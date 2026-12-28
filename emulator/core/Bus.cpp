#include <algorithm>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include "Bus.h"

// Generated at build time from emulator/core/openbios/openbios.bin (embed_file in the root CMakeLists.txt)
extern const unsigned char kOpenBios[];
extern const std::size_t kOpenBiosSize;


Bus::Bus(const EnhancementSettings& enhancementSettings) : gpu(enhancementSettings), dma(this), precisionVertices(enhancementSettings.needsPrecisionTracking()) {
    ram.resize(Hardware::RAM_SIZE, 0);
    bios.resize(Hardware::BIOS_SIZE, 0);

    if (precisionVertices.enabled()) gpu.setPrecisionVertexStore(&precisionVertices);

    timers.setInterruptCallback([this](uint16_t interruptBit) { interruptStatus |= interruptBit; });
    timers.setVBlankCallback([this]() {
        interruptStatus |= Hardware::IRQ_VBLANK; // IRQ0
        totalFrames++;
        precisionVertices.beginFrame();
        gpu.toggleFrameBit();
    });

    spu.setInterruptCallback([this](uint16_t interruptBit) { interruptStatus |= interruptBit; });
    spu.setCDAudioSource([this](int16_t& left, int16_t& right) { return cdrom.readAudioSample(left, right); }); 
    timers.setVideoModeCallback([this]() { return palMode; });
    timers.setDotDividerCallback([this]() {
        switch (gpu.getDisplayWidth()) {
            case 256: return 10;
            case 320: return 8;
            case 368: return 7;
            case 512: return 5;
            default:  return 4; // 640
        }
    });
}


bool Bus::loadBIOS(const std::string& filepath) {
    usingBuiltInBIOS = false;
    bool loaded = false;

    std::ifstream file(filepath, std::ios::binary);
    if (file.is_open()) {
        file.seekg(0, std::ios::end);
        const auto fileSize = file.tellg();
        file.seekg(0, std::ios::beg);
        if (fileSize == static_cast<std::streamoff>(bios.size())) { // a real BIOS dump is exactly 512 KB
            file.read(reinterpret_cast<char*>(bios.data()), bios.size());
            loaded = static_cast<bool>(file);
        }
    }

    if (!loaded) {
        if (kOpenBiosSize != bios.size()) {
            std::cout << "FATAL: built-in OpenBIOS has the wrong size\n";
            exit(1);
        }
        std::copy(kOpenBios, kOpenBios + kOpenBiosSize, bios.begin());
        usingBuiltInBIOS = true;
        std::cout << "BIOS: no usable file at " << filepath << ", using built-in OpenBIOS\n";
    }

    detectConsoleRegion();
    return true;
}


void Bus::detectConsoleRegion() {
    // The console's region is the last letter of the BIOS version string ("System ROM Version 2.2 12/04/95 A"): A = America, E = Europe, J = Japan.
    static constexpr char VERSION_MARKER[] = "System ROM Version";
    char regionLetter = 'A'; // used when the string isn't found
    const auto marker = std::find_end(bios.begin(), bios.end(), VERSION_MARKER, VERSION_MARKER + sizeof(VERSION_MARKER) - 1);
    if (marker != bios.end()) {
        auto stringEnd = std::find(marker, bios.end(), uint8_t{0});
        while (stringEnd != marker && (*(stringEnd - 1) == ' ' || *(stringEnd - 1) == '\r' || *(stringEnd - 1) == '\n')) --stringEnd;
        if (stringEnd != marker) {
            switch (*(stringEnd - 1)) {
                case 'E': regionLetter = 'E'; break;
                case 'J': regionLetter = 'I'; break; // Japan is SCEI
                default: break;
            }
        }
    }
    cdrom.setConsoleRegion(regionLetter);
    std::cout << "BIOS region: SCE" << regionLetter << "\n";
}


void Bus::loadRAMBlock(uint32_t address, const uint8_t* data, size_t size) {
    uint32_t physicalAddress;
    if (!normalizeAddress(address, physicalAddress)) { reportUnhandledAccess("loadRAMBlock", address); }
    address = physicalAddress;

    for (size_t i = 0; i < size; i++) {
        ram[(address + i) & 0x001FFFFF] = data[i];
    }
}


