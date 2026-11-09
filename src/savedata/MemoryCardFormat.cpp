#include "MemoryCardFormat.h"
#include <algorithm>
#include <cstring>

namespace {
	constexpr uint32_t kStateFirstBlock = 0x51;
	constexpr uint32_t kStateMiddleBlock = 0x52;
	constexpr uint32_t kStateLastBlock = 0x53;
	constexpr uint32_t kStateFreshlyFormatted = 0xA0;
	constexpr uint32_t kStateDeletedFirstBlock = 0xA1;
	constexpr uint32_t kStateDeletedMiddleBlock = 0xA2;
	constexpr uint32_t kStateDeletedLastBlock = 0xA3;

	constexpr uint16_t kNoNextBlock = 0xFFFF;
	constexpr size_t kFilenameOffset = 0x0A;
	constexpr size_t kFilenameMaxLength = 20;
	constexpr size_t kChecksumOffset = 127;


	uint16_t readLittleEndian16(const uint8_t* bytes) {
		return static_cast<uint16_t>(bytes[0] | (bytes[1] << 8));
	}


	uint32_t readLittleEndian32(const uint8_t* bytes) {
		return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) | (static_cast<uint32_t>(bytes[2]) << 16) | (static_cast<uint32_t>(bytes[3]) << 24);
	}


	void writeLittleEndian16(uint8_t* bytes, uint16_t value) {
		bytes[0] = value & 0xFF;
		bytes[1] = value >> 8;
	}


	void writeLittleEndian32(uint8_t* bytes, uint32_t value) {
		bytes[0] = value & 0xFF;
		bytes[1] = (value >> 8) & 0xFF;
		bytes[2] = (value >> 16) & 0xFF;
		bytes[3] = value >> 24;
	}


	/// All bytes of a frame except the last, XORed together. The last byte of a frame holds this.
	uint8_t frameChecksum(const uint8_t* frame) {
		uint8_t checksum = 0;
		for (size_t index = 0; index < kChecksumOffset; index++) {
			checksum ^= frame[index];
		}
		return checksum;
	}


	bool isFreeState(uint32_t state) {
		return state >= kStateFreshlyFormatted && state <= kStateDeletedLastBlock;
	}


	const uint8_t* directoryFrame(const std::vector<uint8_t>& image, int block) {
		return &image[static_cast<size_t>(block) * MemoryCardFormat::kFrameSize];
	}


	uint8_t* directoryFrame(std::vector<uint8_t>& image, int block) {
		return &image[static_cast<size_t>(block) * MemoryCardFormat::kFrameSize];
	}


	std::string readFilename(const uint8_t* directoryFrameBytes) {
		std::string filename;
		for (size_t index = 0; index < kFilenameMaxLength; index++) {
			const char character = static_cast<char>(directoryFrameBytes[kFilenameOffset + index]);
			if (character == 0) break;
			filename.push_back(character);
		}
		return filename;
	}


	/// Follows the "next block" pointers from a first block. Stops at the end of the chain, at a block that isn't part of one, or at a loop.
	std::vector<int> followChain(const std::vector<uint8_t>& image, int firstBlock) {
		std::vector<int> blocks;
		bool visited[MemoryCardFormat::kBlockCount] = {};

		int block = firstBlock;
		while (true) {
			blocks.push_back(block);
			visited[block] = true;

			const uint16_t next = readLittleEndian16(directoryFrame(image, block) + 8);
			if (next == kNoNextBlock) break;

			const int nextBlock = static_cast<int>(next) + 1;
			if (nextBlock < 1 || nextBlock > MemoryCardFormat::kUsableBlockCount || visited[nextBlock]) break;

			const uint32_t nextState = readLittleEndian32(directoryFrame(image, nextBlock));
			if (nextState != kStateMiddleBlock && nextState != kStateLastBlock) break;

			block = nextBlock;
		}
		return blocks;
	}


	/// Shift-JIS to plain text, covering only what English titles use: ASCII, space, digits and letters. Anything else becomes '?'.
	std::string shiftJisToText(const std::array<uint8_t, 64>& bytes) {
		std::string text;
		for (size_t index = 0; index < bytes.size() && bytes[index] != 0; index++) {
			const uint8_t first = bytes[index];
			if (first >= 0x20 && first < 0x7F) {
				text.push_back(static_cast<char>(first));
				continue;
			}

			if (index + 1 >= bytes.size()) break;
			const uint8_t second = bytes[++index];

			if (first == 0x81 && second == 0x40) text.push_back(' ');
			else if (first == 0x82 && second >= 0x4F && second <= 0x58) text.push_back(static_cast<char>('0' + (second - 0x4F)));
			else if (first == 0x82 && second >= 0x60 && second <= 0x79) text.push_back(static_cast<char>('A' + (second - 0x60)));
			else if (first == 0x82 && second >= 0x81 && second <= 0x9A) text.push_back(static_cast<char>('a' + (second - 0x81)));
			else text.push_back('?');
		}
		return text;
	}
}


