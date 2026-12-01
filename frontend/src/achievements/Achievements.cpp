#include <algorithm>
#include <cstring>
#include <iostream>
#include <memory>
#include <rc_api_request.h>
#include <rc_client.h>
#include <rc_consoles.h>
#include <rc_error.h>
#include <rc_hash.h>
#include "Achievements.h"
#include "AchievementsHttp.h"
#include "cdrom/Disc.h"
#include "core/PlayStation.h"
#include <deque>
#include <SDL3/SDL.h>
#include <ctime>
#include "achievements/GameTrophies.h"

// Git-ignored file holding ECHO_RA_USERNAME and ECHO_RA_PASSWORD as string literals. Add "*.local.h" to .gitignore.
#if __has_include("AchievementsCredentials.local.h")
#include "AchievementsCredentials.local.h"
#define ECHO_HAS_LOCAL_RA_CREDENTIALS 1
#endif


/// @brief A trophy that has been earned but not yet handed to the app, because its badge picture may still be downloading
struct PendingTrophy {
	uint64_t number = 0; // which unlock this is, in the order they happened
	Trophy trophy;
	bool ready = false;  // the picture is on disk, or couldn't be had
};


/// @brief What rc_client's callbacks reach through its userdata.
struct AchievementsContext {
    HttpWorker http;
    PlayStation* console = nullptr; // the console whose memory is read, null when no game is loaded
    std::string userAgent;
    std::function<void(const Trophy&)> onTrophyEarned; // set by the app, called on the main thread
	TrophyThresholds trophyThresholds;                 // which points make which tier
    std::deque<PendingTrophy> pendingTrophies; // in the order the trophies were earned
	uint64_t nextTrophyNumber = 0;
    GameTrophies trophies;    // the loaded game's trophies, as kept on disk
	std::string trophiesPath; // where they are saved. Empty until a game's trophies have been synced.
    std::string loadedGameId;                                          // the library's id for the game being loaded (see loadGame)
	std::function<void(const std::string&, uint32_t)> onGameIdentified; // set by the app, called on the main thread
    std::function<void(const std::string&, const std::string&)> onLoginSucceeded; // username and token, set by the app, called on the main thread
    std::function<void()> onStoredTokenRejected;                                  // set by the app, called on the main thread
    bool hardcoreWanted = true; // the mode for the next game that loads. Only applied in loadGame(), so the mode never changes mid-session.
    std::function<void(AchievementsNotice)> onNotice; // set by the app, called on the main thread
};


