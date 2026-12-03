#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <string>
#include "CDROM.h"
#include <algorithm>
#include "../core/Constants.h"


CDROM::CDROM() {
    registerIndex = 0;
    interruptEnable = 0;
    interruptFlag = 0;
    operatingMode = 0;
}


bool CDROM::mount(const std::string& discPath, bool announce) {
    return compactDisc.load(discPath, announce);
}


uint8_t CDROM::read8(uint32_t address) {
    switch (address & 0x03) {
        case 0x00: { // Status Register
            uint8_t hardwareStatus = registerIndex;
            if (parameterQueue.empty())     hardwareStatus |= 0x08; // PRMEMPT
            if (extendedArchitectureFrames.size() >= 2) hardwareStatus |= 0x04; // ADPBUSY: XA-ADPCM samples are still waiting to be played
            if (parameterQueue.size() < 16) hardwareStatus |= 0x10; // PRMWRDY
            if (responseReadIndex != (responseLength & 0x0F)) hardwareStatus |= 0x20; // RSLRRDY
            if (!dataQueue.empty())         hardwareStatus |= 0x40; // DRQSTS
            if (commandPending || busyCommandCount > 0) hardwareStatus |= 0x80; // BUSYSTS
            return hardwareStatus;
        }
        case 0x01: { // Response Queue
            // 16-byte circular FIFO: bytes past the response are 00h and the pointer wraps (tests: cdlIdReadsWayTooMuch)
            uint8_t responseValue = responseFifo[responseReadIndex];
            responseReadIndex = (responseReadIndex + 1) & 0x0F;
            return responseValue;
        }
        case 0x02: { // Data Queue (Used by Direct Memory Access Channel 3)
            /// @todo (accuracy): reading past the end of the sector must repeat the byte at index [0x800-8] (data-only) or [0x924-4] (whole sector); this returns 0x00 once the queue is empty. See "RDDATA".
            if (dataQueue.empty()) return 0x00;
            uint8_t dataValue = dataQueue.front();
            dataQueue.pop();
            if (dataQueue.empty()) dataRequestHeld = false; // reading the whole sector drops the data request (cdlReadN1xNextSectorAfterReadingWhole...)
            return dataValue;
        }
        case 0x03: { // Interrupt Flag / Interrupt Enable Registers
            if (registerIndex == 0 || registerIndex == 2) return interruptEnable | 0xE0;
            if (registerIndex == 1 || registerIndex == 3) return interruptFlag | 0xE0;
            return 0;
        }
    }
    return 0;
}


void CDROM::write8(uint32_t address, uint8_t value) {
    switch (address & 0x03) {
        case 0x00: { // Index Register
            registerIndex = value & 0x03; 
            break;
        }
        case 0x01: { // Command Register (or Sound Volume based on Index)
            if (registerIndex == 0) {
                // The command is only latched: BUSYSTS goes high, the parameters stay in the FIFO, and a second command written before the
                // controller picks this one up replaces it (tests: raceNopAndGetLocP, raceGetTD1AndNop)
                pendingCommand = value;
                commandPending = true;
                pendingCommandDue = currentCycle + COMMAND_LATCH_CYCLES;
            }
            /// @todo (unimplemented): bank 1 WRDATA (sound map upload) and bank 2 CI (sound map coding info) writes to 1F801801h are ignored. See "Sound Map Flowchart".
            else if (registerIndex == 3) pendingCompactDiscVolume[2] = value; 
            break;
        }
        case 0x02: { // Parameter Queue / Interrupt Enable (or Sound Volume based on Index)
            if (registerIndex == 0) { if (parameterQueue.size() < 16) parameterQueue.push(value); }
            else if (registerIndex == 1) interruptEnable = value & 0x1F;
            else if (registerIndex == 2) pendingCompactDiscVolume[0] = value; 
            else if (registerIndex == 3) pendingCompactDiscVolume[3] = value; 
            break;
        }
        case 0x03: { // Request Register / Interrupt Flag (or Audio Apply based on Index)
            /// @todo (unimplemented): HCHPCTL SMEN (bit 5, sound map enable) and BFWR (bit 6, buffer write request) are ignored. Sound map would also need BFEMPT/BFWRDY (HINTSTS bits 3-4).
            if (registerIndex == 0) {
                if (value & 0x80) {
                    dataRequestHeld = true;
                    if (dataQueue.empty() && hasSectorInBuffer) {
                        bool isSectorSize2340Bytes = (operatingMode & 0x20) != 0;
                        int bytesToRead = isSectorSize2340Bytes ? 2340 : 2048;
                        int startingOffset = isSectorSize2340Bytes ? 12 : 24;

                        for (int byteIndex = 0; byteIndex < bytesToRead; byteIndex++) {
                            dataQueue.push(sectorBuffer[startingOffset + byteIndex]);
                        }
                    }
                } 
                else {
                    dataRequestHeld = false;
                    while (!dataQueue.empty()) {
                        dataQueue.pop();
                    }
                }
            } 
            else if (registerIndex == 1) {
                /// @todo (accuracy): acknowledging INT flags should also drain the result FIFO and then release a command that was waiting (see BUSYSTS). Bit 5 SMADPCLR (clear sound map buffer / stop playback) and bit 7 CHPRST (reset decoder) are unimplemented.
                interruptFlag &= ~(value & 0x1F);
                if ((interruptFlag & 0x07) == 0) bumpFrontInterruptAfterAcknowledge();
                if (value & 0x40) {
                    while (!parameterQueue.empty()) parameterQueue.pop();
                }
            } 
            else if (registerIndex == 2) {
                pendingCompactDiscVolume[1] = value; 
            } 
            else if (registerIndex == 3) {
                /// @todo (unimplemented): ADPCTL bit 0 ADPMUTE (mute XA-ADPCM) is ignored; only CHNGATV (bit 5) is handled. isAudioMuted is only driven by the Mute/Demute commands.
                if (value & 0x20) {
                    for (int volumeIndex = 0; volumeIndex < 4; volumeIndex++) {
                        activeCompactDiscVolume[volumeIndex] = pendingCompactDiscVolume[volumeIndex];
                    }
                }
            }
            break;
        }
    }
}


void CDROM::advanceClock(int cycles) {
    currentCycle += static_cast<uint64_t>(cycles);

    if (commandPending && currentCycle >= pendingCommandDue && (interruptFlag & 0x07) == 0) {
        commandPending = false;
        executeCommand(pendingCommand);
    }

    if (interruptQueue.empty() && !isReading) {
        return;
    }
    advanceClockSlowly(cycles);
}


bool CDROM::readAudioSample(int16_t& leftChannel, int16_t& rightChannel) {
    leftChannel = 0;
    rightChannel = 0;

    bool hasPendingSample = isPlayingAudio ? readCompactDiscDigitalAudioSample(leftChannel, rightChannel) : readExtendedArchitectureSample(leftChannel, rightChannel);
    if (!hasPendingSample) return false;

    if (isAudioMuted) {
        leftChannel = 0;
        rightChannel = 0;
        return true;
    }

    const int32_t inputLeftChannel = leftChannel;
    const int32_t inputRightChannel = rightChannel;
    
    // Q15 gains measured on a real SCPH-9002 (same figures pcsx-redux uses).
    // CD-DA: 0.950 before the 16-bit clamp. XA: ~0.929 flat. That stands in for the SPU zigzag
    // resampler's ~0.905 DC gain, since your linear interpolator has unity gain.
    // Both: 0.973 after the clamp, so a saturated signal peaks at 31880, not 32767.
    static constexpr int64_t CDDA_PRE_CLAMP_GAIN_Q15 = 31130;
    static constexpr int64_t XA_PRE_CLAMP_GAIN_Q15   = 30441;
    static constexpr int32_t POST_CLAMP_GAIN_Q15     = 31880;

    const int64_t preGain = isPlayingAudio ? CDDA_PRE_CLAMP_GAIN_Q15 : XA_PRE_CLAMP_GAIN_Q15;
    auto applyGain = [&](int32_t atvSum) -> int16_t {
        // atvSum is sample*ATV (ATV 0x80 = 1.0): 7 fractional bits + 15 gain bits = shift 22
        int32_t clamped = clampAudioSample(static_cast<int32_t>((atvSum * preGain) >> 22));
        return static_cast<int16_t>((clamped * POST_CLAMP_GAIN_Q15) >> 15);
    };
    leftChannel  = applyGain(inputLeftChannel  * activeCompactDiscVolume[0] + inputRightChannel * activeCompactDiscVolume[3]);
    rightChannel = applyGain(inputRightChannel * activeCompactDiscVolume[2] + inputLeftChannel  * activeCompactDiscVolume[1]);
    
    return true;
}


