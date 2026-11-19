#include "input/GuideButton.h"

// Holding the button this long is a hold. A shorter press is a tap.
static constexpr Uint64 holdNs = 500 * SDL_NS_PER_MS;

// The keyboard has no joystick id, and SDL never hands out 0 for a real gamepad
static constexpr SDL_JoystickID keyboardSource = 0;

static bool isGuideButtonEvent(const SDL_Event& event) {
	return (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || event.type == SDL_EVENT_GAMEPAD_BUTTON_UP) && event.gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE;
}


bool GuideButton::handleEvent(const SDL_Event& event) {
	if (isGuideButtonEvent(event)) {
		if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) pressed(event.gbutton.which);
		else released(event.gbutton.which);
		return true;
	}

	// F1 does what the PS button does
	if ((event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) && event.key.key == SDLK_F1) {
		if (event.type == SDL_EVENT_KEY_DOWN) { if (!event.key.repeat) pressed(keyboardSource); }
		else released(keyboardSource);
		return true;
	}

	// A controller that is unplugged while its PS button is down never sends the release.
	// This event is not the PS button's, so it is not swallowed.
	if (event.type == SDL_EVENT_GAMEPAD_REMOVED && m_held && event.gdevice.which == m_source) m_held = false;

	return false;
}


void GuideButton::update() {
	if (!m_held || m_holdFired) return;
	if (SDL_GetTicksNS() - m_pressedNs < holdNs) return;

	m_holdFired = true;
	if (m_onHold) m_onHold();
}


void GuideButton::pressed(SDL_JoystickID source) {
	if (m_held) return; // a second controller's PS button while the first is down

	m_held = true;
	m_holdFired = false;
	m_source = source;
	m_pressedNs = SDL_GetTicksNS();
}


void GuideButton::released(SDL_JoystickID source) {
	if (!m_held || source != m_source) return;
	m_held = false;

	// Released before the hold time: a tap. (After the hold time the hold already did its thing.)
	if (!m_holdFired && m_onTap) m_onTap();
}
