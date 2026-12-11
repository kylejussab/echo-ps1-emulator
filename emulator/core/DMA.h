#pragma once

#include <cstdint>
#include <vector>


class Bus;

/// @brief Emulates the PS1 Direct Memory Access (DMA) controller, handling fast data transfers across 7 hardware channels.
class DMA {
public:
	/// @brief Initializes the DMA controller and links it to the main memory bus.
    /// @param bus Pointer to the main Bus for memory and peripheral access.
	explicit DMA(Bus* bus);


	/// @brief Reads an 8-bit value from a DMA register.
    /// @param address The physical memory address of the register.
    /// @return The 8-bit value.
    uint8_t read8(uint32_t address);


	/// @brief Writes an 8-bit value to a DMA register.
    /// @param address The physical memory address of the register.
    /// @param value The 8-bit value to write.
	void write8(uint32_t address, uint8_t value);


    /// @brief Reads a 16-bit value from a DMA register: the matching half of the 32-bit register.
	/// @param address The physical memory address (halfword aligned).
	/// @return The 16-bit value.
	uint16_t read16(uint32_t address);


	/// @brief Reads a 32-bit value from a DMA register.
    /// @param address The physical memory address of the register.
    /// @return The 32-bit value.
	uint32_t read32(uint32_t address);
    

	/// @brief Writes a 32-bit value to a DMA register.
    /// @param address The physical memory address of the register.
    /// @param value The 32-bit value to write.
	void write32(uint32_t address, uint32_t value);


	/// @brief Advances delayed completions and services the CD-ROM channel.
    /// @details Called once per CPU instruction, so the common "nothing to do" case is decided inline: 
    /// advanceClockSlow() only has an effect when a completion is pending or channel 1, 3 or 4 has its start bit set 
    /// (everything else in it is gated on exactly those).
    /// @param cycles The number of CPU cycles that have elapsed.
	void advanceClock(int cycles);


    /// @brief Returns and clears the CPU cycles that finished burst transfers still owe. A burst holds the bus, so the Bus adds these to the next clock advance (psx-spx, "CPU Operation during DMA").
	/// @return CPU cycles the CPU was stalled for.
	uint32_t takeStallCycles() { uint32_t cycles = stallCycles; stallCycles = 0; return cycles; }

private:
	struct Channel {
		uint32_t memoryAddress = 0;
		uint32_t blockControl = 0;
		uint32_t channelControl = 0;
		bool transferActive = false; // started and not yet completed (or stalled forever)
        bool busError = false; // the transfer touched an address outside RAM, raises DICR bit 15 on completion
	};

	/// @brief Real hardware finishes some cycles after the transfer is triggered, not instantly.
	struct PendingCompletion {
		int cyclesRemaining;
		uint8_t channel;
	};

	static constexpr uint32_t CHANNEL_COUNT = 7;
	static constexpr uint32_t START_BIT = 0x01000000;   // CHCR bit 24: enable / busy
	static constexpr uint32_t TRIGGER_BIT = 0x10000000; // CHCR bit 28: manual start trigger (needed in sync mode 0)
    static constexpr uint32_t RAM_REGION_END = 0x00800000; // RAM mirrored across 8MB, the size with default memory settings

    static constexpr uint32_t REGISTER_UNDOCUMENTED_F8 = 0x1F8010F8; // read-only, no documented purpose
    static constexpr uint32_t REGISTER_UNDOCUMENTED_FC = 0x1F8010FC; // read-only, no documented purpose
    static constexpr uint32_t UNDOCUMENTED_F8_POWER_ON = 0x7FFAC68B;
    static constexpr uint32_t UNDOCUMENTED_F8_AFTER_TRANSFER = 0x7FE358D1;
    static constexpr uint32_t UNDOCUMENTED_FC_VALUE = 0x00FFFFF7;

	Bus* bus;
	Channel channels[CHANNEL_COUNT];

    uint32_t controlRegister = 0x07654321; // Power-on value: channel N has priority N+1, every channel disabled, CPU priority 0
    uint8_t channelPriorityOrder[CHANNEL_COUNT] = {0, 1, 2, 3, 4, 5, 6}; // channels sorted by DPCR priority, served first to last. Rebuilt on every DPCR write
    uint32_t interruptControlRegister = 0;
	std::vector<PendingCompletion> pendingCompletions;

    /// @brief Reads 7FFAC68Bh until the first transfer completes, 7FE358D1h after that. Nothing is known about what it holds.
	uint32_t undocumentedRegisterF8 = UNDOCUMENTED_F8_POWER_ON;

	/// @brief A looping linked list never terminates on real hardware, so the transfer just stays busy. Detected by a node limit.
	bool linkedListStalled = false;