std::vector<uint8_t> MemoryCardFormat::createBlankImage() {
	std::vector<uint8_t> image(kImageSize, 0);

	// Frame 0 and its write-test copy at frame 63: "MC", zeros, checksum
	for (const size_t frameNumber : { size_t(0), size_t(63) }) {
		uint8_t* frame = &image[frameNumber * kFrameSize];
		frame[0] = 'M';
		frame[1] = 'C';
		frame[kChecksumOffset] = frameChecksum(frame);
	}

	// Frames 1..15: directory entries, all free and freshly formatted
	for (int block = 1; block <= kUsableBlockCount; block++) {
		uint8_t* frame = directoryFrame(image, block);
		writeLittleEndian32(frame, kStateFreshlyFormatted);
		writeLittleEndian16(frame + 8, kNoNextBlock);
		frame[kChecksumOffset] = frameChecksum(frame);
	}

	// Frames 16..35: broken sector list with no broken sectors
	for (size_t frameNumber = 16; frameNumber <= 35; frameNumber++) {
		uint8_t* frame = &image[frameNumber * kFrameSize];
		writeLittleEndian32(frame, 0xFFFFFFFF);
		frame[kChecksumOffset] = frameChecksum(frame);
	}

	// Frames 36..62: broken sector replacement data and unused frames
	std::fill(image.begin() + 36 * kFrameSize, image.begin() + 63 * kFrameSize, 0xFF);

	return image;
}


bool MemoryCardFormat::isValidImage(const std::vector<uint8_t>& image, std::string* problem) {
	auto fail = [problem](const char* message) {
		if (problem) *problem = message;
		return false;
	};

	if (image.size() != kImageSize) return fail("The card image is not 128 KB.");
	if (image[0] != 'M' || image[1] != 'C') return fail("The card image has no \"MC\" header, so it is unformatted or not a card image.");
	if (image[kChecksumOffset] != frameChecksum(image.data())) return fail("The card image's header checksum is wrong.");
	return true;
}


int MemoryCardFormat::countFreeBlocks(const std::vector<uint8_t>& image) {
	if (image.size() != kImageSize) return 0;

	int freeBlocks = 0;
	for (int block = 1; block <= kUsableBlockCount; block++) {
		if (isFreeState(readLittleEndian32(directoryFrame(image, block)))) freeBlocks++;
	}
	return freeBlocks;
}


std::vector<MemoryCardFormat::SaveEntry> MemoryCardFormat::listSaves(const std::vector<uint8_t>& image) {
	std::vector<SaveEntry> saves;
	if (image.size() != kImageSize) return saves;

	for (int block = 1; block <= kUsableBlockCount; block++) {
		const uint8_t* frame = directoryFrame(image, block);
		if (readLittleEndian32(frame) != kStateFirstBlock) continue;

		SaveEntry entry;
		entry.firstBlock = block;
		entry.blocks = followChain(image, block);
		entry.filename = readFilename(frame);
		entry.sizeBytes = readLittleEndian32(frame + 4);

		// The title frame is frame 0 of the save's first block
		const uint8_t* titleFrame = &image[static_cast<size_t>(block) * kBlockSize];
		const uint8_t iconFlag = titleFrame[2];
		if (titleFrame[0] == 'S' && titleFrame[1] == 'C' && iconFlag >= 0x11 && iconFlag <= 0x13) {
			entry.iconFrameCount = iconFlag - 0x10;
			std::memcpy(entry.titleShiftJis.data(), titleFrame + 0x04, entry.titleShiftJis.size());
			entry.title = shiftJisToText(entry.titleShiftJis);

			for (size_t index = 0; index < entry.iconPalette.size(); index++) {
				entry.iconPalette[index] = readLittleEndian16(titleFrame + 0x60 + index * 2);
			}

			for (int iconFrame = 1; iconFrame <= entry.iconFrameCount; iconFrame++) {
				std::array<uint8_t, kFrameSize> bitmap;
				std::memcpy(bitmap.data(), titleFrame + static_cast<size_t>(iconFrame) * kFrameSize, kFrameSize);
				entry.iconFrames.push_back(bitmap);
			}
		}

		saves.push_back(entry);
	}
	return saves;
}


