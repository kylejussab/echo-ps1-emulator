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

namespace {
	// Slot 0 is Echo's own card (memoryCard1), slot 1 is the imported one (memoryCard2)
	std::string cardStemFor(int slot) { return "memoryCard" + std::to_string(slot + 1); }
	std::string cardFileNameFor(int slot) { return cardStemFor(slot) + ".mcr"; }
	std::string backupPrefixFor(int slot) { return cardStemFor(slot) + "-"; }
	std::string saveTimesFileNameFor(int slot) { return cardStemFor(slot) + ".times"; }
	constexpr size_t backupsToKeep = 5;
	constexpr const char* swapMarkerFileName = "cardsSwapped";
	constexpr const char* noticeMarkerFileName = "cardNoticeMuted";
	constexpr const char* importedHashFileName = "memoryCard2.imported"; // the hash of the file in the game's folder that Echo's memoryCard2 was last copied from

	// 0 when nothing has been copied yet
	uint64_t readImportedHash(const std::filesystem::path& gameFolder) {
		std::ifstream file(gameFolder / importedHashFileName);
		uint64_t hash = 0;
		file >> hash;
		return hash;
	}


	void writeImportedHash(const std::filesystem::path& gameFolder, uint64_t hash) {
		std::ofstream file(gameFolder / importedHashFileName, std::ios::trunc);
		file << hash;
	}


	// A game id becomes a folder name, so anything that isn't a letter, digit, '-' or '_' is replaced
	std::string folderNameFor(const std::string& gameId) {
		std::string name = gameId;
		for (char& character : name) {
			const bool allowed = std::isalnum(static_cast<unsigned char>(character)) || character == '-' || character == '_';
			if (!allowed) character = '_';
		}
		return name.empty() ? "unknown" : name;
	}


	bool readFile(const std::filesystem::path& path, std::vector<uint8_t>& bytes) {
		std::ifstream file(path, std::ios::binary);
		if (!file) return false;
		bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
		return !file.bad();
	}

	struct SaveTime {
		uint64_t contentHash = 0;
		int64_t seconds = 0;
	};

	using SaveTimes = std::map<std::string, SaveTime>; // keyed by the save's file name on the card


	int64_t secondsNow() {
		return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
	}


