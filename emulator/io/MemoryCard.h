#pragma once

#include <cstddef>
#include <cstdint>
#include <array>
#include <vector>

/// @brief Emulates a PlayStation memory card: a 128 KB image (1024 sectors of 128 bytes) and the serial protocol used to read and write it.
/// @details The card never touches the disk. The host hands it an image with loadImage() or insertBlankCard(), and watches
///          hasUnsavedChanges() to know when the image needs saving.
class MemoryCard {
public:
	static constexpr size_t kSectorSize = 128;
	static constexpr size_t kSectorCount = 1024;
	static constexpr size_t kImageSize = kSectorSize * kSectorCount;

	/// @brief Starts a fresh packet. SIO0 calls this when the card is addressed (0x81) and when the port is deselected.
	void resetTransfer();

	/// @brief Processes one byte of a packet. The 0x81 address byte is handled by SIO0, so the first byte seen here is the command.
	/// @param data The byte sent by the console.
	/// @param reply The byte the card answers with.
	/// @return True if the card pulls /ACK for this byte. The last byte of every packet gets no /ACK.
	bool transfer(uint8_t data, uint8_t& reply);

	/// @brief Inserts a card holding the given image. Returns false (and inserts nothing) if the size is not exactly kImageSize.
	bool loadImage(const uint8_t* bytes, size_t size);

	/// @brief Inserts an all-zero, unformatted card. The BIOS offers to format it.
	void insertBlankCard();

	/// @brief Removes the card. Nothing answers when the console addresses the slot.
	void eject();

	bool isInserted() const { return inserted; }
	const uint8_t* getImage() const { return image.data(); }

	/// @brief True if a write has changed the image since loadImage() or the last markSaved().
	bool hasUnsavedChanges() const { return unsavedChanges; }
	void markSaved() { unsavedChanges = false; }

private:
	enum class Command {
		AwaitingCommand,
		Read,
		Write,
		GetId,
		Ignoring // packet finished or unknown command, nothing answers until the next resetTransfer()
	};

	std::vector<uint8_t> image = std::vector<uint8_t>(kImageSize, 0);
	bool inserted = false;
	bool unsavedChanges = false;

	// Sent back as the first reply of every command. Bit 3 = directory not read yet (set on insert, cleared by the first good write), bit 2 = last write failed.
	uint8_t flag = 0x08;

	Command command = Command::AwaitingCommand;
	int position = 0; // how many bytes of the current command have been handled, not counting the command byte
	uint8_t previousSentByte = 0;
	uint8_t sectorMostSignificantByte = 0;
	uint8_t sectorLeastSignificantByte = 0;
	uint16_t sectorNumber = 0;
	uint8_t checksum = 0;
	uint8_t pendingEndByte = 0;
	std::array<uint8_t, kSectorSize> writeBuffer{};

	bool handleCommandByte(uint8_t data, uint8_t& reply);
	bool handleGetIdByte(uint8_t& reply);
	bool handleReadByte(uint8_t data, uint8_t& reply);
	bool handleWriteByte(uint8_t data, uint8_t& reply);
	void finishTransfer() { command = Command::Ignoring; }
};