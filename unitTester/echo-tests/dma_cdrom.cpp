// DMA channel 3 (CD-ROM -> RAM): how a transfer starts when the drive has data, what it leaves behind in CHCR / MADR / BCR, and how it reaches DICR.
// Needs no BIOS: a tiny disc image is generated in a temporary folder and mounted, and one sector is read into the drive's data FIFO the way a game
// does it (Setloc, ReadN, acknowledge the interrupts, set "want data" in the request register). What the DMA should then have moved is worked out
// on a second Bus by draining the same FIFO through the CPU's byte reads of 1F801802h, so this test needs no knowledge of how many bytes of a
// sector the drive exposes or where in the sector they start.
//
// What is checked is what the stable psx-spx page "DMA Channels" documents:
//   - Bit 24 of CHCR is cleared on COMPLETION and bit 28 when the transfer BEGINS, so a finished CD-ROM transfer (normally started with 11000000h)
//     reads back 00000000h; while the channel is still waiting for data, bit 28 and bit 24 stay set.
//   - SyncMode 0 does not update MADR and does not change BCR. SyncMode 1 updates MADR, and counts BA down to zero (BCR keeps just the block size).
//   - A completion sets the channel's flag (bit 24 + 3) in DICR once, and raises IRQ3 once, when the channel and the master enable are set.
//   - One block per request in SyncMode 1: a transfer of part of the FIFO leaves the rest in the FIFO.
// Left out on purpose because the hardware behaviour is not confirmed, or is not defined by the page: how long a transfer takes (24 or 40 clks per
// word depending on the memory control registers), what happens when more is requested than the FIFO holds, the chopped variant (11400100h).
#include "core/Bus.h"
#include "support/echo_check.h"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using echo_check::check;
using echo_check::checkEqual;
using echo_check::hex;

