#pragma once

#include <cstdint>
#include <deque>
#include <queue>
#include <vector>
#include "Disc.h"
#include "../core/Constants.h"


/// @brief Emulates the PlayStation CD-ROM drive, managing asynchronous sector reading, hardware command execution, and optical media audio decoding.
class CDROM {
public:
    /// @brief Initializes the CD-ROM drive and resets its internal registers and queues.
    CDROM();


    /// @brief Mounts a disc image into the virtual drive.
    /// @param discPath The file path to the disc image.
    /// @param announce Whether to print the disc's title and track count once it is mounted.
    /// @return True if the disc was successfully loaded, false otherwise.
    bool mount(const std::string& discPath, bool announce = true);


    /// @brief Reads a single byte from the CD-ROM hardware registers.
    /// @param address The memory address being read.
    /// @return The value of the requested register.
    uint8_t read8(uint32_t address);


    /// @brief Writes a single byte to the CD-ROM hardware registers.
    /// @param address The memory address being written to.
    /// @param value The byte value to write.
    void write8(uint32_t address, uint8_t value);


    /// @brief Advances the CD-ROM internal timers and state machine.
    /// @param cycles The number of system clock cycles to advance.
    void advanceClock(int cycles);


    /// @brief Reads the next audio sample for the SPU, handling both digital audio and extended architecture formats.
    /// @param leftChannel Reference to store the left audio channel output.
    /// @param rightChannel Reference to store the right audio channel output.
    /// @return True if a sample was available and read, false otherwise.
    bool readAudioSample(int16_t& leftChannel, int16_t& rightChannel);
    

    /// @brief Checks if a hardware interrupt has been triggered and is enabled.
    /// @return True if an active interrupt requires CPU attention.
    bool checkInterrupt() { return (interruptFlag & interruptEnable & 0x1F) != 0; }

    
    /// @brief Gets the number of bytes currently waiting in the data queue.
    /// @return The size of the data queue.
    uint32_t getDataQueueSize() const { return static_cast<uint32_t>(dataQueue.size()); }


    /// @brief Converts a Binary Coded Decimal value to a standard integer.
    /// @param binaryCodedDecimalValue The encoded value.
    /// @return The decoded integer.
    static uint8_t binaryCodedDecimalToDecimal(uint8_t binaryCodedDecimalValue) { return ((binaryCodedDecimalValue >> 4) * 10) + (binaryCodedDecimalValue & 0x0F); }
    

    /// @brief Converts a standard integer to a Binary Coded Decimal value.
    /// @param decimalValue The standard integer.
    /// @return The encoded value.
    static uint8_t decimalToBinaryCodedDecimal(uint8_t decimalValue) { return ((decimalValue / 10) << 4) | (decimalValue % 10); }


    /// @brief Checks that both nibbles of a packed Binary Coded Decimal byte are 0-9.
    /// @param value The byte to check.
    /// @return True if the byte is valid packed BCD.
    static bool isValidBinaryCodedDecimal(uint8_t value) { return (value & 0x0F) <= 9 && (value >> 4) <= 9; }


    /// @brief Acknowledges that the CPU has received the interrupt and clears the delivery flag.
    /// @return True if an interrupt was pending delivery.
    bool consumeDeliveredInterrupt();


    /// @brief Simulates the disc tray lid being opened, reporting the shell-open event to the CPU.
	void openShell();


    /// @brief Reads a file from the mounted disc's ISO9660 filesystem without touching drive state. Directories in the path are followed.
    /// @param path Upper-case path with either '\' or '/' as separator, no leading slash needed, version suffixes ignored, e.g. "SYSTEM.CNF" or "TEKKEN3\SLUS_004.02".
    /// @param contents Receives the file's bytes.
    /// @return True if the file was found and read completely.
    bool readFile(const std::string& path, std::vector<uint8_t>& contents);


    /// @brief Sets the drive to the state the BIOS shell leaves it in after its boot-time disc check: all interrupts enabled (1Fh) and double speed. Used by fast boot, which skips the shell.
    void applyPostShellState();


    /// @brief Sets the region letter GetID reports: 'A' (SCEA), 'E' (SCEE) or 'I' (SCEI). Set from the BIOS so every disc passes its region check.
    void setConsoleRegion(char regionLetter) { consoleRegionLetter = regionLetter; }

private:
    struct PendingInterrupt {
        uint64_t dueCycle;                       // absolute time (currentCycle) the response is ready; it is delivered once the previous INT is acknowledged
        uint8_t interruptFlag;
        std::vector<uint8_t> responsePayload;
        bool setsSeekError = false;              // sets stat bit 2 when delivered (cleared by Getstat)
        bool endsBusy = false;                   // the first response of a command: delivering it clears BUSYSTS
    };