	// The file's modified time in Unix seconds. C++17 can't convert the file clock directly, so this measures its age against now.
	std::optional<int64_t> modifiedSeconds(const std::filesystem::path& path) {
		std::error_code error;
		const std::filesystem::file_time_type fileTime = std::filesystem::last_write_time(path, error);
		if (error) return std::nullopt;

		const auto age = std::filesystem::file_time_type::clock::now() - fileTime;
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


	SaveTimes readSaveTimes(const std::filesystem::path& path) {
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


	void writeSaveTimes(const std::filesystem::path& path, const SaveTimes& times) {
		std::ofstream file(path, std::ios::trunc);
		for (const auto& [filename, saveTime] : times) {
			file << filename << '\t' << saveTime.contentHash << '\t' << saveTime.seconds << '\n';
		}
	}


	// The times the card's saves should have once newImage is written. Call before the card file is overwritten, because the old file is needed.
	SaveTimes buildSaveTimes(const std::filesystem::path& cardPath, const std::filesystem::path& timesPath, const std::vector<uint8_t>& newImage) {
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


	bool writeFileAtomically(const std::filesystem::path& path, const uint8_t* bytes, size_t size) {
		const std::filesystem::path temporaryPath = path.string() + ".tmp";
		{
			std::ofstream file(temporaryPath, std::ios::binary | std::ios::trunc);
			if (!file) return false;
			file.write(reinterpret_cast<const char*>(bytes), static_cast<std::streamsize>(size));
			file.flush();
			if (!file) return false;
		}

		std::error_code error;
		std::filesystem::rename(temporaryPath, path, error);
		if (error) {
			std::filesystem::remove(temporaryPath, error);
			return false;
		}
		return true;
	}


	void backUpCard(const std::filesystem::path& gameFolder, const std::filesystem::path& cardPath, const std::string& backupPrefix) {
		std::error_code error;
		if (!std::filesystem::exists(cardPath, error)) return;

		const std::filesystem::path backupFolder = gameFolder / "backups";
		std::filesystem::create_directories(backupFolder, error);

		const long long seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
		std::filesystem::copy_file(cardPath, backupFolder / (std::string(backupPrefix) + std::to_string(seconds) + ".mcr"), std::filesystem::copy_options::overwrite_existing, error);

		// Keep only the newest few. The names hold the time, so sorting by name sorts by age.
		std::vector<std::filesystem::path> backups;
		for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(backupFolder, error)) {
			if (entry.path().filename().string().rfind(backupPrefix, 0) == 0) backups.push_back(entry.path());
		}
		std::sort(backups.begin(), backups.end());
		while (backups.size() > backupsToKeep) {
			std::filesystem::remove(backups.front(), error);
			backups.erase(backups.begin());
		}
	}

	// The first file in the folder called memoryCard2, whatever its extension (.mcr, .mcd, .srm...). "memoryCard2 (Echo)" doesn't match.
	std::optional<std::filesystem::path> findImportFile(const std::filesystem::path& gameFolder) {
		std::error_code error;
		for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(gameFolder, error)) {
			if (entry.is_regular_file(error) && entry.path().stem().string() == cardStemFor(SaveStore::importedSlot)) return entry.path();
		}
		return std::nullopt;
	}
}


void SaveStore::setRootFolder(const std::string& rootFolder) {
	m_rootFolder = rootFolder;
}


std::vector<uint8_t> SaveStore::loadCard(const std::string& gameId) {
	m_backedUpThisSession.erase(std::make_pair(gameId, echoSlot)); // loading starts a new session for this game

	const std::filesystem::path gameFolder = std::filesystem::path(m_rootFolder) / folderNameFor(gameId);
	const std::filesystem::path cardPath = gameFolder / cardFileNameFor(echoSlot);

	std::error_code error;
	std::filesystem::create_directories(gameFolder, error);

	std::vector<uint8_t> image;
	if (std::filesystem::exists(cardPath, error)) {
		if (readFile(cardPath, image) && image.size() == MemoryCardFormat::kImageSize) return image;

		// Never overwrite something that couldn't be used: move it aside so nothing is lost
		const std::filesystem::path asidePath = gameFolder / (cardFileNameFor(echoSlot) + ".unusable");
		std::filesystem::rename(cardPath, asidePath, error);
		std::cout << "Echo: The memory card file for " << gameId << " is not a 128 KB card image. It was moved to " << asidePath.string() << " and a new card was created." << std::endl;
	}

	image = MemoryCardFormat::createBlankImage();
	if (!writeFileAtomically(cardPath, image.data(), image.size())) {
		std::cout << "Echo: Could not create the memory card file " << cardPath.string() << std::endl;
	}
	return image;
}


bool SaveStore::saveCard(const std::string& gameId, int slot, const uint8_t* image, size_t size) {
	if (size != MemoryCardFormat::kImageSize) return false;

	const std::filesystem::path gameFolder = std::filesystem::path(m_rootFolder) / folderNameFor(gameId);
	const std::filesystem::path cardPath = gameFolder / cardFileNameFor(slot);

	std::error_code error;
	std::filesystem::create_directories(gameFolder, error);

	const std::vector<uint8_t> newImage(image, image + size);
	const std::filesystem::path timesPath = gameFolder / saveTimesFileNameFor(slot);
	const SaveTimes times = buildSaveTimes(cardPath, timesPath, newImage); // before the card file is overwritten

	if (m_backedUpThisSession.insert(std::make_pair(gameId, slot)).second) backUpCard(gameFolder, cardPath, backupPrefixFor(slot));

	if (!writeFileAtomically(cardPath, image, size)) return false;
	writeSaveTimes(timesPath, times);
	return true;
}


std::optional<int64_t> SaveStore::lastSavedSeconds(const std::string& gameId, int slot, const std::string& saveFilename) const {
	const std::filesystem::path gameFolder = std::filesystem::path(m_rootFolder) / folderNameFor(gameId);

	const SaveTimes times = readSaveTimes(gameFolder / saveTimesFileNameFor(slot));
	const auto found = times.find(saveFilename);
	if (found != times.end()) return found->second.seconds;

	// A card from before dates were recorded: the card file's modified time is the best there is
	return modifiedSeconds(gameFolder / cardFileNameFor(slot));
}


std::vector<uint8_t> SaveStore::loadImportedCard(const std::string& gameId) {
	m_backedUpThisSession.erase(std::make_pair(gameId, importedSlot)); // loading starts a new session for this game

	const std::filesystem::path cardPath = std::filesystem::path(m_rootFolder) / folderNameFor(gameId) / cardFileNameFor(importedSlot);

	std::vector<uint8_t> image;
	if (!readFile(cardPath, image)) return {};

	if (image.size() != MemoryCardFormat::kImageSize) {
		std::cout << "Echo: " << cardPath.string() << " is not a 128 KB card image, so it was not inserted." << std::endl;
		return {};
	}
	return image;
}


bool SaveStore::importCard(const std::string& gameId, const std::string& libraryGameFolder) {
	const std::optional<std::filesystem::path> sourcePath = findImportFile(libraryGameFolder);
	if (!sourcePath) return false;

	std::vector<uint8_t> image;
	if (!readFile(*sourcePath, image)) return false;

	if (image.size() != MemoryCardFormat::kImageSize) {
		std::cout << "Echo: " << sourcePath->string() << " is not a 128 KB card image, so it was not imported." << std::endl;
		return false;
	}

	// The file stays in the game's folder, so every scan and launch finds it again. It only counts as new when it is a different card than the one copied last time.
	const std::filesystem::path gameFolder = std::filesystem::path(m_rootFolder) / folderNameFor(gameId);
	const uint64_t hash = hashBytes(image);
	if (hash == readImportedHash(gameFolder)) return false;

	// Saving backs up the card it replaces
	if (!saveCard(gameId, importedSlot, image.data(), image.size())) return false;

	writeImportedHash(gameFolder, hash);
	return true;
}


bool SaveStore::exportCards(const std::string& gameId, const std::string& libraryGameFolder) {
	const std::filesystem::path echoFolder = std::filesystem::path(m_rootFolder) / folderNameFor(gameId);
	bool allCopied = true;

	for (const int slot : { echoSlot, importedSlot }) {
		std::vector<uint8_t> image;
		if (!readFile(echoFolder / cardFileNameFor(slot), image)) continue; // Echo has no card in this slot

		std::string exportedStem = cardStemFor(slot);

		const bool folderHasImportFile = slot == importedSlot && findImportFile(libraryGameFolder);
		if (folderHasImportFile) exportedStem += " (Echo)";

		if (!writeFileAtomically(std::filesystem::path(libraryGameFolder) / (exportedStem + ".mcr"), image.data(), image.size())) {
			allCopied = false;
			continue;
		}

		// A memoryCard2 exported under its plain name is exactly what Echo has right now. Remembering that stops the next scan from copying it back over the card.
		if (slot == importedSlot && !folderHasImportFile) writeImportedHash(echoFolder, hashBytes(image));
	}
	return allCopied;
}


std::string SaveStore::libraryFolderOf(const std::string& cuePath) {
	return std::filesystem::path(cuePath).parent_path().string();
}


std::vector<uint8_t> SaveStore::peekCard(const std::string& gameId, int slot) const {
	std::vector<uint8_t> image;
	if (!readFile(std::filesystem::path(m_rootFolder) / folderNameFor(gameId) / cardFileNameFor(slot), image) || image.size() != MemoryCardFormat::kImageSize) return {};
	return image;
}


bool SaveStore::hasSaves(const std::string& gameId) const {
	for (const int slot : { echoSlot, importedSlot }) {
		const std::vector<uint8_t> image = peekCard(gameId, slot);
		if (!image.empty() && !MemoryCardFormat::listSaves(image).empty()) return true;
	}
	return false;
}


bool SaveStore::hasImportedCard(const std::string& gameId) const {
	return !peekCard(gameId, importedSlot).empty();
}


bool SaveStore::cardsSwapped(const std::string& gameId) const {
	std::error_code error;
	const std::filesystem::path marker = std::filesystem::path(m_rootFolder) / folderNameFor(gameId) / swapMarkerFileName;
	return std::filesystem::exists(marker, error) && hasImportedCard(gameId);
}


bool SaveStore::setCardsSwapped(const std::string& gameId, bool swapped) {
	const std::filesystem::path gameFolder = std::filesystem::path(m_rootFolder) / folderNameFor(gameId);
	const std::filesystem::path marker = gameFolder / swapMarkerFileName;

	std::error_code error;
	if (!swapped) {
		std::filesystem::remove(marker, error);
		return !std::filesystem::exists(marker, error);
	}

	std::filesystem::create_directories(gameFolder, error);
	std::ofstream file(marker, std::ios::trunc);
	return static_cast<bool>(file);
}

bool SaveStore::cardNoticeMuted(const std::string& gameId) const {
	std::error_code error;
	return std::filesystem::exists(std::filesystem::path(m_rootFolder) / folderNameFor(gameId) / noticeMarkerFileName, error);
}


bool SaveStore::setCardNoticeMuted(const std::string& gameId, bool muted) {
	const std::filesystem::path gameFolder = std::filesystem::path(m_rootFolder) / folderNameFor(gameId);
	const std::filesystem::path marker = gameFolder / noticeMarkerFileName;

	std::error_code error;
	if (!muted) {
		std::filesystem::remove(marker, error);
		return !std::filesystem::exists(marker, error);
	}

	std::filesystem::create_directories(gameFolder, error);
	std::ofstream file(marker, std::ios::trunc);
	return static_cast<bool>(file);
}

