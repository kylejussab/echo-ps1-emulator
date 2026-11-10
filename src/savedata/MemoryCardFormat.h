#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

/// @brief Builds, reads and edits raw 128 KB memory card images. Pure data work: no files, no SDL, no emulator state.
/// @details Block 0 of a card is the directory, blocks 1 to 15 hold saves. A save is one or more blocks linked together through its directory frames.
class MemoryCardFormat {
public:
	static constexpr size_t kFrameSize = 128;
	static constexpr size_t kBlockSize = 8192;
	static constexpr size_t kBlockCount = 16;
	static constexpr size_t kImageSize = kBlockSize * kBlockCount;
	static constexpr int kUsableBlockCount = 15;

	/// @brief One save on a card, as shown to the user.
	struct SaveEntry {
		int firstBlock = 0;                 // 1..15, also the handle used by extractSave() and deleteSave()
		std::vector<int> blocks;            // every block the save uses, in chain order (first one included)
		std::string filename;               // e.g. "BASCUS-94426SLOT1", identifies the game
		std::string title;                  // the title frame's text, English characters only (anything else shows as '?')
		std::array<uint8_t, 64> titleShiftJis{}; // the raw title, for when the UI can draw Japanese
		uint32_t sizeBytes = 0;
		int iconFrameCount = 0;             // 0 if the title frame is missing or invalid
		std::array<uint16_t, 16> iconPalette{};
		std::vector<std::array<uint8_t, kFrameSize>> iconFrames; // 16x16 pixels, 4 bits each
	};


	/// @brief Creates an empty, correctly formatted card.
	static std::vector<uint8_t> createBlankImage();


	/// @brief Checks the size and the header frame ("MC" and its checksum).
	/// @param problem Optional. Receives a short reason when this returns false.
	static bool isValidImage(const std::vector<uint8_t>& image, std::string* problem = nullptr);


	/// @brief Counts the blocks (0 to 15) that are free, including deleted saves' blocks.
	static int countFreeBlocks(const std::vector<uint8_t>& image);


	/// @brief Lists every save on the card. Damaged chains are cut short rather than rejected.
	static std::vector<SaveEntry> listSaves(const std::vector<uint8_t>& image);


	/// @brief Copies one save out as an .mcs file: its 128 byte directory frame followed by all its blocks in chain order.
	/// @param firstBlock SaveEntry::firstBlock.
	/// @return The .mcs bytes, or an empty vector if firstBlock is not the start of a save.
	static std::vector<uint8_t> extractSave(const std::vector<uint8_t>& image, int firstBlock);


	/// @brief Adds a save from .mcs bytes into the lowest free blocks. Never removes or overwrites anything.
	/// @param problem Optional. Receives the reason when this returns false (bad file, name already on the card, not enough free blocks).
	static bool insertSave(std::vector<uint8_t>& image, const std::vector<uint8_t>& saveBytes, std::string* problem = nullptr);


	/// @brief Deletes a save the way the BIOS does: its directory entries are marked free, and the data stays until something overwrites it.
	/// @return False if firstBlock is not the start of a save.
	static bool deleteSave(std::vector<uint8_t>& image, int firstBlock);


	/// @brief A readable name for a save row: "<game>: Slot 2" when the save's title or file name says which slot it is, otherwise "<game>: Echo <number>".
	/// @param number The save's position on the card, starting at 1. Only used when no slot can be found.
	static std::string displayName(const SaveEntry& save, size_t number);
};