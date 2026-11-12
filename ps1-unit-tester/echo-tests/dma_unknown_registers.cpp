// The two read-only registers after DICR: 1F8010F8h and 1F8010FCh. psx-spx documents them only by the values they read: 1F8010F8h "usually 7FFAC68Bh?
// or 0BFAC688h" and "changes to 7FE358D1h after DMA transfer"; 1F8010FCh "usually 00FFFFF7h" and "stays so even after DMA transfer". Both are described as
// "strange read-only values".
// Needs no BIOS and no devices: the transfer is an ordering-table clear on channel 6, which only writes RAM.
//
// What is checked is only what the page states: the power-on value of 1F8010F8h is one of the two it names, it reads 7FE358D1h after a transfer,
// 1F8010FCh reads 00FFFFF7h before and after, narrower reads return that part of the register, and writes change neither (the page calls them read-only).
// Left out on purpose because the hardware behaviour is not known: which of the two power-on values a given console has, what the registers hold
// DURING a transfer ("not yet tested ... might be remaining length and address?"), and what a write does beyond leaving the value alone.
#include "core/Bus.h"
#include "support/echo_check.h"
#include <cstdint>
#include <string>

using echo_check::check;
using echo_check::checkEqual;
using echo_check::hex;

namespace {

constexpr uint32_t REGISTER_F8 = 0x1F8010F8;
constexpr uint32_t REGISTER_FC = 0x1F8010FC;
constexpr uint32_t DPCR = 0x1F8010F0;

constexpr uint32_t F8_AFTER_TRANSFER = 0x7FE358D1;
constexpr uint32_t FC_VALUE = 0x00FFFFF7;

// A finished transfer without any device: a 4 entry ordering-table clear on channel 6
void runOrderingTableClear(Bus& bus) {
	bus.write32(DPCR, bus.read32(DPCR) | (1u << 27));       // channel 6 master enable
	bus.write32(0x1F8010E0, 0x00001000);
	bus.write32(0x1F8010E4, 4);
	bus.write32(0x1F8010E8, 0x11000000);                    // start + manual trigger
}

void checkPowerOn() {
	Bus bus;
	uint32_t value = bus.read32(REGISTER_F8);
	check(value == 0x7FFAC68B || value == 0x0BFAC688, "1F8010F8h reads one of the two power-on values the page names (7FFAC68Bh or 0BFAC688h)", "it reads " + hex(value));
	checkEqual(bus.read32(REGISTER_FC), FC_VALUE, "1F8010FCh reads 00FFFFF7h at power-on");
}

void checkNarrowReads() {
	Bus bus;
	uint32_t f8 = bus.read32(REGISTER_F8);
	for (uint32_t offset = 0; offset < 4; offset++) {
		checkEqual(bus.read8(REGISTER_F8 + offset), (f8 >> (offset * 8)) & 0xFF, "1F8010F8h byte " + std::to_string(offset) + " is that part of the 32-bit register");
	}
	checkEqual(bus.read16(REGISTER_F8), f8 & 0xFFFF, "1F8010F8h low halfword is that part of the 32-bit register");
	checkEqual(bus.read16(REGISTER_F8 + 2), f8 >> 16, "1F8010F8h high halfword is that part of the 32-bit register");
	checkEqual(bus.read8(REGISTER_FC), FC_VALUE & 0xFF, "1F8010FCh byte 0 is that part of the 32-bit register");
	checkEqual(bus.read16(REGISTER_FC + 2), FC_VALUE >> 16, "1F8010FCh high halfword is that part of the 32-bit register");
}

void checkAfterTransfer() {
	Bus bus;
	runOrderingTableClear(bus);
	checkEqual(bus.read32(REGISTER_F8), F8_AFTER_TRANSFER, "1F8010F8h reads 7FE358D1h after a DMA transfer");
	checkEqual(bus.read32(REGISTER_FC), FC_VALUE, "1F8010FCh still reads 00FFFFF7h after a DMA transfer");
}

void checkReadOnly() {
	Bus bus;
	uint32_t f8 = bus.read32(REGISTER_F8);
	bus.write32(REGISTER_F8, 0);
	bus.write32(REGISTER_FC, 0);
	checkEqual(bus.read32(REGISTER_F8), f8, "1F8010F8h is read-only: a write leaves it as it was");
	checkEqual(bus.read32(REGISTER_FC), FC_VALUE, "1F8010FCh is read-only: a write leaves it as it was");
}

} // namespace

int main() {
	checkPowerOn();
	checkNarrowReads();
	checkAfterTransfer();
	checkReadOnly();
	return echo_check::finish();
}