bool CDROM::consumeDeliveredInterrupt() { 
    bool wasDelivered = interruptWasDelivered; 
    interruptWasDelivered = false; 
    return wasDelivered; 
}


void CDROM::openShell() {
	isReading = false;
	isPlayingAudio = false;
	queueInterrupt(0x05, 0, {0x16, 0x08}); // Bytes taken from what pcsx-redux's waitForDoor test expects, not from psx-spx
}


bool CDROM::readFile(const std::string& path, std::vector<uint8_t>& contents) {
    constexpr uint32_t USER_DATA_SIZE = 2048;
    uint8_t rawSector[2352];

    // Reads one sector's 2048 user bytes. Mode 2 sectors have a 24 byte prefix (sync, header, subheader), Mode 1 sectors 16.
    auto readUserData = [&](uint32_t logicalBlockAddress, uint8_t* destination) {
        if (!compactDisc.readSector(logicalBlockAddress, rawSector)) return false;
        const uint32_t dataOffset = rawSector[15] == 2 ? 24 : 16;
        memcpy(destination, rawSector + dataOffset, USER_DATA_SIZE);
        return true;
    };
    auto readLittleEndian32 = [](const uint8_t* bytes) {
        return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) | (static_cast<uint32_t>(bytes[2]) << 16) | (static_cast<uint32_t>(bytes[3]) << 24);
    };

    if (!compactDisc.isLoaded()) return false;

    uint8_t sector[USER_DATA_SIZE];
    if (!readUserData(16, sector) || memcmp(sector + 1, "CD001", 5) != 0) return false; // primary volume descriptor

    // The directory being searched, starting at the root (its record sits at offset 156 of the descriptor)
    uint32_t extentStart = readLittleEndian32(sector + 156 + 2);
    uint32_t extentSize = readLittleEndian32(sector + 156 + 10);

    std::vector<std::string> components;
    std::string current;
    for (const char character : path) {
        if (character == '\\' || character == '/') {
            if (!current.empty()) components.push_back(current);
            current.clear();
        } else {
            current += character;
        }
    }
    if (!current.empty()) components.push_back(current);
    if (components.empty()) return false;

    // Walk one path component at a time: every component but the last must be a directory, the last must be a file.
    for (size_t depth = 0; depth < components.size(); depth++) {
        const bool isLastComponent = depth + 1 == components.size();
        bool found = false;

        for (uint32_t sectorIndex = 0; !found && sectorIndex * USER_DATA_SIZE < extentSize; sectorIndex++) {
            if (!readUserData(extentStart + sectorIndex, sector)) return false;

            uint32_t position = 0;
            while (position < USER_DATA_SIZE && sector[position] != 0) { // a zero length means padding up to the next sector
                const uint8_t* record = sector + position;
                std::string name(reinterpret_cast<const char*>(record + 33), record[32]);
                const size_t versionSeparator = name.find(';');
                if (versionSeparator != std::string::npos) name.resize(versionSeparator);

                const bool isDirectory = (record[25] & 0x02) != 0;
                if (name == components[depth] && isDirectory != isLastComponent) {
                    extentStart = readLittleEndian32(record + 2);
                    extentSize = readLittleEndian32(record + 10);
                    found = true;
                    break;
                }
                position += record[0];
            }
        }
        if (!found) return false;
    }

    // extentStart and extentSize now describe the file itself
    contents.resize(extentSize);
    for (uint32_t done = 0; done < extentSize; done += USER_DATA_SIZE) {
        if (!readUserData(extentStart + done / USER_DATA_SIZE, sector)) return false;
        memcpy(contents.data() + done, sector, std::min(USER_DATA_SIZE, extentSize - done));
    }
    return true;
}


void CDROM::applyPostShellState() {
    interruptEnable = 0x1F;
    operatingMode = 0x80; // set directly: the shell already paid the speed-change penalty
}


// Privates
void CDROM::decodeExtendedArchitectureSector() {
    const uint8_t fileIndex = sectorBuffer[16];
    const uint8_t channelIndex = sectorBuffer[17];
    const uint8_t codingInformation = sectorBuffer[19];

    if ((operatingMode & 0x08) != 0 && (fileIndex != extendedArchitectureFilterFile || channelIndex != extendedArchitectureFilterChannel)) {
        return;
    }

    /// @todo (unimplemented): coding-info bit 6 (emphasis) is ignored. cdromdrive.md only lists the bit, not the filter itself.
    const bool isStereoFormat = (codingInformation & 0x01) != 0;
    const bool isEightBitFormat = (codingInformation & 0x10) != 0;
    extendedArchitectureHalfRate = (codingInformation & 0x04) != 0;

    const int blocksPerAudioGroup = isEightBitFormat ? 4 : 8;

    for (int groupIndex = 0; groupIndex < 18; groupIndex++) {
        const uint8_t* currentGroupData = &sectorBuffer[24 + groupIndex * 128];
        const uint8_t* audioHeaders = currentGroupData + 4; 
        const uint8_t* packedWords = currentGroupData + 16;

        int16_t decodedSamplesBuffer[2][28 * 8];
        int sampleCount[2] = { 0, 0 };

        for (int blockIndex = 0; blockIndex < blocksPerAudioGroup; blockIndex++) {
            const uint8_t blockHeader = audioHeaders[blockIndex];
            uint32_t shiftAmount = blockHeader & 0x0F;
            if (shiftAmount > 12) shiftAmount = 9;
            
            const uint32_t filterIndex = (blockHeader >> 4) & 0x03;
            const int outputChannelIndex = isStereoFormat ? (blockIndex & 1) : 0;
            int32_t* historyReference = extendedArchitectureHistory[outputChannelIndex];

            for (int wordIndex = 0; wordIndex < 28; wordIndex++) {
                const uint32_t packedWord = static_cast<uint32_t>(packedWords[wordIndex * 4])
                    | (static_cast<uint32_t>(packedWords[wordIndex * 4 + 1]) << 8)
                    | (static_cast<uint32_t>(packedWords[wordIndex * 4 + 2]) << 16)
                    | (static_cast<uint32_t>(packedWords[wordIndex * 4 + 3]) << 24);

                int32_t decodedSample;

                if (isEightBitFormat) {
                    decodedSample = static_cast<int16_t>(((packedWord >> (blockIndex * 8)) & 0xFF) << 8) >> shiftAmount;
                } 
                else {
                    decodedSample = static_cast<int16_t>(((packedWord >> (blockIndex * 4)) & 0xF) << 12) >> shiftAmount;
                }

                decodedSample += (historyReference[0] * EXTENDED_ARCHITECTURE_FILTER_POSITIVE[filterIndex] + historyReference[1] * EXTENDED_ARCHITECTURE_FILTER_NEGATIVE[filterIndex] + 32) >> 6;
                decodedSample = clampAudioSample(decodedSample);

                historyReference[1] = historyReference[0];
                historyReference[0] = decodedSample;
                decodedSamplesBuffer[outputChannelIndex][sampleCount[outputChannelIndex]++] = static_cast<int16_t>(decodedSample);
            }
        }

        for (int frameIndex = 0; frameIndex < sampleCount[0]; frameIndex++) {
            ExtendedArchitectureFrame processedFrame;
            processedFrame.leftChannel = decodedSamplesBuffer[0][frameIndex];
            processedFrame.rightChannel = isStereoFormat ? decodedSamplesBuffer[1][frameIndex] : decodedSamplesBuffer[0][frameIndex];
            extendedArchitectureFrames.push_back(processedFrame);
        }
    }

    constexpr size_t MAXIMUM_EXTENDED_ARCHITECTURE_FRAMES = 18900;

    while (extendedArchitectureFrames.size() > MAXIMUM_EXTENDED_ARCHITECTURE_FRAMES) {
        extendedArchitectureFrames.pop_front();
    }
}


