#include "app/SaveStore.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include "savedata/MemoryCardFormat.h"
#include <map>
#include <cstdlib>
#include <optional>
#include <sstream>

namespace fs = std::filesystem;

namespace {
	constexpr const char* cardFileName = "card1.mcr";
	constexpr const char* backupPrefix = "card1-";
	constexpr size_t backupsToKeep = 5;


	// A game id becomes a folder name, so anything that isn't a letter, digit, '-' or '_' is replaced
	std::string folderNameFor(const std::string& gameId) {
		std::string name = gameId;
		for (char& character : name) {
			const bool allowed = std::isalnum(static_cast<unsigned char>(character)) || character == '-' || character == '_';
			if (!allowed) character = '_';
		}
		return name.empty() ? "unknown" : name;
	}


	bool readFile(const fs::path& path, std::vector<uint8_t>& bytes) {
		std::ifstream file(path, std::ios::binary);
		if (!file) return false;
		bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
		return !file.bad();
	}


	constexpr const char* saveTimesFileName = "card1.times";

	struct SaveTime {
		uint64_t contentHash = 0;
		int64_t seconds = 0;
	};

	using SaveTimes = std::map<std::string, SaveTime>; // keyed by the save's file name on the card


	int64_t secondsNow() {
		return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
	}


	// The file's modified time in Unix seconds. C++17 can't convert the file clock directly, so this measures its age against now.
	std::optional<int64_t> modifiedSeconds(const fs::path& path) {
		std::error_code error;
		const fs::file_time_type fileTime = fs::last_write_time(path, error);
		if (error) return std::nullopt;

		const auto age = fs::file_time_type::clock::now() - fileTime;
		return secondsNow() - std::chrono::duration_cast<std::chrono::seconds>(age).count();
	}


	// FNV-1a: fast, and plenty to notice that a save's bytes changed
	uint64_t hashBytes(const std::vector<uint8_t>& bytes) {
		uint64_t hash = 14695981039346656037ull;
		for (const uint8_t byte : bytes) {
			hash ^= byte;
			hash *= 1099511628211ull;
		}
		return hash;
	}


	// One hash per save on the card, keyed by file name
	std::map<std::string, uint64_t> hashSaves(const std::vector<uint8_t>& image) {
		std::map<std::string, uint64_t> hashes;
		for (const MemoryCardFormat::SaveEntry& save : MemoryCardFormat::listSaves(image)) {
			hashes[save.filename] = hashBytes(MemoryCardFormat::extractSave(image, save.firstBlock));
		}
		return hashes;
	}


	SaveTimes readSaveTimes(const fs::path& path) {
		SaveTimes times;
		std::ifstream file(path);
		std::string line;
		while (std::getline(file, line)) {
			std::istringstream fields(line);
			std::string filename;
			std::string hashText;
			std::string secondsText;
			if (!std::getline(fields, filename, '\t') || !std::getline(fields, hashText, '\t') || !std::getline(fields, secondsText)) continue;

			times[filename] = { std::strtoull(hashText.c_str(), nullptr, 10), std::strtoll(secondsText.c_str(), nullptr, 10) };
		}
		return times;
	}


	void writeSaveTimes(const fs::path& path, const SaveTimes& times) {
		std::ofstream file(path, std::ios::trunc);
		for (const auto& [filename, saveTime] : times) {
			file << filename << '\t' << saveTime.contentHash << '\t' << saveTime.seconds << '\n';
		}
	}


	// The times the card's saves should have once newImage is written. Call before the card file is overwritten, because the old file is needed.
	SaveTimes buildSaveTimes(const fs::path& cardPath, const fs::path& timesPath, const std::vector<uint8_t>& newImage) {
		const SaveTimes recorded = readSaveTimes(timesPath);

		// What the card file holds right now, for saves that have no record yet
		std::vector<uint8_t> previousImage;
		std::map<std::string, uint64_t> previousHashes;
		if (readFile(cardPath, previousImage) && previousImage.size() == MemoryCardFormat::kImageSize) previousHashes = hashSaves(previousImage);
		const std::optional<int64_t> previousFileSeconds = modifiedSeconds(cardPath);
		const int64_t now = secondsNow();

		SaveTimes times;
		for (const auto& [filename, hash] : hashSaves(newImage)) {
			const auto recordedEntry = recorded.find(filename);
			const auto previousEntry = previousHashes.find(filename);

			if (recordedEntry != recorded.end() && recordedEntry->second.contentHash == hash) {
				times[filename] = recordedEntry->second; // unchanged since it was stamped
			}
			else if (previousEntry != previousHashes.end() && previousEntry->second == hash && previousFileSeconds) {
				times[filename] = { hash, *previousFileSeconds }; // unchanged, but never stamped: the card file's old modified time is the best there is
			}
			else {
				times[filename] = { hash, now }; // new or changed
			}
		}
		return times;
	}


