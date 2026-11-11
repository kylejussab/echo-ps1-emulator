#include "MemoryCardFormat.h"
#include <algorithm>
#include <cstring>
#include <cctype>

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


	/// The full-width punctuation that English titles use, as its ASCII look-alike. Anything else becomes '?'.
	char fullWidthPunctuationToAscii(uint8_t second) {
		switch (second) {
			case 0x40: return ' ';
			case 0x41: case 0x43: return ',';
			case 0x42: case 0x44: case 0x45: return '.';
			case 0x46: return ':';
			case 0x47: return ';';
			case 0x48: return '?';
			case 0x49: return '!';
			case 0x5B: case 0x5C: case 0x5D: case 0x7C: return '-';
			case 0x5E: return '/';
			case 0x60: return '~';
			case 0x65: case 0x66: return '\'';
			case 0x67: case 0x68: return '"';
			case 0x69: return '(';
			case 0x6A: return ')';
			case 0x6D: return '[';
			case 0x6E: return ']';
			case 0x7B: return '+';
			case 0x81: return '=';
			case 0x83: return '<';
			case 0x84: return '>';
			case 0x90: return '$';
			case 0x93: return '%';
			case 0x94: return '#';
			case 0x95: return '&';
			case 0x96: return '*';
			case 0x97: return '@';
			default: return '?';
		}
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

			// Anything that isn't a lead byte is a single byte character with no second byte
			const bool isLeadByte = (first >= 0x81 && first <= 0x9F) || (first >= 0xE0 && first <= 0xFC);
			if (!isLeadByte) {
				text.push_back('?');
				continue;
			}

			if (index + 1 >= bytes.size()) break;
			const uint8_t second = bytes[++index];

			if (first == 0x81) text.push_back(fullWidthPunctuationToAscii(second));
			else if (first == 0x82 && second >= 0x4F && second <= 0x58) text.push_back(static_cast<char>('0' + (second - 0x4F)));
			else if (first == 0x82 && second >= 0x60 && second <= 0x79) text.push_back(static_cast<char>('A' + (second - 0x60)));
			else if (first == 0x82 && second >= 0x81 && second <= 0x9A) text.push_back(static_cast<char>('a' + (second - 0x81)));
			else text.push_back('?');
		}
		return text;
	}

	struct SlotMatch {
		std::string word;   // "slot", "file" and so on, in lower case
		int number = 0;
		size_t start = 0;   // where the match begins in the text it was found in
		size_t end = 0;     // one past its last digit
	};


	std::string toLowerCase(std::string text) {
		std::transform(text.begin(), text.end(), text.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
		return text;
	}


	std::string trimSpaces(const std::string& text) {
		const size_t first = text.find_first_not_of(' ');
		if (first == std::string::npos) return "";
		return text.substr(first, text.find_last_not_of(' ') - first + 1);
	}


	/// Finds "slot 1", "FILE2", "save #3" and the like: one of a few words that name a save slot, then a number.
	bool findSlot(const std::string& text, SlotMatch& match) {
		static const char* const slotWords[] = { "slot", "file", "save", "game", "data" };
		const std::string lowerText = toLowerCase(text);

		for (const char* slotWord : slotWords) {
			const size_t wordLength = std::strlen(slotWord);
			size_t position = lowerText.find(slotWord);

			while (position != std::string::npos) {
				size_t cursor = position + wordLength;
				while (cursor < lowerText.size() && (lowerText[cursor] == ' ' || lowerText[cursor] == '#')) cursor++;

				if (cursor < lowerText.size() && std::isdigit(static_cast<unsigned char>(lowerText[cursor]))) {
					int number = 0;
					size_t end = cursor;
					while (end < lowerText.size() && std::isdigit(static_cast<unsigned char>(lowerText[end])) && end - cursor < 4) {
						number = number * 10 + (lowerText[end] - '0');
						end++;
					}
					match = { slotWord, number, position, end };
					return true;
				}
				position = lowerText.find(slotWord, position + 1);
			}
		}
		return false;
	}


	/// A title the game wrote in capitals becomes "Crash Bandicoot". Words of up to 3 letters (CTR, GT, FF7) and roman numerals (VIII) stay as they are.
	/// A title that already has lower case letters is left alone.
	std::string tidyCase(const std::string& text) {
		const bool hasLowerCase = std::any_of(text.begin(), text.end(), [](unsigned char character) { return std::islower(character) != 0; });
		if (hasLowerCase) return text;

		std::string result;
		size_t index = 0;
		while (index < text.size()) {
			if (text[index] == ' ') {
				result.push_back(' ');
				index++;
				continue;
			}

			size_t wordEnd = index;
			while (wordEnd < text.size() && text[wordEnd] != ' ') wordEnd++;
			std::string word = text.substr(index, wordEnd - index);
			index = wordEnd;

			const auto letterCount = std::count_if(word.begin(), word.end(), [](unsigned char character) { return std::isalpha(character) != 0; });
			const bool isRomanNumeral = word.find_first_not_of("IVX") == std::string::npos;
			if (letterCount > 3 && !isRomanNumeral) {
				std::transform(word.begin() + 1, word.end(), word.begin() + 1, [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
			}
			result += word;
		}
		return result;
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
		if (titleFrame[0] == 'S' && titleFrame[1] == 'C') {
			
			// Always extract the title if the "SC" header is present
			std::memcpy(entry.titleShiftJis.data(), titleFrame + 0x04, entry.titleShiftJis.size());
			entry.title = shiftJisToText(entry.titleShiftJis);

			const uint8_t iconFlag = titleFrame[2];
			
			// The lower nibble (bits 0-3) represents the frame count. A game might write 0x01 instead of 0x11, or forget the count entirely (0x10/0x00).
			int frames = iconFlag & 0x0F;
			if (frames == 0) frames = 1; // Safe fallback if they forgot to declare frames
			if (frames > 3) frames = 3;  // Cap to standard PS1 max frames
			
			entry.iconFrameCount = frames;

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

std::string MemoryCardFormat::displayName(const SaveEntry& save, size_t number) {
	const std::string title = save.title.empty() ? save.filename : save.title;

	SlotMatch slot;
	const bool slotInTitle = findSlot(title, slot);
	const bool foundSlot = slotInTitle || findSlot(save.filename, slot);

	// The game's name is what comes before the colon. With no colon, it is the whole title minus any slot text.
	std::string gameName = title;
	const size_t colon = gameName.find(':');
	if (colon != std::string::npos) gameName.erase(colon);
	else if (slotInTitle) gameName.erase(slot.start, slot.end - slot.start);
	gameName = trimSpaces(gameName);
	if (gameName.empty()) gameName = title;

	std::string slotText;
	if (foundSlot) {
		std::string slotWord = slot.word;
		slotWord[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(slotWord[0])));
		slotText = slotWord + " " + std::to_string(slot.number);
	}
	else {
		slotText = "Echo " + std::to_string(number);
	}

	return tidyCase(gameName) + ": " + slotText;
}

