#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include "Constants.h"
#include "DMA.h"
#include "PrecisionVertexStore.h"
#include "Timers.h"
#include "core/EmulatorFatal.h"
#include "../cdrom/CDROM.h"
#include "../gpu/GPU.h"
#include "../mdec/MDEC.h"
#include "../io/SIO0.h"
#include "../io/SIO1.h"
#include "../spu/SPU.h"


class Bus {
public:
    explicit Bus(const EnhancementSettings& enhancementSettings = EnhancementSettings{});

    GPU& getGPU() { return gpu; }
    CDROM& getCDROM() { return cdrom; }
    SIO0& getSIO0() { return sio0; }
    SIO1& getSIO1() { return sio1; }
    SPU& getSPU() { return spu; }
    MDEC& getMDEC() { return mdec; }


    /// @brief Loads the PlayStation BIOS ROM into memory.
    /// @param filepath The path to the BIOS file (e.g., "SCPH1001.BIN").
    /// @return True if the BIOS was loaded successfully, false otherwise.
    bool loadBIOS(const std::string& filepath);


    /// @return True when the built-in OpenBIOS is in use because no usable BIOS file was found.
    bool isUsingBuiltInBIOS() const { return usingBuiltInBIOS; }


    /// @brief Copies raw bytes straight into main RAM (used by the PS-EXE sideloader).
    /// @param address The physical memory address to start writing to.
    /// @param data Pointer to the raw byte buffer.
    /// @param size The number of bytes to copy.
    void loadRAMBlock(uint32_t address, const uint8_t* data, size_t size);

    
    /// @brief Reads an 8-bit value from the physical memory map, routing to RAM, BIOS, or the target peripheral.
    /// @param address The 32-bit physical memory address.
    /// @return The 8-bit value read from the target device.
    uint8_t read8(uint32_t address);


    /// @brief Writes an 8-bit value to the physical memory map. Writes to ROM/BIOS are ignored.
    /// @param address The 32-bit physical memory address.
    /// @param value The 8-bit value to write.
    void write8(uint32_t address, uint8_t value);


    /// @brief Reads a 16-bit value from the physical memory map (must be halfword-aligned).
    /// @param address The 32-bit physical memory address.
    /// @return The 16-bit value read from the target device.
    uint16_t read16(uint32_t address);


    /// @brief Writes a 16-bit value to the physical memory map (must be halfword-aligned).
    /// @param address The 32-bit physical memory address.
    /// @param value The 16-bit value to write.
    void write16(uint32_t address, uint16_t value);


    /// @brief CPU entry point for SB. For 8/16-bit stores to I/O registers hardware puts all 32 bits of the GPR on the bus (psx-spx, CPU spec), so DMA registers receive a 32-bit write of the full register value. Every other address is a plain 8-bit write.
    /// @param address The address of the store.
    /// @param registerValue The full value of the GPR being stored, not just the low byte.
    void cpuStore8(uint32_t address, uint32_t registerValue);


    /// @brief CPU entry point for SH, see cpuStore8.
    /// @param address The halfword-aligned address of the store.
    /// @param registerValue The full value of the GPR being stored, not just the low halfword.
    void cpuStore16(uint32_t address, uint32_t registerValue);


    /// @brief Reads a 32-bit value from the physical memory map (must be word-aligned).
    /// @param address The 32-bit physical memory address.
    /// @return The 32-bit value read from the target device.
    uint32_t read32(uint32_t address);


    /// @brief Writes a 32-bit value to the physical memory map (must be word-aligned).
    /// @param address The 32-bit physical memory address.
    /// @param value The 32-bit value to write.
    void write32(uint32_t address, uint32_t value);


    /// @brief SWC2 store of a projected vertex: write32, plus a note of the unrounded vertex the word came from, for the GPU's DMA path.
    void writeVertexWord32(uint32_t address, uint32_t value, const PreciseVertex& vertex);