uint8_t Bus::read8(uint32_t address) {
    /// @todo (bug): Address normalization discards the original virtual segment.
    /// Preserve segment identity for segment-dependent behaviour:
    /// - Scratchpad is accessible through KUSEG/KSEG0, but not KSEG1.
    /// - KUSEG/KSEG0 writes use the write queue; KSEG1 accesses flush it.
    /// - Instruction-cache behaviour differs between cached and uncached segments.
    
    if (address >= CACHE_CONTROL_ADDRESS && address <= CACHE_CONTROL_ADDRESS + 3) { return (cacheControlRegister >> ((address & 3) * 8)) & 0xFF; }

    uint32_t physicalAddress;
    if (!normalizeAddress(address, physicalAddress)) { reportUnhandledAccess("read8", address); }
    address = physicalAddress;

    // Main RAM with 8MB Mirroring (0x00000000 - 0x007FFFFF)
    if (address >= Hardware::RAM_STARTING_ADDRESS && address < Hardware::RAM_STARTING_ADDRESS + (8 * 1024 * 1024)) {
        return ram[address & 0x001FFFFF];
    }

    // Expansion Region 1 (0x1F000000)
    else if (address >= 0x1F000000 && address < 0x1F080000) {
        return 0xFF; // No cart plugged in
    }

    // Scratchpad RAM (0x1F800000 - 0x1F8003FF)
    if (address >= 0x1F800000 && address <= 0x1F8003FF) {
        return scratchpad[address & 0x3FF];
    }

    // Hardware Registers: SIO0 (0x1F801040)
    else if (address >= 0x1F801040 && address <= 0x1F80104F) {
        return sio0.read8(address);
    }

    // Hardware Registers: SIO1 (0x1F801050 - 0x1F80105F)
    else if (address >= 0x1F801050 && address <= 0x1F80105F) {
        return sio1.read8(address);
    }

    // Bus-owned 32-bit registers: memory control, RAM_SIZE, I_STAT, I_MASK (a byte read returns that byte lane)
    else if (isBusOwnedRegister(address)) {
        return static_cast<uint8_t>(readBusRegisterNarrow(address, 0xFF));
    }

    // Hardware Registers: DMA (0x1F801080 - 0x1F8010FF)
    else if (address >= 0x1F801080 && address <= 0x1F8010FF) {
        return dma.read8(address);
    }

    // Hardware Registers: Timers (0x1F801100 - 0x1F80113F), a byte read returns that byte lane of the 32-bit register
    else if (address >= 0x1F801100 && address < 0x1F801140) {
        return static_cast<uint8_t>(timers.read(address) >> ((address & 3) * 8));
    }

    // Hardware Registers: CD-ROM (0x1F801800)
    else if (address >= Hardware::REG_CDROM_BASE && address <= Hardware::REG_CDROM_BASE + 3) {
        return cdrom.read8(address);
    }

    // Hardware Registers: GPU (0x1F801810 - 0x1F801817)
    // GPU uses a 32-bit data bus; extract the requested byte lane.
    else if ((address & ~3u) == Hardware::REG_GPU_GP0) {
        return static_cast<uint8_t>(gpu.readGP0() >> ((address & 3) * 8));
    }
    else if ((address & ~3u) == Hardware::REG_GPU_GP1) {
        return static_cast<uint8_t>(gpu.readGP1() >> ((address & 3) * 8));
    }

    // Hardware Registers: MDEC (0x1F801820 - 0x1F801827)
    else if (address >= 0x1F801824 && address <= 0x1F801827) {
        return static_cast<uint8_t>(
            mdec.readStatus() >> ((address & 3) * 8)
        );
    }

    // Hardware Registers: SPU (0x1F801C00 - 0x1F801FFF), byte reads return half of a halfword
    else if (address >= 0x1F801C00 && address <= 0x1F801FFF) {
        return spu.read8(address);
    }

    // BIOS ROM (0x1FC00000)
    else if (address >= Hardware::BIOS_STARTING_ADDRESS && address < Hardware::BIOS_STARTING_ADDRESS + Hardware::BIOS_SIZE) {
        return bios[address - Hardware::BIOS_STARTING_ADDRESS];
    }
    
    if (isOpenBus(address)) {
        return 0xFF;
    }

    /// @todo psx-spx: unused regions (including gaps in the I/O region) raise a Bus Error (DBE, ExcCode 07h); this prints and exit(1)s. Switch once crash-loud debugging is no longer needed (the CPU needs a way to receive the fault, see the CPU DBE todo). Per iomap.md the I/O gaps are 1F801024h-1F80103Fh, 1F801064h-1F80106Fh, 1F801078h-1F80107Fh, 1F801140h-1F8017FFh, 1F801804h-1F80180Fh, 1F801818h-1F80181Fh and 1F801828h-1F801BFFh (plus 1F8010F8h/FCh, listed as unknown). 1F801130h-1F80113Fh is the 4th timer slot (decoded as (A>>4)&3): it reads 0 and ignores writes instead of faulting, because Gran Turismo 2 reads 1F801130h.
    reportUnhandledAccess("read8", address);
}


