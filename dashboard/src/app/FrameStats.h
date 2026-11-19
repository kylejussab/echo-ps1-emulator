#pragma once

#include <SDL3/SDL.h>
#include <iostream>
#include <map>
#include <string>

// A debug counter that answers "how many frames is Echo drawing, and who is drawing them?"
// It does nothing unless the environment variable ECHO_FRAME_STATS is set (to anything but 0):
//
//     ECHO_FRAME_STATS=1 ./Echo
//
// About once a second it prints how many frames were drawn since the last line, split by the screen that drew them, for example:
//
//     Echo: 60 frames in 1001 ms (dashboard 60)
class FrameStats {
public:
	FrameStats() {
		const char* value = SDL_getenv("ECHO_FRAME_STATS");
		m_enabled = value && value[0] != '\0' && value[0] != '0';
	}

	// Call once for every frame that is actually drawn. `source` names the screen that drew it.
	void frameDrawn(const char* source) {
		if (!m_enabled) return;

		const Uint64 nowNs = SDL_GetTicksNS();
		if (m_windowStartNs == 0) m_windowStartNs = nowNs;

		++m_total;
		++m_perSource[source];

		const Uint64 windowNs = nowNs - m_windowStartNs;
		if (windowNs < SDL_NS_PER_SECOND) return;

		std::cout << "Echo: " << m_total << " frames in " << (windowNs / SDL_NS_PER_MS) << " ms (";
		bool first = true;
		for (const auto& [name, count] : m_perSource) {
			if (!first) std::cout << ", ";
			std::cout << name << " " << count;
			first = false;
		}
		std::cout << ")" << std::endl;

		m_windowStartNs = nowNs;
		m_total = 0;
		m_perSource.clear();
	}

private:
	bool m_enabled = false;
	Uint64 m_windowStartNs = 0;
	int m_total = 0;
	std::map<std::string, int> m_perSource;
};