namespace {

// DRY RUN. While true, achievements and leaderboards are evaluated and their events are raised, but nothing is ever submitted to RetroAchievements, so testing can't credit the account. Two independent safeguards enforce it:
//   1. rc_client's spectator mode, which skips the unlock and leaderboard server calls (set in the constructor, before any game loads).
//   2. serverCall() refuses any unlock or leaderboard request that gets through anyway and prints a loud warning.
// Set this to false only when the integration is ready to record real unlocks.
constexpr bool DRY_RUN = true;

// The server sends its notices about the client ("Warning: Unknown Emulator", "Unsupported Game Version") as fake achievements with ids from here up. They unlock at once and are worth nothing, so they are not trophies.
constexpr uint32_t SERVER_NOTICE_FIRST_ACHIEVEMENT_ID = 101000001;

// RetroAchievements reads this to negotiate versions and to decide whether hardcore unlocks are accepted: "<product>/<numeric version>", no spaces in the product name. Bump the version when the emulator version changes.
constexpr const char* USER_AGENT_PRODUCT = "Echo/0.1.0";

constexpr uint32_t SECTOR_HEADER_BYTES = 24;     // a Mode 2 Form 1 sector: 12 bytes of sync, 4 of header and 8 of subheader come before the data
constexpr uint32_t SECTOR_DATA_BYTES = 2048;
constexpr uint32_t RAW_SECTOR_BYTES = 2352;


/// @brief rc_client asks for memory through this, in RetroAchievements' PlayStation address space (see Bus::peekAchievementMemory). It reads without side effects, and returns 0 for "no memory read".
uint32_t readMemory(uint32_t address, uint8_t* buffer, uint32_t byteCount, rc_client_t* client) {
    AchievementsContext* context = static_cast<AchievementsContext*>(rc_client_get_userdata(client));
    if (!context->console) {
        return 0;
    }

    return context->console->peekAchievementMemory(address, buffer, byteCount);
}


/// @brief True for the requests that record an unlock or a leaderboard entry on the server.
bool isSubmission(const rc_api_request_t* request) {
    // "awardachievement" is a prefix match on purpose: it also catches a batched variant
    static const char* const submissionTypes[] = { "r=awardachievement", "r=submitlbentry" };

    for (const char* submissionType : submissionTypes) {
        if ((request->post_data && std::strstr(request->post_data, submissionType)) || (request->url && std::strstr(request->url, submissionType))) {
            return true;
        }
    }

    return false;
}


/// @brief rc_client calls this whenever it needs to talk to the server. The request is handed to the HTTP worker, and the result comes back through HttpWorker::pumpCompleted().
void serverCall(const rc_api_request_t* request, rc_client_server_callback_t callback, void* callbackData, rc_client_t* client) {
    AchievementsContext* context = static_cast<AchievementsContext*>(rc_client_get_userdata(client));

    if (DRY_RUN && isSubmission(request)) {
        // Spectator mode should have kept this from ever being asked. If this line prints, something let a submission through.
        std::cout << "RetroAchievements: !!! DRY RUN: blocked a request that would have recorded an unlock or leaderboard entry on the server !!!" << std::endl;

        // Answer with a non-retryable error, or rc_client would keep trying to send it
        context->http.deliverLocally(HttpWorker::Response{}, [callback, callbackData](const HttpWorker::Response&) {
            static const char message[] = "Blocked by Echo's dry run";

            rc_api_server_response_t serverResponse;
            std::memset(&serverResponse, 0, sizeof(serverResponse));
            serverResponse.body = message;
            serverResponse.body_length = sizeof(message) - 1;
            serverResponse.http_status_code = RC_API_SERVER_RESPONSE_CLIENT_ERROR;
            callback(&serverResponse, callbackData);
        });
        return;
    }

    const bool isPost = request->post_data != nullptr;

    // The request object is only valid during this call, so everything needed later is copied into the worker's queue
    context->http.submit(request->url, isPost ? request->post_data : "", isPost, context->userAgent,
        [callback, callbackData](const HttpWorker::Response& response) {
            rc_api_server_response_t serverResponse;
            std::memset(&serverResponse, 0, sizeof(serverResponse));

            if (response.statusCode == 0) {
                // No HTTP answer at all. Pass the error text through and tell rc_client it may retry.
                serverResponse.body = response.errorMessage.c_str();
                serverResponse.body_length = response.errorMessage.size();
                serverResponse.http_status_code = RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
            }
            else {
                serverResponse.body = response.body.c_str();
                serverResponse.body_length = response.body.size();
                serverResponse.http_status_code = response.statusCode;
            }

            // The callback must be called with the same callbackData rc_client gave us, whatever the outcome
            callback(&serverResponse, callbackData);
        });
}


void logMessage(const char* message, const rc_client_t* client) {
    (void)client;
    std::cout << "RetroAchievements: " << message << std::endl;
}


bool isPng(const std::string& data) {
	static const unsigned char signature[] = { 0x89, 'P', 'N', 'G' };
	return data.size() > sizeof(signature) && std::memcmp(data.data(), signature, sizeof(signature)) == 0;
}


/// @brief Where a downloaded picture is kept: <app data folder>/badges/<the end of the url>. "https://media.retroachievements.org/Badge/12345.png" becomes "Badge_12345.png" (the slash becomes an underscore, so the name can't point out of the folder). Empty when it can't be worked out.
std::string badgeCachePath(const std::string& imageUrl) {
	const size_t hostStart = imageUrl.find("://");
	const size_t pathStart = imageUrl.find('/', hostStart == std::string::npos ? 0 : hostStart + 3);
	if (pathStart == std::string::npos) return std::string();

	std::string fileName = imageUrl.substr(pathStart + 1);
	if (fileName.empty()) return std::string();
	std::replace(fileName.begin(), fileName.end(), '/', '_');

	char* preferencesPath = SDL_GetPrefPath(nullptr, "Echo");
	if (!preferencesPath) return std::string();
	const std::string folder = std::string(preferencesPath) + "badges";
	SDL_free(preferencesPath);

	SDL_CreateDirectory(folder.c_str());
	return folder + "/" + fileName;
}


/// @brief Hands the app the trophies at the front of the line whose pictures are settled. One that is still downloading holds back the ones after it, so trophies always arrive in the order they were earned.
void deliverReadyTrophies(AchievementsContext* context) {
	while (!context->pendingTrophies.empty() && context->pendingTrophies.front().ready) {
		const Trophy trophy = std::move(context->pendingTrophies.front().trophy);
		context->pendingTrophies.pop_front();

		if (context->onTrophyEarned) context->onTrophyEarned(trophy);
	}
}


/// @brief A trophy has been earned. It goes to the app once its picture is on disk: straight away when it was downloaded before, otherwise after the download. If the picture can't be had, the trophy still goes, without one.
void earnTrophy(AchievementsContext* context, Trophy trophy, const std::string& imageUrl) {
	const uint64_t number = context->nextTrophyNumber++;
	const std::string cachePath = imageUrl.empty() ? std::string() : badgeCachePath(imageUrl);

	const bool cached = !cachePath.empty() && SDL_GetPathInfo(cachePath.c_str(), nullptr);
	if (cached) trophy.badgeImagePath = cachePath;

	const bool needsDownload = !cachePath.empty() && !cached;
	context->pendingTrophies.push_back({ number, std::move(trophy), !needsDownload });

	if (needsDownload) {
		context->http.submit(imageUrl.c_str(), "", false, context->userAgent, [context, number, cachePath](const HttpWorker::Response& response) {
			auto pending = std::find_if(context->pendingTrophies.begin(), context->pendingTrophies.end(), [number](const PendingTrophy& entry) { return entry.number == number; });

			if (pending != context->pendingTrophies.end()) {
				// Only a real picture is kept, so a bad download can't leave a broken file behind for good
				if (response.statusCode == 200 && isPng(response.body) && SDL_SaveFile(cachePath.c_str(), response.body.data(), response.body.size())) {
					pending->trophy.badgeImagePath = cachePath;
				}
				pending->ready = true;
			}
			deliverReadyTrophies(context);
		});
	}

	deliverReadyTrophies(context);
}


/// @brief Where a game's trophies are kept: <app data folder>/trophies/<account>/<RetroAchievements game id>.txt. Empty when there is no app data folder.
std::string trophiesFilePath(const std::string& username, uint32_t gameId) {
	char* preferencesPath = SDL_GetPrefPath(nullptr, "Echo");
	if (!preferencesPath) return std::string();

	const std::string path = std::string(preferencesPath) + "trophies/" + username + "/" + std::to_string(gameId) + ".txt";
	SDL_free(preferencesPath);
	return path;
}


TrophyRecord trophyRecordFrom(const rc_client_achievement_t* achievement, const TrophyThresholds& thresholds, int64_t earnedTime) {
	TrophyRecord record;
	record.id = achievement->id;
	record.title = achievement->title;
	record.description = achievement->description;
	record.points = achievement->points;
	record.tier = thresholds.tierForPoints(achievement->points);
	record.earnedTime = earnedTime;
	record.rarity = achievement->rarity; // the percent of players who have earned it

	char badgeUrl[256] = {};
	rc_client_achievement_get_image_url(achievement, RC_CLIENT_ACHIEVEMENT_STATE_UNLOCKED, badgeUrl, sizeof(badgeUrl));
	record.badgeUrl = badgeUrl;
	return record;
}


void saveTrophies(AchievementsContext* context) {
	if (context->trophiesPath.empty()) return;

	if (!context->trophies.save(context->trophiesPath)) {
		std::cout << "RetroAchievements: Could not save the trophies to " << context->trophiesPath << std::endl;
	}
}


/// @brief Brings the loaded game's trophies on disk up to date from what rc_client knows: new achievements are added, the details of known ones are refreshed, and what the account has earned (possibly on another emulator) is recorded. Called once the game has loaded.
void syncTrophies(AchievementsContext* context, rc_client_t* client) {
	const rc_client_game_t* game = rc_client_get_game_info(client);
	const rc_client_user_t* user = rc_client_get_user_info(client);
	if (!game || !user) return;

	context->trophiesPath = trophiesFilePath(user->username, game->id);
	context->trophies = GameTrophies();
	if (context->trophiesPath.empty()) return;

    const bool hadTrophyList = SDL_GetPathInfo(context->trophiesPath.c_str(), nullptr);
	context->trophies.load(context->trophiesPath); // no file yet just means this game is new to the list

	char imageUrl[256] = {};
	rc_client_game_get_image_url(game, imageUrl, sizeof(imageUrl));
	bool changed = context->trophies.setGame(game->title, imageUrl);

	rc_client_achievement_list_t* list = rc_client_create_achievement_list(client, RC_CLIENT_ACHIEVEMENT_CATEGORY_PROMOTED, RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE);
	if (list) {
		for (uint32_t bucketIndex = 0; bucketIndex < list->num_buckets; ++bucketIndex) {
			const rc_client_achievement_bucket_t& bucket = list->buckets[bucketIndex];

			for (uint32_t achievementIndex = 0; achievementIndex < bucket.num_achievements; ++achievementIndex) {
				const rc_client_achievement_t* achievement = bucket.achievements[achievementIndex];
				if (achievement->id >= SERVER_NOTICE_FIRST_ACHIEVEMENT_ID) continue;

				int64_t earnedTime = 0;
				if (achievement->unlocked != RC_CLIENT_ACHIEVEMENT_UNLOCKED_NONE) {
					earnedTime = achievement->unlock_time > 0 ? static_cast<int64_t>(achievement->unlock_time) : static_cast<int64_t>(std::time(nullptr));
				}

				changed |= context->trophies.merge(trophyRecordFrom(achievement, context->trophyThresholds, earnedTime));
			}
		}
		rc_client_destroy_achievement_list(list);
	}

	changed |= context->trophies.awardPlatinumIfComplete();

	// A game with no achievements gets no file
	if (context->trophies.trophies().empty()) {
		if (context->onNotice) context->onNotice(AchievementsNotice::TrophyListNotFound);
		return;
	}

	// A list that was already up to date has nothing to save or announce. A list that is new always counts as changed.
	if (!changed) return;

	saveTrophies(context);
	if (context->onNotice) context->onNotice(hadTrophyList ? AchievementsNotice::TrophiesSynced : AchievementsNotice::TrophiesAdded);
}


/// @brief Every achievement, leaderboard and server event arrives here. Only logged for now: the toasts and overlay come later.
void handleEvent(const rc_client_event_t* event, rc_client_t* client) {
    AchievementsContext* context = static_cast<AchievementsContext*>(rc_client_get_userdata(client));

    switch (event->type) {
        case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED: {
			std::cout << "RetroAchievements: *** ACHIEVEMENT TRIGGERED: " << event->achievement->title << " - " << event->achievement->description;
			if (DRY_RUN) std::cout << "  [dry run: NOT sent to RetroAchievements]";
			std::cout << std::endl;

			if (event->achievement->id >= SERVER_NOTICE_FIRST_ACHIEVEMENT_ID) break;

			const TrophyRecord record = trophyRecordFrom(event->achievement, context->trophyThresholds, std::time(nullptr));

			// While the dry run is on nothing is kept: the server doesn't get these unlocks, so the account doesn't have them either
			if (!DRY_RUN) {
				const bool changed = context->trophies.merge(record);
				const bool platinumAwarded = context->trophies.awardPlatinumIfComplete();
				if (changed || platinumAwarded) saveTrophies(context);
			}

			earnTrophy(context, { record.title, record.tier, std::string() }, record.badgeUrl);
			break;
		}

        case RC_CLIENT_EVENT_GAME_COMPLETED: {
			std::cout << "RetroAchievements: *** GAME COMPLETED" << std::endl;

			// The platinum. Its picture is the game's own.
			const rc_client_game_t* game = rc_client_get_game_info(client);
			if (game) {
				char imageUrl[256] = {};
				rc_client_game_get_image_url(game, imageUrl, sizeof(imageUrl));
				earnTrophy(context, { game->title, TrophyTier::Platinum, std::string() }, imageUrl);
			}
			break;
		}

        case RC_CLIENT_EVENT_RESET:
            // rc_client only asks for this when hardcore is switched on with a game loaded. The mode is only set in loadGame(), so it should never arrive.
            std::cout << "RetroAchievements: Unexpected reset request" << std::endl;
            break;

        case RC_CLIENT_EVENT_DISCONNECTED:
			std::cout << "RetroAchievements: Connection lost, unlocks are queued until it is back" << std::endl;
			if (context->onNotice) context->onNotice(AchievementsNotice::ConnectionLost);
			break;

		case RC_CLIENT_EVENT_RECONNECTED:
			std::cout << "RetroAchievements: Connection restored" << std::endl;
			if (context->onNotice) context->onNotice(AchievementsNotice::ConnectionRestored);
			break;

        case RC_CLIENT_EVENT_SERVER_ERROR:
            std::cout << "RetroAchievements: Server error (" << event->server_error->api << "): " << event->server_error->error_message << std::endl;
            break;

        case RC_CLIENT_EVENT_LEADERBOARD_TRACKER_UPDATE:
            break; // fires every frame while a timer runs

        default:
            std::cout << "RetroAchievements: Event " << event->type << std::endl;
            break;
    }
}


/// @brief What both kinds of login do with the server's answer. usedToken says whether this login was made with a saved token.
void handleLoginResult(int result, const char* errorMessage, rc_client_t* client, bool usedToken) {
    AchievementsContext* context = static_cast<AchievementsContext*>(rc_client_get_userdata(client));

    if (result != RC_OK) {
        std::cout << "RetroAchievements: Login failed: " << (errorMessage ? errorMessage : rc_error_str(result)) << std::endl;

        // Only a refusal of the credentials means the saved token is dead. No network, a timeout or a server hiccup says nothing about it, so the token stays.
        const bool tokenRefused = result == RC_INVALID_CREDENTIALS || result == RC_EXPIRED_TOKEN;
        if (usedToken && tokenRefused && context->onStoredTokenRejected) {
            context->onStoredTokenRejected();
        }
        return;
    }

    // The token is deliberately never printed
    const rc_client_user_t* user = rc_client_get_user_info(client);
    std::cout << "RetroAchievements: Logged in as " << user->display_name << " (" << user->score << " points)" << std::endl;

    if (context->onLoginSucceeded && user->username && user->token) {
        context->onLoginSucceeded(user->username, user->token);
    }
}


void passwordLoginFinished(int result, const char* errorMessage, rc_client_t* client, void* userData) {
    (void)userData;
    handleLoginResult(result, errorMessage, client, false);
}


void tokenLoginFinished(int result, const char* errorMessage, rc_client_t* client, void* userData) {
    (void)userData;
    handleLoginResult(result, errorMessage, client, true);
}


void gameLoaded(int result, const char* errorMessage, rc_client_t* client, void* userData) {
	(void)userData;

	AchievementsContext* context = static_cast<AchievementsContext*>(rc_client_get_userdata(client));

	if (result != RC_OK) {
		std::cout << "RetroAchievements: Game load failed: " << (errorMessage ? errorMessage : rc_error_str(result)) << std::endl;

		// A failed load can also just be the network, which says nothing about the game, so only an unknown game counts
		if (result == RC_NO_GAME_LOADED && context->onNotice) context->onNotice(AchievementsNotice::TrophyListNotFound);
		return;
	}

    const rc_client_game_t* game = rc_client_get_game_info(client);

    rc_client_user_game_summary_t summary;
    rc_client_get_user_game_summary(client, &summary);

    // A large "unsupported" count usually means the memory address mapping is wrong
    std::cout << "RetroAchievements: Game loaded: " << (game ? game->title : "?")
          << " - " << summary.num_promoted_achievements + summary.num_unpromoted_achievements
          << " achievements (" << summary.num_unlocked_achievements
          << " unlocked, " << summary.num_unsupported_achievements
          << " unsupported) [" << (rc_client_get_hardcore_enabled(client) ? "hardcore" : "casual") << "]" << std::endl;
    
	if (context->onGameIdentified && game) context->onGameIdentified(context->loadedGameId, game->id);
	syncTrophies(context, client);
}


// Disc hashing. rhash identifies a PlayStation disc by reading its files through these callbacks, which sit on top of the emulator's own Disc class so .cue/.bin and .chd both work. Each opened track gets its own Disc, separate from the console's, so hashing never disturbs the drive.

struct DiscTrackHandle {
    Disc disc;
    uint32_t firstSector = 0; // the absolute sector (in Disc's numbering) where the track's data starts
};


/// @brief Opens the disc image and finds the requested track. rhash passes a track number, or one of the RC_HASH_CDTRACK_ constants.
void* openDiscTrack(const char* path, uint32_t requestedTrack) {
    std::unique_ptr<DiscTrackHandle> handle = std::make_unique<DiscTrackHandle>();
    if (!handle->disc.load(path, false)) {
        return nullptr;
    }

    const Disc::Track* track = nullptr;
    const uint32_t trackCount = handle->disc.getTrackCount();

    if (requestedTrack == RC_HASH_CDTRACK_LAST) {
        track = handle->disc.getTrack(static_cast<int>(trackCount));
    }
    else if (requestedTrack >= 1 && requestedTrack <= trackCount) {
        track = handle->disc.getTrack(static_cast<int>(requestedTrack));
    }
    else {
        // RC_HASH_CDTRACK_FIRST_DATA, and anything else rhash might ask for: the first data track
        for (uint32_t trackNumber = 1; trackNumber <= trackCount && !track; ++trackNumber) {
            const Disc::Track* candidate = handle->disc.getTrack(static_cast<int>(trackNumber));
            if (candidate && candidate->type == Disc::TrackType::Mode2_2352) {
                track = candidate;
            }
        }
    }

    if (!track) {
        return nullptr;
    }

    handle->firstSector = track->startLogicalBlockAddress;
    return handle.release();
}


/// @brief Reads one sector's user data: the 2048 bytes after the 24-byte header, which is what the ISO 9660 filesystem on the disc sits in.
size_t readDiscSector(void* trackHandle, uint32_t sector, void* buffer, size_t requestedBytes) {
    DiscTrackHandle* handle = static_cast<DiscTrackHandle*>(trackHandle);

    uint8_t rawSector[RAW_SECTOR_BYTES];
    if (!handle->disc.readSector(sector, rawSector)) {
        return 0;
    }

    const size_t byteCount = std::min<size_t>(requestedBytes, SECTOR_DATA_BYTES);
    std::memcpy(buffer, rawSector + SECTOR_HEADER_BYTES, byteCount);
    return byteCount;
}


void closeDiscTrack(void* trackHandle) {
    delete static_cast<DiscTrackHandle*>(trackHandle);
}


uint32_t firstDiscTrackSector(void* trackHandle) {
    return static_cast<DiscTrackHandle*>(trackHandle)->firstSector;
}

} // namespace