void Bus::write8(uint32_t address, uint8_t value) {
    if (address >= CACHE_CONTROL_ADDRESS && address <= CACHE_CONTROL_ADDRESS + 3) {
        uint32_t shift = (address & 3) * 8;
        uint32_t mask = 0xFFu << shift;
        cacheControlRegister = (cacheControlRegister & ~mask) | ((value << shift) & mask);
        return;
    }

    uint32_t physicalAddress;
    if (!normalizeAddress(address, physicalAddress)) { reportUnhandledAccess("write8", address); }
    address = physicalAddress;

    // Scratchpad RAM (0x1F800000 - 0x1F8003FF)
    if (address >= 0x1F800000 && address <= 0x1F8003FF) {
        scratchpad[address & 0x3FF] = value;
        if (precisionVertices.enabled()) precisionVertices.invalidate(address);
        return;
    }


    // Main RAM with 8MB Mirroring (0x00000000 - 0x007FFFFF)
    if (address >= Hardware::RAM_STARTING_ADDRESS && address < Hardware::RAM_STARTING_ADDRESS + (8 * 1024 * 1024)) {
        ram[address & 0x001FFFFF] = value;
        if (precisionVertices.enabled()) precisionVertices.invalidate(address);
    }

    // Hardware Registers: SIO0 (0x1F801040)
    else if (address >= 0x1F801040 && address <= 0x1F80104F) {
        sio0.write8(address, value);
    }

    // Hardware Registers: SIO1 (0x1F801050 - 0x1F80105F)
    else if (address >= 0x1F801050 && address <= 0x1F80105F) {
        sio1.write8(address, value);
    }

    // Bus-owned 32-bit registers: memory control, RAM_SIZE, I_STAT, I_MASK (lane based, see writeBusRegisterNarrow)
    else if (isBusOwnedRegister(address)) {
        writeBusRegisterNarrow(address, value, 0xFF);
    }

    // Hardware Registers: DMA (0x1F801080 - 0x1F8010FF)
    else if (address >= 0x1F801080 && address <= 0x1F8010FF) {
        dma.write8(address, value);
    }

    // Hardware Registers: Timers (0x1F801100 - 0x1F80113F)
    // CPU byte stores reach the timers through cpuStore8 (full register value). This route is only for direct write8 callers.
    else if (address >= 0x1F801100 && address < 0x1F801140) {
        timers.write(address & ~3u, value);
    }

    // Hardware Registers: CD-ROM (0x1F801800)
    else if (address >= Hardware::REG_CDROM_BASE && address <= Hardware::REG_CDROM_BASE + 3) {
        cdrom.write8(address, value);
    }

    // Hardware Registers: SPU (0x1F801C00 - 0x1F801FFF), a byte write lands on the whole halfword (pcsx-redux spu-wide-writes)
    else if (address >= 0x1F801C00 && address <= 0x1F801FFF) {
        spu.write8(address, value);
    }

    // BIOS POST Register (0x1F802041)
	else if (address == 0x1F802041) {
		std::cout << "BIOS: " << std::hex;
		switch (value) {
			case 0x00: std::cout << "Booting Shell"; break;
			case 0x01: std::cout << "CPU & ROM Check"; break;
			case 0x02: std::cout << "RAM Setup"; break;
			case 0x03: std::cout << "Initial RAM Test & Clear"; break;
			case 0x04: std::cout << "Installing Device Drivers & Interrupt Handlers"; break;
			case 0x05: std::cout << "Initializing Serial Comm & Controllers"; break;
			case 0x06: std::cout << "Initializing CD-ROM & Timers"; break;
			case 0x07: std::cout << "Configuring Machine Environment & DMA"; break;
			case 0x08: std::cout << "Loading Auto-Boot Executable from CD-ROM"; break;
			case 0x09: std::cout << "Jumping to Game Executable"; break;
			case 0x0E: std::cout << "Checking Expansion ROM (EXP1)"; break;
			case 0x0F: std::cout << "Initializing Coprocessor 0"; break;
			default:   std::cout << "Unknown POST Code"; break;
		}
		std::cout << " (0x" << std::hex << std::uppercase << std::setfill('0') << std::setw(2) << (int)value << std::dec << std::nouppercase << ")" << std::endl;
        //std::cout << " (0x" << std::hex << std::uppercase << std::setfill('0') << std::setw(2) << (int)value << std::dec << std::nouppercase << ")" << " [frame " << totalFrames << "]" << std::endl;
	}
    else if (isIgnoredWrite(address)) {
        // The hardware ignores these writes
    }
    else {
        /// @todo psx-spx: unmapped regions raise a Bus Error (DBE), see the todo in Bus::read8.
        reportUnhandledAccess("write8", address);
    }
}


