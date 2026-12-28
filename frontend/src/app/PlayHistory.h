#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include "app/UserData.h"
#include "library/GameLibrary.h"

// What the player has played, and for how long. It keeps the saved numbers (UserData) and the library's copy of them in step.
//
// It knows nothing about the screen. When a number changes it says so through a callback, and whoever shows that number (the tiles) updates it.
class PlayHistory {
public:
	explicit PlayHistory(GameLibrary& library) : m_library(library) {}

	bool load() { return m_userData.load(); }

	// Copies the saved numbers onto the games. Has to run after every scan, because a scan starts from fresh GameInfo.
	void apply();

	// The game was just started: it is now the one played last. Saved right away, so a crash during the game doesn't lose it.
	void recordPlayed(const std::string& gameId);

	// Adds time played to the saved total (the session counts it, see GameSession::setOnPlaytime)
	void addPlayTime(const std::string& gameId, int64_t seconds);

	// Where the order of the games changed. Only the games that are sorted by it need to be built again.
	void setOnLastPlayedChanged(std::function<void(const std::string& gameId)> callback) { m_onLastPlayed = std::move(callback); }

	// Where a game's total time played changed
	void setOnPlayTimeChanged(std::function<void(const std::string& gameId, int64_t totalSeconds)> callback) { m_onPlayTime = std::move(callback); }

	// Links a library game to its RetroAchievements game. Saved straight away, and only when it changes.
	void setRetroAchievementsGameId(const std::string& gameId, uint32_t retroAchievementsId);

	// Whether the player has this game in their favorites
	bool isFavorite(const std::string& gameId) const { return m_userData.isFavorite(gameId); }

	// Adds the game to the favorites or takes it out. Saved straight away, and only when it changes.
	void setFavorite(const std::string& gameId, bool favorite);

private:
	GameLibrary& m_library;
	UserData m_userData;

	std::function<void(const std::string&)> m_onLastPlayed;
	std::function<void(const std::string&, int64_t)> m_onPlayTime;
};