    // Hardware Registers & Core State
    uint8_t operatingMode = 0;
    uint8_t registerIndex = 0;
    uint8_t interruptEnable = 0;
    uint8_t interruptFlag = 0;

    
    // Communication Queues
    std::queue<uint8_t> parameterQueue;
    uint8_t responseFifo[16] = {};   // 16-byte result FIFO, 00h padded
    uint8_t responseLength = 0;      // write pointer
    uint8_t responseReadIndex = 0;   // read pointer (0-15, wraps)
    std::queue<uint8_t> dataQueue;


    // Interrupt Handling
    std::deque<PendingInterrupt> interruptQueue; // kept sorted by dueCycle
    uint64_t currentCycle = 0;
    bool commandPending = false;                 // a command was written and the controller has not picked it up yet
    uint8_t pendingCommand = 0;
    uint64_t pendingCommandDue = 0;
    bool isExecutingCommand = false;
    bool firstInterruptQueuedForCommand = false;
    uint64_t lastCommandInterruptDue = 0;
    int busyCommandCount = 0;                    // commands whose first response has not been delivered yet (BUSYSTS)
    static constexpr uint64_t COMMAND_LATCH_CYCLES = 1500; // ~44 us: back-to-back writes inside this window replace each other
    bool interruptWasDelivered = false;


    // Drive & Media State
    Disc compactDisc;
    uint8_t consoleRegionLetter = 'A';
    bool isReading = false;
    bool hasSectorInBuffer = false;
    bool motorOn = true;        // stat bit 1; Stop clears it, MotorOn / Init / reads and seeks set it
    bool shellOpenFlag = false; // stat bit 4, set by Reset until a Getstat
    bool seekErrorFlag = false; // stat bit 2, set by a failed seek until a Getstat
    bool dataRequestHeld = false; // BFRD (request register bit 7) as last written by software
    bool setLocationPending = false;
    bool headerValid = true;
    int readCycleTimer = 0;
    uint32_t seekTargetLogicalBlockAddress = 0;
    uint32_t currentReadLogicalBlockAddress = 0;
    uint8_t sectorBuffer[2352] = {};
    bool speedChangePending = false;
    uint64_t seekEndCycle = 0; // until this cycle the drive reports the Seek status bit (40h) instead of Read/Play
    uint64_t seekPEndCycle = 0; // due time of the in-flight SeekP's INT2; 0 = none
    uint64_t driveSettleEndCycle = 0; // until this cycle a new seek/read still reports the idle status (a Nop right after it sees 02h)
    static constexpr uint64_t DRIVE_SETTLE_CYCLES = 169344; // ~5 ms
    static constexpr uint64_t READ_SETTLE_CYCLES  = 677376; // ~20 ms

    int pendingInitializationCycles = 0;
    uint8_t playingTrackNumber = 0;


    // Audio Playback State
    struct ExtendedArchitectureFrame { 
        int16_t leftChannel; 
        int16_t rightChannel; 
    };
    
    std::deque<ExtendedArchitectureFrame> extendedArchitectureFrames;
    int32_t extendedArchitecturePhase = 0;              
    bool extendedArchitectureHalfRate = false;          
    int32_t extendedArchitectureHistory[2][2] = {};     
    uint8_t extendedArchitectureFilterFile = 0;         
    uint8_t extendedArchitectureFilterChannel = 0;
    
    bool isPlayingAudio = false;      
    bool isAudioMuted = false;          
    uint8_t compactDiscDigitalAudioBuffer[2352] = {};
    uint32_t compactDiscDigitalAudioFrame = 588;         
    
    uint8_t pendingCompactDiscVolume[4] = { 0x80, 0x00, 0x80, 0x00 };
    uint8_t activeCompactDiscVolume[4] = { 0x80, 0x00, 0x80, 0x00 };


    uint32_t reportHoldoffSectors = 0; // Play's seek-busy phase: reports only start this many sectors after Play begins
    static constexpr uint32_t REPORT_HOLDOFF_SECTORS = 50;

    // Constants
    static constexpr int32_t EXTENDED_ARCHITECTURE_FILTER_POSITIVE[4] = { 0, 60, 115, 98 };
    static constexpr int32_t EXTENDED_ARCHITECTURE_FILTER_NEGATIVE[4] = { 0, 0, -52, -55 };


    /// @brief Decodes and begins execution of a hardware command sent to the drive.
    /// @param command The hexadecimal command identifier.
    void executeCommand(uint8_t command);