uint16_t Bus::read16(uint32_t address) {
    if (address >= CACHE_CONTROL_ADDRESS && address <= CACHE_CONTROL_ADDRESS + 2) { return (cacheControlRegister >> ((address & 2) * 8)) & 0xFFFF; }

    uint32_t physicalAddress;
    if (!normalizeAddress(address, physicalAddress)) { reportUnhandledAccess("read16", address); }
    address = physicalAddress;

    // Scratchpad RAM (0x1F800000 - 0x1F8003FF)
    if (address >= 0x1F800000 && address <= 0x1F8003FF) {
        uint32_t offset = address & 0x3FF;
        return scratchpad[offset] | (scratchpad[offset + 1] << 8);
    }


    // Main RAM with 8MB Mirroring (0x00000000 - 0x007FFFFF)
    if (address >= Hardware::RAM_STARTING_ADDRESS && address < Hardware::RAM_STARTING_ADDRESS + (8 * 1024 * 1024)) {
        uint32_t offset = address & 0x001FFFFF;
        return ram[offset] | (ram[offset + 1] << 8);
    }

    // Hardware Registers: SIO0 (0x1F801040)
    else if (address >= 0x1F801040 && address <= 0x1F80104E) {
        return sio0.read16(address);
    }

    // Hardware Registers: SIO1 (0x1F801050 - 0x1F80105F)
    else if (address >= 0x1F801050 && address <= 0x1F80105F) {
        return sio1.read16(address);
    }

    // Hardware Registers: DMA (0x1F801080 - 0x1F8010FF)
	else if (address >= 0x1F801080 && address <= 0x1F8010FF) {
		return dma.read16(address);
	}

    // Bus-owned 32-bit registers: memory control, RAM_SIZE, I_STAT, I_MASK (a halfword read returns that halfword lane)
    else if (isBusOwnedRegister(address)) {
        return static_cast<uint16_t>(readBusRegisterNarrow(address, 0xFFFF));
    }

    // Hardware Registers: Timers (0x1F801100)
    else if (address >= 0x1F801100 && address < 0x1F801140) {
        return timers.read(address);
    }

    // Hardware Registers: CD-ROM (0x1F801800 - 0x1F801803)
    else if (address >= Hardware::REG_CDROM_BASE && address <= Hardware::REG_CDROM_BASE + 3) {
        if (address == Hardware::REG_CDROM_BASE + 2) {
            // RDDATA: a halfword load consumes two consecutive FIFO bytes.
            uint16_t low = cdrom.read8(address);
            uint16_t high = cdrom.read8(address);
            return low | (high << 8);
        }

        // Other CD-ROM registers use the 8-bit bus.
        // With BIU auto-increment disabled, the same register is read for both byte lanes.
        uint16_t value = cdrom.read8(address);
        return value | (value << 8);
    }

    // Hardware Registers: GPU (0x1F801810 - 0x1F801817)
    else if (address == Hardware::REG_GPU_GP0) {
        return static_cast<uint16_t>(gpu.readGP0());
    }
    else if (address == Hardware::REG_GPU_GP1) {
        return static_cast<uint16_t>(gpu.readGP1());
    }

    // Hardware Registers: MDEC (0x1F801820 - 0x1F801827)
    else if (address >= 0x1F801824 && address <= 0x1F801827) {
        return static_cast<uint16_t>(
            mdec.readStatus() >> ((address & 2) * 8)
        );
    }

    // Hardware Registers: SPU (0x1F801C00)
    else if (address >= 0x1F801C00 && address <= 0x1F801FFF) {
       return spu.read16(address);
    }

    // BIOS ROM (0x1FC00000)
    else if (address >= Hardware::BIOS_STARTING_ADDRESS && address < Hardware::BIOS_STARTING_ADDRESS + Hardware::BIOS_SIZE) {
        uint32_t offset = address - Hardware::BIOS_STARTING_ADDRESS;
        return bios[offset] | (bios[offset + 1] << 8);
    }

    if (isOpenBus(address)) {
        return 0xFFFF;
    }

    /// @todo psx-spx: unmapped regions raise a Bus Error (DBE), see the todo in Bus::read8.
    reportUnhandledAccess("read16", address);
}


void Bus::write16(uint32_t address, uint16_t value) {
    if (address >= CACHE_CONTROL_ADDRESS && address <= CACHE_CONTROL_ADDRESS + 2) {
        uint32_t shift = (address & 2) * 8;
        uint32_t mask = 0xFFFFu << shift;
        cacheControlRegister = (cacheControlRegister & ~mask) | ((value << shift) & mask);
        return;
    }

    uint32_t physicalAddress;
    if (!normalizeAddress(address, physicalAddress)) { reportUnhandledAccess("write16", address); }
    address = physicalAddress;

    // Scratchpad RAM (0x1F800000 - 0x1F8003FF)
    if (address >= 0x1F800000 && address <= 0x1F8003FF) {
        uint32_t offset = address & 0x3FF;
        scratchpad[offset + 0] = value & 0xFF;
        scratchpad[offset + 1] = (value >> 8) & 0xFF;
        if (precisionVertices.enabled()) precisionVertices.invalidate(address);
        return;
    }


    // Main RAM with 8MB Mirroring (0x00000000 - 0x007FFFFF)
    if (address >= Hardware::RAM_STARTING_ADDRESS && address < Hardware::RAM_STARTING_ADDRESS + (8 * 1024 * 1024)) {
        uint32_t offset = address & 0x001FFFFF;
        ram[offset + 0] = value & 0xFF;
        ram[offset + 1] = (value >> 8) & 0xFF;
        if (precisionVertices.enabled()) precisionVertices.invalidate(offset);
    }

    // Hardware Registers: SIO0 (0x1F801040)
    else if (address >= 0x1F801040 && address <= 0x1F80104E) {
        sio0.write16(address, value);
    }

    // Hardware Registers: SIO1 (0x1F801050 - 0x1F80105F)
    else if (address >= 0x1F801050 && address <= 0x1F80105F) {
        sio1.write16(address, value);
    }

    // Hardware Registers: DICR (0x1F8010F4 - 0x1F8010F7), a halfword is two byte lanes
    else if (address >= 0x1F8010F4 && address < 0x1F8010F8) {
        dma.write8(address, value & 0xFF);
        dma.write8(address + 1, value >> 8);
    }

    // Bus-owned 32-bit registers: memory control, RAM_SIZE, I_STAT, I_MASK (lane based, see writeBusRegisterNarrow)
    /// @todo 8/16-bit stores to the Bus-owned registers (memory control, RAM_SIZE, I_STAT, I_MASK) only change the addressed lane. Whether hardware instead takes the full GPR on a CPU SB/SH (like DMA and the timers, see tryWideRegisterStore) is unverified: compare the IRQ_STAT/IRQ_MASK rows of jaczekanski io-access-bitwidth against a hardware run.
    else if (isBusOwnedRegister(address)) {
        writeBusRegisterNarrow(address, value, 0xFFFF);
    }

    // Hardware Registers: CD-ROM (0x1F801800 - 0x1F801803)
    else if (address >= Hardware::REG_CDROM_BASE && address <= Hardware::REG_CDROM_BASE + 3) {
        writeCDROMWide(address, value, 2);
    }

    // Hardware Registers: Timers (0x1F801100)
    else if (address >= 0x1F801100 && address < 0x1F801140) {
        timers.write(address, value);
    }

    // Hardware Registers: SPU (0x1F801C00)
    else if (address >= 0x1F801C00 && address <= 0x1F801FFF) {
        spu.write16(address, value);
    }
    else if (isIgnoredWrite(address)) {
        // The hardware ignores these writes
    }
    else {
        /// @todo psx-spx: unmapped regions raise a Bus Error (DBE), see the todo in Bus::read8.
        reportUnhandledAccess("write16", address);
    }
}


