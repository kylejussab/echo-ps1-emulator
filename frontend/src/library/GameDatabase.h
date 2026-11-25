#pragma once

#include "library/GameInfo.h"
#include "library/GameScanner.h"
#include <string>
#include <unordered_map>

class GameDatabase {
public:
	// Loads lines like:  SCUS-94900|Crash Bandicoot|Naughty Dog
	bool load(const std::string& path);

	// Turns a scanned game into display-ready info, using the dictionary where it can
	GameInfo describe(const ScannedGame& scanned) const;

private:
	struct Entry {
		std::string name;
		std::string developer;
	};

	std::unordered_map<std::string, Entry> entries; // keyed by uppercase serial
};