    /// @brief Handles the heavy lifting of processing pending interrupts and continuous disc reading.
    /// @param cycles The number of system clock cycles to advance.
    void advanceClockSlowly(int cycles);


    /// @brief Decodes a raw audio sector into Extended Architecture Adaptive Differential Pulse Code Modulation frames.
    void decodeExtendedArchitectureSector();


    /// @brief Interpolates and outputs the next Extended Architecture audio sample.
    /// @param leftChannel Reference to store the left audio channel output.
    /// @param rightChannel Reference to store the right audio channel output.
    /// @return True if a sample was successfully generated.
    bool readExtendedArchitectureSample(int16_t& leftChannel, int16_t& rightChannel);


    /// @brief Reads and outputs the next standard CD Digital Audio sample.
    /// @param leftChannel Reference to store the left audio channel output.
    /// @param rightChannel Reference to store the right audio channel output.
    /// @return True if a sample was successfully read.
    bool readCompactDiscDigitalAudioSample(int16_t& leftChannel, int16_t& rightChannel);


    /// @brief Clamps a 32-bit audio sample to standard 16-bit bounds to prevent peaking or overflow.
    /// @param value The calculated audio value.
    /// @return The clamped 16-bit audio sample.
    static int16_t clampAudioSample(int32_t value) { return static_cast<int16_t>(value < -0x8000 ? -0x8000 : (value > 0x7FFF ? 0x7FFF : value)); };
    

    /// @brief Schedules a hardware interrupt to fire after a specified delay.
    /// @param flag The interrupt identifier.
    /// @param delayCycles The number of cycles to wait before firing.
    /// @param response The payload of bytes to push to the response queue.
    void queueInterrupt(uint8_t flag, int delayCycles, std::vector<uint8_t> response, bool setsSeekError = false);


    /// @brief Pushes the next response back by the CPU <-> mechacon roundtrip if it was already due when its predecessor got acknowledged.
    void bumpFrontInterruptAfterAcknowledge();


    /// @brief Runs a latched command: the part of executeCommand that decodes and starts it.
    /// @param command The command identifier.
    void runCommand(uint8_t command);
    

    /// @brief Queues the INT3 + INT5 pair for a seek or read that cannot succeed (past the end of the disc, or a data seek onto an audio track).
    /// @param targetLogicalBlockAddress The sector the drive was told to go to.
    /// @param isDataSeek True for SeekL/ReadN/ReadS, false for SeekP.
    /// @param seekCycles The estimated seek time already computed for this command.
    /// @param statusBeforeCommand The stat byte for the first response.
    /// @return True if the failure was queued and the caller must not start the seek or read.
    bool queueFailedSeekIfAny(uint32_t targetLogicalBlockAddress, bool isDataSeek, int seekCycles, uint8_t statusBeforeCommand);


    /// @brief Approximates the mechanical delay required for the optical drive laser to travel between two data sectors.
    /// This is a heuristic estimation factoring in physical distance, pending drive initializations, and motor speed changes.
    /// @param fromLogicalBlockAddress The starting sector position of the laser head.
    /// @param toLogicalBlockAddress The target destination sector.
    /// @return The estimated seek time converted into Central Processing Unit clock cycles.
    int calculateSeekCycles(uint32_t fromLogicalBlockAddress, uint32_t toLogicalBlockAddress);


    /// @brief Checks the current operating mode to determine if the drive is running at double speed.
    /// @return True if double speed mode is active.
    bool isDoubleSpeed() const { return (operatingMode & 0x80) != 0; };
    

    /// @brief Calculates the correct cycle delay between sector reads based on the current drive speed.
    /// @return The number of delay cycles.
    int calculateReadDelayCycles() const { return isDoubleSpeed() ? Hardware::DELAY_CDROM_READ_DOUBLE_SPEED : Hardware::DELAY_CDROM_READ_SINGLE_SPEED; };


	/// @brief Determines the track number containing a specific sector based on its Logical Block Address.
    /// @param logicalBlockAddress The absolute Logical Block Address of the target sector.
    /// @return The corresponding track number (1 through 99), or 0 if the disc contains no tracks.
    uint8_t findTrackNumber(uint32_t logicalBlockAddress);


    /// @brief Starts the status window of a seek, read or play: the idle status first, then the Seek bit until the seek ends.
    /// @param seekCycles The estimated seek time.
    void beginDriveMovement(int seekCycles, uint64_t settleCycles = DRIVE_SETTLE_CYCLES);


    /// @brief Finds the loudest sample of the CD-DA sector currently in the audio buffer, as the CXD2510Q reports it.
    /// @return The peak level, 0 to 7FFFh.
    uint16_t calculateSectorPeak() const;
};