void Bus::cpuStore8(uint32_t address, uint32_t registerValue) {
    if (tryWideRegisterStore(address, registerValue, 1)) return;
    write8(address, registerValue & 0xFF);
}


void Bus::cpuStore16(uint32_t address, uint32_t registerValue) {
    if (tryWideRegisterStore(address, registerValue, 2)) return;
    write16(address, registerValue & 0xFFFF);
}


uint32_t Bus::read32(uint32_t address) {
    if (address == CACHE_CONTROL_ADDRESS) { return cacheControlRegister; }

    uint32_t physicalAddress;
    if (!normalizeAddress(address, physicalAddress)) { reportUnhandledAccess("read32", address); }
    address = physicalAddress;

    // Main RAM first: nearly every instruction fetch and data access lands here, and this range overlaps none of the others
    if (address < 8 * 1024 * 1024) {
        uint32_t value;
        std::memcpy(&value, &ram[address & 0x001FFFFF], sizeof(value)); // little-endian host, same as the byte-by-byte assembly
        return value;
    }

    /// @todo (bug): BCC (FFFE0130h) is raw storage, 32-bit only. psx-spx: bits 6 and 10 always read 0; TAG(2)/INV(1)/LOCK(0)/IS1(11) steer isolated-cache stores (see the CPU.cpp isolate todo); IBLKSZ (8-9) sets the i-cache refill burst; RAM(3)/DS(7) control the scratchpad mapping (clearing bit 3 unmaps it: loads update it but never hit).

    // Scratchpad RAM (0x1F800000 - 0x1F8003FF)
    if (address >= 0x1F800000 && address <= 0x1F8003FF) {
        uint32_t offset = address & 0x3FF;
        return scratchpad[offset] | 
              (scratchpad[offset + 1] << 8) | 
              (scratchpad[offset + 2] << 16) | 
              (scratchpad[offset + 3] << 24);
    }

    // Main RAM with 8MB Mirroring (0x00000000 - 0x007FFFFF)
    if (address >= Hardware::RAM_STARTING_ADDRESS && address < Hardware::RAM_STARTING_ADDRESS + (8 * 1024 * 1024)) {
        uint32_t offset = address & 0x001FFFFF;
        return ram[offset] | (ram[offset + 1] << 8) | (ram[offset + 2] << 16) | (ram[offset + 3] << 24);
    }

    // Memory Control (0x1F801000 - 0x1F801020)
    /// @todo memory control regs (1F801000h-1F801020h) are raw storage and 32-bit. psx-spx: 1F801000h/04h bits 24-31 are fixed 1Fh; Delay/Size bits 21-23 are always 0 and bit 28 is a write-1-to-clear address-error flag; COM_DELAY bits 16-31 read 0. The base, size, width and delay fields have no effect (see the timing todo).
	else if (address >= 0x1F801000 && address <= 0x1F801020) {
		return memoryControlRegisters[(address - 0x1F801000) >> 2];
	}

    // Hardware Registers: SIO0 (0x1F801040)
    else if (address >= 0x1F801040 && address <= 0x1F80104E) {
        return sio0.read32(address);
    }

    // Hardware Registers: SIO1 (Serial Port)
    else if (address >= 0x1F801050 && address <= 0x1F80105F) {
        return sio1.read32(address);
    }

    // RAM Size Configuration (0x1F801060)
    else if (address == 0x1F801060) {
        return ramSizeRegister;
    }

    // Hardware Registers: Interrupts (0x1F801070)
    else if (address == Hardware::REG_INTERRUPT_STATUS) {
        return interruptStatus & 0x7FF;
    }
    else if (address == Hardware::REG_INTERRUPT_MASK) {
        return interruptMask;
    }

    // Hardware Registers: CD-ROM (0x1F801800)
    else if (address == Hardware::REG_CDROM_BASE) {
        uint32_t value = cdrom.read8(address);
        return value * 0x01010101u;
    }

    // Hardware Registers: DMA (0x1F801080 - 0x1F8010FF)
    else if (address >= 0x1F801080 && address <= 0x1F8010FF) {
  		return dma.read32(address);
  	}

    // Hardware Registers: Timers (0x1F801100)
    else if (address >= 0x1F801100 && address < 0x1F801140) {
        return timers.read(address);
    }

    // Hardware Registers: GPU (0x1F801810)
    else if (address == Hardware::REG_GPU_GP0) {
        return gpu.readGP0();
    }
    else if (address == Hardware::REG_GPU_GP1) {
        return gpu.readGP1();
    }


    // Hardware Registers: MDEC (Video Decoder)
    else if (address == 0x1F801824) {
		return mdec.readStatus();
	}
	else if (address == 0x1F801820) {
		return mdec.readDataCpu();
	}

    // SPU
    else if(address >= 0x1F801C00 && address <= 0x1F801FFF) {
        return spu.read32(address);
    }


    // BIOS ROM (0x1FC00000)
    else if (address >= Hardware::BIOS_STARTING_ADDRESS && address < Hardware::BIOS_STARTING_ADDRESS + Hardware::BIOS_SIZE) {
        uint32_t offset = address - Hardware::BIOS_STARTING_ADDRESS;
        return bios[offset] | (bios[offset + 1] << 8) | (bios[offset + 2] << 16) | (bios[offset + 3] << 24);
    }

    if (isOpenBus(address)) {
        return 0xFFFFFFFF;
    }

    /// @todo psx-spx: unmapped regions raise a Bus Error (DBE), see the todo in Bus::read8.
    reportUnhandledAccess("read32", address);
}


