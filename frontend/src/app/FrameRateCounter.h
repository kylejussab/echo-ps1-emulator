#pragma once

#include <SDL3/SDL.h>

// Counts how often something happens and works out the rate over the last second.
class FrameRateCounter {
public:
	// Call once each time the thing happens. Returns true when a new rate was just worked out (about once a second).
	bool tick() {
		const Uint64 nowNanoseconds = SDL_GetTicksNS();

		// The first tick only starts the clock
		if (m_windowStartNanoseconds == 0) {
			m_windowStartNanoseconds = nowNanoseconds;
			return false;
		}

		m_windowTicks++;

		const double windowSeconds = static_cast<double>(nowNanoseconds - m_windowStartNanoseconds) / 1.0e9;
		if (windowSeconds < 1.0) return false;

		m_ticksPerSecond = m_windowTicks / windowSeconds;
		m_windowStartNanoseconds = nowNanoseconds;
		m_windowTicks = 0;
		return true;
	}

	// Forgets everything, for when the counting is interrupted (a pause, a new game)
	void reset() {
		m_windowStartNanoseconds = 0;
		m_windowTicks = 0;
		m_ticksPerSecond = 0.0;
	}

	// The rate over the last full second, or 0 before the first second has passed
	double ticksPerSecond() const { return m_ticksPerSecond; }

private:
	Uint64 m_windowStartNanoseconds = 0;
	int m_windowTicks = 0;
	double m_ticksPerSecond = 0.0;
};