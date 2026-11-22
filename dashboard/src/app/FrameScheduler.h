#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>

// Decides whether the main loop draws a frame, or sleeps until something happens.
//
// With nothing moving on screen there is nothing new to draw, so a frame is only drawn for one of these reasons:
//   - an event came in that can change what is on screen (a button, a window resize, a controller plugged in...)
//   - a timer ran out (the controller widget's refresh, an icon's next frame, the PS button's hold time)
//   - something on screen is still moving (an animation), and then one more frame after it stops: the update that finishes a movement
//     can come after that frame's drawing, so the last picture would otherwise be left a hair short of where things ended up
//   - the game is running, which draws every frame (the emulator and the audio queue pace it, not this)
//
// It is only the bookkeeping. It knows nothing about SDL or the screen: the app tells it what happened and asks what to do.
class FrameScheduler {
public:
	// True when the loop must not wait for an event, because a frame is already due.
	bool mustStep(bool gameRunning) const { return gameRunning || m_stepNext; }

	// The time step the animations get for a frame, in seconds. realSeconds is what the clock says passed since the last frame,
	// frameSeconds is how long one frame lasts on the display (1/120 on a ProMotion screen).
	//
	// It is one display frame, give or take, instead of the real time. Just after the app wakes, the display is still ramping up and
	// the first few frames don't come out evenly: two can be handed over back to back, then one arrives late. Animations that follow the
	// real time then jump, stall, and jump again, which shows most in the first movement after a rest. The picture appears at the
	// display's pace whatever the clock says, so moving by one display frame per frame is the smooth thing to do.
	// The real time still counts when it is long (a frame that took longer than that really did take that long), but only up to twice a
	// frame: a stall must not make anything jump either.
	static float animationDelta(float realSeconds, float frameSeconds) {
		return std::clamp(realSeconds, frameSeconds, frameSeconds * 2.0f);
	}

	// The loop is about to sleep. The time asleep is not animation time (see takeSlept).
	void noteSlept() { m_slept = true; }

	// True if the loop has slept since the last frame. The caller then gives that frame one ordinary frame's time step instead of the
	// real gap, so an animation that starts after a long sleep starts gently instead of jumping to its end.
	bool takeSlept() {
		const bool slept = m_slept;
		m_slept = false;
		return slept;
	}

	// Why a frame should be drawn now, or nullptr to go back to waiting.
	// wakeReason is what the events and timers found (nullptr if nothing). detail says more about the reason, when there is more.
	// The reasons are names for what woke the loop; only whether there is one decides anything.
	const char* decide(bool gameRunning, const char* wakeReason, const char*& detail) const {
		detail = nullptr;
		if (gameRunning) return "game";
		if (wakeReason) return wakeReason;
		if (m_stepNext) {
			detail = m_detail;
			return m_reason;
		}
		return nullptr;
	}

	// Call after every frame step.
	//   wasGameRunning: the step was a running game's (every frame is drawn then)
	//   drew:           the frame was actually drawn (it isn't when the window is minimized, for instance)
	//   animating:      what is still moving after the step (nullptr when nothing is), for the reason text
	void frameFinished(bool wasGameRunning, bool drew, const char* animating, uint64_t nowNs) {
		if (wasGameRunning) {
			// The game stopped being the one on screen during this step (a fade reached black, the control center opened, a crash).
			// Whatever is on screen now hasn't been drawn yet.
			m_stepNext = true;
			m_reason = "handoff";
			m_detail = nullptr;
			m_wasAnimating = false;
			m_retryAtNs = 0;
			return;
		}

		if (!drew) {
			// Nothing could be drawn to. Trying again right away would spin the CPU, so try again in a moment.
			m_stepNext = false;
			m_wasAnimating = false;
			m_retryAtNs = nowNs + retryDelayNs;
			return;
		}

		m_retryAtNs = 0;
		m_stepNext = animating != nullptr || m_wasAnimating;
		m_reason = animating ? "animating" : "settle";
		m_detail = animating;
		m_wasAnimating = animating != nullptr;
	}

	// Seconds until the next try at drawing, after a frame couldn't be drawn. Infinity when there is nothing to retry.
	float secondsUntilRetry(uint64_t nowNs) const {
		if (m_retryAtNs == 0) return std::numeric_limits<float>::infinity();
		return m_retryAtNs > nowNs ? static_cast<float>(m_retryAtNs - nowNs) / 1.0e9f : 0.0f;
	}

private:
	static constexpr uint64_t retryDelayNs = 100'000'000; // 100 ms

	bool m_stepNext = true;            // the very first frame is always drawn
	bool m_wasAnimating = false;
	bool m_slept = false;
	const char* m_reason = "start";
	const char* m_detail = nullptr;
	uint64_t m_retryAtNs = 0;
};