void Bus::write32(uint32_t address, uint32_t value) {
    if (address == CACHE_CONTROL_ADDRESS) {
        cacheControlRegister = value;
        return;
    }

    uint32_t physicalAddress;
    if (!normalizeAddress(address, physicalAddress)) { reportUnhandledAccess("write32", address); }
    address = physicalAddress;

    // Scratchpad RAM (0x1F800000 - 0x1F8003FF)
    if (address >= 0x1F800000 && address <= 0x1F8003FF) {
        uint32_t offset = address & 0x3FF;
        scratchpad[offset + 0] = value & 0xFF;
        scratchpad[offset + 1] = (value >> 8) & 0xFF;
        scratchpad[offset + 2] = (value >> 16) & 0xFF;
        scratchpad[offset + 3] = (value >> 24) & 0xFF;
        if (precisionVertices.enabled()) precisionVertices.invalidate(address);
        return;
    }


    // Main RAM with 8MB Mirroring (0x00000000 - 0x007FFFFF)
    if (address >= Hardware::RAM_STARTING_ADDRESS && address < Hardware::RAM_STARTING_ADDRESS + (8 * 1024 * 1024)) {
        uint32_t offset = address & 0x001FFFFF;
        ram[offset + 0] = value & 0xFF;
        ram[offset + 1] = (value >> 8) & 0xFF;
        ram[offset + 2] = (value >> 16) & 0xFF;
        ram[offset + 3] = (value >> 24) & 0xFF;
        if (precisionVertices.enabled()) precisionVertices.invalidate(offset);
    }

    // Memory Control (0x1F801000 - 0x1F801020)
    /// @todo memory control regs (1F801000h-1F801020h) are raw storage and 32-bit. psx-spx: 1F801000h/04h bits 24-31 are fixed 1Fh; Delay/Size bits 21-23 are always 0 and bit 28 is a write-1-to-clear address-error flag; COM_DELAY bits 16-31 read 0. The base, size, width and delay fields have no effect (see the timing todo).
    else if (address >= 0x1F801000 && address <= 0x1F801020) {
        memoryControlRegisters[(address - 0x1F801000) >> 2] = value;
    }

    // Hardware Registers: SIO0 (0x1F801040)
    else if (address >= 0x1F801040 && address <= 0x1F80104E) {
        sio0.write32(address, value);
    }

    // Hardware Registers: SIO1 (Serial Port)
    else if (address >= 0x1F801050 && address <= 0x1F80105F) {
        sio1.write32(address, value);
    }

    // RAM Size Configuration (0x1F801060)
    /// @todo RAM_SIZE is stored and read back, but its fields have no effect. psx-spx: bits 8-11 set the /RAS0 and /RAS1 bank sizes (1/2/4/8MB), bit 10 enables bank 1, and unmapped areas fault instead of mirroring. The 2MB-in-8MB mirrors exist only because the BIOS programs an 8MB bank (Wipeout shrinks it with SetMem). Bits 0-2 and 7 affect DMA/RAM timing.
    else if (address == 0x1F801060) {
        ramSizeRegister = value;
    }

    // Hardware Registers: Interrupts (0x1F801070)
    else if (address == Hardware::REG_INTERRUPT_STATUS) {
        interruptStatus &= value;
    }
    else if (address == Hardware::REG_INTERRUPT_MASK) {
        interruptMask = value & 0xFFFF07FF;
    }

    // Hardware Registers: CD-ROM (0x1F801800)
    else if (address == Hardware::REG_CDROM_BASE) {
        writeCDROMWide(address, value, 4);
    }

    // Hardware Registers: DMA (0x1F801080 - 0x1F8010FF)
    /// @todo psx-spx (memorymap.md, "Write queue"): in KUSEG/KSEG0 a store to a DMA register sits in the CPU's 4-entry write queue and reaches the hardware later than the store instruction itself (the doc's flash example shows loads overtaking queued stores). Sony code writes 4 dummy values to force a flush, and any KSEG1 access flushes the whole queue. DMA starts at the CHCR store here, so a transfer begins earlier than on hardware. The queue isn't modelled, see the segment masking todo in Bus::read8.
    else if (address >= 0x1F801080 && address <= 0x1F8010FF) {
  		dma.write32(address, value);
  	}

    // Hardware Registers: Timers (0x1F801100)
    else if (address >= 0x1F801100 && address < 0x1F801140) {
        timers.write(address, value);
    }

    // Hardware Registers: GPU (0x1F801810)
    else if (address == Hardware::REG_GPU_GP0) {
        gpu.writeGP0(value);
    }
    else if (address == Hardware::REG_GPU_GP1) {
        uint32_t gp1Command = value >> 24;
        if (gp1Command == 0x00) palMode = false;                    // GP1(00h) reset puts the display mode back to NTSC
        else if (gp1Command == 0x08) palMode = (value & 0x08) != 0; // GP1(08h) bit 3: video mode
        gpu.writeGP1(value);
        timers.notifyVideoStateMayHaveChanged(); // display width / video mode may have changed
    }

    // Hardware Registers: MDEC (Video Decoder)
    else if (address == 0x1F801824) {
		mdec.writeControl(value);
	}
	else if (address == 0x1F801820) {
		mdec.writeCommand(value);
	}

    // SPU
    else if(address >= 0x1F801C00 && address <= 0x1F801FFF) {
        spu.write32(address, value);
    }

    // Cache Control (0x1FFE0130)
    else if (isIgnoredWrite(address)) {
        // The hardware ignores these writes
    }
    else {
        /// @todo psx-spx: unmapped regions raise a Bus Error (DBE), see the todo in Bus::read8.
        reportUnhandledAccess("write32", address);
    }
}


