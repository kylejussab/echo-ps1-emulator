#pragma once

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <vector>
#include <optional>

/// @brief Where each game's memory card lives on disk: <root>/<gameId>/card1.mcr. Nothing else in the app knows how or where cards are stored.
class SaveStore {
public:
	/// @brief The folder that holds one sub-folder per game.
	void setRootFolder(const std::string& rootFolder);


	/// @brief The game's slot 1 card image, always exactly one card long.
	/// @details A game with no card yet gets a blank formatted one, which is stored right away. A file that is not a 128 KB image is moved
	///          aside (card1.mcr.unusable) instead of being overwritten, and a blank card takes its place.
	std::vector<uint8_t> loadCard(const std::string& gameId);


	/// @brief Writes the card to disk without ever leaving a half-written file (written to a temporary file, then renamed over the old one).
	/// @details The first save of a session copies the previous file into the game's backups folder first. The newest five backups are kept.
	/// @return False if the card could not be written.
	bool saveCard(const std::string& gameId, const uint8_t* image, size_t size);

	
	/// @brief When the save with this file name (MemoryCardFormat::SaveEntry::filename) was last changed, in Unix seconds.
	/// @details Cards don't store dates, so the store records them: each time a card is saved, every new or changed save is stamped with the current time.
	///          A save with no record yet gets the card file's modified time.
	std::optional<int64_t> lastSavedSeconds(const std::string& gameId, const std::string& saveFilename) const;


private:
	std::string m_rootFolder;
	std::set<std::string> m_backedUpThisSession; // games whose previous card has already been backed up since they were loaded
};