#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "achievements/Trophy.h"

struct rc_client_t;
class PlayStation;
struct AchievementsContext; // what rc_client's callbacks reach through its userdata: the HTTP worker and the running console (defined in the .cpp)

/// @brief Something about the RetroAchievements connection or the game's trophy list that is worth telling the player.
enum class AchievementsNotice {
	TrophiesAdded,      // the game's trophy list was created from RetroAchievements for the first time
	TrophiesSynced,     // the game already had a trophy list, and it was brought up to date
	ConnectionLost,     // the server can't be reached, so unlocks are queued until it can
	ConnectionRestored,  // the server can be reached again and the queued unlocks went through
    TrophyListNotFound, // RetroAchievements doesn't know the game, or has no achievements for it
    HardcoreMode,       // the game loaded in hardcore mode (RetroAchievements requires the mode to be shown when a game starts)
    UnknownEmulator,     // the server doesn't know Echo yet, so it records hardcore unlocks as casual
    OfflineUnlocksSent, // unlocks that couldn't be sent earlier (offline, or the app was closed) reached the server
};

/// @brief Something the in-game HUD keeps on screen while a game runs.
struct AchievementsIndicator {
	enum class Type {
		Challenge,          // an achievement is primed: every condition but the last is true
		Progress,           // the progress of a measured achievement changed ("42/100")
		LeaderboardTracker  // a leaderboard attempt is running, with its time or score
	};

	Type type = Type::Challenge;
	bool visible = true;   // false: take it off the screen
	uint32_t id = 0;       // the achievement's id (Challenge, Progress) or the leaderboard's (LeaderboardTracker)
	std::string badgeUrl;  // Challenge and Progress: the achievement's badge picture
	std::string text;      // Progress: "42/100". LeaderboardTracker: the running time or score.
};

/// @brief A leaderboard event worth telling the player about.
struct AchievementsLeaderboardEvent {
	enum class Type {
		Started,    // an attempt has started
		Failed,     // the attempt failed
		Submitted,  // the attempt was submitted, with its value
		Scoreboard  // the server answered with the player's rank
	};

	Type type = Type::Started;
	std::string title;       // the leaderboard's name
	std::string value;       // Submitted: the value that was submitted ("01:23.45"). Scoreboard: the submitted score.
	uint32_t rank = 0;       // Scoreboard only
	uint32_t entries = 0;    // Scoreboard only: how many entries the leaderboard has
};

/// @brief What a locked achievement of the loaded game is doing right now, for the trophy list.
struct AchievementLiveState {
	uint32_t id = 0;
	std::string measuredProgress; // "42/100", empty when the achievement doesn't measure anything
	float measuredPercent = 0.0f; // how far along that is, 0 to 100
	bool primed = false;          // a challenge whose conditions are met right now (the same as its badge on the HUD)
};

/// @brief Connects the emulator to RetroAchievements through the rcheevos rc_client runtime. rcheevos does no networking and draws nothing, so this class supplies the HTTP layer, the memory, the disc hashing, and receives the events.
/// @note Everything here must be called from one thread (the app's main thread). rc_client is never touched from the HTTP worker thread.
/// @note While DRY_RUN is true in Achievements.cpp, unlocks and leaderboard entries are never sent to the server: they only trigger locally.
class Achievements {
public:
    Achievements();
    ~Achievements();
    Achievements(const Achievements&) = delete;
    Achievements& operator=(const Achievements&) = delete;


    /// @brief Sets a function called from the HTTP worker thread whenever a server response is ready. It must be thread-safe, for example by pushing an SDL event. The app uses it to wake its main loop, which can otherwise sleep until the next input event. Set it before logging in.
    void setWakeCallback(std::function<void()> callback);

    
    /// @brief Sets a function called when an achievement unlocks, with the trophy it becomes. It runs on the main thread, from inside doFrame() or update(), so it must not call back into this class. Set it before loading a game.
	void setOnTrophyEarned(std::function<void(const Trophy&)> callback);


    /// @brief Sets a function called when RetroAchievements has identified the loaded game, with the library's id for it and the RetroAchievements game id. It runs on the main thread, from inside update(), so it must not call back into this class. Set it before loading a game. It is not called for a disc RetroAchievements doesn't know.
    void setOnGameIdentified(std::function<void(const std::string&, uint32_t)> callback);


    /// @brief Sets a function called when a login succeeds, with the account's username and the login token the server gave for it. It runs on the main thread, from inside update(), so it must not call back into this class. Save both and use beginLoginWithToken() next time: the token is what is kept on disk, never the password. It is called after a token login too, with the same token, so only write it if it changed. Set it before logging in.
    void setOnLoginSucceeded(std::function<void(const std::string& username, const std::string& token)> callback);


    /// @brief Sets a function called when a login with a saved token was refused because the token is no longer valid (it was reset on the site, or it expired). A network failure doesn't count: the token is still good then. It runs on the main thread, from inside update(), so it must not call back into this class. Forget the saved token when it is called. Set it before logging in.
    void setOnStoredTokenRejected(std::function<void()> callback);


    /// @brief Sets a function called when a login with a password is refused or can't be made, with the reason to show the player. Not called for a saved-token login (see setOnStoredTokenRejected). Runs on the main thread, from inside update(). Set it before logging in.
    void setOnLoginFailed(std::function<void(const std::string& reason)> callback);

    
    /// @brief Logs the account out and drops what belongs to it: the loaded game's achievements, a running trophy sync, and the queued unlocks (they stay in the account's file for its next login). Safe when nobody is logged in.
    void logout();