    /// @brief For LWC2: the precise vertex tracked at an address, if its integer position still matches the word that was loaded.
    bool findPreciseVertex(uint32_t address, uint32_t word, PreciseVertex& vertex) const;


    /// @brief Advances the system clocks for peripherals, timers, and interrupts.
    /// @param cycles The number of CPU cycles that just executed.
    void advanceClock(int cycles);


    /// @brief Checks if any unmasked hardware interrupts are pending.
    /// @return True if an interrupt needs to be serviced by the CPU.
    bool hasPendingInterrupts() const { return (interruptStatus & interruptMask) != 0; };


    /// @brief Flags a specific hardware interrupt to be processed.
    /// @param interruptBit The bitmask corresponding to the hardware component (e.g., IRQ_VBLANK).
    void triggerHardwareInterrupt(uint16_t interruptBit)  { interruptStatus |= interruptBit; };


    /// @brief Gets the raw BCC (BIU/Cache Configuration, FFFE0130h) value, which the CPU reads for the i-cache enable, TAG mode and IBLKSZ bits.
    uint32_t getCacheControlRegister() const { return cacheControlRegister; }


    /// @brief Gets the raw DEV5 (CD-ROM) Delay/Size register (1F801018h), which decides the CD-ROM DMA rate.
    uint32_t getCDROMDelaySize() const { return memoryControlRegisters[6]; }


    /// @brief Copies bytes out of main RAM or the scratchpad with no side effects, for the achievement runtime, which reads memory every frame. Addresses are RetroAchievements' PlayStation map: 0x000000-0x1FFFFF is main RAM, 0x200000-0x2003FF is the scratchpad.
    /// @return The number of bytes copied, or 0 if the range isn't entirely inside one of those regions.
    uint32_t peekAchievementMemory(uint32_t address, uint8_t* destination, uint32_t byteCount) const;

    
    auto getTotalFrames() const { return totalFrames; }

private:
    GPU gpu;
    CDROM cdrom;
    SIO0 sio0;
    SIO1 sio1;
    SPU spu;
    MDEC mdec;
    DMA dma;
    Timers timers;
    PrecisionVertexStore precisionVertices;

    std::vector<uint8_t> ram;
    std::vector<uint8_t> bios;
    uint8_t scratchpad[1024] = {0};

    bool usingBuiltInBIOS = false;

    /// @brief Reads the region letter out of the loaded BIOS image and tells the CD-ROM drive.
    void detectConsoleRegion();

    // Interupts & Timers
    uint32_t interruptStatus = 0;
    uint32_t interruptMask = 0;
    bool lastCDROMInt = false;
    bool lastSio0Int = false;

    uint32_t memoryControlRegisters[9] = {};
    uint32_t cacheControlRegister = 0; // 0x1FFE0130
        uint32_t ramSizeRegister = 0x00000B88; // 0x1F801060

    uint64_t totalFrames = 0;

    // Video mode last selected through GP1 (08h) bit 3: false = NTSC, true = PAL. Drives the timers' scanline length.
    bool palMode = false;

    static constexpr uint32_t CACHE_CONTROL_ADDRESS = 0xFFFE0130;


    /// @brief Handles a CPU 8/16-bit store to a 32-bit I/O register, which hardware executes as a 32-bit store of the full GPR value (psx-spx, CPU spec).
    /// @param address The address of the store.
    /// @param registerValue The full value of the GPR being stored.
    /// @return True if the address belongs to such a register and the store was handled, false if the caller should do a normal byte/halfword write.
    bool tryWideRegisterStore(uint32_t address, uint32_t registerValue, int storeBytes);


    /// @brief Narrow (8/16-bit) read of a Bus-owned 32-bit register: returns the addressed byte lane / halfword lane of the 32-bit value.
    /// @param address Physical address inside a register accepted by isBusOwnedRegister.
    /// @param laneMask 0xFF for a byte read, 0xFFFF for a halfword read.
    uint32_t readBusRegisterNarrow(uint32_t address, uint32_t laneMask);