bool CDROM::readExtendedArchitectureSample(int16_t& leftChannel, int16_t& rightChannel) {
    if (extendedArchitectureFrames.size() < 2) return false;

    const ExtendedArchitectureFrame& previousFrame = extendedArchitectureFrames[0];
    const ExtendedArchitectureFrame& nextFrame = extendedArchitectureFrames[1];
    
    leftChannel = static_cast<int16_t>(previousFrame.leftChannel + (nextFrame.leftChannel - previousFrame.leftChannel) * extendedArchitecturePhase / 7);
    rightChannel = static_cast<int16_t>(previousFrame.rightChannel + (nextFrame.rightChannel - previousFrame.rightChannel) * extendedArchitecturePhase / 7);

    extendedArchitecturePhase += extendedArchitectureHalfRate ? 3 : 6;

    while (extendedArchitecturePhase >= 7 && !extendedArchitectureFrames.empty()) {
        extendedArchitecturePhase -= 7;
        extendedArchitectureFrames.pop_front();
    }
    
    return true;
}


bool CDROM::readCompactDiscDigitalAudioSample(int16_t& leftChannel, int16_t& rightChannel) {
    if (compactDiscDigitalAudioFrame >= 588) {
        // AutoPause (Setmode bit 1): playback stops when it runs into the next track, and the drive reports end of data (INT4).
        // Behaviour written from memory of the hardware docs, unverified.
        /// @todo (accuracy): after AutoPause the head should stay at the END of the old track (a Play with no new Seek/Setloc must instantly pause again). Here currentReadLogicalBlockAddress already points at the next track. Real detection uses SubQ track numbers, which switch inside the next track's INDEX 00 pregap; Disc doesn't parse INDEX 00/PREGAP (Disc.cpp L78).
        if ((operatingMode & 0x02) != 0 && findTrackNumber(currentReadLogicalBlockAddress) != playingTrackNumber) {
            isPlayingAudio = false;
            queueInterrupt(0x04, 0, {0x02});
            return false;
        }

        /// @todo (accuracy): Play on a data track must output silence ("all sectors from data tracks are treated as 00"); this plays raw Mode2 bytes as PCM. Check Disc::Track::type.
        if (!compactDisc.readSector(currentReadLogicalBlockAddress, compactDiscDigitalAudioBuffer)) {
            isPlayingAudio = false;
            queueInterrupt(0x04, 0, {0x02}); 
            return false;
        }

        uint32_t playedSector = currentReadLogicalBlockAddress;
        currentReadLogicalBlockAddress++;
        compactDiscDigitalAudioFrame = 0;

        // Report (Setmode bit 2): about 8 INT1 reports per second while playing, alternating between the absolute position
        // and the position relative to the track (seconds byte has bit 7 set). Format from memory, unverified.
        // Skipped while an earlier interrupt is still unacknowledged so reports never pile up in the queue.
        const bool isReportHeldOff = reportHoldoffSectors > 0;
        if (isReportHeldOff) reportHoldoffSectors--;
        if ((operatingMode & 0x04) != 0 && !isReportHeldOff) {
            uint32_t absoluteTotalFrames = playedSector + 150;
            uint32_t absoluteFrameInSecond = absoluteTotalFrames % 75;

            if (absoluteFrameInSecond % 10 == 0 && interruptQueue.empty() && (interruptFlag & 0x07) == 0) {
                bool sendRelativePosition = ((absoluteFrameInSecond / 10) & 1) != 0;

                uint8_t minutes;
                uint8_t seconds;
                uint8_t frames;

                if (sendRelativePosition) {
                    const auto* track = compactDisc.getTrack(playingTrackNumber);
                    uint32_t trackStart = (track != nullptr) ? static_cast<uint32_t>(track->startLogicalBlockAddress) : 0;
                    uint32_t relativeTotalFrames = (playedSector >= trackStart) ? (playedSector - trackStart) : 0;

                    minutes = decimalToBinaryCodedDecimal(relativeTotalFrames / (60 * 75));
                    seconds = decimalToBinaryCodedDecimal((relativeTotalFrames / 75) % 60) | 0x80;
                    frames = decimalToBinaryCodedDecimal(relativeTotalFrames % 75);
                }
                else {
                    minutes = decimalToBinaryCodedDecimal(absoluteTotalFrames / (60 * 75));
                    seconds = decimalToBinaryCodedDecimal((absoluteTotalFrames / 75) % 60);
                    frames = decimalToBinaryCodedDecimal(absoluteTotalFrames % 75);
                }

                // Status, track, index, position (3 bytes), peak level (15-bit level + L/R flag)
                const uint16_t peakWord = static_cast<uint16_t>(calculateSectorPeak() | (((absoluteTotalFrames & 1) != 0) ? 0x8000 : 0x0000)); // the L/R flag toggles per SubQ read, so with reports 10 frames apart it flips once per second
                queueInterrupt(0x01, 0, {0x82, decimalToBinaryCodedDecimal(playingTrackNumber), 0x01, minutes, seconds, frames, static_cast<uint8_t>(peakWord & 0xFF), static_cast<uint8_t>(peakWord >> 8)});
            }
        }
    }

    const uint8_t* currentAudioFrame = &compactDiscDigitalAudioBuffer[compactDiscDigitalAudioFrame * 4];
    leftChannel = static_cast<int16_t>(currentAudioFrame[0] | (currentAudioFrame[1] << 8));
    rightChannel = static_cast<int16_t>(currentAudioFrame[2] | (currentAudioFrame[3] << 8));
    
    compactDiscDigitalAudioFrame += isDoubleSpeed() ? 2 : 1;
    return true;
}