    /// @brief Sets a function called when something in AchievementsNotice happens. It runs on the main thread, from inside doFrame() or update(), so it must not call back into this class. Set it before logging in.
    /// @note ConnectionLost and ConnectionRestored come from unlocks and leaderboard entries failing to reach the server, so they never happen while DRY_RUN is true.
    void setOnNotice(std::function<void(AchievementsNotice)> callback);


    /// @brief Sets a function called when something the in-game HUD shows appears, changes or goes away. It runs on the main thread, from inside doFrame(), so it must not call back into this class. Set it before loading a game.
    void setOnIndicator(std::function<void(const AchievementsIndicator&)> callback);


    /// @brief Sets a function called for leaderboard attempts starting, failing and being submitted, and for the rank the server gives back. It runs on the main thread, from inside doFrame() or update(), so it must not call back into this class. Set it before loading a game.
    void setOnLeaderboardEvent(std::function<void(const AchievementsLeaderboardEvent&)> callback);


    /// @brief Chooses whether the next game that loads runs in hardcore mode, RetroAchievements' no-assists mode. The mode is only read when loadGame() is called and never changes while a game is loaded: RetroAchievements doesn't allow switching to hardcore mid-session without a full reset of the game, so a change made while a game is loaded waits for the next one. On by default once RetroAchievements has verified Echo (see Release.h). Until then it can't be turned on
    void setHardcoreEnabled(bool enabled);


    /// @brief True while a game is loaded in hardcore mode. The app has to show this during play, and anything RetroAchievements forbids in hardcore (cheats, rewind, slow motion, frame advance, loading save states, memory editors, debuggers) has to check it before it works.
    bool isHardcoreActive() const;

    /// @brief The locked achievements of the loaded game that are measuring something or are primed. Empty when no game is loaded. A snapshot: call it when the trophy list opens.
    std::vector<AchievementLiveState> liveStates() const;


    /// @brief Where a trophy's picture is kept once it is on disk, or an empty string while it isn't (see downloadBadges()).
    /// @param imageUrl A trophy's badge url (TrophyRecord::badgeUrl).
    static std::string cachedBadgePath(const std::string& imageUrl);


    /// @brief Downloads the pictures that aren't on disk yet and keeps them where cachedBadgePath() finds them. The ones that already are, or can't be, are skipped. Asynchronous.
    /// @param imageUrls Badge urls (TrophyRecord::badgeUrl).
    /// @param onDownloaded Called once for each picture that arrived, with its url and where it is now. It runs on the main thread, from inside update(), so it must not call back into this class. It can be called after the screen that asked has gone, so it has to check.
    void downloadBadges(const std::vector<std::string>& imageUrls, std::function<void(const std::string&, const std::string&)> onDownloaded);


    /// @brief How long the main loop may sleep before it has to call update() again. Unlocks the server hasn't taken yet are retried on a timer from update(), and nothing else wakes the loop. Infinity when nothing is waiting.
	float secondsUntilWake() const;


    /// @brief The RetroAchievements account that is logged in. Empty until the login has been answered.
    std::string username() const;


    /// @brief Starts an asynchronous login. The result is printed to the console when the server answers.
    /// @param username The RetroAchievements username.
    /// @param password The account's password. Only used for this call: the server returns a token for later logins.
    void beginLogin(const std::string& username, const std::string& password);


    /// @brief Starts an asynchronous login with a token saved from an earlier login. The result is printed to the console when the server answers.
    /// @param username The RetroAchievements username the token belongs to.
    /// @param token The token that setOnLoginSucceeded() delivered.
    void beginLoginWithToken(const std::string& username, const std::string& token);


    /// @brief Brings the trophy lists of every PS1 game on the logged-in account up to date from the server, including games that were never played in Echo. Lists that already match what the server counts are left alone, and a list that claims more than the account has is rebuilt. Games that need it go one at a time. Asynchronous: it runs after every login by itself, and this runs it again (the settings menu's sync button).
	/// @param onFinished Called once on the main thread when the sync ends, with whether it got through and how many lists were created or changed. A game that is loaded is skipped: it syncs itself when it loads.
	/// @return false when a sync is already running or nobody is logged in. onFinished is not called then.
	bool syncAllTrophies(std::function<void(bool succeeded, uint32_t gamesChanged)> onFinished = nullptr);


    /// @brief Sets a function called when an all-games trophy sync ends, whether syncAllTrophies() started it or a login did, with whether it got through and how many lists were created or changed. It runs on the main thread, from inside update(). Set it before logging in.
    void setOnSyncFinished(std::function<void(bool succeeded, uint32_t gamesChanged)> callback);

    
    /// @brief True while an all-games trophy sync is running.
    bool isSyncing() const;

    /// @brief Identifies the disc, fetches its achievements and starts watching the console's memory. Asynchronous: the outcome is printed when the server answers. Call it right after the console has powered on with this disc.
    /// @param console The running console. It must outlive the game: call unloadGame() before it is destroyed.
    /// @param discPath The .cue or .chd that is in the drive.
    /// @param gameId The game's id in the library (see GameInfo::id), which setOnGameIdentified() hands back with the RetroAchievements game it turned out to be.
    void loadGame(PlayStation& console, const std::string& discPath, const std::string& gameId);


    /// @brief Stops watching the game. Safe to call with nothing loaded. Call it before the console is destroyed.
    void unloadGame();


    /// @brief Checks the achievements against the console's memory. Call once after every emulated frame.
    void doFrame();


    /// @brief Delivers finished HTTP responses to rc_client and does its periodic housekeeping. Call once per pass of the main loop, whether or not a game is running.
    void update();

private:
    std::unique_ptr<AchievementsContext> context; // declared first so it outlives the client: destroying the client can still queue a request
    rc_client_t* client = nullptr;
};
