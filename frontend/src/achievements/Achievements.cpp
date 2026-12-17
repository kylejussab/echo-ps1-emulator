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
#include <set>
#include <cstdlib>
#include <limits>
#include <optional>
#include <sstream>
#include <rc_api_runtime.h>
#include <rc_api_user.h>
#include "achievements/Signature.h"
#include <map>
#include <filesystem>
#include <cctype>
#include "app/Release.h"

#ifdef __APPLE__
#include <sys/sysctl.h>
#endif

/// @brief A trophy that has been earned but not yet handed to the app, because its badge picture may still be downloading
struct PendingTrophy {
	uint64_t number = 0; // which unlock this is, in the order they happened
	Trophy trophy;
	bool ready = false;  // the picture is on disk, or couldn't be had
};

/// @brief An unlock that was sent to the server and hasn't been answered for good yet. It is kept on disk until it is, so it survives closing the app. It holds no token: that comes from the login that sends it.
struct PendingUnlock {
	std::string username;
	uint32_t achievementId = 0;
	bool hardcore = false;
	std::string gameHash;
	int64_t unlockedAt = 0; // seconds since 1970
};

/// @brief One achievement of a game as the server has it, before it is known what the account did with it
struct ServerTrophy {
	TrophyRecord record;      // everything but the earned time
	bool unlocked = false;    // the server says the account has it
	int64_t unlockTime = 0;   // when, or 0 when the server didn't say
};


/// @brief One run of the all-games trophy sync (see syncAllTrophies())
struct TrophySyncRun {
	rc_client_t* client = nullptr;
	std::string username;                                                   // the account it runs for: the run stops if another one logs in
	std::map<uint32_t, rc_client_all_user_progress_entry_t> serverProgress; // what the server counts for each game of the console
	std::deque<uint32_t> gamesToRebuild;
	uint32_t currentGameId = 0;                                             // the game whose answers are being waited for
	std::string currentTitle;
	std::string currentImageUrl;
	std::vector<ServerTrophy> currentTrophies;
	uint32_t gamesChanged = 0;
	std::function<void(bool, uint32_t)> onFinished;
};

/// @brief Whether hardcore mode may be offered at all. It needs RetroAchievements' verification (see Release.h): until then public builds stay casual. Setting ECHO_DEV_HARDCORE in the environment lets you test hardcore yourself. The server treats an unverified client's hardcore as casual anyway.
bool hardcoreAllowed() {
	return release::hardcoreVerified || SDL_getenv("ECHO_DEV_HARDCORE") != nullptr;
}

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
    std::function<void(const std::string&)> onLoginFailed; // a password login failed: the reason. Set by the app, called on the main thread
	std::function<void(const AchievementsLeaderboardEvent&)> onLeaderboardEvent; // set by the app, called on the main thread
    std::function<void(const AchievementsIndicator&)> onIndicator; // set by the app, called on the main thread
	bool hardcoreWanted = hardcoreAllowed(); // the mode for the next game that loads. Only applied in loadGame(), so the mode never changes mid-session.
    std::function<void(AchievementsNotice)> onNotice; // set by the app, called on the main thread
    std::set<uint32_t> primedAchievements; // the challenge indicators on screen right now
    std::vector<PendingUnlock> pendingUnlocks; // everything in the file at pendingUnlocksPath
	std::string pendingUnlocksPath;
	uint32_t unlocksBeingSent = 0; // requests of the current round after a login that haven't been answered yet
	uint32_t unlocksDelivered = 0; // of those, the ones the server accepted
	std::unique_ptr<TrophySyncRun> trophySync; // null while no all-games sync is running
	std::function<void(bool, uint32_t)> onSyncFinished; // set by the app, called on the main thread, for every sync
	std::map<uint32_t, int64_t> unlockTimes; // when the account unlocked each achievement of the game that was loaded last, in either mode (see rememberUnlockTimes)
};


