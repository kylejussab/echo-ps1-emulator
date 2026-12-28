#pragma once

#include "library/GameScanner.h" // for DiscInfo
#include "library/Region.h"
#include <string>
#include <vector>
#include <cstdint>
#include <optional>

// Everything the UI knows about one game.
struct GameInfo {
	std::string id;                // unique key (serial of disc 1, or the cue path if there's no serial)
	std::string name;              // display name, e.g. "Crash Team Racing"
	std::string developer;         // e.g. "Naughty Dog", or "Unknown"
	std::vector<DiscInfo> discs;   // one entry per disc, sorted by disc number. Always at least one.
	std::optional<int64_t> lastPlayed; // Unix time (seconds) of the last launch, empty if never played
	int64_t timePlayedSeconds = 0; // total time spent actively in the game
	uint32_t retroAchievementsId = 0; // the game's id on RetroAchievements, 0 until it has been identified (see PlayHistory::setRetroAchievementsGameId)
	Region region = Region::Unknown; // from the disc serial, Unknown if the serial couldn't be read or isn't recognised

	// From games.db. Empty or 0 means the game isn't in the database, or the field was left blank.
	std::string regionName;            // "North America", "Europe", "Japan" as written in games.db
	std::string releaseDate;           // "YYYY-MM-DD", empty if unknown
	std::vector<std::string> genres;   // up to 2, e.g. { "Action", "Platform" }
	int minPlayers = 0;                // 0 = unknown
	int maxPlayers = 0;                // equal to minPlayers when games.db has a single number
	int discCount = 0;                 // how many discs the game has according to games.db, 0 = unknown
	float rating = 0.0f;               // LaunchBox rating, 0 = unrated / unknown
	std::string synopsis;
	std::string controlsId;            // key into controls.db, empty if there's no control guide
};