Achievements::Achievements() : context(std::make_unique<AchievementsContext>()) {
    client = rc_client_create(readMemory, serverCall);
    rc_client_set_userdata(client, context.get());

    rc_client_enable_logging(client, RC_CLIENT_LOG_LEVEL_VERBOSE, logMessage);
    rc_client_set_event_handler(client, handleEvent);

    // Hardcore is chosen per game, in loadGame(): the mode never changes while a game is loaded

    // Spectator mode has to be on before a game loads: unlock and leaderboard events are raised as usual, but the server calls that record them never happen
    if (DRY_RUN) {
        rc_client_set_spectator_mode_enabled(client, 1);
        std::cout << "RetroAchievements: DRY RUN is on: unlocks only trigger locally, nothing is recorded on the account." << std::endl;
    }

    // Tell rhash how to read a disc
    rc_hash_callbacks_t hashCallbacks;
    std::memset(&hashCallbacks, 0, sizeof(hashCallbacks));
    hashCallbacks.cdreader.open_track = openDiscTrack;
    hashCallbacks.cdreader.read_sector = readDiscSector;
    hashCallbacks.cdreader.close_track = closeDiscTrack;
    hashCallbacks.cdreader.first_track_sector = firstDiscTrackSector;
    rc_client_set_hash_callbacks(client, &hashCallbacks);

    // The server reads this to decide which clients it trusts, so it carries the rcheevos version too: "Echo/0.1.0 rcheevos/12.x"
    char versionClause[64] = {};
    rc_client_get_user_agent_clause(client, versionClause, sizeof(versionClause));
    context->userAgent = USER_AGENT_PRODUCT;
    if (versionClause[0] != '\0') {
        context->userAgent += " ";
        context->userAgent += versionClause;
    }
}


