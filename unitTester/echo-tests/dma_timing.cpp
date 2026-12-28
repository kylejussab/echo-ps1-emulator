// How long a paced DMA transfer stays busy, measured on channel 2 (GPU) in linked-list mode. The list is made of GP0 NOP words (00000000h), so the
// GPU draws nothing and no BIOS is needed. Bit 24 of CHCR is set while the transfer runs and cleared, with the channel's DICR flag set, when it completes.
// GP1(04h) is set so the channel’s request is up.
//
// What is checked is what the stable psx-spx page "DMA Channels" documents in its transfer-rate table: DMA2 (GPU) moves 1 clk per word, which the
// page writes as 0110h clks per 100h words (the extra 10h is the DRAM hyper page row loading, "17 clks per 16 words"). So 128 words take 110h/2 = 88h
// (136) clocks and 256 words take 110h (272) clocks.
// Left out on purpose because the hardware behaviour is not confirmed: GPU rendering time (the page lists it as unknown), the per-node header cost of
// a linked list, the SPU rate (the page itself asks "is SPU really only 4 clks?"), and the CD-ROM / MDEC rates.
#include "core/Bus.h"
#include "support/echo_check.h"
#include <cstdint>
#include <string>

using echo_check::check;
using echo_check::checkEqual;
using echo_check::hex;

namespace {

constexpr uint32_t DPCR = 0x1F8010F0;
constexpr uint32_t DICR = 0x1F8010F4;
constexpr uint32_t GPU_MADR = 0x1F8010A0;
constexpr uint32_t GPU_BCR = 0x1F8010A4;
constexpr uint32_t GPU_CHCR = 0x1F8010A8;
constexpr uint32_t CHANNEL_2_ENABLE = 1u << 11;     // DPCR bit 4n+3

constexpr uint32_t DICR_MASTER_ENABLE = 1u << 23;
constexpr uint32_t DICR_CHANNEL_2_ENABLE = 1u << 18;
constexpr uint32_t DICR_CHANNEL_2_FLAG = 1u << 26;

constexpr uint32_t CHCR_LIST_START = 0x01000401;    // start, linked list, RAM to device
constexpr uint32_t CHCR_LIST_DONE = 0x00000401;     // the start bit cleared on completion, the rest left as written

constexpr uint32_t FIRST_NODE = 0x1000;
constexpr uint32_t SECOND_NODE = 0x2000;
constexpr uint32_t END_MARKER = 0x00FFFFFF;

constexpr uint32_t GPU_GP1 = 0x1F801814;
constexpr uint32_t GP1_DMA_CPU_TO_GP0 = 0x04000002;  // GP1(04h), DMA direction 2

// Two nodes of `wordsPerNode` NOP words each: 2 * wordsPerNode words in all
void buildNopList(Bus& bus, uint32_t wordsPerNode) {
	bus.write32(FIRST_NODE, (wordsPerNode << 24) | SECOND_NODE);
	bus.write32(SECOND_NODE, (wordsPerNode << 24) | END_MARKER);
	for (uint32_t index = 1; index <= wordsPerNode; index++) {
		bus.write32(FIRST_NODE + index * 4, 0);
		bus.write32(SECOND_NODE + index * 4, 0);
	}
}

void checkListDuration(uint32_t wordsPerNode, int expectedCycles) {
	const std::string name = std::to_string(wordsPerNode * 2) + " words";

	Bus bus;
	buildNopList(bus, wordsPerNode);
	bus.write32(DPCR, bus.read32(DPCR) | CHANNEL_2_ENABLE);
	bus.write32(DICR, DICR_MASTER_ENABLE | DICR_CHANNEL_2_ENABLE);
	bus.write32(GPU_GP1, GP1_DMA_CPU_TO_GP0);   // otherwise the GPU holds its DMA request low and channel 2 waits
	bus.write32(GPU_MADR, FIRST_NODE);
	bus.write32(GPU_BCR, 0);
	bus.write32(GPU_CHCR, CHCR_LIST_START);

	bus.advanceClock(expectedCycles - 1);
	uint32_t whileBusy = bus.read32(GPU_CHCR);
	check(whileBusy == CHCR_LIST_START, "GPU list, " + name + ": still busy one clock before " + std::to_string(expectedCycles) + " clocks (bit 24 set)", "CHCR is " + hex(whileBusy));
	check((bus.read32(DICR) & DICR_CHANNEL_2_FLAG) == 0, "GPU list, " + name + ": no completion flag while busy", "DICR is " + hex(bus.read32(DICR)));

	bus.advanceClock(1);
	uint32_t whenDone = bus.read32(GPU_CHCR);
	check(whenDone == CHCR_LIST_DONE, "GPU list, " + name + ": done after " + std::to_string(expectedCycles) + " clocks (bit 24 cleared)", "CHCR is " + hex(whenDone));
	check((bus.read32(DICR) & DICR_CHANNEL_2_FLAG) != 0, "GPU list, " + name + ": the completion sets DICR flag 26 (channel 2)", "DICR is " + hex(bus.read32(DICR)));
}

} // namespace

int main() {
	checkListDuration(64, 0x88);    // 128 words: 110h * 128 / 100h
	checkListDuration(128, 0x110);  // 256 words: 0110h clks per 100h words
	return echo_check::finish();
}