    /// @brief CPU cycles owed by burst transfers that already completed, see takeStallCycles().
	uint32_t stallCycles = 0;

    /// @brief Bit n set: channel n (0 or 2) was started but its device isn't requesting yet. advanceClockSlow retries it.
	uint8_t waitingForRequest = 0;

	/// @brief psx-spx transfer rate of a channel in CPU clocks per 100h words, 0 for channels without a modelled rate.
	uint64_t clocksPer256Words(uint32_t channelIndex) const;


	/// @brief The slow-path for advanceClock that processes actual DMA transfers and delayed completions.
    /// @param cycles CPU cycles elapsed.
    void advanceClockSlow(int cycles);


    /// @brief Handles a write to a specific channel's CHCR (Channel Control Register).
    /// @param channelIndex The DMA channel (0-6).
    /// @param value The 32-bit control value.
    void writeChannelControl(uint32_t channelIndex, uint32_t value);


    /// @brief Evaluates if a channel is ready to begin a transfer and triggers it if conditions are met.
    /// @param channelIndex The DMA channel (0-6).
    void tryStartChannel(uint32_t channelIndex);


    /// @brief Rebuilds channelPriorityOrder from the DPCR priority fields (bits 4n..4n+2, 0 = highest). Equal priorities go to the higher channel number (DMA6 highest, DMA0 lowest).
    void updatePriorityOrder();


    /// @brief Starts the CD-ROM channel if it is armed, enabled in DPCR and the drive has data. Called from advanceClockSlow, since the drive's sector delivery paces this channel.
    void tryStartCDROMChannel();


    /// @brief Forcibly aborts an active transfer on a channel.
    /// @param channelIndex The DMA channel (0-6).
    void cancelTransfer(uint32_t channelIndex);


    /// @brief Checks if a channel is globally enabled in the DMA Control Register (DPCR).
    /// @param channelIndex The DMA channel (0-6).
    bool isChannelEnabledInDPCR(uint32_t channelIndex) const { return (controlRegister >> (channelIndex * 4 + 3)) & 1; }
	

    /// @brief The MADR step in bytes from CHCR bit 1 (0 = +4, 1 = -4).
    static uint32_t addressStepBytes(const Channel& channel) { return (channel.channelControl & 0x2) ? static_cast<uint32_t>(-4) : 4u; }

	
    /// @brief Reads a word from RAM for a transfer. An address outside RAM flags a bus error on the channel and reads as 0.
	uint32_t readRAM(Channel& channel, uint32_t address);


	/// @brief Writes a word to RAM for a transfer. An address outside RAM flags a bus error on the channel and nothing is written.
	void writeRAM(Channel& channel, uint32_t address, uint32_t value);


	/// @brief Raises DICR bit 15 (which forces bit 31) if the channel's transfer hit an address outside RAM, then clears the flag.
	void flushBusError(uint32_t channelIndex);


	//Transfer Handlers
    /// @todo psx-spx: "outside RAM" is fixed at 8MB (RAM_REGION_END), which is only right with default memory settings. The real limit comes from the DRAM_CTRL bank sizes (1F801060h, see the RAM size register todo in Bus.cpp). A DMA read from outside RAM returns 0 here, the value the hardware returns is unknown.
	uint32_t performGPUTransfer(bool directionToRAM);
	uint32_t performOrderingTableClearTransfer();
	uint32_t performCDROMTransfer();
	uint32_t performSPUTransfer();
    uint32_t performMDECInTransfer();
	uint32_t performMDECOutTransfer();


	//Interrupts and Completions

	/// @brief Asserts the completion interrupt flag for a specific channel in the DICR.
    /// @param channel The DMA channel (0-6).
    void setInterruptFlag(uint8_t channel);
    

    /// @brief Re-evaluates the master DMA interrupt status based on channel flags and enables.
    void updateInterruptLine();
    

    /// @brief Finalizes a transfer, clearing active flags and triggering interrupts if requested.
    /// @param channelIndex The DMA channel (0-6).
    void completeTransfer(uint32_t channelIndex);
    

    /// @brief Initiates the delayed completion process for a transfer that just finished its work.
    /// @param channelIndex The DMA channel (0-6).
    /// @param wordsTransferred The total number of 32-bit words moved.
    /// @param syncMode The synchronization mode (0-2) used for the transfer.
    void beginCompletion(uint32_t channelIndex, uint32_t wordsTransferred, uint32_t syncMode);
    

    /// @brief Queues a completion event to resolve after calculated hardware delay cycles.
    /// @param channel The DMA channel (0-6).
    /// @param wordsTransferred The total number of 32-bit words moved.
    void scheduleCompletion(uint8_t channel, uint32_t wordsTransferred);
};