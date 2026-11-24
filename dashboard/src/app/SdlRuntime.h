#pragma once

// SDL and SDL_ttf, brought up and taken down together.
//
// Everything in the app that uses SDL (the window, the GPU, the audio, the controllers, the fonts) has to be gone before SDL shuts down.
// So App declares this as its first member: members are destroyed in reverse order, which makes this the last thing to go, and the
// shutdown can't run too early however the other members are arranged.
class SdlRuntime {
public:
	SdlRuntime() = default;
	~SdlRuntime();

	SdlRuntime(const SdlRuntime&) = delete;
	SdlRuntime& operator=(const SdlRuntime&) = delete;

	// Starts SDL_ttf and SDL (video and gamepads). Prints the reason and returns false if either can't start.
	// Whatever did start is shut down by the destructor, and nothing else is.
	bool initialize();

private:
	bool m_ttfStarted = false;
	bool m_sdlStarted = false;
};