namespace {

// Unlocks and leaderboard entries are only held back from the server when ECHO_RA_DRY_RUN is set in the environment, so a shipped build can't forget to turn this off
const bool DRY_RUN = SDL_getenv("ECHO_RA_DRY_RUN") != nullptr;

// The server sends its notices about the client ("Warning: Unknown Emulator", "Unsupported Game Version") as fake achievements with ids from here up. They unlock at once and are worth nothing, so they are not trophies.
constexpr uint32_t SERVER_NOTICE_FIRST_ACHIEVEMENT_ID = 101000001;

/// @brief The OS the way the user agent wants it: "macOS 15.1" on a Mac, otherwise just the platform's name
std::string operatingSystemName() {
	std::string name = SDL_GetPlatform();

#ifdef __APPLE__
	char version[64] = {};
	size_t size = sizeof(version);
	if (sysctlbyname("kern.osproductversion", version, &size, nullptr, 0) == 0) {
		name += " ";
		name += version;
	}
#endif

	return name;
}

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


// How often the main loop wakes while unlocks are waiting, so rc_client's retries (which run from update()) happen without any input
constexpr float PENDING_UNLOCKS_POLL_SECONDS = 5.0f;


/// @brief Where an account's trophies are kept: <app data folder>/trophies/<account>. Empty when there is no app data folder.
std::string trophiesFolderPath(const std::string& username) {
	char* preferencesPath = SDL_GetPrefPath(nullptr, "Echo");
	if (!preferencesPath) return std::string();

	const std::string path = std::string(preferencesPath) + "trophies/" + username;
	SDL_free(preferencesPath);
	return path;
}


/// @brief Where unlocks the server hasn't taken yet are kept: <app data folder>/pendingUnlocks.txt. Empty when there is no app data folder.
/// @brief Where an account's unlocks the server hasn't taken yet are kept, next to its trophies: <app data folder>/trophies/<account>/pendingUnlocks.queue. Empty when there is no app data folder.
std::string pendingUnlocksFilePath(const std::string& username) {
	const std::string folder = trophiesFolderPath(username);
	if (folder.empty()) return std::string();

	SDL_CreateDirectory(folder.c_str()); // the account may not have any trophies yet
	return folder + "/pendingUnlocks.queue";
}


std::string checksumSubject(const PendingUnlock& unlock) {
	return unlock.username + "|" + std::to_string(unlock.achievementId) + "|" + (unlock.hardcore ? "1" : "0") + "|" + unlock.gameHash + "|" + std::to_string(unlock.unlockedAt);
}


bool isSameUnlock(const PendingUnlock& first, const PendingUnlock& second) {
	return first.username == second.username && first.achievementId == second.achievementId && first.hardcore == second.hardcore;
}


void savePendingUnlocks(AchievementsContext* context) {
	if (context->pendingUnlocksPath.empty()) return;

	std::string text;
	for (const PendingUnlock& unlock : context->pendingUnlocks) {
		text += unlock.username + "\t" + std::to_string(unlock.achievementId) + "\t" + (unlock.hardcore ? "1" : "0") + "\t" + unlock.gameHash + "\t" + std::to_string(unlock.unlockedAt) + "\t" + std::to_string(signature::of(checksumSubject(unlock))) + "\n";
	}

	// Written next to the real file and renamed over it, so a crash halfway through can't leave a half-written queue behind
	const std::string temporaryPath = context->pendingUnlocksPath + ".tmp";
	if (!SDL_SaveFile(temporaryPath.c_str(), text.data(), text.size()) || !SDL_RenamePath(temporaryPath.c_str(), context->pendingUnlocksPath.c_str())) {
		std::cout << "RetroAchievements: Could not save the pending unlocks to " << context->pendingUnlocksPath << std::endl;
	}
}


/// @brief Reads the account's queue left by earlier sessions. A line that doesn't add up (wrong shape, another account, wrong checksum) is dropped, and the next save leaves it out.
void loadPendingUnlocks(AchievementsContext* context, const std::string& username) {
	context->pendingUnlocks.clear();
	context->pendingUnlocksPath = pendingUnlocksFilePath(username);
	if (context->pendingUnlocksPath.empty()) return;

	size_t fileSize = 0;
	void* fileData = SDL_LoadFile(context->pendingUnlocksPath.c_str(), &fileSize);
	if (!fileData) return; // no file just means nothing is waiting

	std::istringstream lines(std::string(static_cast<const char*>(fileData), fileSize));
	SDL_free(fileData);

	uint32_t rejectedCount = 0;
	std::string line;
	while (std::getline(lines, line)) {
		std::vector<std::string> fields;
		std::istringstream lineStream(line);
		std::string field;
		while (std::getline(lineStream, field, '\t')) fields.push_back(field);

		if (fields.size() != 6 || fields[0] != username) {
			++rejectedCount;
			continue;
		}

		PendingUnlock unlock;
		unlock.username = fields[0];
		unlock.achievementId = static_cast<uint32_t>(std::strtoul(fields[1].c_str(), nullptr, 10));
		unlock.hardcore = fields[2] == "1";
		unlock.gameHash = fields[3];
		unlock.unlockedAt = std::strtoll(fields[4].c_str(), nullptr, 10);

		if (unlock.achievementId == 0 || std::strtoull(fields[5].c_str(), nullptr, 10) != signature::of(checksumSubject(unlock))) {
			++rejectedCount;
			continue;
		}

		context->pendingUnlocks.push_back(std::move(unlock));
	}

	if (rejectedCount > 0) std::cout << "RetroAchievements: Ignored " << rejectedCount << " damaged line(s) in the pending unlocks" << std::endl;
}


void queueUnlock(AchievementsContext* context, const PendingUnlock& unlock) {
	const bool alreadyQueued = std::any_of(context->pendingUnlocks.begin(), context->pendingUnlocks.end(), [&unlock](const PendingUnlock& queued) { return isSameUnlock(queued, unlock); });
	if (alreadyQueued) return; // rc_client sends the same unlock again on every retry

	context->pendingUnlocks.push_back(unlock);
	savePendingUnlocks(context);
}


void removePendingUnlock(AchievementsContext* context, const PendingUnlock& unlock) {
	const auto removed = std::remove_if(context->pendingUnlocks.begin(), context->pendingUnlocks.end(), [&unlock](const PendingUnlock& queued) { return isSameUnlock(queued, unlock); });
	if (removed == context->pendingUnlocks.end()) return;

	context->pendingUnlocks.erase(removed, context->pendingUnlocks.end());
	savePendingUnlocks(context);
}


const PendingUnlock* findPendingUnlock(const AchievementsContext* context, uint32_t achievementId) {
	const auto found = std::find_if(context->pendingUnlocks.begin(), context->pendingUnlocks.end(), [achievementId](const PendingUnlock& queued) { return queued.achievementId == achievementId; });
	return found == context->pendingUnlocks.end() ? nullptr : &*found;
}


/// @brief One value from a url-encoded request body ("r=awardachievement&u=Name&a=123&h=1"). Empty when the parameter isn't there.
std::string formValue(const char* body, const std::string& name) {
	const std::string marker = "&" + name + "=";
	const char* found = std::strstr(body, marker.c_str());
	if (!found) return std::string();

	const char* valueStart = found + marker.size();
	const char* valueEnd = std::strchr(valueStart, '&');
	return valueEnd ? std::string(valueStart, valueEnd) : std::string(valueStart);
}


/// @brief The unlock a request records on the server, or nothing when the request is something else.
std::optional<PendingUnlock> unlockInRequest(const rc_api_request_t* request, rc_client_t* client) {
	if (!request->post_data || !std::strstr(request->post_data, "r=awardachievement")) return std::nullopt;

	const rc_client_user_t* user = rc_client_get_user_info(client);
	if (!user || !user->username) return std::nullopt;

	PendingUnlock unlock;
	unlock.username = user->username;
	unlock.achievementId = static_cast<uint32_t>(std::strtoul(formValue(request->post_data, "a").c_str(), nullptr, 10));
	unlock.hardcore = formValue(request->post_data, "h") == "1";
	unlock.gameHash = formValue(request->post_data, "m");
	if (unlock.achievementId == 0) return std::nullopt;

	// The first send says nothing about time, which means it happened just now. A retry says how many seconds ago.
	const int64_t secondsSinceUnlock = std::strtoll(formValue(request->post_data, "o").c_str(), nullptr, 10);
	unlock.unlockedAt = static_cast<int64_t>(std::time(nullptr)) - secondsSinceUnlock;
	return unlock;
}


/// @brief The server's answer the way rc_client wants it. It points into response, so it is only good while response is.
rc_api_server_response_t toServerResponse(const HttpWorker::Response& response) {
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

	return serverResponse;
}


enum class UnlockAnswer {
	Unanswered, // no answer, or one that sending later could change: the unlock stays queued
	Accepted,   // the server has the unlock (also when it already had it)
	Refused     // the server said no in a way sending again can't change
};


/// @brief Sorts the server's answer to an unlock the way rc_client does when it decides whether to retry
UnlockAnswer answerToUnlock(const rc_api_server_response_t& serverResponse) {
	const int status = serverResponse.http_status_code;
	const bool noAnswer = status == RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR || status == 429 || status == 502 || status == 503 || status == 504 || (status >= 521 && status <= 525) || serverResponse.body_length == 0;
	if (noAnswer) return UnlockAnswer::Unanswered;

	rc_api_award_achievement_response_t parsed;
	const int result = rc_api_process_award_achievement_server_response(&parsed, &serverResponse);

	const bool accepted = result == RC_OK && parsed.response.succeeded;
	const bool explainedRefusal = !accepted && parsed.response.error_message != nullptr; // an answer that isn't JSON (a captive portal's page, say) has no message and isn't final
	const bool loginRefused = result == RC_INVALID_CREDENTIALS || result == RC_EXPIRED_TOKEN || result == RC_ACCESS_DENIED; // the unlock is still good once there is a valid login
	rc_api_destroy_award_achievement_response(&parsed);

	if (accepted) return UnlockAnswer::Accepted;
	return (explainedRefusal && !loginRefused) ? UnlockAnswer::Refused : UnlockAnswer::Unanswered;
}


/// @brief Sends the unlocks earlier sessions couldn't get to the server. Called after every successful login, because the token is only known then and is never kept on disk.
void sendPendingUnlocks(AchievementsContext* context, rc_client_t* client) {
	if (DRY_RUN) return; // serverCall()'s dry run guard doesn't see these requests, so it is checked here

	const rc_client_user_t* user = rc_client_get_user_info(client);
	if (!user || !user->username || !user->token) return;

	// Copied first: an answer removes entries from the real list
	const std::vector<PendingUnlock> unlocksToSend = context->pendingUnlocks;

	const int64_t now = static_cast<int64_t>(std::time(nullptr));

	for (const PendingUnlock& unlock : unlocksToSend) {
		rc_api_award_achievement_request_t parameters;
		std::memset(&parameters, 0, sizeof(parameters));
		parameters.username = user->username;
		parameters.api_token = user->token;
		parameters.achievement_id = unlock.achievementId;
		parameters.hardcore = unlock.hardcore ? 1 : 0;
		parameters.game_hash = unlock.gameHash.c_str();
		parameters.seconds_since_unlock = static_cast<uint32_t>(std::max<int64_t>(1, now - unlock.unlockedAt));

		rc_api_request_t request;
		if (rc_api_init_award_achievement_request(&request, &parameters) == RC_OK) {
			++context->unlocksBeingSent;

			context->http.submit(request.url, request.post_data, true, context->userAgent, [context, unlock](const HttpWorker::Response& response) {
				const rc_api_server_response_t serverResponse = toServerResponse(response);
				const UnlockAnswer answer = answerToUnlock(serverResponse);

				if (answer != UnlockAnswer::Unanswered) removePendingUnlock(context, unlock);
				if (answer == UnlockAnswer::Accepted) ++context->unlocksDelivered;

				// The last answer of the round: tell the player if anything got through
				if (--context->unlocksBeingSent == 0 && context->unlocksDelivered > 0) {
					context->unlocksDelivered = 0;
					if (context->onNotice) context->onNotice(AchievementsNotice::OfflineUnlocksSent);
				}
			});
		}
		rc_api_destroy_request(&request);
	}
}


/// @brief Keeps when the account unlocked each achievement of the game that is starting, in either mode. rc_client only shows the time of the mode it runs in, and until RetroAchievements knows Echo it records Echo's hardcore unlocks as casual ones, so a hardcore session would see no time at all for them.
void rememberUnlockTimes(AchievementsContext* context, const rc_api_server_response_t& serverResponse) {
	rc_api_start_session_response_t session;
	if (rc_api_process_start_session_server_response(&session, &serverResponse) == RC_OK) {
		context->unlockTimes.clear();

		const auto remember = [context](const rc_api_unlock_entry_t* entries, uint32_t count) {
			for (uint32_t entryIndex = 0; entryIndex < count; ++entryIndex) {
				int64_t& time = context->unlockTimes[entries[entryIndex].achievement_id];
				const int64_t when = static_cast<int64_t>(entries[entryIndex].when);
				if (time == 0 || when < time) time = when; // the first time it was earned, in either mode
			}
		};
		remember(session.unlocks, session.num_unlocks);
		remember(session.hardcore_unlocks, session.num_hardcore_unlocks);
	}
	rc_api_destroy_start_session_response(&session);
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
	const bool startsSession = isPost && std::strstr(request->post_data, "r=startsession") != nullptr;

	// An unlock is kept on disk from the moment it is sent until the server has answered it for good, so closing the app before it gets through doesn't lose it
	const std::optional<PendingUnlock> unlock = unlockInRequest(request, client);
	if (unlock) queueUnlock(context, *unlock);

	// The request object is only valid during this call, so everything needed later is copied into the worker's queue
	context->http.submit(request->url, isPost ? request->post_data : "", isPost, context->userAgent, [callback, callbackData, context, unlock, startsSession](const HttpWorker::Response& response) {
        const rc_api_server_response_t serverResponse = toServerResponse(response);

        if (startsSession) rememberUnlockTimes(context, serverResponse);
        if (unlock && answerToUnlock(serverResponse) != UnlockAnswer::Unanswered) removePendingUnlock(context, *unlock);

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


/// @brief The platinum trophy. Its picture is the game's own.
void earnPlatinum(AchievementsContext* context, rc_client_t* client) {
	const rc_client_game_t* game = rc_client_get_game_info(client);
	if (!game) return;

	char imageUrl[256] = {};
	rc_client_game_get_image_url(game, imageUrl, sizeof(imageUrl));
	earnTrophy(context, { game->title, TrophyTier::Platinum, std::string() }, imageUrl);
}


/// @brief Where a game's trophies are kept: <app data folder>/trophies/<account>/<RetroAchievements game id>.txt. Empty when there is no app data folder.
std::string trophiesFilePath(const std::string& username, uint32_t gameId) {
	const std::string folder = trophiesFolderPath(username);
	return folder.empty() ? std::string() : folder + "/" + std::to_string(gameId) + ".txt";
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


TrophyRecord trophyRecordFrom(const rc_api_achievement_definition_t& definition, const TrophyThresholds& thresholds) {
	TrophyRecord record;
	record.id = definition.id;
	record.title = definition.title ? definition.title : "";
	record.description = definition.description ? definition.description : "";
	record.points = definition.points;
	record.tier = thresholds.tierForPoints(definition.points);
	record.rarity = definition.rarity;
	record.badgeUrl = definition.badge_url ? definition.badge_url : "";
	return record;
}


/// @brief A game's trophy list rebuilt from what the server says. Nothing the server doesn't confirm is kept, so an edited file can't hold on to a trophy the account doesn't have.
/// @param previous The copy on disk. It is empty when there is none or its signature isn't genuine.
GameTrophies rebuildTrophies(const AchievementsContext* context, const GameTrophies& previous, const std::string& title, const std::string& imageUrl, const std::vector<ServerTrophy>& serverTrophies) {
	GameTrophies rebuilt;
	rebuilt.setGame(title, imageUrl);

	for (const ServerTrophy& serverTrophy : serverTrophies) {
		TrophyRecord record = serverTrophy.record;

		const auto known = previous.trophies().find(record.id);
		const bool knownEarned = known != previous.trophies().end() && known->second.earnedTime != 0;

		if (serverTrophy.unlocked) {
			if (serverTrophy.unlockTime > 0) record.earnedTime = serverTrophy.unlockTime;
			else record.earnedTime = knownEarned ? known->second.earnedTime : UNKNOWN_EARNED_TIME;
		}
		else if (const PendingUnlock* pendingUnlock = findPendingUnlock(context, record.id)) {
			record.earnedTime = pendingUnlock->unlockedAt; // earned, and the server hasn't taken it yet
		}

		// An earned trophy keeps its tier, so retuning the thresholds never changes what the player has
		if (record.earnedTime != 0 && knownEarned) record.tier = known->second.tier;

		rebuilt.merge(record);
	}

	// The platinum stays earned when RetroAchievements adds trophies later, which the server can't confirm. So it is kept from a genuine copy, but only while the server still confirms every trophy that copy listed.
	bool platinumHolds = previous.platinumEarnedTime() != 0;
	for (const auto& entry : previous.trophies()) {
		const auto now = rebuilt.trophies().find(entry.first);
		if (now != rebuilt.trophies().end() && now->second.earnedTime == 0) platinumHolds = false;
	}
	if (platinumHolds) rebuilt.restorePlatinum(previous.platinumEarnedTime());

	rebuilt.awardPlatinumIfComplete();
	return rebuilt;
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

	GameTrophies previous;
	const bool hadTrophyList = previous.load(context->trophiesPath);

	char imageUrl[256] = {};
	rc_client_game_get_image_url(game, imageUrl, sizeof(imageUrl));

	std::vector<ServerTrophy> serverTrophies;
	rc_client_achievement_list_t* list = rc_client_create_achievement_list(client, RC_CLIENT_ACHIEVEMENT_CATEGORY_PROMOTED, RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE);
	if (list) {
		for (uint32_t bucketIndex = 0; bucketIndex < list->num_buckets; ++bucketIndex) {
			const rc_client_achievement_bucket_t& bucket = list->buckets[bucketIndex];

			for (uint32_t achievementIndex = 0; achievementIndex < bucket.num_achievements; ++achievementIndex) {
				const rc_client_achievement_t* achievement = bucket.achievements[achievementIndex];
				if (achievement->id >= SERVER_NOTICE_FIRST_ACHIEVEMENT_ID) continue;

				ServerTrophy serverTrophy;
				serverTrophy.record = trophyRecordFrom(achievement, context->trophyThresholds, 0);
				serverTrophy.unlocked = achievement->unlocked != RC_CLIENT_ACHIEVEMENT_UNLOCKED_NONE;
                
				// The server's own time first: rc_client's is 0 for anything unlocked in the other mode
				const auto unlockTime = context->unlockTimes.find(achievement->id);
				serverTrophy.unlockTime = unlockTime != context->unlockTimes.end() ? unlockTime->second : static_cast<int64_t>(achievement->unlock_time);
				serverTrophies.push_back(std::move(serverTrophy));
			}
		}
		rc_client_destroy_achievement_list(list);
	}

	context->trophies = rebuildTrophies(context, previous, game->title, imageUrl, serverTrophies);

	// A game with no achievements gets no file
	if (context->trophies.trophies().empty()) {
		if (context->onNotice) context->onNotice(AchievementsNotice::TrophyListNotFound);
		return;
	}

	// A list that is the same as the one on disk has nothing to save or announce. One that is new (or wasn't genuine) always counts as changed.
	if (hadTrophyList && context->trophies.serialize() == previous.serialize()) return;

	saveTrophies(context);
	if (context->onNotice) context->onNotice(hadTrophyList ? AchievementsNotice::TrophiesSynced : AchievementsNotice::TrophiesAdded);
}


/// @brief Sends a request built by rcheevos and hands the server's answer to onAnswer, on the main thread
void sendRequest(AchievementsContext* context, const rc_api_request_t& request, std::function<void(const rc_api_server_response_t&)> onAnswer) {
	const bool isPost = request.post_data != nullptr;

	context->http.submit(request.url, isPost ? request.post_data : "", isPost, context->userAgent, [onAnswer](const HttpWorker::Response& response) {
		const rc_api_server_response_t serverResponse = toServerResponse(response);
		onAnswer(serverResponse);
	});
}


void finishTrophySync(AchievementsContext* context, bool succeeded) {
	const std::unique_ptr<TrophySyncRun> run = std::move(context->trophySync); // taken out first, so what the callbacks do can start another sync
	if (!run) return;
	if (run->onFinished) run->onFinished(succeeded, run->gamesChanged);
	if (context->onSyncFinished) context->onSyncFinished(succeeded, run->gamesChanged);
}


/// @brief The games whose list on disk doesn't match what the server counts: no list for a game the account has unlocks in, or a list whose earned and total counts differ. This is also the audit that finds files that claim more than the account has.
std::deque<uint32_t> gamesNeedingRebuild(const AchievementsContext* context, const TrophySyncRun& run) {
	std::set<uint32_t> gameIds;
	for (const auto& entry : run.serverProgress) {
		if (entry.second.num_unlocked_achievements > 0) gameIds.insert(entry.first);
	}

	// Every list on disk is checked too, whether or not the server says the account has anything in that game
	std::error_code error;
	for (std::filesystem::directory_iterator it(trophiesFolderPath(run.username), error); !error && it != std::filesystem::directory_iterator(); it.increment(error)) {
		const std::filesystem::path& path = it->path();
		const std::string stem = path.stem().string();
		if (path.extension() != ".txt" || stem.empty() || !std::all_of(stem.begin(), stem.end(), [](unsigned char character) { return std::isdigit(character) != 0; })) continue;

		gameIds.insert(static_cast<uint32_t>(std::strtoul(stem.c_str(), nullptr, 10)));
	}

	std::deque<uint32_t> needed;
	for (const uint32_t gameId : gameIds) {
		GameTrophies local;
		if (!local.load(trophiesFilePath(run.username, gameId))) {
			needed.push_back(gameId); // no list, or one that isn't genuine
			continue;
		}

		// What the server has taken is what counts: an unlock still waiting in the queue isn't on the server yet
		uint32_t confirmedEarned = 0;
		for (const auto& entry : local.trophies()) {
			if (entry.second.earnedTime != 0 && !findPendingUnlock(context, entry.first)) ++confirmedEarned;
		}

		const auto serverEntry = run.serverProgress.find(gameId);
		const uint32_t serverUnlocked = serverEntry != run.serverProgress.end() ? serverEntry->second.num_unlocked_achievements : 0;
		const uint32_t serverTotal = serverEntry != run.serverProgress.end() ? serverEntry->second.num_achievements : 0;

		if (confirmedEarned != serverUnlocked || local.trophies().size() != serverTotal) needed.push_back(gameId);
	}
	return needed;
}


void rebuildNextGame(AchievementsContext* context);


/// @brief Both answers for a game are in: its list is made and saved
void saveSyncedGame(AchievementsContext* context) {
	TrophySyncRun& run = *context->trophySync;

	// The game that is loaded syncs itself, with the dates the server gives a running game
	const rc_client_game_t* loadedGame = rc_client_get_game_info(run.client);
	if (loadedGame && loadedGame->id == run.currentGameId) return;

	const std::string path = trophiesFilePath(run.username, run.currentGameId);
	if (path.empty()) return;

	GameTrophies previous;
	const bool hadTrophyList = previous.load(path);

	const GameTrophies rebuilt = rebuildTrophies(context, previous, run.currentTitle, run.currentImageUrl, run.currentTrophies);
	if (hadTrophyList && rebuilt.serialize() == previous.serialize()) return;

	if (rebuilt.save(path)) ++run.gamesChanged;
}


void userUnlocksFetched(AchievementsContext* context, const rc_api_server_response_t& serverResponse) {
	if (!context->trophySync) return;
	TrophySyncRun& run = *context->trophySync;

	rc_api_fetch_user_unlocks_response_t unlocks;
	const int result = rc_api_process_fetch_user_unlocks_server_response(&unlocks, &serverResponse);
	if (result != RC_OK || !unlocks.response.succeeded) {
		rc_api_destroy_fetch_user_unlocks_response(&unlocks);
		finishTrophySync(context, false);
		return;
	}

	const std::set<uint32_t> unlockedIds(unlocks.achievement_ids, unlocks.achievement_ids + unlocks.num_achievement_ids);
	rc_api_destroy_fetch_user_unlocks_response(&unlocks);

	uint32_t unlockedCount = 0;
	for (ServerTrophy& serverTrophy : run.currentTrophies) {
		serverTrophy.unlocked = unlockedIds.count(serverTrophy.record.id) != 0;
		if (serverTrophy.unlocked) ++unlockedCount;
	}

	// If the server's own count for the game disagrees with the list it just gave, say so: this game will be rebuilt on every login until it is looked at
	const auto serverEntry = run.serverProgress.find(run.currentGameId);
	if (serverEntry != run.serverProgress.end() && serverEntry->second.num_unlocked_achievements != unlockedCount) {
		std::cout << "RetroAchievements: Game " << run.currentGameId << " has " << unlockedCount << " unlocked achievements in its list, the server counts " << serverEntry->second.num_unlocked_achievements << std::endl;
	}

	saveSyncedGame(context);
	rebuildNextGame(context);
}


void gameDataFetched(AchievementsContext* context, const rc_api_server_response_t& serverResponse) {
	if (!context->trophySync) return;
	TrophySyncRun& run = *context->trophySync;

	rc_api_fetch_game_data_response_t gameData;
	const int result = rc_api_process_fetch_game_data_server_response(&gameData, &serverResponse);
	if (result != RC_OK || !gameData.response.succeeded) {
		rc_api_destroy_fetch_game_data_response(&gameData);
		finishTrophySync(context, false);
		return;
	}

	run.currentTitle = gameData.title ? gameData.title : "";
	run.currentImageUrl = gameData.image_url ? gameData.image_url : "";

	run.currentTrophies.clear();
	for (uint32_t achievementIndex = 0; achievementIndex < gameData.num_achievements; ++achievementIndex) {
		const rc_api_achievement_definition_t& definition = gameData.achievements[achievementIndex];
		if (definition.category != RC_ACHIEVEMENT_CATEGORY_PROMOTED || definition.id >= SERVER_NOTICE_FIRST_ACHIEVEMENT_ID) continue;

		ServerTrophy serverTrophy;
		serverTrophy.record = trophyRecordFrom(definition, context->trophyThresholds);
		run.currentTrophies.push_back(std::move(serverTrophy));
	}
	rc_api_destroy_fetch_game_data_response(&gameData);

	// A game with no achievements gets no list
	if (run.currentTrophies.empty()) {
		rebuildNextGame(context);
		return;
	}

	const rc_client_user_t* user = rc_client_get_user_info(run.client);
	if (!user || run.username != user->username) {
		finishTrophySync(context, false);
		return;
	}

	rc_api_fetch_user_unlocks_request_t parameters;
	std::memset(&parameters, 0, sizeof(parameters));
	parameters.username = user->username;
	parameters.api_token = user->token;
	parameters.game_id = run.currentGameId;

	rc_api_request_t request;
	const bool built = rc_api_init_fetch_user_unlocks_request(&request, &parameters) == RC_OK;
	if (built) sendRequest(context, request, [context](const rc_api_server_response_t& answer) { userUnlocksFetched(context, answer); });
	rc_api_destroy_request(&request);

	if (!built) finishTrophySync(context, false);
}


/// @brief Takes the next game that needs a list and asks the server for its achievements. The games go one at a time, so a sync is never a burst of requests.
void rebuildNextGame(AchievementsContext* context) {
	TrophySyncRun& run = *context->trophySync;

	const rc_client_user_t* user = rc_client_get_user_info(run.client);
	if (!user || run.username != user->username) {
		finishTrophySync(context, false);
		return;
	}

	if (run.gamesToRebuild.empty()) {
		finishTrophySync(context, true);
		return;
	}

	run.currentGameId = run.gamesToRebuild.front();
	run.gamesToRebuild.pop_front();

	rc_api_fetch_game_data_request_t parameters;
	std::memset(&parameters, 0, sizeof(parameters));
	parameters.username = user->username;
	parameters.api_token = user->token;
	parameters.game_id = run.currentGameId;

	rc_api_request_t request;
	const bool built = rc_api_init_fetch_game_data_request(&request, &parameters) == RC_OK;
	if (built) sendRequest(context, request, [context](const rc_api_server_response_t& answer) { gameDataFetched(context, answer); });
	rc_api_destroy_request(&request);

	if (!built) finishTrophySync(context, false);
}


void allProgressFetched(int result, const char* errorMessage, rc_client_all_user_progress_t* list, rc_client_t*, void* userData) {
	AchievementsContext* context = static_cast<AchievementsContext*>(userData);
	if (!context->trophySync) {
		if (list) rc_client_destroy_all_user_progress(list);
		return;
	}
	TrophySyncRun& run = *context->trophySync;

	if (result != RC_OK || !list) {
		std::cout << "RetroAchievements: Could not fetch the account's progress: " << (errorMessage ? errorMessage : "unknown error") << std::endl;
		finishTrophySync(context, false);
		return;
	}

	for (uint32_t entryIndex = 0; entryIndex < list->num_entries; ++entryIndex) {
		run.serverProgress[list->entries[entryIndex].game_id] = list->entries[entryIndex];
	}

	rc_client_destroy_all_user_progress(list);

	run.gamesToRebuild = gamesNeedingRebuild(context, run);
	if (!run.gamesToRebuild.empty()) std::cout << "RetroAchievements: Syncing the trophies of " << run.gamesToRebuild.size() << " game(s)" << std::endl;

	rebuildNextGame(context);
}


/// @brief Starts the all-games trophy sync. False when one is already running or nobody is logged in.
bool beginTrophySync(AchievementsContext* context, rc_client_t* client, std::function<void(bool, uint32_t)> onFinished) {
	const rc_client_user_t* user = rc_client_get_user_info(client);
	if (context->trophySync || !user || !user->username) return false;

	context->trophySync = std::make_unique<TrophySyncRun>();
	context->trophySync->client = client;
	context->trophySync->username = user->username;
	context->trophySync->onFinished = std::move(onFinished);

	rc_client_begin_fetch_all_user_progress(client, RC_CONSOLE_PLAYSTATION, allProgressFetched, context);
	return true;
}


/// @brief An achievement's badge picture, the way its trophy shows it
std::string badgeUrlOf(const rc_client_achievement_t* achievement) {
	char badgeUrl[256] = {};
	rc_client_achievement_get_image_url(achievement, RC_CLIENT_ACHIEVEMENT_STATE_UNLOCKED, badgeUrl, sizeof(badgeUrl));
	return badgeUrl;
}


void sendIndicator(AchievementsContext* context, AchievementsIndicator::Type type, bool visible, uint32_t id, const std::string& badgeUrl, const std::string& text) {
    if (!context->onIndicator) return;

	AchievementsIndicator indicator;
	indicator.type = type;
	indicator.visible = visible;
	indicator.id = id;
	indicator.badgeUrl = badgeUrl;
	indicator.text = text;
	context->onIndicator(indicator);
}


/// @brief True when the account already has this achievement's trophy. The list was brought up to date from the server's unlocks (any mode, any emulator) when the game loaded, and an unlock is saved to it the moment it happens, even offline.
bool trophyAlreadyEarned(const AchievementsContext* context, uint32_t achievementId) {
	const auto found = context->trophies.trophies().find(achievementId);
	return found != context->trophies.trophies().end() && found->second.earnedTime != 0;
}

/// @brief Every achievement, leaderboard and server event arrives here. Only logged for now: the toasts and overlay come later.
void handleEvent(const rc_client_event_t* event, rc_client_t* client) {
    AchievementsContext* context = static_cast<AchievementsContext*>(rc_client_get_userdata(client));

    switch (event->type) {
        case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED: {
			std::cout << "RetroAchievements: Achievement Triggered: " << event->achievement->title << " - " << event->achievement->description;
			if (DRY_RUN) std::cout << "  [dry run: NOT sent to RetroAchievements]";
			std::cout << std::endl;

			if (event->achievement->id >= SERVER_NOTICE_FIRST_ACHIEVEMENT_ID) {
				// The server's own notice about the client. The one the player needs is that Echo isn't verified yet, so its hardcore unlocks are recorded as casual.
				if (event->achievement->title && std::strstr(event->achievement->title, "Unknown Emulator") && context->onNotice) context->onNotice(AchievementsNotice::UnknownEmulator);
				break;
			}

			const TrophyRecord record = trophyRecordFrom(event->achievement, context->trophyThresholds, std::time(nullptr));

            // The account already has it, and rc_client triggered it again because it only counts the mode it is running in. It is still sent, which is all that should happen: no second trophy.
			if (trophyAlreadyEarned(context, record.id)) break;

			// While the dry run is on nothing is kept: the server doesn't get these unlocks, so the account doesn't have them either
			bool platinumAwarded = false;
			if (!DRY_RUN) {
				const bool changed = context->trophies.merge(record);
				platinumAwarded = context->trophies.awardPlatinumIfComplete();
				if (changed || platinumAwarded) saveTrophies(context);
			}

			earnTrophy(context, { record.title, record.tier, std::string() }, record.badgeUrl);
			if (platinumAwarded) earnPlatinum(context, client);
			break;
		}

        case RC_CLIENT_EVENT_LEADERBOARD_STARTED:
        case RC_CLIENT_EVENT_LEADERBOARD_FAILED:
        case RC_CLIENT_EVENT_LEADERBOARD_SUBMITTED:
            if (context->onLeaderboardEvent && event->leaderboard) {
                AchievementsLeaderboardEvent leaderboardEvent;
                leaderboardEvent.title = event->leaderboard->title;

                if (event->type == RC_CLIENT_EVENT_LEADERBOARD_STARTED) {
                    leaderboardEvent.type = AchievementsLeaderboardEvent::Type::Started;
                }
                else if (event->type == RC_CLIENT_EVENT_LEADERBOARD_FAILED) {
                    leaderboardEvent.type = AchievementsLeaderboardEvent::Type::Failed;
                }
                else {
                    leaderboardEvent.type = AchievementsLeaderboardEvent::Type::Submitted;
                    leaderboardEvent.value = event->leaderboard->tracker_value;
                }
                context->onLeaderboardEvent(leaderboardEvent);
            }
            break;

        case RC_CLIENT_EVENT_LEADERBOARD_SCOREBOARD:
            if (context->onLeaderboardEvent && event->leaderboard && event->leaderboard_scoreboard) {
                AchievementsLeaderboardEvent leaderboardEvent;
                leaderboardEvent.type = AchievementsLeaderboardEvent::Type::Scoreboard;
                leaderboardEvent.title = event->leaderboard->title;
                leaderboardEvent.value = event->leaderboard_scoreboard->submitted_score;
                leaderboardEvent.rank = event->leaderboard_scoreboard->new_rank;
                leaderboardEvent.entries = event->leaderboard_scoreboard->num_entries;
                context->onLeaderboardEvent(leaderboardEvent);
            }
            break;

        case RC_CLIENT_EVENT_GAME_COMPLETED:
			// The platinum is announced when the trophy list awards it (see ACHIEVEMENT_TRIGGERED)
			std::cout << "RetroAchievements: *** GAME COMPLETED" << std::endl;
			break;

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

        case RC_CLIENT_EVENT_ACHIEVEMENT_CHALLENGE_INDICATOR_SHOW:
        case RC_CLIENT_EVENT_ACHIEVEMENT_CHALLENGE_INDICATOR_HIDE:
            if (event->achievement) {
                const bool primed = event->type == RC_CLIENT_EVENT_ACHIEVEMENT_CHALLENGE_INDICATOR_SHOW;
                if (primed) context->primedAchievements.insert(event->achievement->id);
                else context->primedAchievements.erase(event->achievement->id);

                sendIndicator(context, AchievementsIndicator::Type::Challenge, primed, event->achievement->id, badgeUrlOf(event->achievement), std::string());
            }
            break;

        case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_SHOW:
        case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_UPDATE:
            if (event->achievement) sendIndicator(context, AchievementsIndicator::Type::Progress, true, event->achievement->id, badgeUrlOf(event->achievement), event->achievement->measured_progress);
            break;

        case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_HIDE:
            // A hide event has no achievement attached. There is only one progress indicator at a time, so no id is needed.
            sendIndicator(context, AchievementsIndicator::Type::Progress, false, 0, std::string(), std::string());
            break;

        case RC_CLIENT_EVENT_LEADERBOARD_TRACKER_SHOW:
        case RC_CLIENT_EVENT_LEADERBOARD_TRACKER_UPDATE: // fires every frame while a timer runs
        case RC_CLIENT_EVENT_LEADERBOARD_TRACKER_HIDE:
            if (event->leaderboard_tracker) sendIndicator(context, AchievementsIndicator::Type::LeaderboardTracker, event->type != RC_CLIENT_EVENT_LEADERBOARD_TRACKER_HIDE, event->leaderboard_tracker->id, std::string(), event->leaderboard_tracker->display);
            break;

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

        if (!usedToken && context->onLoginFailed) {
            context->onLoginFailed(errorMessage ? errorMessage : rc_error_str(result));
        }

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

    if (user->username) {
		loadPendingUnlocks(context, user->username);
		sendPendingUnlocks(context, client);
		beginTrophySync(context, client, nullptr);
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
    
	if (rc_client_get_hardcore_enabled(client) && context->onNotice) context->onNotice(AchievementsNotice::HardcoreMode);          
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
	context->userAgent = "Echo/" + release::versionString() + " (" + operatingSystemName() + ")";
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

void Achievements::setOnIndicator(std::function<void(const AchievementsIndicator&)> callback) {
    context->onIndicator = std::move(callback);
}


void Achievements::setOnLeaderboardEvent(std::function<void(const AchievementsLeaderboardEvent&)> callback) {
    context->onLeaderboardEvent = std::move(callback);
}


void Achievements::setOnNotice(std::function<void(AchievementsNotice)> callback) {
	context->onNotice = std::move(callback);
}


void Achievements::setOnLoginFailed(std::function<void(const std::string&)> callback) {
    context->onLoginFailed = std::move(callback);
}


void Achievements::logout() {
    // A sync that is running belongs to the account that is leaving. What the server answers for it later finds no sync and is ignored.
    if (context->trophySync) finishTrophySync(context.get(), false);

    context->primedAchievements.clear();
    context->pendingUnlocks.clear(); // still in the account's file
    context->pendingUnlocksPath.clear();

    rc_client_logout(client); // also unloads the game

	context->trophySync.reset();        // a sync that is running belongs to the account that is leaving
	context->pendingUnlocks.clear();    // the file stays on disk and is sent the next time that account signs in
	context->pendingUnlocksPath.clear();
	context->unlockTimes.clear();
	context->trophies = GameTrophies();
	context->trophiesPath.clear();
    context->console = nullptr;
}


void Achievements::beginLogin(const std::string& username, const std::string& password) {
    rc_client_begin_login_with_password(client, username.c_str(), password.c_str(), passwordLoginFinished, nullptr);
}


void Achievements::beginLoginWithToken(const std::string& username, const std::string& token) {
    rc_client_begin_login_with_token(client, username.c_str(), token.c_str(), tokenLoginFinished, nullptr);
}


bool Achievements::syncAllTrophies(std::function<void(bool succeeded, uint32_t gamesChanged)> onFinished) {
	return beginTrophySync(context.get(), client, std::move(onFinished));
}


void Achievements::setHardcoreEnabled(bool enabled) {
    context->hardcoreWanted = enabled && hardcoreAllowed();
}

void Achievements::setOnSyncFinished(std::function<void(bool, uint32_t)> callback) {
	context->onSyncFinished = std::move(callback);
}

bool Achievements::isSyncing() const {
	return context->trophySync != nullptr;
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
    context->primedAchievements.clear();
    rc_client_unload_game(client);
    context->console = nullptr;
}


std::vector<AchievementLiveState> Achievements::liveStates() const {
	std::vector<AchievementLiveState> states;
	if (!context->console) return states;

	rc_client_achievement_list_t* list = rc_client_create_achievement_list(client, RC_CLIENT_ACHIEVEMENT_CATEGORY_PROMOTED, RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE);
	if (!list) return states;

	for (uint32_t bucketIndex = 0; bucketIndex < list->num_buckets; ++bucketIndex) {
		const rc_client_achievement_bucket_t& bucket = list->buckets[bucketIndex];

		for (uint32_t achievementIndex = 0; achievementIndex < bucket.num_achievements; ++achievementIndex) {
			const rc_client_achievement_t* achievement = bucket.achievements[achievementIndex];
			if (achievement->id >= SERVER_NOTICE_FIRST_ACHIEVEMENT_ID) continue;
			if (achievement->unlocked != RC_CLIENT_ACHIEVEMENT_UNLOCKED_NONE) continue;

			AchievementLiveState state;
			state.id = achievement->id;
			state.measuredProgress = achievement->measured_progress;
			state.measuredPercent = achievement->measured_percent;
			state.primed = context->primedAchievements.count(achievement->id) != 0;

			if (!state.measuredProgress.empty() || state.primed) states.push_back(std::move(state));
		}
	}

	rc_client_destroy_achievement_list(list);
	return states;
}


void Achievements::doFrame() {
    if (context->console) {
        rc_client_do_frame(client);
    }
}


void Achievements::update() {
	context->http.pumpCompleted();

	// Unlocks that didn't reach the server are retried from rc_client_idle(). It has to run with no game loaded too, or an unlock made just before a game was closed waits until the next game starts.
	rc_client_idle(client);
}


float Achievements::secondsUntilWake() const {
	return context->pendingUnlocks.empty() ? std::numeric_limits<float>::infinity() : PENDING_UNLOCKS_POLL_SECONDS;
}

