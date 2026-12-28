#pragma once

#include "library/GameInfo.h"
#include "library/GameScanner.h"
#include <string>
#include <unordered_map>
#include <vector>

class GameDatabase {
public:
	// Loads lines like:
	//   Serial|Title|Region|Release|Developer|Genre|Players|Discs|Rating|Synopsis|Controls(optional)|crash-team-racing
	//   SCUS-94426|Crash Team Racing|North America|1999-10-19|Naughty Dog|Racing|1-4|1|4.5|The self-proclaimed...
	bool load(const std::string& path);

	// Turns a scanned game into display-ready info, using the dictionary where it can
	GameInfo describe(const ScannedGame& scanned) const;

private:
	struct Entry {
		std::string name;
		std::string regionName;
		std::string releaseDate;
		std::string developer;
		std::vector<std::string> genres;
		int minPlayers = 0;
		int maxPlayers = 0;
		int discCount = 0;
		float rating = 0.0f;
		std::string synopsis;
		std::string controlsId;
	};

	std::unordered_map<std::string, Entry> entries; // keyed by uppercase serial
};