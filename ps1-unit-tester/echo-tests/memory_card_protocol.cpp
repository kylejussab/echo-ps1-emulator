// The memory card protocol, driven byte for byte the way the console drives it (after the 0x81 address, which SIO0 handles), against the psx-spx
// page "Controllers and Memory Cards". Checked: the Get ID, Read and Write transactions byte for byte, /ACK after every byte but the last, the FLAG
// byte (08h on insert, bit 3 cleared by a good write), bad checksum (4Eh) and bad sector (FFh) on write, the invalid sector answer on read (FFFFh,
// transfer aborted), an invalid command still answering with FLAG, a write cut short by a restart (nothing is written), a card with no image.
// Left out because the hardware behaviour is not confirmed: /ACK on the aborted bytes of an invalid read, when the write error bit clears,
// the extra delay Sony cards add before the Read data.
#include "io/MemoryCard.h"
#include "support/echo_check.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

using echo_check::check;
using echo_check::checkEqual;
using echo_check::hex;

namespace {

struct Exchange {
	std::vector<uint8_t> replies;
	std::vector<bool> acknowledges;
};

Exchange runPacket(MemoryCard& card, const std::vector<uint8_t>& sent) {
	Exchange result;
	card.resetTransfer();
	for (const uint8_t byte : sent) {
		uint8_t reply = 0;
		const bool acknowledge = card.transfer(byte, reply);
		result.replies.push_back(reply);
		result.acknowledges.push_back(acknowledge);
	}
	return result;
}

std::vector<uint8_t> patternImage() {
	std::vector<uint8_t> image(MemoryCard::kImageSize);
	for (size_t index = 0; index < image.size(); index++) image[index] = static_cast<uint8_t>(index * 31 + index / 128);
	return image;
}

std::array<uint8_t, 128> patternData() {
	std::array<uint8_t, 128> data;
	for (size_t index = 0; index < data.size(); index++) data[index] = static_cast<uint8_t>(index * 7 + 3);
	return data;
}

uint8_t sectorChecksum(uint16_t sector, const uint8_t* data) {
	uint8_t checksum = (sector >> 8) ^ (sector & 0xFF);
	for (int index = 0; index < 128; index++) checksum ^= data[index];
	return checksum;
}

// Read: command, 2 dummies, MSB, LSB, then 134 more dummies (2 ack bytes, 2 confirm bytes, 128 data, checksum, end byte) = 139 bytes
std::vector<uint8_t> readPacket(uint16_t sector) {
	std::vector<uint8_t> sent(139, 0x00);
	sent[0] = 0x52;
	sent[3] = sector >> 8;
	sent[4] = sector & 0xFF;
	return sent;
}

// Write: command, 2 dummies, MSB, LSB, 128 data bytes, checksum, 3 dummies = 137 bytes
std::vector<uint8_t> writePacket(uint16_t sector, const std::array<uint8_t, 128>& data, uint8_t checksum) {
	std::vector<uint8_t> sent = { 0x57, 0x00, 0x00, static_cast<uint8_t>(sector >> 8), static_cast<uint8_t>(sector & 0xFF) };
	sent.insert(sent.end(), data.begin(), data.end());
	sent.push_back(checksum);
	sent.insert(sent.end(), { 0x00, 0x00, 0x00 });
	return sent;
}

std::string firstMismatch(const std::vector<uint8_t>& actual, const std::vector<uint8_t>& expected) {
	if (actual.size() != expected.size()) return "length " + std::to_string(actual.size()) + ", expected " + std::to_string(expected.size());
	for (size_t index = 0; index < actual.size(); index++) {
		if (actual[index] != expected[index]) return "byte " + std::to_string(index) + " is " + hex(actual[index], 2) + ", expected " + hex(expected[index], 2);
	}
	return "";
}

bool acknowledgesAllButLast(const std::vector<bool>& acknowledges) {
	for (size_t index = 0; index + 1 < acknowledges.size(); index++) {
		if (!acknowledges[index]) return false;
	}
	return !acknowledges.empty() && !acknowledges.back();
}

void checkGetId() {
	MemoryCard card;
	card.insertBlankCard();

	const Exchange result = runPacket(card, { 0x53, 0, 0, 0, 0, 0, 0, 0, 0 });
	const std::vector<uint8_t> expected = { 0x08, 0x5A, 0x5D, 0x5C, 0x5D, 0x04, 0x00, 0x00, 0x80 };

	check(result.replies == expected, "Get ID: FLAG (08h on a fresh card), 5Ah 5Dh, 5Ch 5Dh, 04h 00h 00h 80h", firstMismatch(result.replies, expected));
	check(acknowledgesAllButLast(result.acknowledges), "Get ID: /ACK after every byte but the last", "acknowledge pattern is wrong");
}

void checkRead() {
	const std::vector<uint8_t> image = patternImage();
	MemoryCard card;
	card.loadImage(image.data(), image.size());

	const uint16_t sector = 0x0123;
	std::vector<uint8_t> expected = { 0x08, 0x5A, 0x5D, 0x00, 0x01, 0x5C, 0x5D, 0x01, 0x23 };
	expected.insert(expected.end(), image.begin() + sector * 128, image.begin() + (sector + 1) * 128);
	expected.push_back(sectorChecksum(sector, &image[sector * 128]));
	expected.push_back(0x47);

	const Exchange result = runPacket(card, readPacket(sector));
	check(result.replies == expected, "Read sector 0123h: FLAG, 5Ah 5Dh, 00h, MSB, 5Ch 5Dh, confirmed MSB LSB, 128 data bytes, checksum, 47h", firstMismatch(result.replies, expected));
	check(acknowledgesAllButLast(result.acknowledges), "Read: /ACK after every byte but the last", "acknowledge pattern is wrong");
	check(!card.hasUnsavedChanges(), "Read: a read changes nothing", "the card reports unsaved changes");

	// The FLAG byte is not cleared by reads, only by writes
	const Exchange second = runPacket(card, readPacket(sector));
	checkEqual(second.replies[0], 0x08, "Read: FLAG bit 3 stays set after a read");
}

void checkReadInvalidSector() {
	const std::vector<uint8_t> image = patternImage();
	MemoryCard card;
	card.loadImage(image.data(), image.size());

	const Exchange result = runPacket(card, readPacket(0x0400));
	check(result.replies[7] == 0xFF && result.replies[8] == 0xFF, "Read sector 0400h (beyond the card): the confirmed address is FFFFh",
		"replies " + hex(result.replies[7], 2) + " " + hex(result.replies[8], 2));

	// The transfer is aborted: nothing answers any more
	uint8_t reply = 0x12;
	const bool acknowledge = card.transfer(0x00, reply);
	check(!acknowledge, "Read sector 0400h: the transfer is aborted (no /ACK for further bytes)", "the card kept acknowledging");
}

void checkWrite() {
	const std::vector<uint8_t> image = patternImage();
	MemoryCard card;
	card.loadImage(image.data(), image.size());

	const uint16_t sector = 0x0005;
	const std::array<uint8_t, 128> data = patternData();
	const uint8_t checksum = sectorChecksum(sector, data.data());

	// Replies: FLAG, 5Ah, 5Dh, 00h (to the MSB), MSB (to the LSB), then each data byte is answered with the byte sent before it
	// (the LSB for the first one), the checksum is answered with the last data byte, then 5Ch, 5Dh and the end byte.
	std::vector<uint8_t> expected = { 0x08, 0x5A, 0x5D, 0x00, 0x00, 0x05 };
	for (size_t index = 1; index < data.size(); index++) expected.push_back(data[index - 1]);
	expected.push_back(data.back());
	expected.insert(expected.end(), { 0x5C, 0x5D, 0x47 });

	const Exchange result = runPacket(card, writePacket(sector, data, checksum));
	check(result.replies == expected, "Write sector 0005h: FLAG, 5Ah 5Dh, 00h, MSB, each byte echoed back one byte late, 5Ch 5Dh, 47h", firstMismatch(result.replies, expected));
	check(acknowledgesAllButLast(result.acknowledges), "Write: /ACK after every byte but the last", "acknowledge pattern is wrong");

	check(std::equal(data.begin(), data.end(), card.getImage() + sector * 128), "Write: the sector holds the written data", "the sector differs");
	check(card.hasUnsavedChanges(), "Write: the card reports unsaved changes", "it does not");

	const Exchange next = runPacket(card, { 0x53, 0, 0, 0, 0, 0, 0, 0, 0 });
	checkEqual(next.replies[0], 0x00, "FLAG bit 3 (directory not read yet) is cleared by a good write");

	card.markSaved();
	check(!card.hasUnsavedChanges(), "markSaved() clears the unsaved changes flag", "it is still set");
}

void checkWriteFailures() {
	const std::vector<uint8_t> image = patternImage();
	const std::array<uint8_t, 128> data = patternData();

	{
		MemoryCard card;
		card.loadImage(image.data(), image.size());
		const uint8_t wrongChecksum = static_cast<uint8_t>(sectorChecksum(0x0005, data.data()) ^ 0xFF);
		const Exchange result = runPacket(card, writePacket(0x0005, data, wrongChecksum));
		checkEqual(result.replies.back(), 0x4E, "Write with a wrong checksum ends with 4Eh (bad checksum)");
		check(std::equal(image.begin(), image.end(), card.getImage()) && !card.hasUnsavedChanges(), "Write with a wrong checksum writes nothing", "the card changed");
	}
	{
		MemoryCard card;
		card.loadImage(image.data(), image.size());
		const Exchange result = runPacket(card, writePacket(0x0400, data, sectorChecksum(0x0400, data.data())));
		checkEqual(result.replies.back(), 0xFF, "Write to sector 0400h ends with FFh (bad sector)");
		check(std::equal(image.begin(), image.end(), card.getImage()) && !card.hasUnsavedChanges(), "Write to a bad sector writes nothing", "the card changed");
	}
	{
		// The console drops /CS partway through the data: nothing may be written
		MemoryCard card;
		card.loadImage(image.data(), image.size());
		std::vector<uint8_t> packet = writePacket(0x0005, data, sectorChecksum(0x0005, data.data()));
		packet.resize(60);
		runPacket(card, packet);
		card.resetTransfer();
		check(std::equal(image.begin(), image.end(), card.getImage()) && !card.hasUnsavedChanges(), "a write cut short by a restart writes nothing", "the card changed");
	}
}

void checkOtherBehaviour() {
	{
		MemoryCard card;
		card.insertBlankCard();
		uint8_t reply = 0;
		const bool acknowledge = card.transfer(0x99, reply);
		check(reply == 0x08 && !acknowledge, "an invalid command byte still answers with FLAG and the transfer is aborted",
			"reply " + hex(reply, 2) + ", acknowledge " + (acknowledge ? "true" : "false"));
	}
	{
		MemoryCard card;
		check(!card.isInserted(), "a new MemoryCard has no card inserted", "it has");
		const std::vector<uint8_t> tooSmall(1000, 0);
		check(!card.loadImage(tooSmall.data(), tooSmall.size()) && !card.isInserted(), "loadImage refuses an image that is not 128 KB and inserts nothing", "it was accepted");
		card.insertBlankCard();
		check(card.isInserted(), "insertBlankCard inserts a card", "not inserted");
		card.eject();
		check(!card.isInserted(), "eject removes the card", "still inserted");
	}
}

} // namespace

int main() {
	checkGetId();
	checkRead();
	checkReadInvalidSector();
	checkWrite();
	checkWriteFailures();
	checkOtherBehaviour();
	return echo_check::finish();
}