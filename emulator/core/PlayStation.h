#pragma once

#include <string>
#include <vector>
#include <SDL3/SDL.h>
#include "Bus.h"
#include "VideoOutput.h"
#include "../cpu/CPU.h"

/// @brief The emulated console and nothing else: no window, no renderer, no audio device, no event loop, no frame pacing.
/// A host (the standalone window today, the dashboard later) drives it one frame at a time and decides what to do with the picture and sound.
class PlayStation {
public:
    explicit PlayStation(const EnhancementSettings& enhancementSettings = EnhancementSettings{});


    /// @brief Loads the BIOS and optionally mounts a disc.
    /// @param biosPath The filesystem path to the PS1 BIOS binary (e.g., SCPH1001.BIN).
    /// @param cuePath The filesystem path to the disc's .cue file, or empty for no disc.
    /// @return True if the BIOS loaded (and the disc mounted, if given), false otherwise.
    bool powerOn(const std::string& biosPath, const std::string& cuePath = "");


    /// @brief Runs one frame's worth of CPU work. Nothing else: no events, no drawing, no waiting.
    void runFrame();


    /// @brief The number of controller ports on the console.
    static constexpr int controllerPortCount = SIO0::portCount;


    /// @brief Chooses which host gamepad feeds a controller port. The host decides who is player 1 and 2, so call this again whenever that changes (a gamepad plugged in or out).
    /// @param port 0 for port 1, 1 for port 2. Anything else is ignored.
    /// @param joystickId The SDL joystick id of the gamepad, or 0 for none.
    void setController(int port, SDL_JoystickID joystickId);


    /// @brief Collects the audio the SPU produced since the last call.
    /// @param output Receives interleaved stereo 16-bit samples at 44100 Hz. The host owns this buffer and reuses it each frame.
    void drainAudio(std::vector<int16_t>& output);


    /// @brief Describes the picture for the current frame. Call after runFrame().
    /// @return The frame description. Its pixel pointer stays valid until the next call to this or to runFrame().
    DisplayFrame getDisplayFrame();


    /// @brief The memory card in a slot. The host loads a card image into it before the first runFrame() and watches it for unsaved changes.
    /// @param slot 0 for slot 1 (the default), 1 for slot 2.
    /// @return A reference to the card. It stays valid for the life of the console.
    MemoryCard& getMemoryCard(int slot = 0);


    /// @brief The controller on a port, for the host to read and change its mode.
    /// @param port 0 for port 1 (the default), 1 for port 2.
    DualShock& getController(int port = 0) { return bus.getSIO0().getController(port); }


    /// @brief Memory for the achievement runtime, with no side effects. See Bus::peekAchievementMemory.
    uint32_t peekAchievementMemory(uint32_t address, uint8_t* destination, uint32_t byteCount) const { return bus.peekAchievementMemory(address, destination, byteCount); }


    /// @brief True once fast boot has reached the point where the BIOS would run its shell. Only ever true when fast boot is on.
    bool hasReachedShell() const { return cpu.hasReachedShell(); }

    /// @brief Whether the display is on and shows something other than black. Call after runFrame().
    bool displayShowsPicture() { return bus.getGPU().displayShowsPicture(); }


    /// @brief How many times the game has addressed the memory card in a slot (even an empty one). The host watches it change to see which slots the game is using.
    uint32_t memoryCardTransactionCount(int slot) { return bus.getSIO0().memoryCardTransactionCount(slot); }

    
    /// @brief The frame rate of the video mode the game is currently using (about 59.82 NTSC, 49.76 PAL). Call after runFrame(), the host should pace on this instead of a fixed 60.
    double getFramesPerSecond();

private:
    // Emulated Hardware
    Bus bus;
    CPU cpu;
    VideoOutput videoOutput;
};