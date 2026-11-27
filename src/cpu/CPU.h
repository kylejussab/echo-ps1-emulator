#pragma once

#include <cstdint>
#include "GTE.h"
#include "../core/Bus.h"

/// @brief Emulates the MIPS R3000A CPU, managing instruction execution, the delay slot pipeline, and Coprocessor state.
class CPU {
public:
    /// @brief Initializes the CPU and links it to the main memory bus.
    /// @param bus Pointer to the main Bus for memory and peripheral access.
    /// @param enhancementSettings Optional improvements over real hardware. The default emulates the console exactly.
    explicit CPU(Bus* bus, const EnhancementSettings& enhancementSettings = EnhancementSettings{});
    
    
    /// @brief Executes a single CPU instruction cycle, including load delays and pipelining.
    void step();


    /// @brief Reads a general purpose register ($0 always reads as zero).
    /// @param index Register index (0-31).
    /// @return The 32-bit register value.
    uint32_t getRegister(uint32_t index) const;


    /// @brief Writes to a general purpose register (writes to $0 are ignored).
    /// @param index Register index (0-31).
    /// @param value The 32-bit value to write.
    void setRegister(uint32_t index, uint32_t value);


    /// @brief Gets the exact memory address of the instruction currently being executed.
    /// @return The 32-bit program counter.
    uint32_t getProgramCounter() const { return currentProgramCounter; }


    /// @brief Flags the CPU to handle a hardware interrupt on the next execution cycle.
    void requestInterrupt() { interruptPending = true; }


    // Unit Testing Helpers

    /// @brief Redirects execution to an address, discarding any pending load or delay slot.
    /// @param address The 32-bit memory address to jump to.
    void jumpTo(uint32_t address);


    /// @brief Gets the address of the next instruction step() will execute.
    uint32_t getNextInstructionAddress() const { return programCounter; }


    // For fast boot
    bool hasReachedShell() const { return shellReached; }

private:
    // Instruction Cache (I-Cache): 4KB, direct-mapped, 256 lines of 4 words indexed by address bits [11:4]
    struct CacheLine {
        uint32_t tag = 0;      // physical address bits 31:12
        uint8_t valid = 0;     // per-word valid bits [3:0]
        uint32_t words[4] = {};
    };

    Bus* bus;
    EnhancementSettings enhancementSettings;
    GTE gte;

    // Core CPU State
    uint32_t programCounter = 0; // Current execution address
    uint32_t nextProgramCounter = 0; // Used for pipelining
    uint32_t currentProgramCounter = 0; // Exact instruction being executed

    uint32_t registers[32] = {0}; // General Purpose Registers

    uint32_t hi = 0;
    uint32_t lo = 0;
    uint32_t lastWrittenRegister = 0xFFFFFFFF; // Sentinel: no register written this instruction

    uint32_t pendingLoadRegister = 0;
    uint32_t pendingLoadValue = 0;
    uint32_t inFlightLoadRegister = 0;
    uint32_t inFlightLoadValue = 0;

    bool isDelaySlot = false;
    bool nextIsDelaySlot = false;
    bool interruptPending = false;

    CacheLine iCache[256];

    // Coprocessor 0 (System Control)
    uint32_t coprocessor0Registers[32] = {0}; 
    


    /// @brief Checks if the Instruction Cache is currently isolated (COP0 SR bit 16).
    bool isInstructionCacheIsolated() const;


    /// @brief Dispatches and executes a single decoded MIPS instruction.
    /// @param instruction The 32-bit opcode.
    void execute(uint32_t instruction);


    /// @brief Triggers a Coprocessor Unusable exception.
    /// @param coprocessorNumber Coprocessor index (0-3).
    void triggerCoprocessorUnusable(uint32_t coprocessorNumber);


    /// @brief Executes BCzF/BCzT (rs = 0x08). Hardware-measured: the condition input always reads false,
    /// so BCzF always branches and BCzT never does; rt bit 1 (the "likely" bit) is ignored.
    /// Raises CpU if Status.CUz is clear, COP0 included (no kernel-mode bypass).
    /// @param instruction The 32-bit opcode.
    /// @param coprocessorNumber Coprocessor index (0-3).
    void executeCoprocessorBranch(uint32_t instruction, uint32_t coprocessorNumber);


    /// @brief Triggers a general exception (Syscall, Break, Overflow, etc.).
    /// @param cause The exception cause code.
    /// @param useDebugVector Jump to the COP0 breakpoint vector (80000040h / BFC00140h) instead of the general one.
    void triggerException(uint32_t cause, bool useDebugVector = false);


    /// @brief Raises a data breakpoint exception if DCIC/BDA/BDAM match this access. Called after the access completes.
    /// @param address The virtual address of the access.
    /// @param isWrite True for stores, false for loads.
    void checkDataBreakpoint(uint32_t address, bool isWrite);


    /// @brief Services pending hardware interrupts if the IEc bit is active.
    void triggerHardwareInterrupt();


    /// @brief Triggers an address error (AdEL/AdES) and records the faulting address in BadVaddr.
    void triggerAddressError(uint32_t cause, uint32_t badVirtualAddress);


    /// @brief Accrues cycle timing costs based on memory load wait states.
    /// @param address The physical memory address being loaded.
    /// @warning The extra cycle count is an empirical hack, not a measured hardware RAM latency. 
    /// It is the smallest value (7) that allows Resident Evil 2's second FMV to start.
    void chargeLoad(uint32_t address);


    /// @brief D-cache "ds-only" mode (BCC bit 7 set, bit 3 clear): a cacheable word load also writes the loaded word into the D-cache line (scratchpad word) (address >> 2) & 0xFF. Inferred from the pcsx-redux dcache test, no tags or hits are modelled.
    /// @param address The virtual address that was loaded.
    /// @param value The word the load returned.
    void fillDataCacheOnLoad(uint32_t address, uint32_t value);
    

    /// @brief Checks if a specific coprocessor is usable (Status.CU0-CU3 = bits 28-31).
    /// @param coprocessorNumber Coprocessor index (0-3).
    bool isCoprocessorEnabled(uint32_t coprocessorNumber) const { return (coprocessor0Registers[12] >> (28 + coprocessorNumber)) & 1; }


    /// @brief Extends a 16-bit signed integer to a 32-bit signed integer.
    int32_t signExtend16(uint32_t value) const { return static_cast<int32_t>(static_cast<int16_t>(value)); }


    /// @brief Fetches an instruction word through the i-cache (KUSEG/KSEG0, when enabled in BCC) and charges the fill or waitstate cycles. Stores never touch the cache, so stale code is served until it is flushed.
    /// @param address The program counter.
    uint32_t fetchInstruction(uint32_t address);


    /// @brief Returns the word fetchInstruction would return, without filling the cache or charging cycles.
    /// @param address The program counter.
    uint32_t peekInstruction(uint32_t address) const;


    /// @brief Handles a word store while the cache is isolated (SR.IsC): in TAG mode it writes the line's tag and valid bits (the BIOS flush), otherwise the line's code word.
    /// @param address The store address.
    /// @param value The register value being stored.
    void storeToInstructionCache(uint32_t address, uint32_t value);


    // Enchancement settings

    /// @brief Called when the BIOS reaches the shell: loads the BOOT executable named in SYSTEM.CNF into RAM and jumps to it. Does nothing if the disc has no usable PS-X EXE, so the real shell runs.
    void performFastBoot();

    bool shellReached = false;


    // The precise vertex a CPU register picked up from an SXY register with MFC2. Only trusted while the register still holds that same word.
    PreciseVertex registerVertices[32];
};