namespace {

constexpr uint32_t INTERRUPT_STATUS = 0x1F801070;   // I_STAT
constexpr uint32_t IRQ3_DMA = 0x00000008;

constexpr uint32_t DPCR = 0x1F8010F0;
constexpr uint32_t DICR = 0x1F8010F4;
constexpr uint32_t CDROM_MADR = 0x1F8010B0;
constexpr uint32_t CDROM_BCR = 0x1F8010B4;
constexpr uint32_t CDROM_CHCR = 0x1F8010B8;
constexpr uint32_t CHANNEL_3_ENABLE = 1u << 15;     // DPCR bit 4n+3

constexpr uint32_t DICR_MASTER_ENABLE = 1u << 23;
constexpr uint32_t DICR_CHANNEL_3_ENABLE = 1u << 19;
constexpr uint32_t DICR_CHANNEL_3_FLAG = 1u << 27;
constexpr uint32_t DICR_MASTER_FLAG = 1u << 31;

constexpr uint32_t CHCR_BURST_START = 0x11000000;   // start + trigger, SyncMode 0, device to RAM: the documented "normal" CD-ROM value
constexpr uint32_t CHCR_BLOCK_START = 0x01000200;   // start, SyncMode 1, device to RAM

// CD-ROM registers (the index in the low two bits of 1F801800h picks what 1F801801h..03h mean)
constexpr uint32_t CDROM_INDEX = 0x1F801800;
constexpr uint32_t CDROM_REGISTER_1 = 0x1F801801;   // index 0: write = command, read = response
constexpr uint32_t CDROM_REGISTER_2 = 0x1F801802;   // index 0: write = parameter, read = data FIFO; index 1: write = interrupt enable
constexpr uint32_t CDROM_REGISTER_3 = 0x1F801803;   // index 0: write = request (bit 7 = want data); index 1: read/write = interrupt flags
constexpr uint8_t CDROM_STATUS_RESPONSE_READY = 0x20;
constexpr uint8_t COMMAND_SETLOC = 0x02;
constexpr uint8_t COMMAND_READN = 0x06;

constexpr uint32_t RAM_DESTINATION = 0x30000;
constexpr uint32_t SENTINEL = 0xA5A5A5A5;

void runCycles(Bus& bus, int cycles) {
	for (int done = 0; done < cycles; done += 100) bus.advanceClock(100);
}

bool irq3Pending(Bus& bus) { return (bus.read32(INTERRUPT_STATUS) & IRQ3_DMA) != 0; }

// A disc of a few sectors in a temporary folder (MODE2/2352, so a sector is 2352 bytes with a sync pattern, header and sub-header), removed again at the end
class TemporaryDisc {
public:
	TemporaryDisc() {
		directory = std::filesystem::temp_directory_path() / "echo_dma_cdrom_disc";
		std::filesystem::create_directories(directory);
		std::ofstream bin(directory / "disc.bin", std::ios::binary);
		for (uint32_t sector = 0; sector < SECTOR_COUNT; sector++) {
			std::vector<uint8_t> raw(2352);
			for (uint32_t offset = 0; offset < raw.size(); offset++) raw[offset] = static_cast<uint8_t>(offset * 7 + sector * 31 + 1);
			raw[0] = 0x00;
			for (int index = 1; index <= 10; index++) raw[index] = 0xFF;
			raw[11] = 0x00;
			uint32_t absolute = sector + 150;                   // 00:02:00 is the first sector
			raw[12] = toBcd(absolute / (60 * 75));
			raw[13] = toBcd((absolute / 75) % 60);
			raw[14] = toBcd(absolute % 75);
			raw[15] = 0x02;                                     // mode 2
			for (int index = 16; index < 24; index++) raw[index] = 0x00;   // sub-header: form 1, no file / channel filtering
			bin.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
		}
		bin.close();
		std::ofstream cue(directory / "disc.cue");
		cue << "FILE \"disc.bin\" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n";
		cue.close();
		cuePath = (directory / "disc.cue").string();
	}
	~TemporaryDisc() {
		std::error_code ignored;
		std::filesystem::remove_all(directory, ignored);
	}
	const std::string& path() const { return cuePath; }

private:
	static constexpr uint32_t SECTOR_COUNT = 8;
	static uint8_t toBcd(uint32_t value) { return static_cast<uint8_t>(((value / 10) << 4) | (value % 10)); }
	std::filesystem::path directory;
	std::string cuePath;
};

uint8_t pendingCdromInterrupts(Bus& bus) {
	bus.write8(CDROM_INDEX, 1);
	return bus.read8(CDROM_REGISTER_3) & 0x1F;
}

// Runs the drive until an interrupt is pending, then acknowledges it and empties the response FIFO, as a driver would. False if none ever came.
bool waitForAndAcknowledgeInterrupt(Bus& bus) {
	for (int step = 0; step < 6000; step++) {
		if (pendingCdromInterrupts(bus) != 0) {
			bus.write8(CDROM_REGISTER_3, 0x1F);
			bus.write8(CDROM_INDEX, 0);
			for (int guard = 0; guard < 16 && (bus.read8(CDROM_INDEX) & CDROM_STATUS_RESPONSE_READY) != 0; guard++) bus.read8(CDROM_REGISTER_1);
			return true;
		}
		bus.advanceClock(1000);
	}
	return false;
}

void sendCommand(Bus& bus, uint8_t command, const std::vector<uint8_t>& parameters) {
	bus.write8(CDROM_INDEX, 0);
	for (uint8_t parameter : parameters) bus.write8(CDROM_REGISTER_2, parameter);
	bus.write8(CDROM_REGISTER_1, command);
}

// Mounts the disc and gets one sector into the data FIFO. Returns the FIFO size in bytes, 0 if it did not work.
uint32_t mountAndFeedSector(Bus& bus, const TemporaryDisc& disc) {
	if (!bus.getCDROM().mount(disc.path())) return 0;

	bus.write8(CDROM_INDEX, 1);
	bus.write8(CDROM_REGISTER_2, 0x1F);                     // enable every drive interrupt

	sendCommand(bus, COMMAND_SETLOC, {0x00, 0x02, 0x00});   // 00:02:00
	if (!waitForAndAcknowledgeInterrupt(bus)) return 0;

	sendCommand(bus, COMMAND_READN, {});
	for (int interrupt = 0; interrupt < 4; interrupt++) {
		if (!waitForAndAcknowledgeInterrupt(bus)) return 0;
		bus.write8(CDROM_INDEX, 0);
		bus.write8(CDROM_REGISTER_3, 0x80);                 // want data
		if (bus.getCDROM().getDataQueueSize() != 0) return bus.getCDROM().getDataQueueSize();
	}
	return 0;
}

// What the CPU would read out of the FIFO, as words
std::vector<uint32_t> drainFifoThroughCpuReads(Bus& bus, uint32_t sizeBytes) {
	std::vector<uint32_t> words;
	for (uint32_t index = 0; index + 3 < sizeBytes; index += 4) {
		uint32_t word = 0;
		for (int byte = 0; byte < 4; byte++) word |= static_cast<uint32_t>(bus.read8(CDROM_REGISTER_2)) << (byte * 8);
		words.push_back(word);
	}
	return words;
}

void armChannel3(Bus& bus, uint32_t blockControl, uint32_t channelControl) {
	bus.write32(DICR, DICR_MASTER_ENABLE | DICR_CHANNEL_3_ENABLE);
	bus.write32(DPCR, bus.read32(DPCR) | CHANNEL_3_ENABLE);
	bus.write32(CDROM_MADR, RAM_DESTINATION);
	bus.write32(CDROM_BCR, blockControl);
	bus.write32(CDROM_CHCR, channelControl);
}

std::string firstDifference(Bus& bus, const std::vector<uint32_t>& expected, uint32_t wordCount) {
	for (uint32_t index = 0; index < wordCount && index < expected.size(); index++) {
		uint32_t got = bus.read32(RAM_DESTINATION + index * 4);
		if (got != expected[index]) return "word " + std::to_string(index) + " is " + hex(got) + ", expected " + hex(expected[index]);
	}
	return "";
}

// Started with nothing in the FIFO the channel waits: bit 28 is cleared only when the transfer BEGINS, so it and bit 24 stay set, and nothing completes
void checkWaitsForData() {
	Bus bus;
	bus.write32(RAM_DESTINATION, SENTINEL);
	armChannel3(bus, 0x00010200, CHCR_BURST_START);
	runCycles(bus, 2000);
	checkEqual(bus.read32(CDROM_CHCR), CHCR_BURST_START, "waiting: with no data in the drive, CHCR keeps bit 24 and bit 28 set");
	checkEqual(bus.read32(DICR), DICR_MASTER_ENABLE | DICR_CHANNEL_3_ENABLE, "waiting: no flag is set while the transfer has not begun");
	checkEqual(bus.read32(RAM_DESTINATION), SENTINEL, "waiting: nothing is written to RAM while the transfer has not begun");
	check(!irq3Pending(bus), "waiting: no IRQ3 is raised while the transfer has not begun");
}

// SyncMode 0, started with 11000000h like the BIOS and games do
void checkBurstTransfer(const TemporaryDisc& disc) {
	std::vector<uint32_t> expected;
	{
		Bus reference;
		uint32_t size = mountAndFeedSector(reference, disc);
		expected = drainFifoThroughCpuReads(reference, size);
	}

	Bus bus;
	uint32_t sizeBytes = mountAndFeedSector(bus, disc);
	check(sizeBytes != 0 && (sizeBytes % 4) == 0 && expected.size() == sizeBytes / 4, "burst: the drive was fed one sector through its registers (the checks below rely on it)",
		"FIFO size " + std::to_string(sizeBytes) + " bytes, reference read " + std::to_string(expected.size()) + " words");
	if (sizeBytes == 0 || (sizeBytes % 4) != 0 || expected.size() != sizeBytes / 4) return;

	const uint32_t words = sizeBytes / 4;
	const uint32_t blockControl = words | 0x00010000;       // BC words, one block
	for (uint32_t index = 0; index <= words; index++) bus.write32(RAM_DESTINATION + index * 4, SENTINEL);
	armChannel3(bus, blockControl, CHCR_BURST_START);
	runCycles(bus, 2000);

	std::string difference = firstDifference(bus, expected, words);
	check(difference.empty(), "burst: the words in RAM are the words the CPU would have read from the FIFO, in order", difference);
	checkEqual(bus.read32(RAM_DESTINATION + words * 4), SENTINEL, "burst: nothing is written past the end of the transfer");
	checkEqual(bus.getCDROM().getDataQueueSize(), 0, "burst: the FIFO is drained");
	checkEqual(bus.read32(CDROM_CHCR), 0, "burst: CHCR reads 00000000h after the transfer (bit 24 cleared on completion, bit 28 cleared when it began)");
	checkEqual(bus.read32(CDROM_MADR), RAM_DESTINATION, "burst: MADR still holds the start address (SyncMode 0 does not update it)");
	checkEqual(bus.read32(CDROM_BCR), blockControl, "burst: BCR is unchanged (SyncMode 0)");
	uint32_t dicr = bus.read32(DICR);
	checkEqual(dicr, DICR_MASTER_FLAG | DICR_CHANNEL_3_FLAG | DICR_MASTER_ENABLE | DICR_CHANNEL_3_ENABLE, "burst: the completion sets flag bit 27 (channel 3) and bit 31");
	check(irq3Pending(bus), "burst: the completion raises IRQ3");

	// Acknowledge IRQ3 (I_STAT: a 0 bit acknowledges). Nothing may raise it again: the flag in DICR is still set, so bit 31 never fell, and the channel is idle.
	bus.write32(INTERRUPT_STATUS, ~IRQ3_DMA);
	runCycles(bus, 2000);
	check(!irq3Pending(bus), "burst: IRQ3 is raised once, not again after it was acknowledged");
	checkEqual(bus.read32(CDROM_CHCR), 0, "burst: CHCR stays 00000000h afterwards");
}

// SyncMode 1 with half of the FIFO: one block moves, MADR follows, BCR keeps the block size, and the rest stays in the FIFO. Single-cycle steps
// right after the start show that a transfer waiting for its completion is not started a second time while bit 24 is still set.
void checkBlockTransfer(const TemporaryDisc& disc) {
	std::vector<uint32_t> expected;
	{
		Bus reference;
		uint32_t size = mountAndFeedSector(reference, disc);
		expected = drainFifoThroughCpuReads(reference, size);
	}

	Bus bus;
	uint32_t sizeBytes = mountAndFeedSector(bus, disc);
	if (sizeBytes < 16 || (sizeBytes % 4) != 0 || expected.size() != sizeBytes / 4) {
		check(false, "block: the drive was fed one sector through its registers (the checks below rely on it)", "FIFO size " + std::to_string(sizeBytes) + " bytes");
		return;
	}

	const uint32_t blockSize = sizeBytes / 8;               // half of the FIFO, in words
	const uint32_t blockControl = blockSize | 0x00010000;   // one block
	armChannel3(bus, blockControl, CHCR_BLOCK_START);
	for (int tick = 0; tick < 20; tick++) bus.advanceClock(1);

	// A fresh Bus has DEV5 Delay/Size (1F801018h) at 0, the BIOS rate of 24 clks/word (psx-spx), so the block takes blockSize * 24 cycles. Halfway through it is still busy.
	const int blockCycles = static_cast<int>(blockSize) * 24;
	runCycles(bus, blockCycles / 2);
	checkEqual(bus.read32(CDROM_CHCR), CHCR_BLOCK_START, "block: still busy halfway through the transfer time (24 clks/word)");
	check((bus.read32(DICR) & DICR_CHANNEL_3_FLAG) == 0, "block: no completion flag halfway through the transfer time", "DICR is " + hex(bus.read32(DICR)));
	runCycles(bus, blockCycles);

	std::string difference = firstDifference(bus, expected, blockSize);
	check(difference.empty(), "block: the block in RAM is the first words of the FIFO, in order", difference);
	checkEqual(bus.getCDROM().getDataQueueSize(), sizeBytes - blockSize * 4, "block: only one block was taken, the rest is still in the FIFO (the transfer did not start again while busy)");
	checkEqual(bus.read32(CDROM_MADR), RAM_DESTINATION + blockSize * 4, "block: MADR holds the end address after the transfer (SyncMode 1 updates it)");
	checkEqual(bus.read32(CDROM_BCR), blockSize, "block: BCR has its block counter counted down to zero, the block size is left");
	checkEqual(bus.read32(CDROM_CHCR), 0x00000200, "block: CHCR has the start bit cleared and the rest left as written");
	check((bus.read32(DICR) & DICR_CHANNEL_3_FLAG) != 0, "block: the completion sets DICR flag 27 (channel 3)", "DICR is " + hex(bus.read32(DICR)));
}

// CHCR bit 1 set steps MADR by -4: each word is written 4 bytes below the one before it, starting at MADR
void checkBackwardStep(const TemporaryDisc& disc) {
	std::vector<uint32_t> expected;
	{
		Bus reference;
		uint32_t size = mountAndFeedSector(reference, disc);
		expected = drainFifoThroughCpuReads(reference, size);
	}

	Bus bus;
	uint32_t sizeBytes = mountAndFeedSector(bus, disc);
	if (sizeBytes == 0 || (sizeBytes % 4) != 0 || expected.size() != sizeBytes / 4) {
		check(false, "backward: the drive was fed one sector through its registers (the checks below rely on it)", "FIFO size " + std::to_string(sizeBytes) + " bytes");
		return;
	}

	const uint32_t words = sizeBytes / 4;
	const uint32_t lastWordAddress = RAM_DESTINATION + (words - 1) * 4;
	bus.write32(RAM_DESTINATION - 4, SENTINEL);
	bus.write32(lastWordAddress + 4, SENTINEL);
	armChannel3(bus, words | 0x00010000, CHCR_BURST_START | 0x2);
	bus.write32(CDROM_MADR, lastWordAddress);              // start at the top, the transfer goes down
	runCycles(bus, 2000);

	std::string difference;
	for (uint32_t index = 0; index < words && difference.empty(); index++) {
		uint32_t got = bus.read32(lastWordAddress - index * 4);
		if (got != expected[index]) difference = "word " + std::to_string(index) + " (at " + hex(lastWordAddress - index * 4) + ") is " + hex(got) + ", expected " + hex(expected[index]);
	}
	check(difference.empty(), "backward: the first word of the FIFO is at MADR and each next word 4 bytes lower", difference);
	checkEqual(bus.read32(RAM_DESTINATION - 4), SENTINEL, "backward: nothing is written below the last word");
	checkEqual(bus.read32(lastWordAddress + 4), SENTINEL, "backward: nothing is written above MADR");
	checkEqual(bus.read32(CDROM_CHCR), 0x00000002, "backward: CHCR has the start and trigger bits cleared and the step bit left as written");
}

} // namespace

int main() {
	TemporaryDisc disc;
	checkWaitsForData();
	checkBurstTransfer(disc);
	checkBlockTransfer(disc);
	checkBackwardStep(disc);
	return echo_check::finish();
}