Achievements::~Achievements() {
    rc_client_destroy(client);
    client = nullptr;
}


void Achievements::setWakeCallback(std::function<void()> callback) {
    context->http.setWakeCallback(std::move(callback));
}


void Achievements::setOnTrophyEarned(std::function<void(const Trophy&)> callback) {
	context->onTrophyEarned = std::move(callback);
}

void Achievements::setOnGameIdentified(std::function<void(const std::string&, uint32_t)> callback) {
	context->onGameIdentified = std::move(callback);
}

void Achievements::setOnLoginSucceeded(std::function<void(const std::string&, const std::string&)> callback) {
    context->onLoginSucceeded = std::move(callback);
}


void Achievements::setOnStoredTokenRejected(std::function<void()> callback) {
    context->onStoredTokenRejected = std::move(callback);
}


void Achievements::setOnNotice(std::function<void(AchievementsNotice)> callback) {
	context->onNotice = std::move(callback);
}

void Achievements::beginLogin(const std::string& username, const std::string& password) {
    rc_client_begin_login_with_password(client, username.c_str(), password.c_str(), passwordLoginFinished, nullptr);
}


void Achievements::beginLoginWithToken(const std::string& username, const std::string& token) {
    rc_client_begin_login_with_token(client, username.c_str(), token.c_str(), tokenLoginFinished, nullptr);
}