    /// @brief Narrow (8/16-bit) write to a Bus-owned 32-bit register, lane based: only the addressed lane changes (I_STAT acknowledges only bits inside that lane).
    /// @param address Physical address inside a register accepted by isBusOwnedRegister.
    /// @param value The value being written (low byte / halfword is used).
    /// @param laneMask 0xFF for a byte write, 0xFFFF for a halfword write.
    void writeBusRegisterNarrow(uint32_t address, uint32_t value, uint32_t laneMask);


    /// @brief 16/32-bit write to the CD-ROM registers. The CD-ROM sits on an 8-bit bus, so the access is split into byte writes, low byte first.
    /// @param address Address inside 1F801800h-1F801803h.
    /// @param value The value being written.
    /// @param byteCount 2 for a halfword write, 4 for a word write.
    void writeCDROMWide(uint32_t address, uint32_t value, int byteCount);
    
    
    /// @brief Checks if a physical address belongs to an unconnected expansion region.
    /// @param address The 32-bit physical memory address.
    /// @return True if the address is open bus (reads return 0xFF).
    /// @note Real expansion 3 reads back some bytes you wrote, but all-ones is acceptable for most cases.
    /// @todo region sizes are approximations. psx-spx/iomap.md: DEV0 is 512KB by default (1F801008h bits 16-20), DEV8 128 bytes (1F80101Ch, 1F802000h-1F80207Fh) and DEV1 1 byte (1F80100Ch), with maximums of 8MB, 8KB and 2MB. Accesses past the configured size cause a bus exception, so 1F080000h-1F7FFFFFh, 1F802080h+ and 1FA00001h+ should fault instead of reading 0xFF. DEV8 is 8K max (1F802000h-1F803FFFh) but only its first 4K is open bus here. DEV8 uses an 8-bit bus and iomap says 16-bit access may crash. read8's expansion-1 check also includes 1F080000h itself.
    static bool isOpenBus(uint32_t address) {
        return (address >= 0x1F000000 && address < 0x1F800000)   // Expansion region 1 (no cartridge)
            || (address >= 0x1F802000 && address < 0x1F803000)   // Expansion region 2
            || (address >= 0x1FA00000 && address < 0x1FC00000);  // Expansion region 3
    }

    /// @brief Checks if a physical address belongs to a 32-bit register the Bus owns itself: memory control (1F801000h-1F801023h), RAM_SIZE (1F801060h-1F801063h) and I_STAT/I_MASK (1F801070h-1F801077h).
    /// @param address The 32-bit physical memory address (any byte of the register).
    /// @return True if a narrow (8/16-bit) access to this address should be routed through readBusRegisterNarrow / writeBusRegisterNarrow.
    static bool isBusOwnedRegister(uint32_t address) {
        return (address >= 0x1F801000 && address < 0x1F801024)
            || (address >= 0x1F801060 && address < 0x1F801064)
            || (address >= 0x1F801070 && address < 0x1F801078);
    }

    /// @brief Checks if a physical address belongs to a read-only or unconnected region.
    /// @param address The 32-bit physical memory address.
    /// @return True if writes to this address should be safely ignored by the hardware.
    static bool isIgnoredWrite(uint32_t address) {
        return isOpenBus(address)
            || (address >= 0x1FC00000 && address < 0x1FC00000 + 512 * 1024); // BIOS ROM
    }



    /// @brief Translates a CPU address into a physical bus address.
    /// @param address The original 32-bit CPU address.
    /// @param physicalAddress Receives the translated address on success.
    /// @return True if the CPU address is in a directly mapped segment.
    static bool normalizeAddress(uint32_t address, uint32_t& physicalAddress);


    /// @brief Reports an unhandled bus access and terminates emulation.
    [[noreturn]] void reportUnhandledAccess(const char* operation, uint32_t address) { emulatorFatal(FatalCategory::Bus, FatalMessage() << "Unhandled " << operation << " at address: 0x" << std::hex << std::uppercase << std::setfill('0') << std::setw(8) << address); };
};