/// @todo (accuracy): the doc has no INT queue. Delivery is flag-based: one pending INT2 flag and one INT1 flag (at most one undelivered INT1), and INT3 is generated immediately when a command executes (which needs no INT pending). This unbounded FIFO lets several stale INT1s pile up in front of a later command's INT3. See "Mainloop/Responses".
void CDROM::advanceClockSlowly(int cycles) {
    // Process pending hardware interrupts
    if (!interruptQueue.empty()) {
        // Responses are scheduled on an absolute clock, in due order: the controller keeps working while the previous INT is unacknowledged
        // (cdlInitDelayed) and a later command's first response can overtake an earlier command's slow one (raceSeekP2to85AckWaitAndNop).
        // Only the delivery waits for the ack.
        if ((interruptFlag & 0x07) == 0) {
            if (interruptQueue.front().dueCycle <= currentCycle) {
                PendingInterrupt activeInterrupt = std::move(interruptQueue.front());
                interruptQueue.pop_front();
                if (activeInterrupt.endsBusy) busyCommandCount--;

                for (uint8_t& fifoByte : responseFifo) fifoByte = 0x00;
                responseLength = 0;
                for (uint8_t payloadByte : activeInterrupt.responsePayload) {
                    if (responseLength < 16) responseFifo[responseLength++] = payloadByte;
                }
                responseReadIndex = 0;
                
                if (activeInterrupt.setsSeekError) seekErrorFlag = true;
                interruptFlag = (interruptFlag & ~0x07) | activeInterrupt.interruptFlag;
                interruptWasDelivered = true; 
            }
        }
    }

    // Process continuous optical drive reading
    if (isReading) {
        readCycleTimer -= cycles;

        if (readCycleTimer <= 0) {
            readCycleTimer += calculateReadDelayCycles();

            if (compactDisc.readSector(currentReadLogicalBlockAddress, sectorBuffer)) {
                const bool isMode2          = sectorBuffer[15] == 2;
                const bool isRealTimeAudio  = isMode2 && (sectorBuffer[18] & 0x44) == 0x44;
                if (isRealTimeAudio && (operatingMode & 0x48) != 0) {   // XA-ADPCM (0x40) OR XA-Filter (0x08)
                    currentReadLogicalBlockAddress++;
                    if ((operatingMode & 0x40) != 0) decodeExtendedArchitectureSector(); // file/channel filter is applied inside
                    return; // withheld from the host regardless of filter match
                }

                /// @todo (accuracy): The hardware keeps just the oldest undelivered sector plus the newest (see "Sector Buffer" test cases: INT1 jumps from sector 1 to 6, 9, ...). Here every sector queues an INT1 and overwrites dataQueue.
                const bool isDataReadyAlreadyQueued = std::any_of(interruptQueue.begin(), interruptQueue.end(), [](const PendingInterrupt& queuedInterrupt) { return queuedInterrupt.interruptFlag == 0x01; });
                if ((interruptFlag & 0x07) == 0x01 || isDataReadyAlreadyQueued) {
                    currentReadLogicalBlockAddress++; // the drive keeps spinning, this sector is lost
                    return;
                }

                /// @todo (unimplemented): ReadN/ReadS on an Audio track needs Setmode bit 0 (CDDA), otherwise INT5 error 40h. Region-mismatched discs give 40h too unless CDDA is set, and unlicensed discs need the drive unlocked (commands 50h-57h).
                bool isSectorSize2340Bytes = (operatingMode & 0x20) != 0;
                int bytesToRead = isSectorSize2340Bytes ? 2340 : 2048;

                int startingOffset = isSectorSize2340Bytes ? 12 : 24;

                while (!dataQueue.empty()) {
                    dataQueue.pop();
                }

                // The new sector only reaches the data FIFO by itself if the data request is already held (cdlReadN1xWithDataRequestHeld, ...AfterReadingPart...).
                // Otherwise it waits in the buffer until software sets BFRD.
                if (dataRequestHeld) {
                    for (int byteIndex = 0; byteIndex < bytesToRead; byteIndex++) {
                        dataQueue.push(sectorBuffer[startingOffset + byteIndex]);
                    }
                }

                hasSectorInBuffer = true;
                headerValid = true;
                currentReadLogicalBlockAddress++;

                queueInterrupt(0x01, 0, {0x22});
            } 
            else {
                /// @todo (accuracy): INT5 has the shape (stat with error bit set, error byte); this sends a single byte 22h. The doc marks the read-error response as unknown, but one byte matches no other INT5.
                queueInterrupt(0x05, 0, {0x22}); 
                isReading = false;
            }
        }
    }
}


/// @todo (accuracy): error handling is still partial. With no disc, commands 02h-09h, 0Bh-0Dh, 10h-16h, 1Ah, 1Bh and 1Dh answer INT5(stat|1, 80h); only GetID and GetTN check isLoaded().
void CDROM::executeCommand(uint8_t command) {
    // Responses of one command are chained: the first is due after its own delay, the next one after the previous one is due (not after it is acknowledged)
    isExecutingCommand = true;
    firstInterruptQueuedForCommand = false;
    lastCommandInterruptDue = currentCycle;

    runCommand(command);

    isExecutingCommand = false;
}


void CDROM::queueInterrupt(uint8_t flag, int delayCycles, std::vector<uint8_t> response, bool setsSeekError) {
    const uint64_t base = isExecutingCommand ? lastCommandInterruptDue : currentCycle;
    const uint64_t due = base + static_cast<uint64_t>(delayCycles > 0 ? delayCycles : 0);
    if (isExecutingCommand) lastCommandInterruptDue = due;

    PendingInterrupt interrupt{due, flag, std::move(response), setsSeekError, false};
    if (isExecutingCommand && !firstInterruptQueuedForCommand) {
        interrupt.endsBusy = true; // BUSYSTS stays high until the first response of a command is delivered
        busyCommandCount++;
        firstInterruptQueuedForCommand = true;
    }

    auto position = std::upper_bound(interruptQueue.begin(), interruptQueue.end(), due, [](uint64_t newDue, const PendingInterrupt& queued) { return newDue < queued.dueCycle; });
    interruptQueue.insert(position, std::move(interrupt));
}


void CDROM::bumpFrontInterruptAfterAcknowledge() {
    // A response that was already due when its predecessor got acknowledged still takes a CPU <-> mechacon roundtrip
    if (interruptQueue.empty() || interruptQueue.front().dueCycle >= currentCycle + Hardware::DELAY_CDROM_ACK_ROUNDTRIP) return;

    PendingInterrupt front = std::move(interruptQueue.front());
    interruptQueue.pop_front();
    front.dueCycle = currentCycle + Hardware::DELAY_CDROM_ACK_ROUNDTRIP;
    auto position = std::upper_bound(interruptQueue.begin(), interruptQueue.end(), front.dueCycle, [](uint64_t newDue, const PendingInterrupt& queued) { return newDue < queued.dueCycle; });
    interruptQueue.insert(position, std::move(front));
}