void Achievements::beginLoginWithLocalCredentials() {
#ifdef ECHO_HAS_LOCAL_RA_CREDENTIALS
    beginLogin(ECHO_RA_USERNAME, ECHO_RA_PASSWORD);
#else
    std::cout << "RetroAchievements: No AchievementsCredentials.local.h found, skipping login." << std::endl;
#endif
}


void Achievements::setHardcoreEnabled(bool enabled) {
    context->hardcoreWanted = enabled;
}


bool Achievements::isHardcoreActive() const {
    return context->console && rc_client_get_hardcore_enabled(client);
}


std::string Achievements::cachedBadgePath(const std::string& imageUrl) {
    const std::string path = badgeCachePath(imageUrl);
    return (!path.empty() && SDL_GetPathInfo(path.c_str(), nullptr)) ? path : std::string();
}


void Achievements::downloadBadges(const std::vector<std::string>& imageUrls, std::function<void(const std::string&, const std::string&)> onDownloaded) {
    for (const std::string& imageUrl : imageUrls) {
        if (imageUrl.empty()) continue;

        const std::string cachePath = badgeCachePath(imageUrl);
        if (cachePath.empty() || SDL_GetPathInfo(cachePath.c_str(), nullptr)) continue;

        context->http.submit(imageUrl.c_str(), "", false, context->userAgent, [imageUrl, cachePath, onDownloaded](const HttpWorker::Response& response) {
            // Only a real picture is kept, so a bad download can't leave a broken file behind for good
            if (response.statusCode == 200 && isPng(response.body) && SDL_SaveFile(cachePath.c_str(), response.body.data(), response.body.size())) {
                if (onDownloaded) onDownloaded(imageUrl, cachePath);
            }
        });
    }
}


std::string Achievements::username() const {
    const rc_client_user_t* user = rc_client_get_user_info(client);
    return (user && user->username) ? std::string(user->username) : std::string();
}


void Achievements::loadGame(PlayStation& console, const std::string& discPath, const std::string& gameId) {
    context->console = &console;
    context->loadedGameId = gameId;

    // Set before the game loads, never after: switching to hardcore with a game loaded makes rc_client ask for a reset
    rc_client_set_hardcore_enabled(client, context->hardcoreWanted ? 1 : 0);

    rc_client_begin_identify_and_load_game(client, RC_CONSOLE_PLAYSTATION, discPath.c_str(), nullptr, 0, gameLoaded, nullptr);
}


void Achievements::unloadGame() {
    rc_client_unload_game(client);
    context->console = nullptr;
}


void Achievements::doFrame() {
    if (context->console) {
        rc_client_do_frame(client);
    }
}


void Achievements::update() {
    context->http.pumpCompleted();

    // While the game is paused do_frame isn't called, and this keeps the session alive. Calling it while frames run is harmless.
    if (rc_client_is_game_loaded(client)) {
        rc_client_idle(client);
    }
}
