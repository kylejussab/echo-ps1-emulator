#pragma once

#include <cstdint>
#include <map>
#include <string>
#include "achievements/Trophy.h"

// The earned time of a trophy that is earned but whose date isn't known: Unix time 1. The server says which trophies an account has without saying when (it only tells a running game), so a game synced without being played gets this. The next time the game loads, the server's real date replaces it.
inline constexpr int64_t UNKNOWN_EARNED_TIME = 1;

// One trophy of one game, as kept on disk
struct TrophyRecord {
	uint32_t id = 0;        // RetroAchievements' id for the achievement
	std::string title;
	std::string description;
	uint32_t points = 0;
	TrophyTier tier = TrophyTier::Bronze;
	std::string badgeUrl;   // the picture's address. The picture itself is downloaded when it is needed.
	int64_t earnedTime = 0; // Unix time in seconds, 0 while it isn't earned
	float rarity = -1.0f;   // the percent of players who have earned it (RetroAchievements' unlock rate), -1 while that isn't known
};

// Everything kept about one game's trophies: the game's title and picture, its trophies, and whether the platinum is earned.
// Kept on disk in a plain text file (see save()), one per game.
class GameTrophies {
public:
	const std::string& title() const { return m_title; }
	const std::string& imageUrl() const { return m_imageUrl; }

	// 0 while the platinum isn't earned
	int64_t platinumEarnedTime() const { return m_platinumEarnedTime; }

	// One entry per achievement, in id order
	const std::map<uint32_t, TrophyRecord>& trophies() const { return m_trophies; }

	// Returns whether anything changed
	bool setGame(const std::string& title, const std::string& imageUrl);

	// Adds a trophy that isn't here yet. A known one has its title, description, points and picture refreshed, because RetroAchievements' authors edit those.
	// A trophy that is earned stays earned with the time it had, and keeps its tier. One that isn't earned yet becomes earned when the incoming one is.
	// Returns whether anything changed.
	bool merge(const TrophyRecord& incoming);

	// The platinum is earned once every trophy is, and then stays earned, even if more trophies are added later. Returns whether it was just awarded.
	bool awardPlatinumIfComplete();

	// The counts the dashboard's trophy widget shows (the same numbers as the top of the game's own trophy page)
	TrophySummary summary() const;

	// The text of the list as it is kept in a file, without the signature. Two lists with the same text are the same list.
	std::string serialize() const;

	// Takes over the earned platinum of an earlier copy of this game's list (see syncTrophies in Achievements.cpp)
	void restorePlatinum(int64_t earnedTime) { m_platinumEarnedTime = earnedTime; }

	// A file that doesn't exist (yet), or whose signature isn't genuine, returns false and leaves this empty
	bool load(const std::string& filePath);
	bool save(const std::string& filePath) const;

private:
	std::string m_title;
	std::string m_imageUrl;
	int64_t m_platinumEarnedTime = 0;
	std::map<uint32_t, TrophyRecord> m_trophies;
};