void CDROM::runCommand(uint8_t command) {
    /// @todo (unimplemented): stat only reflects isPlayingAudio/isReading. Not tracked: Spindle Motor bit 1 (stays 1 after Stop and with no disc), ShellOpen bit 4 (cleared by Nop), IdError bit 3, SeekError bit 2, and the INT5 08h lid-open event.
    const uint8_t motorStatus = motorOn ? 0x02 : 0x00;
    uint8_t activityStatus = isPlayingAudio ? 0x82 : (isReading ? 0x22 : motorStatus);
    if (currentCycle < seekEndCycle) activityStatus = 0x42;
    if (currentCycle < driveSettleEndCycle) activityStatus = motorStatus;
    uint8_t defaultHardwareStatus = activityStatus | (shellOpenFlag ? 0x10 : 0x00) | (seekErrorFlag ? 0x04 : 0x00);

    // Exact parameter count per command; -1 = variable or unimplemented (the command checks for itself).
    // A wrong count answers INT5(stat|1, 20h) and the command has no effect (tests: cdlNopTooManyArgs, cdlInitWithArgs, cdlGetTNWithArgs...).
    static constexpr int8_t EXPECTED_PARAMETER_COUNT[0x20] = {
        -1, 0, 3, -1, 0, 0, 0, 0,    // 00 Sync, 01 Getstat, 02 Setloc, 03 Play, 04 Forward, 05 Backward, 06 ReadN, 07 MotorOn
         0, 0, 0, 0, 0, 2, 1, 0,     // 08 Stop, 09 Pause, 0A Init, 0B Mute, 0C Demute, 0D Setfilter, 0E Setmode, 0F Getparam
         0, 0, 1, 0, 1, 0, 0, -1,    // 10 GetlocL, 11 GetlocP, 12 SetSession, 13 GetTN, 14 GetTD, 15 SeekL, 16 SeekP, 17 unused
        -1, -1, 0, 0, -1, -1, 0, -1  // 18 unused, 19 Test, 1A GetID, 1B ReadS, 1C Reset, 1D GetQ, 1E ReadTOC, 1F VideoCD
    };
    if (command < 0x20 && EXPECTED_PARAMETER_COUNT[command] >= 0 && parameterQueue.size() != static_cast<size_t>(EXPECTED_PARAMETER_COUNT[command])) {
        queueInterrupt(0x05, Hardware::DELAY_CDROM_ACK, {static_cast<uint8_t>(defaultHardwareStatus | 0x01), 0x20});
        while (!parameterQueue.empty()) parameterQueue.pop();
        return;
    }

    // Anything that reads, plays or seeks spins the motor up (the first response still shows the status from before)
    if (command == 0x03 || command == 0x06 || command == 0x15 || command == 0x16 || command == 0x1B) motorOn = true;

    switch (command) {
        case 0x01: { // Getstat (Get Status)
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
            // Shell-open (bit 4) and SeekError (bit 2) are reported once and cleared by Getstat (tests: cdlResetMode)
            shellOpenFlag = false;
            seekErrorFlag = false;
            break;
        }
        case 0x02: { // Setloc (Set Target Location)
            uint8_t binaryCodedMinutes = parameterQueue.front(); parameterQueue.pop();
            uint8_t binaryCodedSeconds = parameterQueue.front(); parameterQueue.pop();
            uint8_t binaryCodedFrames = parameterQueue.front(); parameterQueue.pop();

            // Not packed BCD, seconds >= 60h or frames >= 75h: INT5(stat|1, 10h) and the old target is kept (tests: cdlSetLocInvalid1/2)
            if (!isValidBinaryCodedDecimal(binaryCodedMinutes) || !isValidBinaryCodedDecimal(binaryCodedSeconds) || !isValidBinaryCodedDecimal(binaryCodedFrames)
                || binaryCodedSeconds >= 0x60 || binaryCodedFrames >= 0x75) {
                queueInterrupt(0x05, Hardware::DELAY_CDROM_ACK, {static_cast<uint8_t>(defaultHardwareStatus | 0x01), 0x10});
                break;
            }

            int absoluteFrames = (binaryCodedDecimalToDecimal(binaryCodedMinutes) * 60 + binaryCodedDecimalToDecimal(binaryCodedSeconds)) * 75 + binaryCodedDecimalToDecimal(binaryCodedFrames);
            /// @todo (accuracy): targets below 00:02:00 (the lead-in) are clamped to LBA 0; the doc has nothing on what the drive does there.
            seekTargetLogicalBlockAddress = absoluteFrames >= 150 ? static_cast<uint32_t>(absoluteFrames - 150) : 0;
            setLocationPending = true;

            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
            break;
        }
        case 0x03: { // Play (Play Compact Disc Digital Audio)
            uint8_t trackNumber = 0;
            if (!parameterQueue.empty()) {
                trackNumber = binaryCodedDecimalToDecimal(parameterQueue.front());
            }
            if (trackNumber != 0 && compactDisc.getTrack(trackNumber) != nullptr) {
                currentReadLogicalBlockAddress = compactDisc.getTrack(trackNumber)->startLogicalBlockAddress;
                setLocationPending = false;
            } 
            else if (setLocationPending) {
                currentReadLogicalBlockAddress = seekTargetLogicalBlockAddress;
                setLocationPending = false;
            }

            playingTrackNumber = findTrackNumber(currentReadLogicalBlockAddress);
            
            isReading = false;
            isPlayingAudio = true;
            reportHoldoffSectors = REPORT_HOLDOFF_SECTORS;
            compactDiscDigitalAudioFrame = 588; 
            
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
            break;
        }
        /// @todo (unimplemented): Forward/Backward while playing are still stubs. Needed: skipping sectors, Report INT1s, Backward switching to Play at the start of track 1, Forward stopping with INT4 at the end of the last track, and the error when sent immediately after Play (Play must have actually started).
        case 0x04: { // Forward (Fast Forward Audio)
            if (!isPlayingAudio) {
                queueInterrupt(0x05, Hardware::DELAY_CDROM_ACK, {static_cast<uint8_t>(defaultHardwareStatus | 0x01), 0x80});
                break;
            }
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
            break;
        }
        case 0x05: { // Backward (Fast Backward Audio)
            if (!isPlayingAudio) {
                queueInterrupt(0x05, Hardware::DELAY_CDROM_ACK, {static_cast<uint8_t>(defaultHardwareStatus | 0x01), 0x80});
                break;
            }
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
            break;
        }
        case 0x06: { // ReadN (Read Data Sectors With Retry)
            while (!dataQueue.empty()) {
                dataQueue.pop();
            }

            int seekCycles = 0;
            bool tookOverSeekP = false;
            if (seekPEndCycle != 0 && currentCycle < seekPEndCycle) {
                // The read takes over: the seek never completes and its INT2 is dropped.
                seekCycles = static_cast<int>(seekPEndCycle - currentCycle);
                const uint64_t due = seekPEndCycle;
                interruptQueue.erase(std::remove_if(interruptQueue.begin(), interruptQueue.end(),
                    [due](const PendingInterrupt& i) { return i.interruptFlag == 0x02 && i.dueCycle == due; }),
                    interruptQueue.end());
                currentReadLogicalBlockAddress = seekTargetLogicalBlockAddress; // exactly the target, no undershoot
                tookOverSeekP = true;
            }
            seekPEndCycle = 0;
            if (setLocationPending) {
                seekCycles = calculateSeekCycles(currentReadLogicalBlockAddress, seekTargetLogicalBlockAddress);
                currentReadLogicalBlockAddress = seekTargetLogicalBlockAddress;
                setLocationPending = false;
            }

            beginDriveMovement(seekCycles, seekCycles > 0 ? READ_SETTLE_CYCLES : DRIVE_SETTLE_CYCLES);

            if (queueFailedSeekIfAny(currentReadLogicalBlockAddress, true, seekCycles, defaultHardwareStatus)) {
                isReading = false;
                isPlayingAudio = false;
                break;
            }

            // a successful read never spends more than 1.9 s seeking
            const int maxReadSeekCycles = static_cast<int>(1.9 * Hardware::CPU_CLOCK_SPEED_HERTZ);
            if (seekCycles > maxReadSeekCycles) {
                seekCycles = maxReadSeekCycles;
                seekEndCycle = currentCycle + seekCycles;   // beginDriveMovement already set it from the uncapped value
            }

            isReading = true;
            isPlayingAudio = false;
            readCycleTimer = calculateReadDelayCycles() + seekCycles;

            /// @todo (accuracy): No disc must give INT5(stat|1, 80h).
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
            break;
        }
        case 0x07: { // MotorOn (Spin Up Drive Motor)
            /// @todo (accuracy): MotorOn does NOT pause reading/playing. No disc: INT5(stat, 80h).
            if (motorOn) {
                queueInterrupt(0x05, Hardware::DELAY_CDROM_ACK,
                    {static_cast<uint8_t>(defaultHardwareStatus | 0x01), 0x20});
                break;
            }

            motorOn = true;
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
            queueInterrupt(0x02, Hardware::DELAY_CDROM_MOTORON_SECOND_RESPONSE, {0x02});
            break;
        }
        case 0x08: { // Stop (Stop Drive Motor)
            const bool wasSpinning = motorOn;
            isReading = false;
            isPlayingAudio = false;
            motorOn = false;

            while (!dataQueue.empty()) {
                dataQueue.pop();
            }

            currentReadLogicalBlockAddress = 0;

            // The first response is the status without the Play/Read/Seek bits
            // (02h while spinning, 00h when already stopped); INT2 shows the motor off
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK,
                {static_cast<uint8_t>(defaultHardwareStatus & ~0xE0)});

            int stopDelay = Hardware::DELAY_CDROM_STOP_WHEN_STOPPED;

            if (wasSpinning) {
                stopDelay = isDoubleSpeed()
                    ? Hardware::DELAY_CDROM_STOP_DOUBLE_SPEED
                    : Hardware::DELAY_CDROM_STOP_SINGLE_SPEED;
            }

            queueInterrupt(0x02, stopDelay, {0x00});
            break;
        }        
        case 0x09: { // Pause (Pause Reading or Playing)
            bool wasReadingPreviously = isReading;
            isPlayingAudio = false;
            isReading = false;

            int secondResponseDelayTime = Hardware::DELAY_CDROM_PAUSE_WHEN_PAUSED;
            
            if (wasReadingPreviously) {
                secondResponseDelayTime = isDoubleSpeed() ? Hardware::DELAY_CDROM_PAUSE_DOUBLE_SPEED : Hardware::DELAY_CDROM_PAUSE_SINGLE_SPEED;
            }

            /// @todo (accuracy): Pause also fails with INT5(stat|1, 80h) during a seek phase and with no disc. No timing is documented for Pause while playing audio.
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
            queueInterrupt(0x02, secondResponseDelayTime, {0x02});
            break;
        }
        /// @todo (accuracy): an Init sent while a previous Init's second response is pending is silently dropped (no INT3, no INT5). The 0.70 s speed-change + seek-back penalty (L495-500) and Init clearing mute (L490) are not in psx-spx (it only says mode=20h, motor on, Standby, commands aborted).
        case 0x0A: { // Init (Initialize Drive State)
            interruptQueue.clear(); // Init aborts everything in flight, including responses still waiting to be delivered
            busyCommandCount = 0;
            operatingMode = 0x20;
            motorOn = true;
            headerValid = true; // quirk: GetlocL works right after a reset (cdlGetLocL test)
            isPlayingAudio = false;
            isAudioMuted = false;
            extendedArchitectureFrames.clear();
            extendedArchitecturePhase = 0;
            isReading = false;
            seekEndCycle = 0; 
            seekPEndCycle = 0;
            driveSettleEndCycle = 0;

            // Init resets the drive: a speed change (0.7 s) plus the head returning to the start of the disc.
            // Charged to the next seek or read, so the BIOS doesn't time out and re-send Init.
            pendingInitializationCycles = 0; // a penalty from an earlier Init that was never charged is replaced, not added to
            speedChangePending = false;
            int seekBackCycles = calculateSeekCycles(currentReadLogicalBlockAddress, 0);
            pendingInitializationCycles = static_cast<int>(0.70 * Hardware::CPU_CLOCK_SPEED_HERTZ) + seekBackCycles;
            currentReadLogicalBlockAddress = 0;

            // Init resets the status bits: the shell-open and SeekError flags are gone and don't show in its own response either
            shellOpenFlag = false;
            seekErrorFlag = false;
            queueInterrupt(0x03, Hardware::DELAY_CDROM_INIT_ACK, {static_cast<uint8_t>(defaultHardwareStatus & ~0x14)});
            queueInterrupt(0x02, Hardware::DELAY_CDROM_INIT_SECOND_RESPONSE, {0x02});
            break;
        }
        case 0x0B: { // Mute (Mute Audio Output)
            isAudioMuted = true;
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
            break;
        }
        case 0x0C: { // Demute (Unmute Audio Output)
            isAudioMuted = false;
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
            break;
        }
        case 0x0D: { // Setfilter (Set Extended Architecture Audio Filter)
            extendedArchitectureFilterFile = parameterQueue.front(); parameterQueue.pop();
            extendedArchitectureFilterChannel = parameterQueue.front(); parameterQueue.pop();

            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
            break;
        }
        /// @todo (unimplemented): Setmode bit 4 (Ignore: keeps previous sector size, ignores exact Setloc position, INT1 stat gets bit 3) and bit 0 (CDDA, needed for L346) aren't modelled.
        case 0x0E: { // Setmode (Set Drive Operating Mode)
            uint8_t newMode = parameterQueue.front();
            parameterQueue.pop();

            // Switching between single and double speed (bit 7) on an idle drive costs a one-time penalty
            if (((newMode ^ operatingMode) & 0x80) && !isReading) speedChangePending = true;

            operatingMode = newMode;

            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
            break;
        }
        case 0x0F: { // Getparam (Get Drive Operating Mode Parameters)
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus, operatingMode, 0x00, extendedArchitectureFilterFile, extendedArchitectureFilterChannel});
            break;
        }
        case 0x10: { // GetlocL (Get Logical Location Data Sector Header)
            /// @todo (accuracy): GetlocL also fails while a ReadN/ReadS seek is in progress and with no disc, and should report the NEWEST buffered sector (see "Sector Buffer VS GetlocL" tests).
            if (isPlayingAudio || !headerValid) {
                queueInterrupt(0x05, Hardware::DELAY_CDROM_ACK, {static_cast<uint8_t>(defaultHardwareStatus | 0x01), 0x80});
                break;
            }
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK , {
                sectorBuffer[12], sectorBuffer[13], sectorBuffer[14], sectorBuffer[15],  // MM SS FF mode
                sectorBuffer[16], sectorBuffer[17], sectorBuffer[18], sectorBuffer[19]   // file channel submode coding
            });
            break;
        }
        case 0x11: { // GetlocP
            uint32_t position = currentReadLogicalBlockAddress;
            uint8_t trackNumber = findTrackNumber(position);
            if (trackNumber == 0) trackNumber = 1;
            const auto* track = compactDisc.getTrack(trackNumber);
            uint32_t trackStart = track ? static_cast<uint32_t>(track->startLogicalBlockAddress) : 0;

            bool inPregap = position < trackStart;
            uint32_t relative = inPregap ? (trackStart - position) : (position - trackStart);
            uint32_t absolute = position + 150;

            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {
                decimalToBinaryCodedDecimal(trackNumber),
                decimalToBinaryCodedDecimal(inPregap ? 0 : 1),
                decimalToBinaryCodedDecimal(relative / (60 * 75)),
                decimalToBinaryCodedDecimal((relative / 75) % 60),
                decimalToBinaryCodedDecimal(relative % 75),
                decimalToBinaryCodedDecimal(absolute / (60 * 75)),
                decimalToBinaryCodedDecimal((absolute / 75) % 60),
                decimalToBinaryCodedDecimal(absolute % 75)
            });
            break;
        }
        case 0x12: { // Setsession (Set Active Disc Session)
            uint8_t targetSession = parameterQueue.front();
            parameterQueue.pop();
            
            if (targetSession == 0) {
                queueInterrupt(0x05, Hardware::DELAY_CDROM_ACK, {static_cast<uint8_t>(defaultHardwareStatus | 0x01), 0x10}); 
                break;
            }
            
            /// @todo (accuracy): only session 0 and "OK" are handled. Missing: on a non-multisession disc, session 02h+ must answer INT3(stat) then INT5(06h,40h) twice (drive then spins down); during active read/play the command returns error 80h; Play spin-up is aborted.
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
            queueInterrupt(0x02, Hardware::DELAY_CDROM_SETSESSION_SECOND_RESPONSE, {defaultHardwareStatus});
            break;
        }
        case 0x13: { // GetTN (Get Track Numbers First and Last)

            if (!compactDisc.isLoaded()) {
                queueInterrupt(0x05, Hardware::DELAY_CDROM_ACK, {static_cast<uint8_t>(defaultHardwareStatus | 0x01), 0x80}); // "cannot respond yet"
                break;
            }

            uint8_t firstTrackNumber = decimalToBinaryCodedDecimal(1);
            uint8_t lastTrackNumber = decimalToBinaryCodedDecimal(static_cast<uint8_t>(compactDisc.getTrackCount()));
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus, firstTrackNumber, lastTrackNumber});
            break;
        }
        case 0x14: { // GetTD (Get Track Duration or Start Address)

            uint8_t binaryCodedTrackNumber = parameterQueue.front();
            parameterQueue.pop();
            if (!isValidBinaryCodedDecimal(binaryCodedTrackNumber)) {
                queueInterrupt(0x05, Hardware::DELAY_CDROM_ACK, {static_cast<uint8_t>(defaultHardwareStatus | 0x01), 0x10});
                break;
            }
            uint8_t targetTrackNumber = binaryCodedDecimalToDecimal(binaryCodedTrackNumber);

            uint32_t absoluteTotalFrames = 0;
            if (targetTrackNumber == 0) {
                absoluteTotalFrames = compactDisc.getTotalSectors() + 150;
            } 
            else {
                const Disc::Track* trackReference = compactDisc.getTrack(targetTrackNumber);
                if (trackReference == nullptr) {
                    queueInterrupt(0x05, Hardware::DELAY_CDROM_ACK, {static_cast<uint8_t>(defaultHardwareStatus | 0x01), 0x10});
                    break;
                }
                absoluteTotalFrames = trackReference->startLogicalBlockAddress + 150;
            }

            uint32_t calculatedMinutes = absoluteTotalFrames / (60 * 75);
            uint32_t calculatedSeconds = (absoluteTotalFrames / 75) % 60;
            
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {
                defaultHardwareStatus, 
                decimalToBinaryCodedDecimal(static_cast<uint8_t>(calculatedMinutes)), 
                decimalToBinaryCodedDecimal(static_cast<uint8_t>(calculatedSeconds))
            });
            break;
        }
        case 0x15: { // SeekL (Seek to Logical Data Sector)
            int seekCycles = calculateSeekCycles(currentReadLogicalBlockAddress, seekTargetLogicalBlockAddress);
            currentReadLogicalBlockAddress = seekTargetLogicalBlockAddress;
            headerValid = false;
            setLocationPending = false;
            isReading = false;
            isPlayingAudio = false;

            beginDriveMovement(seekCycles);

            if (queueFailedSeekIfAny(seekTargetLogicalBlockAddress, true, seekCycles, defaultHardwareStatus)) break; // data seek: audio tracks and the end of the disc fail
            /// @todo (accuracy): the Seek bit (42h) shows in the status while the seek is in progress (cdlSeekP2to85AndDelayedNop); the first response is plain 02h.
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
            queueInterrupt(0x02, seekCycles, {0x02});
            break;
        }
        case 0x16: { // SeekP (Seek to Physical Audio Track)
            int seekCycles = calculateSeekCycles(currentReadLogicalBlockAddress, seekTargetLogicalBlockAddress);
            const uint32_t undershoot = isDoubleSpeed() ? 3 : 5; // simplePlayingUntilEndDoubleTime needs at least N-3 (the doc says N-2..N)
            currentReadLogicalBlockAddress = seekTargetLogicalBlockAddress >= undershoot ? seekTargetLogicalBlockAddress - undershoot : 0;
            headerValid = false;
            setLocationPending = false;
            isReading = false;
            isPlayingAudio = false;

            beginDriveMovement(seekCycles);

            if (queueFailedSeekIfAny(seekTargetLogicalBlockAddress, false, seekCycles, defaultHardwareStatus)) break; // only the end of the disc fails
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
            queueInterrupt(0x02, seekCycles, {0x02});
            seekPEndCycle = lastCommandInterruptDue;
            break;
        }
        case 0x19: { // Test (Execute Internal Drive Tests)
            if (parameterQueue.empty()) { // no subfunction byte
                queueInterrupt(0x05, Hardware::DELAY_CDROM_ACK, {static_cast<uint8_t>(defaultHardwareStatus | 0x01), 0x20});
                break;
            }
            uint8_t subCommand = parameterQueue.front(); parameterQueue.pop();
            /// @todo (unimplemented): the report is vC0 (94h,09h,19h,C0h), which has no 22h-25h; those answer INT5(stat|1, 10h) like every unknown sub. Missing: 21h drive switches (bit0 POS0, bit1 DOOR), 25h decoder chip, the 00h-03h/10h-18h motor/lens tests, 50h/51h, 60h, 71h-76h. A vC2 console (97h,01h,10h,C2h) would add 22h "for U/C" and the chip strings.
            if (subCommand == 0x20 && parameterQueue.empty()) {
                queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {0x94, 0x09, 0x19, 0xC0});
            }
            else if (subCommand == 0x20) { // 20h takes no further parameters
                queueInterrupt(0x05, Hardware::DELAY_CDROM_ACK, {static_cast<uint8_t>(defaultHardwareStatus | 0x01), 0x20});
            }
            else if (subCommand == 0x04) { // Reset SCEx counters, the counters aren't modelled yet
				queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
			}
            else if (subCommand == 0x05) { // Get SCEx counters: the head is never in the Lead-In, so a stock drive has seen no SCEx strings
				queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {0x00, 0x00});
			}
            else {
				std::cout << "CDROM: unimplemented Test subfunction 0x" << std::hex << static_cast<int>(subCommand) << std::dec << "\n";
				queueInterrupt(0x05, Hardware::DELAY_CDROM_ACK, {static_cast<uint8_t>(defaultHardwareStatus | 0x01), 0x10});
			}
            break;
        }
        case 0x1A: { // GetID (Get Disc Identification and Authenticate)
            if (!compactDisc.isLoaded()) {
				queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
				queueInterrupt(0x05, Hardware::DELAY_CDROM_GETID_SECOND_RESPONSE, {0x08, 0x40, 0, 0, 0, 0, 0, 0});
			}
            else {
                queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
                /// @todo (unimplemented): only "licensed Mode2 disc" is produced. Missing: Audio disc INT5(0Ah,90h,...), unlicensed discs INT5(0Ah,80h,...), door-open/spin-up INT5(...,80h), and stat bit 3 (IdError) mirroring the denied flag. Disc::Track::type is available for the audio case.
                // Region free on purpose: the region reported is the console's, not the disc's, so every disc passes the BIOS check.
                queueInterrupt(0x02, Hardware::DELAY_CDROM_GETID_SECOND_RESPONSE, {0x02, 0x00, 0x20, 0x00, 'S', 'C', 'E', consoleRegionLetter});
            }
            break;
        }
        case 0x1B: { // ReadS (Read Data Sectors Without Retry)
            while (!dataQueue.empty()) {
                dataQueue.pop();
            }

            int seekCycles = 0;
            bool tookOverSeekP = false;
            if (seekPEndCycle != 0 && currentCycle < seekPEndCycle) {
                // The read takes over: the seek never completes and its INT2 is dropped.
                seekCycles = static_cast<int>(seekPEndCycle - currentCycle);
                const uint64_t due = seekPEndCycle;
                interruptQueue.erase(std::remove_if(interruptQueue.begin(), interruptQueue.end(),
                    [due](const PendingInterrupt& i) { return i.interruptFlag == 0x02 && i.dueCycle == due; }),
                    interruptQueue.end());
                currentReadLogicalBlockAddress = seekTargetLogicalBlockAddress; // exactly the target, no undershoot
                tookOverSeekP = true;
            }
            seekPEndCycle = 0;
            if (setLocationPending) {
                seekCycles = calculateSeekCycles(currentReadLogicalBlockAddress, seekTargetLogicalBlockAddress);
                currentReadLogicalBlockAddress = seekTargetLogicalBlockAddress;
                setLocationPending = false;
            }

            beginDriveMovement(seekCycles, seekCycles > 0 ? READ_SETTLE_CYCLES : DRIVE_SETTLE_CYCLES);

            if (queueFailedSeekIfAny(currentReadLogicalBlockAddress, true, seekCycles, defaultHardwareStatus)) {
                isReading = false;
                isPlayingAudio = false;
                break;
            }

            // a successful read never spends more than 1.9 s seeking
            const int maxReadSeekCycles = static_cast<int>(1.9 * Hardware::CPU_CLOCK_SPEED_HERTZ);
            if (seekCycles > maxReadSeekCycles) {
                seekCycles = maxReadSeekCycles;
                seekEndCycle = currentCycle + seekCycles;   // beginDriveMovement already set it from the uncapped value
            }

            isReading = true;
            isPlayingAudio = false;
            readCycleTimer = calculateReadDelayCycles() + seekCycles;

            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus}); 
            break;
        }
        case 0x1C: { // Reset
            /// @todo (accuracy): after Reset the drive is unresponsive for ~1/8 s; commands are answered immediately here. Not supported on vC0.
            // INT3 only. The drive restarts: default mode, head home, and the shell-open bit set until a Getstat clears it (cdlResetMode)
            operatingMode = 0x20;
            isReading = false;
            isPlayingAudio = false;
            isAudioMuted = false;
            extendedArchitectureFrames.clear();
            extendedArchitecturePhase = 0;
            setLocationPending = false;
            headerValid = true;
            currentReadLogicalBlockAddress = 0;
            shellOpenFlag = true;
            seekEndCycle = 0;
            seekPEndCycle = 0;
            driveSettleEndCycle = 0;
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus}); // the status from before the reset
            break;
        }
        case 0x1E: { // ReadTOC (Read Table of Contents)
            /// @todo (timing): ReadTOC's first response is "late" (similar to Init, ~DELAY_CDROM_INIT_ACK); this uses DELAY_CDROM_ACK. Not supported on vC0.
            queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {defaultHardwareStatus});
            queueInterrupt(0x02, Hardware::DELAY_CDROM_READTOC_SECOND_RESPONSE, {defaultHardwareStatus});
            break;
        }
        default: {
            /// @todo (unimplemented): 00h Sync, 1Ch Reset (INT3, then software needs ~1/8 s), 1Dh GetQ, 1Fh VideoCD (SCPH-5903 only), 50h-57h Unlock/Lock (still INT5 stat|1,40h but change lock state), 58h-5Fh (crash the HC05, no response). Invalid commands answer INT5(stat|1, 40h) (tests: invalid0, invalidUnused); psx-spx's "11h" is just the stat of a console that was measured with the lid open.
            std::cout << "WARNING: CDROM: Unhandled command 0x" << std::hex << std::uppercase << std::setfill('0') << std::setw(2) << (int)command << std::dec << "\n";
            queueInterrupt(0x05, Hardware::DELAY_CDROM_ACK, {static_cast<uint8_t>(defaultHardwareStatus | 0x01), 0x40});
            break;
        }
    }

    while (!parameterQueue.empty()) {
        parameterQueue.pop();
    }
}

