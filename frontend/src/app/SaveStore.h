#pragma once

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <vector>
#include <optional>
#include <utility>

/// @brief Where each game's memory card lives on disk: <root>/<gameId>/memoryCard1.mcr and memoryCard2.mcr. <root>/<gameId>/cardsSwapped is an empty marker file. Nothing else in the app knows how or where cards are stored.
class SaveStore {
public:
	/// @brief The folder that holds one sub-folder per game.
	void setRootFolder(const std::string& rootFolder);


	/// @brief The game's slot 1 card image, always exactly one card long.
	/// @details A game with no card yet gets a blank formatted one, which is stored right away. A file that is not a 128 KB image is moved aside (memoryCard1.mcr.unusable) instead of being overwritten, and a blank card takes its place.
	std::vector<uint8_t> loadCard(const std::string& gameId);


	/// @brief Writes the card to disk without ever leaving a half-written file (written to a temporary file, then renamed over the old one).
	/// @details The first save of a session copies the previous file into the game's backups folder first. The newest five backups are kept.
	/// @return False if the card could not be written.
	bool saveCard(const std::string& gameId, int slot, const uint8_t* image, size_t size);

	
	/// @brief When the save with this file name (MemoryCardFormat::SaveEntry::filename) was last changed, in Unix seconds.
	/// @details Cards don't store dates, so the store records them: each time a card is saved, every new or changed save is stamped with the current time. A save with no record yet gets the card file's modified time.
	std::optional<int64_t> lastSavedSeconds(const std::string& gameId, int slot, const std::string& saveFilename) const;


	/// @brief Slot 0 is Echo's own card (memoryCard1), slot 1 is the card imported from the game's folder (memoryCard2). Same numbering as SIO0::getMemoryCard().
	static constexpr int echoSlot = 0;
	static constexpr int importedSlot = 1;


	/// @brief The imported card, or an empty vector if the game has none (or the file is not a 128 KB image).
	std::vector<uint8_t> loadImportedCard(const std::string& gameId);


	/// @brief Copies a file called memoryCard2 (any extension) from the game's own folder in the library into Echo's files, replacing the imported card Echo has. The file stays where it is.
	/// @details It is copied again only when the player replaces it with a different card, so the same file never overwrites what the game has since written to Echo's copy.
	bool importCard(const std::string& gameId, const std::string& libraryGameFolder);


	/// @brief Copies Echo's cards into the game's own folder: memoryCard1.mcr, and memoryCard2.mcr ("memoryCard2 (Echo).mcr" if the folder still holds a memoryCard2).
	/// @return False if a card could not be copied.
	bool exportCards(const std::string& gameId, const std::string& libraryGameFolder);


	/// @brief The game's own folder in the library: the folder its disc's cue file sits in.
	static std::string libraryFolderOf(const std::string& cuePath);


	/// @brief The card in a slot as it is on disk, or an empty vector if there is no usable card file there. Unlike loadCard(), this creates and moves nothing.
	std::vector<uint8_t> peekCard(const std::string& gameId, int slot) const;


	/// @brief Whether either of the game's cards holds at least one save. Creates nothing.
	bool hasSaves(const std::string& gameId) const;


	/// @brief Whether this game's cards are swapped: the imported card (memoryCard2) goes in console slot 1 and Echo's own card (memoryCard1) in slot 2, for games that only read slot 1.
	/// @details Only the console slots swap, the card files stay where they are. Never true for a game with no imported card, because there is nothing to swap with.
	bool cardsSwapped(const std::string& gameId) const;


	/// @brief Remembers that this game's cards are swapped (or not). Takes effect the next time the game starts.
	/// @return False if the setting could not be written.
	bool setCardsSwapped(const std::string& gameId, bool swapped);


	/// @brief Whether the game has a usable imported card (memoryCard2).
	bool hasImportedCard(const std::string& gameId) const;


	/// @brief Whether the player turned off the "imported save not in use" notice for this game. Per game: it is a marker file in the game's folder, next to its cards.
	bool cardNoticeMuted(const std::string& gameId) const;


	/// @brief Turns that notice off for the game, or on again.
	/// @return False if the setting could not be written.
	bool setCardNoticeMuted(const std::string& gameId, bool muted);

private:
	std::string m_rootFolder;
	std::set<std::pair<std::string, int>> m_backedUpThisSession; // (game, slot) pairs whose previous card has already been backed up since they were loaded
};