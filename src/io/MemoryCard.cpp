#include "MemoryCard.h"
#include <algorithm>
#include <cstring>

namespace {
	constexpr uint8_t kCommandRead = 0x52;  // 'R'
	constexpr uint8_t kCommandWrite = 0x57; // 'W'
	constexpr uint8_t kCommandGetId = 0x53; // 'S'

	constexpr uint8_t kIdFirst = 0x5A;
	constexpr uint8_t kIdSecond = 0x5D;
	constexpr uint8_t kAcknowledgeFirst = 0x5C;
	constexpr uint8_t kAcknowledgeSecond = 0x5D;

	constexpr uint8_t kEndGood = 0x47;
	constexpr uint8_t kEndBadChecksum = 0x4E;
	constexpr uint8_t kEndBadSector = 0xFF;

	constexpr uint8_t kFlagWriteError = 1 << 2;
	constexpr uint8_t kFlagDirectoryUnread = 1 << 3;

	// Position (counted after the command byte) where the 128 data bytes start
	constexpr int kReadDataStart = 8;
	constexpr int kWriteDataStart = 4;
}


void MemoryCard::resetTransfer() {
	command = Command::AwaitingCommand;
	position = 0;
}


bool MemoryCard::transfer(uint8_t data, uint8_t& reply) {
	reply = 0xFF;
	bool acknowledge = false;

	switch (command) {
		case Command::AwaitingCommand: { acknowledge = handleCommandByte(data, reply); break; }
		case Command::GetId:           { acknowledge = handleGetIdByte(reply); break; }
		case Command::Read:            { acknowledge = handleReadByte(data, reply); break; }
		case Command::Write:           { acknowledge = handleWriteByte(data, reply); break; }
		case Command::Ignoring:        { break; }
	}

	previousSentByte = data;
	return acknowledge;
}


bool MemoryCard::loadImage(const uint8_t* bytes, size_t size) {
	if (bytes == nullptr || size != kImageSize) return false;

	std::memcpy(image.data(), bytes, kImageSize);
	inserted = true;
	unsavedChanges = false;
	flag = kFlagDirectoryUnread;
	resetTransfer();
	return true;
}


void MemoryCard::insertBlankCard() {
	std::fill(image.begin(), image.end(), 0);
	inserted = true;
	unsavedChanges = false;
	flag = kFlagDirectoryUnread;
	resetTransfer();
}


void MemoryCard::eject() {
	inserted = false;
	resetTransfer();
}


// Privates
bool MemoryCard::handleCommandByte(uint8_t data, uint8_t& reply) {
	switch (data) {
		case kCommandRead:  { command = Command::Read; break; }
		case kCommandWrite: { command = Command::Write; break; }
		case kCommandGetId: { command = Command::GetId; break; }
		default: {
			command = Command::Ignoring;
			reply = flag;
			return false;
		}
	}

	position = 0;
	reply = flag;
	return true;
}


bool MemoryCard::handleGetIdByte(uint8_t& reply) {
	// 5Ah 5Dh, then the acknowledge pair, then 04h 00h 00h 80h
	static constexpr uint8_t kReplies[8] = { 0x5A, 0x5D, 0x5C, 0x5D, 0x04, 0x00, 0x00, 0x80 };

	reply = kReplies[position];
	position++;

	if (position == 8) {
		finishTransfer();
		return false;
	}
	return true;
}


bool MemoryCard::handleReadByte(uint8_t data, uint8_t& reply) {
	const int current = position++;
	const bool sectorIsValid = sectorNumber < kSectorCount;

	if (current == 0) { reply = kIdFirst; return true; }
	if (current == 1) { reply = kIdSecond; return true; }

	if (current == 2) {
		sectorMostSignificantByte = data;
		reply = 0x00;
		return true;
	}

	if (current == 3) {
		sectorLeastSignificantByte = data;
		sectorNumber = (static_cast<uint16_t>(sectorMostSignificantByte) << 8) | sectorLeastSignificantByte;
		checksum = sectorMostSignificantByte ^ sectorLeastSignificantByte;
		reply = previousSentByte; // echoes the MSB
		return true;
	}

	if (current == 4) { reply = kAcknowledgeFirst; return true; }
	if (current == 5) { reply = kAcknowledgeSecond; return true; }

	// Confirmed address. An invalid sector answers FFFFh and the packet ends there.
	if (current == 6) {
		reply = sectorIsValid ? sectorMostSignificantByte : 0xFF;
		return true;
	}

	if (current == 7) {
		if (!sectorIsValid) {
			reply = 0xFF;
			finishTransfer();
			return false;
		}
		reply = sectorLeastSignificantByte;
		return true;
	}

	if (current < kReadDataStart + static_cast<int>(kSectorSize)) {
		reply = image[sectorNumber * kSectorSize + (current - kReadDataStart)];
		checksum ^= reply;
		return true;
	}

	if (current == kReadDataStart + static_cast<int>(kSectorSize)) {
		reply = checksum;
		return true;
	}

	reply = kEndGood;
	finishTransfer();
	return false;
}


bool MemoryCard::handleWriteByte(uint8_t data, uint8_t& reply) {
	const int current = position++;
	const int checksumPosition = kWriteDataStart + static_cast<int>(kSectorSize);

	if (current == 0) { reply = kIdFirst; return true; }
	if (current == 1) { reply = kIdSecond; return true; }

	if (current == 2) {
		sectorMostSignificantByte = data;
		reply = 0x00;
		return true;
	}

	if (current == 3) {
		sectorLeastSignificantByte = data;
		sectorNumber = (static_cast<uint16_t>(sectorMostSignificantByte) << 8) | sectorLeastSignificantByte;
		checksum = sectorMostSignificantByte ^ sectorLeastSignificantByte;
		reply = previousSentByte; // echoes the MSB
		return true;
	}

	// Data bytes. Every reply echoes the byte sent before it.
	if (current < checksumPosition) {
		writeBuffer[current - kWriteDataStart] = data;
		checksum ^= data;
		reply = previousSentByte;
		return true;
	}

	// The checksum byte decides whether the sector is written
	if (current == checksumPosition) {
		reply = previousSentByte;

		if (sectorNumber >= kSectorCount) {
			pendingEndByte = kEndBadSector;
		}
		else if (data != checksum) {
			pendingEndByte = kEndBadChecksum;
			flag |= kFlagWriteError;
		}
		else {
			uint8_t* destination = &image[sectorNumber * kSectorSize];
			if (!std::equal(writeBuffer.begin(), writeBuffer.end(), destination)) {
				std::copy(writeBuffer.begin(), writeBuffer.end(), destination);
				unsavedChanges = true;
			}
			flag &= ~(kFlagDirectoryUnread | kFlagWriteError);
			pendingEndByte = kEndGood;
		}
		return true;
	}

	if (current == checksumPosition + 1) { reply = kAcknowledgeFirst; return true; }
	if (current == checksumPosition + 2) { reply = kAcknowledgeSecond; return true; }

	reply = pendingEndByte;
	finishTransfer();
	return false;
}
