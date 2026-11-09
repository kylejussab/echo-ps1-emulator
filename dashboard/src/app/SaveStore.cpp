#include "app/SaveStore.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include "savedata/MemoryCardFormat.h"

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

	if (m_backedUpThisSession.insert(gameId).second) backUpCard(gameFolder, cardPath);

	return writeFileAtomically(cardPath, image, size);
}