std::vector<uint8_t> MemoryCardFormat::extractSave(const std::vector<uint8_t>& image, int firstBlock) {
	std::vector<uint8_t> save;
	if (image.size() != kImageSize || firstBlock < 1 || firstBlock > kUsableBlockCount) return save;
	if (readLittleEndian32(directoryFrame(image, firstBlock)) != kStateFirstBlock) return save;

	const std::vector<int> blocks = followChain(image, firstBlock);

	const uint8_t* frame = directoryFrame(image, firstBlock);
	save.insert(save.end(), frame, frame + kFrameSize);
	writeLittleEndian32(&save[4], static_cast<uint32_t>(blocks.size() * kBlockSize)); // keep the size consistent with what is actually included

	for (const int block : blocks) {
		const uint8_t* data = &image[static_cast<size_t>(block) * kBlockSize];
		save.insert(save.end(), data, data + kBlockSize);
	}
	return save;
}


bool MemoryCardFormat::insertSave(std::vector<uint8_t>& image, const std::vector<uint8_t>& saveBytes, std::string* problem) {
	auto fail = [problem](const std::string& message) {
		if (problem) *problem = message;
		return false;
	};

	if (image.size() != kImageSize) return fail("The card image is not 128 KB.");
	if (saveBytes.size() <= kFrameSize) return fail("The save file is too small.");

	const uint32_t sizeBytes = readLittleEndian32(&saveBytes[4]);
	const size_t blockCount = sizeBytes / kBlockSize;
	if (sizeBytes % kBlockSize != 0 || blockCount < 1 || blockCount > static_cast<size_t>(kUsableBlockCount) || saveBytes.size() != kFrameSize + sizeBytes) {
		return fail("The save file's size doesn't match its header.");
	}

	const std::string filename = readFilename(saveBytes.data());
	if (filename.empty()) return fail("The save file has no name.");

	std::vector<int> freeBlocks;
	for (int block = 1; block <= kUsableBlockCount; block++) {
		const uint32_t state = readLittleEndian32(directoryFrame(image, block));
		if (state == kStateFirstBlock && readFilename(directoryFrame(image, block)) == filename) {
			return fail("A save named " + filename + " is already on this card.");
		}
		if (isFreeState(state)) freeBlocks.push_back(block);
	}

	if (freeBlocks.size() < blockCount) {
		return fail("Not enough free blocks: the save needs " + std::to_string(blockCount) + " and the card has " + std::to_string(freeBlocks.size()) + ".");
	}

	for (size_t index = 0; index < blockCount; index++) {
		const int block = freeBlocks[index];
		const bool isFirst = (index == 0);
		const bool isLast = (index == blockCount - 1);

		std::memcpy(&image[static_cast<size_t>(block) * kBlockSize], &saveBytes[kFrameSize + index * kBlockSize], kBlockSize);

		uint8_t* frame = directoryFrame(image, block);
		std::memset(frame, 0, kFrameSize);
		writeLittleEndian32(frame, isFirst ? kStateFirstBlock : (isLast ? kStateLastBlock : kStateMiddleBlock));
		writeLittleEndian16(frame + 8, isLast ? kNoNextBlock : static_cast<uint16_t>(freeBlocks[index + 1] - 1));

		// Size and name are only stored in the first block's entry
		if (isFirst) {
			writeLittleEndian32(frame + 4, sizeBytes);
			std::memcpy(frame + kFilenameOffset, filename.data(), std::min(filename.size(), kFilenameMaxLength));
		}

		frame[kChecksumOffset] = frameChecksum(frame);
	}
	return true;
}


bool MemoryCardFormat::deleteSave(std::vector<uint8_t>& image, int firstBlock) {
	if (image.size() != kImageSize || firstBlock < 1 || firstBlock > kUsableBlockCount) return false;
	if (readLittleEndian32(directoryFrame(image, firstBlock)) != kStateFirstBlock) return false;

	const std::vector<int> blocks = followChain(image, firstBlock);
	for (size_t index = 0; index < blocks.size(); index++) {
		const bool isLast = (index == blocks.size() - 1);

		uint8_t* frame = directoryFrame(image, blocks[index]);
		writeLittleEndian32(frame, index == 0 ? kStateDeletedFirstBlock : (isLast ? kStateDeletedLastBlock : kStateDeletedMiddleBlock));
		frame[kChecksumOffset] = frameChecksum(frame);
	}
	return true;
}