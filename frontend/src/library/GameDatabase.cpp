#include "library/GameDatabase.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iostream>

namespace {

// Column order in games.db
enum Column : size_t {
	ColSerial,
	ColTitle,
	ColRegion,
	ColRelease,
	ColDeveloper,
	ColGenre,
	ColPlayers,
	ColDiscs,
	ColRating,
	ColSynopsis,
	ColControls,
	ColumnCount
};

std::string trim(const std::string& text) {
	const size_t first = text.find_first_not_of(" \t\r\n");
	if (first == std::string::npos) return "";
	const size_t last = text.find_last_not_of(" \t\r\n");
	return text.substr(first, last - first + 1);
}

std::string uppercase(std::string text) {
	std::transform(text.begin(), text.end(), text.begin(),
	               [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
	return text;
}

// Splits on '|', but the last field takes the rest of the line, so dont put "|" in a synopsis
std::vector<std::string> splitFields(const std::string& line, size_t maxFields) {
	std::vector<std::string> fields;
	size_t start = 0;
	while (fields.size() + 1 < maxFields) {
		const size_t bar = line.find('|', start);
		if (bar == std::string::npos) break;
		fields.push_back(trim(line.substr(start, bar - start)));
		start = bar + 1;
	}
	fields.push_back(trim(line.substr(start)));
	return fields;
}

// "Action, Platform" -> { "Action", "Platform" }
std::vector<std::string> splitGenres(const std::string& text) {
	std::vector<std::string> genres;
	size_t start = 0;
	while (start <= text.size()) {
		size_t comma = text.find(',', start);
		if (comma == std::string::npos) comma = text.size();
		const std::string genre = trim(text.substr(start, comma - start));
		if (!genre.empty()) genres.push_back(genre);
		start = comma + 1;
	}
	return genres;
}

// "2" -> 2..2, "1-4" -> 1..4. Leaves both at 0 if it can't be read
void parsePlayers(const std::string& text, int& minPlayers, int& maxPlayers) {
	minPlayers = 0;
	maxPlayers = 0;

	const char* begin = text.c_str();
	char* end = nullptr;
	const long low = std::strtol(begin, &end, 10);
	if (end == begin || low <= 0) return;

	long high = low;
	while (*end == ' ') ++end;
	if (*end == '-') {
		const char* rangeStart = end + 1;
		char* rangeEnd = nullptr;
		const long parsed = std::strtol(rangeStart, &rangeEnd, 10);
		if (rangeEnd != rangeStart && parsed >= low) high = parsed;
	}

	minPlayers = static_cast<int>(low);
	maxPlayers = static_cast<int>(high);
}

int parseInt(const std::string& text) {
	const char* begin = text.c_str();
	char* end = nullptr;
	const long value = std::strtol(begin, &end, 10);
	return (end == begin || value < 0) ? 0 : static_cast<int>(value);
}

float parseFloat(const std::string& text) {
	const char* begin = text.c_str();
	char* end = nullptr;
	const double value = std::strtod(begin, &end);
	return (end == begin || value < 0.0) ? 0.0f : static_cast<float>(value);
}

} // namespace

bool GameDatabase::load(const std::string& path) {
	std::ifstream file(path);
	if (!file) {
		std::cout << "Game database not found: " << path << std::endl;
		return false;
	}

	entries.clear();

	std::string line;
	while (std::getline(file, line)) {
		line = trim(line);
		if (line.empty() || line[0] == '#') continue; // blank lines and comments

		const std::vector<std::string> fields = splitFields(line, ColumnCount);
		if (fields.size() <= ColTitle || fields[ColSerial].empty() || fields[ColTitle].empty()) {
			std::cout << "Skipping malformed game database line: " << line << std::endl;
			continue;
		}

		// Anything past the title is optional, so a short line just leaves defaults
		auto field = [&fields](size_t column) -> const std::string& {
			static const std::string empty;
			return column < fields.size() ? fields[column] : empty;
		};

		Entry entry;
		entry.name = fields[ColTitle];
		entry.regionName = field(ColRegion);
		entry.releaseDate = field(ColRelease);
		entry.developer = field(ColDeveloper);
		entry.genres = splitGenres(field(ColGenre));
		parsePlayers(field(ColPlayers), entry.minPlayers, entry.maxPlayers);
		entry.discCount = parseInt(field(ColDiscs));
		entry.rating = parseFloat(field(ColRating));
		entry.synopsis = field(ColSynopsis);
		entry.controlsId = field(ColControls);

		entries[uppercase(fields[ColSerial])] = std::move(entry);
	}

	return true;
}


GameInfo GameDatabase::describe(const ScannedGame& scanned) const {
	GameInfo info;
	info.discs = scanned.discs;

	const DiscInfo& firstDisc = scanned.discs.front();
	info.id = firstDisc.serial.empty() ? firstDisc.discPath : firstDisc.serial;

	// Fallbacks for games that aren't in the dictionary
	info.name = scanned.name;
	info.developer = "Unknown";

	// Any disc of the game can match, so a multi-disc game only needs one line to be listed
	for (const DiscInfo& disc : scanned.discs) {
		if (disc.serial.empty()) continue;

		const auto it = entries.find(uppercase(disc.serial));
		if (it != entries.end()) {
			const Entry& entry = it->second;
			info.name = entry.name;
			info.developer = entry.developer.empty() ? "Unknown" : entry.developer;
			info.regionName = entry.regionName;
			info.releaseDate = entry.releaseDate;
			info.genres = entry.genres;
			info.minPlayers = entry.minPlayers;
			info.maxPlayers = entry.maxPlayers;
			info.discCount = entry.discCount;
			info.rating = entry.rating;
			info.synopsis = entry.synopsis;
			info.controlsId = entry.controlsId;
			break;
		}
	}

	// Every disc of a game is from the same region, so the first recognisable serial decides
	for (const DiscInfo& disc : scanned.discs) {
		info.region = regionFromSerial(disc.serial);
		if (info.region != Region::Unknown) break;
	}

	return info;
}