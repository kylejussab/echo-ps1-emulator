#pragma once

#include <SDL3/SDL.h>
#include <functional>
#include <utility>

// The PS button (SDL calls it the Guide button), and F1 as a stand-in for controllers (or macOS) that don't deliver it.
//
// A tap and a hold do different things, so nothing is reported on the press itself:
//   - a tap is reported on the release
//   - a hold is reported from update() while the button is still down, like on a PS5, rather than waiting for the release
class GuideButton {
public:
	using Callback = std::function<void()>;

	void setOnTap(Callback callback) { m_onTap = std::move(callback); }
	void setOnHold(Callback callback) { m_onHold = std::move(callback); }

	// Feed every SDL event through this. Returns true when the event was the PS button (or F1).
	// That event belongs to Echo and must not go anywhere else: not to the emulated controller and not to the dashboard navigation.
	// Both the press and the release are swallowed.
	bool handleEvent(const SDL_Event& event);

	// Call every pass of the main loop, so a hold fires on time. Returns true when it just fired.
	bool update();

	// Seconds until a hold would fire (0 if it is due). Infinity when the button isn't down, or the hold already fired.
	float secondsUntilHold() const;

private:
	void pressed(SDL_JoystickID source);
	void released(SDL_JoystickID source);

	bool m_held = false;
	bool m_holdFired = false;
	SDL_JoystickID m_source = 0;
	Uint64 m_pressedNs = 0;

	Callback m_onTap;
	Callback m_onHold;
};