void Bus::writeVertexWord32(uint32_t address, uint32_t value, const PreciseVertex& vertex) {
    write32(address, value); // also clears whatever entry was here

    if (!precisionVertices.enabled()) return;

    uint32_t physicalAddress;
    if (!normalizeAddress(address, physicalAddress)) return;

    precisionVertices.set(physicalAddress, vertex);
    precisionVertices.addWeld(vertex);
}


bool Bus::findPreciseVertex(uint32_t address, uint32_t word, PreciseVertex& vertex) const {
    if (!precisionVertices.enabled()) return false;

    uint32_t physicalAddress;
    if (!normalizeAddress(address, physicalAddress)) return false;

    const PreciseVertex* found = precisionVertices.find(physicalAddress, word);
    if (!found) return false;

    vertex = *found;
    return true;
}


void Bus::advanceClock(int cycles) {
    //cycles += static_cast<int>(dma.takeStallCycles()); // time spent stalled behind a burst DMA

    // Feed cycles to the CD-ROM state machine
    cdrom.advanceClock(cycles);

    /// @todo psx-spx (dmachannels.md "CPU Operation during DMA", memorymap.md "Write queue"): burst transfers now stall the CPU for their full duration (see the top of this function), but the CPU really keeps running during DMA while it only touches cache, scratchpad, COP0 and GTE, plus the 4-entry write queue. Only a RAM or I/O read (including reads of the DMA registers themselves) or a 5th queued write stalls it, and it resumes between SyncMode 1 blocks, SyncMode 2 nodes and chopping windows. Here the stall is charged unconditionally on the next clock tick, and slice and linked-list transfers still run as one lump. Modelling the rest needs a "DMA busy until cycle N" that the CPU can query on RAM/I/O reads. The write queue exists only in KUSEG/KSEG0 and any KSEG1 access flushes the whole queue first, so it also needs the unmasked address (see the segment masking todo in Bus::read8). CD-ROM bursts are not charged yet, see the rate table in DMA::clocksPer256Words.
    dma.advanceClock(cycles);

    bool currentCDROMInt = cdrom.checkInterrupt();
    bool newInterruptDelivered = cdrom.consumeDeliveredInterrupt();
    if (currentCDROMInt && (!lastCDROMInt || newInterruptDelivered)) {
        interruptStatus |= Hardware::IRQ_CDROM;
    }

    lastCDROMInt = currentCDROMInt;

    // GPU Interrupt (IRQ1) - Edge Triggered
    if (gpu.consumeInterruptRequest()) {
        interruptStatus |= Hardware::IRQ_GPU;
    }

    gpu.advanceClock(cycles);

    for (int i = 0; i < cycles; i++) {
        bool currentSio0Int = sio0.advanceClock();
        
        if (currentSio0Int && !lastSio0Int) {
            interruptStatus |= Hardware::IRQ_SIO0;
        }

        lastSio0Int = currentSio0Int;
    }

    sio1.advanceClock(cycles);
    
    if (sio1.consumeInterruptRequest()) {
        interruptStatus |= Hardware::IRQ_SIO1;
    }

    timers.advanceClock(cycles);
    spu.advanceClock(cycles);
};