/// @todo (timing): psx-spx says seek timings are unknown, so these breakpoints and the 0.6 s speed-change / 0.7 s Init penalties are heuristics, not doc values.
bool CDROM::queueFailedSeekIfAny(uint32_t targetLogicalBlockAddress, bool isDataSeek, int seekCycles, uint8_t statusBeforeCommand) {
    if (!compactDisc.isLoaded()) return false;

    const double clock = Hardware::CPU_CLOCK_SPEED_HERTZ;
    uint8_t errorCode = 0;
    int failureDelay = 0;

    if (targetLogicalBlockAddress >= compactDisc.getTotalSectors()) {
        // Past the end of the disc: the drive gives up quickly, roughly the seek plus a small retry (SeekL/SeekP 85:00:00: 500-650 ms, ReadN 600+ ms)
        errorCode = 0x10;
        failureDelay = std::max(seekCycles, static_cast<int>(0.55 * clock)) + static_cast<int>(0.10 * clock);
    }
    else if (isDataSeek && (operatingMode & 0x01) == 0) {
        // Data seeks and reads onto an audio track keep retrying to find a data header for about 4 seconds (cdlSeekL2to71, cdlReadNInAudio)
        const Disc::Track* track = compactDisc.getTrack(findTrackNumber(targetLogicalBlockAddress));
        if (track == nullptr || track->type != Disc::TrackType::Audio) return false;
        errorCode = 0x04;
        failureDelay = seekCycles + static_cast<int>(4.0 * clock);
    }
    else {
        return false;
    }

    seekEndCycle = currentCycle + failureDelay;

    /// @todo (accuracy): the retry time varies on hardware; these are the lower bounds the tests accept plus a little.
    queueInterrupt(0x03, Hardware::DELAY_CDROM_ACK, {statusBeforeCommand});
    queueInterrupt(0x05, failureDelay, {0x06, errorCode}, true); // 06h = motor on + SeekError
    return true;
}