	bool writeFileAtomically(const fs::path& path, const uint8_t* bytes, size_t size) {
		const fs::path temporaryPath = path.string() + ".tmp";
		{
			std::ofstream file(temporaryPath, std::ios::binary | std::ios::trunc);
			if (!file) return false;
			file.write(reinterpret_cast<const char*>(bytes), static_cast<std::streamsize>(size));
			file.flush();
			if (!file) return false;
		}

		std::error_code error;
		fs::rename(temporaryPath, path, error);
		if (error) {
			fs::remove(temporaryPath, error);
			return false;
		}
		return true;
	}


	void backUpCard(const fs::path& gameFolder, const fs::path& cardPath) {
		std::error_code error;
		if (!fs::exists(cardPath, error)) return;

		const fs::path backupFolder = gameFolder / "backups";
		fs::create_directories(backupFolder, error);

		const long long seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
		fs::copy_file(cardPath, backupFolder / (std::string(backupPrefix) + std::to_string(seconds) + ".mcr"), fs::copy_options::overwrite_existing, error);

		// Keep only the newest few. The names hold the time, so sorting by name sorts by age.
		std::vector<fs::path> backups;
		for (const fs::directory_entry& entry : fs::directory_iterator(backupFolder, error)) {
			if (entry.path().filename().string().rfind(backupPrefix, 0) == 0) backups.push_back(entry.path());
		}
		std::sort(backups.begin(), backups.end());
		while (backups.size() > backupsToKeep) {
			fs::remove(backups.front(), error);
			backups.erase(backups.begin());
		}
	}
}


void SaveStore::setRootFolder(const std::string& rootFolder) {
	m_rootFolder = rootFolder;
}


std::vector<uint8_t> SaveStore::loadCard(const std::string& gameId) {
	m_backedUpThisSession.erase(gameId); // loading starts a new session for this game

	const fs::path gameFolder = fs::path(m_rootFolder) / folderNameFor(gameId);
	const fs::path cardPath = gameFolder / cardFileName;

	std::error_code error;
	fs::create_directories(gameFolder, error);

	std::vector<uint8_t> image;
	if (fs::exists(cardPath, error)) {
		if (readFile(cardPath, image) && image.size() == MemoryCardFormat::kImageSize) return image;

		// Never overwrite something that couldn't be used: move it aside so nothing is lost
		const fs::path asidePath = gameFolder / (std::string(cardFileName) + ".unusable");
		fs::rename(cardPath, asidePath, error);
		std::cout << "Echo: The memory card file for " << gameId << " is not a 128 KB card image. It was moved to " << asidePath.string() << " and a new card was created." << std::endl;
	}

	image = MemoryCardFormat::createBlankImage();
	if (!writeFileAtomically(cardPath, image.data(), image.size())) {
		std::cout << "Echo: Could not create the memory card file " << cardPath.string() << std::endl;
	}
	return image;
}


bool SaveStore::saveCard(const std::string& gameId, const uint8_t* image, size_t size) {
	if (size != MemoryCardFormat::kImageSize) return false;

	const fs::path gameFolder = fs::path(m_rootFolder) / folderNameFor(gameId);
	const fs::path cardPath = gameFolder / cardFileName;

	std::error_code error;
	fs::create_directories(gameFolder, error);

	const std::vector<uint8_t> newImage(image, image + size);
	const fs::path timesPath = gameFolder / saveTimesFileName;
	const SaveTimes times = buildSaveTimes(cardPath, timesPath, newImage); // before the card file is overwritten

	if (m_backedUpThisSession.insert(gameId).second) backUpCard(gameFolder, cardPath);

	if (!writeFileAtomically(cardPath, image, size)) return false;
	writeSaveTimes(timesPath, times);
	return true;
}

std::optional<int64_t> SaveStore::lastSavedSeconds(const std::string& gameId, const std::string& saveFilename) const {
	const fs::path gameFolder = fs::path(m_rootFolder) / folderNameFor(gameId);

	const SaveTimes times = readSaveTimes(gameFolder / saveTimesFileName);
	const auto found = times.find(saveFilename);
	if (found != times.end()) return found->second.seconds;

	// A card from before dates were recorded: the card file's modified time is the best there is
	return modifiedSeconds(gameFolder / cardFileName);
}