uint32_t Bus::peekAchievementMemory(uint32_t address, uint8_t* destination, uint32_t byteCount) const {
    constexpr uint32_t SCRATCHPAD_START = 0x200000;
    const uint64_t endAddress = static_cast<uint64_t>(address) + byteCount;

    if (byteCount == 0) return 0;

    if (endAddress <= Hardware::RAM_SIZE) {
        std::memcpy(destination, &ram[address], byteCount);
        return byteCount;
    }

    if (address >= SCRATCHPAD_START && endAddress <= SCRATCHPAD_START + sizeof(scratchpad)) {
        std::memcpy(destination, &scratchpad[address - SCRATCHPAD_START], byteCount);
        return byteCount;
    }

    return 0;
}


uint32_t Bus::readBusRegisterNarrow(uint32_t address, uint32_t laneMask) {
    uint32_t shift = (address & 3) * 8;
    return (read32(address & ~3u) >> shift) & laneMask;
}


void Bus::writeBusRegisterNarrow(uint32_t address, uint32_t value, uint32_t laneMask) {
    uint32_t alignedAddress = address & ~3u;
    uint32_t shift = (address & 3) * 8;
    uint32_t lane = laneMask << shift;         // the bits of the 32-bit register this access covers
    uint32_t placed = (value << shift) & lane; // the written value moved into that lane

    if (alignedAddress == Hardware::REG_INTERRUPT_STATUS) {
        interruptStatus &= (placed | ~lane);   // I_STAT is write-0-to-acknowledge: bits outside the lane are left alone
    } else {
        write32(alignedAddress, (read32(alignedAddress) & ~lane) | placed); // read-modify-write through the 32-bit path
    }
}


void Bus::writeCDROMWide(uint32_t address, uint32_t value, int byteCount) {
    // DEV5 delay/size bit 13: address auto-increment. Off by default, so every byte hits the same register.
    bool autoIncrement = (memoryControlRegisters[6] & (1u << 13)) != 0;
    for (int i = 0; i < byteCount; ++i) {
        uint32_t byteAddress = autoIncrement ? Hardware::REG_CDROM_BASE + ((address + i) & 3) : address;
        cdrom.write8(byteAddress, (value >> (8 * i)) & 0xFF);
    }
}


/// @todo psx-spx (CPU spec): only "certain" 32-bit I/O registers take the full GPR value on an 8/16-bit store, and the doc doesn't list them. Known so far: DICR byte stores are lane based (RE2), and soundscope's `sh` stores to DMA registers need the full value (which registers is unknown). Everything else routed here is a guess. Narrow the list as tests or games show which registers behave which way.
bool Bus::tryWideRegisterStore(uint32_t address, uint32_t registerValue, int storeBytes) {
    if (address >= CACHE_CONTROL_ADDRESS && address <= CACHE_CONTROL_ADDRESS + 3) { return false; }

    uint32_t physicalAddress;
    if (!normalizeAddress(address, physicalAddress)) return false;

    uint32_t alignedAddress = physicalAddress & ~3u;
    // What the CPU puts on the bus for an SB/SH: the register shifted into the addressed lane.
    uint32_t busWord = registerValue << ((physicalAddress & (storeBytes == 1 ? 3u : 2u)) * 8);

    // DICR (1F8010F4h)
    if (physicalAddress >= 0x1F8010F4 && physicalAddress < 0x1F8010F8) {
        dma.write32(0x1F8010F4, busWord);
        return true;
    }

    // DMA (rest of 1F801080h - 1F8010FFh)
    if (physicalAddress >= 0x1F801080 && physicalAddress <= 0x1F8010FF) {
        dma.write32(alignedAddress, registerValue);
        return true;
    }

    // Timers
    if (physicalAddress >= 0x1F801100 && physicalAddress < 0x1F801140) {
        timers.write(alignedAddress, registerValue);
        return true;
    }

    // I_MASK
    if (alignedAddress == Hardware::REG_INTERRUPT_MASK) {
        write32(alignedAddress, busWord);
        return true;
    }

    // GPU
    if (physicalAddress >= 0x1F801810 && physicalAddress < 0x1F801818) {
        write32(alignedAddress, registerValue);
        return true;
    }

    // MDEC
    if (physicalAddress >= 0x1F801820 && physicalAddress < 0x1F801828) {
        write32(alignedAddress, registerValue);
        return true;
    }

    // SPU
    if (physicalAddress >= 0x1F801C00 && physicalAddress <= 0x1F801FFF) {
        uint32_t half = (storeBytes == 1 && (physicalAddress & 1)) ? (registerValue & 0xFF) << 8 : registerValue & 0xFFFF;
        spu.write16(physicalAddress & ~1u, static_cast<uint16_t>(half));
        return true;
    }

    return false;
}


bool Bus::normalizeAddress(uint32_t address, uint32_t& physicalAddress){
    // KUSEG: directly mapped.
    if (address <= 0x1FFFFFFF){
        physicalAddress = address;
        return true;
    }

    // KSEG0 and KSEG1: map to the lower 512 MB.
    if (address >= 0x80000000 && address <= 0xBFFFFFFF){
        physicalAddress = address & 0x1FFFFFFF;
        return true;
    }

    return false;
}