// GameScanner.cpp
#include "library/GameScanner.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iostream>
#include <map>
#include <iterator>
#include <set>
#include "library/DiscReader.h"

namespace fs = std::filesystem;

namespace {

std::string lowercase(std::string text) {
	std::transform(text.begin(), text.end(), text.begin(),
	               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return text;
}

bool hasExtension(const fs::path& path, const std::string& extension) {
	return lowercase(path.extension().string()) == extension;
}

// Finds a "(Disc N)" tag, removes it from `name` and returns N. Returns 1 if there is no tag.
int extractDiscNumber(std::string& name) {
	const std::string lower = lowercase(name);

	size_t start = lower.find("(disc ");
	while (start != std::string::npos) {
		size_t digitsStart = start + 6;
		size_t digitsEnd = digitsStart;
		while (digitsEnd < lower.size() && std::isdigit(static_cast<unsigned char>(lower[digitsEnd]))) ++digitsEnd;

		if (digitsEnd > digitsStart && digitsEnd < lower.size() && lower[digitsEnd] == ')') {
			const int number = std::stoi(lower.substr(digitsStart, digitsEnd - digitsStart));

			// Also remove the space before the tag, so we don't leave a double space behind
			size_t eraseFrom = start;
			if (eraseFrom > 0 && name[eraseFrom - 1] == ' ') --eraseFrom;
			name.erase(eraseFrom, digitsEnd + 1 - eraseFrom);
			return number;
		}
		start = lower.find("(disc ", start + 1);
	}

	return 1;
}

struct FoundDisc {
	fs::path path;
	std::string name; // file name without the extension and without the "(Disc N)" tag
	int discNumber;
};

// The same disc can sit in the folder in more than one format. It is listed once, and the .cue wins because it needs no decompressing.
void addDisc(ScannedGame& game, const fs::path& path, int discNumber) {
	auto sameDisc = std::find_if(game.discs.begin(), game.discs.end(), [discNumber](const DiscInfo& disc) { return disc.discNumber == discNumber; });
	if (sameDisc != game.discs.end()) {
		const bool keepExistingDisc = hasExtension(sameDisc->discPath, ".cue") || !hasExtension(path, ".cue");
		if (keepExistingDisc) return;

		game.discs.erase(sameDisc);
	}

	game.discs.push_back({ path.string(), discNumber, readDiscSerial(path.string()) });
}

} // namespace

std::vector<ScannedGame> scanForGames(const std::string& rootFolder) {
	// Keyed by lowercase name so discs of the same game land in the same entry
	std::map<std::string, ScannedGame> byName;

	// Files straight in the games folder are separate games unless their names say otherwise. Files in a subfolder are decided per folder.
	std::vector<FoundDisc> looseDiscs;
	std::map<fs::path, std::vector<FoundDisc>> discsBySubfolder;

	std::error_code ec;
	if (!fs::is_directory(rootFolder, ec)) {
		std::cout << "Games folder not found: " << rootFolder << std::endl;
		return {};
	}

	fs::recursive_directory_iterator it(rootFolder, fs::directory_options::skip_permission_denied, ec);
	const fs::recursive_directory_iterator end;

	for (; !ec && it != end; it.increment(ec)) {
		if (!it->is_regular_file(ec)) continue;

		const fs::path& path = it->path();
		const std::string filename = path.filename().string();

		// Skip hidden files, like macOS's ._ copies and .DS_Store
		if (filename.empty() || filename[0] == '.') continue;
		if (!hasExtension(path, ".cue") && !hasExtension(path, ".chd")) continue;

		std::string name = path.stem().string();
		const int discNumber = extractDiscNumber(name);

		const FoundDisc found{ path, name, discNumber };
		if (it.depth() == 0) looseDiscs.push_back(found);
		else discsBySubfolder[path.parent_path()].push_back(found);
	}

	auto addByName = [&byName](const FoundDisc& found) {
		ScannedGame& game = byName[lowercase(found.name)];
		if (game.name.empty()) game.name = found.name;
		addDisc(game, found.path, found.discNumber);
	};

	for (const FoundDisc& found : looseDiscs) addByName(found);

	for (const auto& folderEntry : discsBySubfolder) {
		const std::vector<FoundDisc>& foundDiscs = folderEntry.second;

		std::set<std::string> distinctChdNames;
		for (const FoundDisc& found : foundDiscs) {
			if (hasExtension(found.path, ".chd")) distinctChdNames.insert(lowercase(found.name));
		}

		if (distinctChdNames.size() < 2) {
			for (const FoundDisc& found : foundDiscs) addByName(found);
			continue;
		}

		// Different .chd names in one subfolder: the folder is the game and each name is one of its discs
		const std::string folderName = folderEntry.first.filename().string();
		ScannedGame& game = byName[lowercase(folderName)];
		if (game.name.empty()) game.name = folderName;

		for (const FoundDisc& found : foundDiscs) {
			if (!hasExtension(found.path, ".chd")) {
				addByName(found);
				continue;
			}

			const auto position = distinctChdNames.find(lowercase(found.name));
			addDisc(game, found.path, 1 + static_cast<int>(std::distance(distinctChdNames.begin(), position)));
		}
	}

	std::vector<ScannedGame> games;
	games.reserve(byName.size());
	for (auto& entry : byName) {
		ScannedGame& game = entry.second;
		std::sort(game.discs.begin(), game.discs.end(),
		          [](const DiscInfo& a, const DiscInfo& b) { return a.discNumber < b.discNumber; });
		games.push_back(std::move(game));
	}

	// std::map already iterates in sorted key order, so `games` is alphabetical
	return games;
}