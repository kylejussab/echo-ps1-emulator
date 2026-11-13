// The order in which DMA channels that become ready in the same moment run, set by the DPCR priority fields (bits 4n..4n+2 of channel n, 0 = highest).
// Needs no BIOS and no devices that matter: channel 6 (ordering-table clear) writes 00FFFFFFh to RAM, and channel 2 in device-to-RAM mode writes. The GPU’s DMA direction is set
// whatever the GPU's read register holds to RAM. Both are pointed at the same RAM word while disabled in DPCR, then enabled by ONE write to DPCR.
// Transfers are instant, so the word ends up holding the value of the channel that ran LAST.
//
// What is checked is what the stable psx-spx page "DMA Channels" documents: DPCR resets to 07654321h, each channel has a 3-bit priority (0 = highest,
// 7 = lowest), and "if two or more channels have the same priority setting, then the priority is determined by the channel number (DMA0 = lowest,
// DMA6 = highest)". Left out on purpose because the hardware behaviour is not confirmed or not modelled: CPU priority (bits 28-30), and what happens
// when a lower priority channel is requested while a higher priority one is mid-transfer.
#include "core/Bus.h"
#include "support/echo_check.h"
#include <cstdint>
#include <string>

using echo_check::check;
using echo_check::checkEqual;
using echo_check::hex;

namespace {

constexpr uint32_t DPCR = 0x1F8010F0;
constexpr uint32_t RESET_DPCR = 0x07654321;

constexpr uint32_t GPU_MADR = 0x1F8010A0;
constexpr uint32_t GPU_BCR = 0x1F8010A4;
constexpr uint32_t GPU_CHCR = 0x1F8010A8;
constexpr uint32_t OTC_MADR = 0x1F8010E0;
constexpr uint32_t OTC_BCR = 0x1F8010E4;
constexpr uint32_t OTC_CHCR = 0x1F8010E8;

constexpr uint32_t GPU_ENABLE = 1u << 11;       // DPCR bit 4n+3 for channel 2
constexpr uint32_t OTC_ENABLE = 1u << 27;       // and for channel 6
constexpr uint32_t CHCR_START_AND_TRIGGER = 0x11000000;

constexpr uint32_t TARGET = 0x4000;
constexpr uint32_t SENTINEL = 0xA5A5A5A5;
constexpr uint32_t OTC_VALUE = 0x00FFFFFF;      // a one-entry clear writes just the end marker

constexpr uint32_t GPU_GP1 = 0x1F801814;
constexpr uint32_t GP1_DMA_GPUREAD_TO_CPU = 0x04000003;  // GP1(04h), DMA direction 3

// The reset DPCR with channel 2's and channel 6's priorities replaced
uint32_t dpcrWith(uint32_t gpuPriority, uint32_t otcPriority, uint32_t enableBits) {
	uint32_t value = RESET_DPCR & ~((7u << 8) | (7u << 24));
	return value | (gpuPriority << 8) | (otcPriority << 24) | enableBits;
}

// Armed with the channel still disabled in DPCR, so it waits instead of running
void armGpuToRam(Bus& bus) {
	bus.write32(GPU_GP1, GP1_DMA_GPUREAD_TO_CPU);   // the GPU only requests a GPUREAD DMA once its direction says so
	bus.write32(GPU_MADR, TARGET);
	bus.write32(GPU_BCR, 1);
	bus.write32(GPU_CHCR, CHCR_START_AND_TRIGGER);
}

void armOrderingTableClear(Bus& bus) {
	bus.write32(OTC_MADR, TARGET);
	bus.write32(OTC_BCR, 1);
	bus.write32(OTC_CHCR, CHCR_START_AND_TRIGGER);
}

// What channel 2 leaves in RAM when it runs alone
uint32_t gpuReadValue() {
	Bus bus;
	bus.write32(TARGET, SENTINEL);
	armGpuToRam(bus);
	bus.write32(DPCR, dpcrWith(3, 7, GPU_ENABLE));
	return bus.read32(TARGET);
}

void checkOrder(uint32_t gpuValue, uint32_t gpuPriority, uint32_t otcPriority, uint32_t expectedLastWriter, const std::string& name) {
	Bus bus;
	bus.write32(TARGET, SENTINEL);
	armGpuToRam(bus);
	armOrderingTableClear(bus);
	check(bus.read32(TARGET) == SENTINEL, name + ": both channels wait while disabled in DPCR (the checks below rely on it)");

	bus.write32(DPCR, dpcrWith(gpuPriority, otcPriority, GPU_ENABLE | OTC_ENABLE));
	uint32_t got = bus.read32(TARGET);
	check(got == expectedLastWriter, name, "RAM word is " + hex(got) + ", expected " + hex(expectedLastWriter) + " (GPU value " + hex(gpuValue) + ", OTC value " + hex(OTC_VALUE) + ")");
}

} // namespace

int main() {
	uint32_t gpuValue = gpuReadValue();
	check(gpuValue != SENTINEL && gpuValue != OTC_VALUE, "priority: the GPU's value can be told apart from the clear's and the untouched word (the checks below rely on it)", "GPU read " + hex(gpuValue));

	// The channel that runs last leaves its value in the word
	checkOrder(gpuValue, 1, 0, gpuValue, "priority: OTC priority 0 beats GPU priority 1, so the GPU runs last");
	checkOrder(gpuValue, 0, 1, OTC_VALUE, "priority: GPU priority 0 beats OTC priority 1, so the OTC runs last");
	checkOrder(gpuValue, 3, 3, gpuValue, "priority: equal priorities go by channel number, DMA6 (OTC) before DMA2 (GPU), so the GPU runs last");
	checkOrder(gpuValue, 3, 7, OTC_VALUE, "priority: with the reset priorities (GPU 3, OTC 7) the GPU runs first and the OTC last");
	return echo_check::finish();
}