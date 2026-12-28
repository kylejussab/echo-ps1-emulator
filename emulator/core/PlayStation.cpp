#include "Constants.h"
#include "PlayStation.h"


PlayStation::PlayStation(const EnhancementSettings& enhancementSettings) : bus(enhancementSettings), cpu(&bus, enhancementSettings) {}


bool PlayStation::powerOn(const std::string& biosPath, const std::string& cuePath) {
    if (!bus.loadBIOS(biosPath)) {
        return false;
    }

    if (!cuePath.empty()) {
        bus.getCDROM().mount(cuePath);
    }
    
    return true;
}


void PlayStation::runFrame() {
	const auto startingFrameCount = bus.getTotalFrames();
	while (bus.getTotalFrames() == startingFrameCount) {
		cpu.step();
	}
}


void PlayStation::setController(int port, SDL_JoystickID joystickId) {
    if (port < 0 || port >= controllerPortCount) return;
    bus.getSIO0().getController(port).setHostController(joystickId);
}


void PlayStation::drainAudio(std::vector<int16_t>& output) {
    bus.getSPU().drainOutput(output);
}


DisplayFrame PlayStation::getDisplayFrame() {
    return videoOutput.capture(bus.getGPU());
}


MemoryCard& PlayStation::getMemoryCard(int slot) {
	return bus.getSIO0().getMemoryCard(slot);
}


double PlayStation::getFramesPerSecond() {
    const int cyclesPerFrame = bus.getGPU().isPalMode() ? Hardware::CYCLES_PER_FRAME_PAL : Hardware::CYCLES_PER_FRAME;
    return Hardware::CPU_CLOCK_SPEED_HERTZ / cyclesPerFrame;
}