int CDROM::calculateSeekCycles(uint32_t fromLogicalBlockAddress, uint32_t toLogicalBlockAddress) {
    const int initializationExtraCycles = pendingInitializationCycles;
    pendingInitializationCycles = 0;

    uint32_t distance = fromLogicalBlockAddress > toLogicalBlockAddress 
        ? fromLogicalBlockAddress - toLogicalBlockAddress 
        : toLogicalBlockAddress - fromLogicalBlockAddress;
        
    double seconds;

    if (distance < 32) {
        seconds = 0.0139 + (distance > 2 ? (distance - 2) / 150.0 : 0.0);
    }     
    else if (distance < 300) {
        seconds = 0.051;
    }
    else if (distance < 3000) {
        seconds = 0.100;
    }
    else {
        seconds = 0.328 + distance * 0.0000023; // 71:00:00 from the start of the disc must take over a full second (cdlSeekP2to71)
    } 

    int cycles = static_cast<int>(seconds * Hardware::CPU_CLOCK_SPEED_HERTZ) + initializationExtraCycles;
    
    if (speedChangePending) { 
        cycles += static_cast<int>(0.6 * Hardware::CPU_CLOCK_SPEED_HERTZ); 
        speedChangePending = false; 
    }
    
    return cycles;
}


uint8_t CDROM::findTrackNumber(uint32_t logicalBlockAddress) {
    uint8_t foundTrackNumber = 0;
    for (uint8_t trackNumber = 1; trackNumber <= 99; trackNumber++) {
        const auto* track = compactDisc.getTrack(trackNumber);
        if (track == nullptr) break;
        if (static_cast<uint32_t>(track->pregapStartLogicalBlockAddress) <= logicalBlockAddress) foundTrackNumber = trackNumber;
    }
    return foundTrackNumber;
}


void CDROM::beginDriveMovement(int seekCycles, uint64_t settleCycles) {
    driveSettleEndCycle = currentCycle + settleCycles;
    seekEndCycle = currentCycle + seekCycles;
}


uint16_t CDROM::calculateSectorPeak() const {
	int32_t peakLevel = 0;
	for (uint32_t byteIndex = 0; byteIndex < sizeof(compactDiscDigitalAudioBuffer); byteIndex += 2) {
		const int32_t sampleLevel = std::abs(static_cast<int16_t>(compactDiscDigitalAudioBuffer[byteIndex] | (compactDiscDigitalAudioBuffer[byteIndex + 1] << 8)));
		if (sampleLevel > peakLevel) peakLevel = sampleLevel;
	}
	return static_cast<uint16_t>(peakLevel > 0x7FFF ? 0x7FFF : peakLevel);
}
