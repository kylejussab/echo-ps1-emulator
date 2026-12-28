#include "input/ControllerInput.h"
#include <iostream>
#include <algorithm>

namespace {
// Returns -1, 0 or 1, with hysteresis between the press and release thresholds
int updateDirection(int current, Sint16 value, Sint16 press, Sint16 release) {
	if (current == 0) {
		if (value <= -press) return -1;
		if (value >= press) return 1;
		return 0;
	}
	if (current < 0) return value <= -release ? -1 : 0;
	return value >= release ? 1 : 0;
}

bool isDirection(NavInput input) {
	return input == NavInput::Up || input == NavInput::Down ||
	       input == NavInput::Left || input == NavInput::Right;
}

void readBattery(SDL_Gamepad* pad, int& percent, bool& charging) {
	int raw = -1;
	const SDL_PowerState state = SDL_GetGamepadPowerInfo(pad, &raw);

	if (state == SDL_POWERSTATE_NO_BATTERY || state == SDL_POWERSTATE_ERROR) {
		percent = -1;
		charging = false;
		return;
	}

	if (state == SDL_POWERSTATE_CHARGED && raw < 0) raw = 100; // full, but no number reported
	percent = raw;
	charging = (state == SDL_POWERSTATE_CHARGING);
}

// SDL sends the Switch Pro controller's Home LED command whenever its hint changes value. The first send, while the controller is still
// being opened, can be missed, so after opening change the hint between two spellings of "full brightness" to send it again.
void resendSwitchHomeLED() {
	static bool alternate = false;
	alternate = !alternate;
	SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_SWITCH_HOME_LED, alternate ? "1.0" : "1");
}

} // namespace

ControllerInput::~ControllerInput() {
	close();
}

NavInput ControllerInput::handleEvent(const SDL_Event& event) {
	switch (event.type) {
	case SDL_EVENT_GAMEPAD_ADDED:
		open(event.gdevice.which);
		break;

	case SDL_EVENT_GAMEPAD_REMOVED:
		removePad(event.gdevice.which);
		break;

	case SDL_EVENT_JOYSTICK_BATTERY_UPDATED:
		for (Pad& pad : pads) {
			if (pad.id == event.jbattery.which) {
				if (pad.connectPending) {
					pad.connectPending = false;
					int percent = -1;
					bool charging = false;
					readBattery(pad.handle, percent, charging);
					notify(ControllerNotice::Type::Connected, pad.slot, percent);
				}
				checkBattery(pad);
				break;
			}
		}
		break;
		

	case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
		if (gamepad && event.gbutton.which == gamepadId) {
			const NavInput input = handleButton(event.gbutton.button);
			return isDirection(input) ? press(input) : input;
		}
		break;

	case SDL_EVENT_GAMEPAD_BUTTON_UP:
		if (gamepad && event.gbutton.which == gamepadId) {
			release(handleButton(event.gbutton.button));
		}
		break;

	case SDL_EVENT_GAMEPAD_AXIS_MOTION:
		if (gamepad && event.gaxis.which == gamepadId) return handleStickAxis(event.gaxis.axis, event.gaxis.value);
		break;
    
	default:
		break;
	}

	return NavInput::None;
}

// Closes every controller. App calls this before SDL_Quit().
void ControllerInput::close() {
	if (!pads.empty()) {
		SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_SWITCH_HOME_LED, "0"); // Home LED off
		SDL_Delay(50); // let the commands go out before the handles close
	}

	for (Pad& pad : pads) SDL_CloseGamepad(pad.handle);
	pads.clear();

	gamepad = nullptr;
	gamepadId = 0;
	stickX = stickY = 0;
	held = NavInput::None;
}


void ControllerInput::open(SDL_JoystickID id) {
	if (static_cast<int>(pads.size()) >= maxControllers) return;
	for (const Pad& pad : pads) if (pad.id == id) return; // already open

	// SDL leaves the Switch Pro controller's Home button LED alone unless asked, so ask for it on
	SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_SWITCH_HOME_LED, "1");

	SDL_Gamepad* handle = SDL_OpenGamepad(id);
	if (!handle) {
		std::cout << "Failed to open gamepad: " << SDL_GetError() << std::endl;
		return;
	}

	// Lowest slot not in use, so player 2 stays player 2 when player 1 unplugs
	int slot = 1;
	while (std::any_of(pads.begin(), pads.end(), [slot](const Pad& pad) { return pad.slot == slot; })) ++slot;

	pads.push_back({ handle, id, slot });

	// Controllers with player lights (DualSense, Switch Pro and others) show their number. SDL picks its own on connect, so tell it ours.
	SDL_SetGamepadPlayerIndex(handle, slot - 1);
	resendSwitchHomeLED();

	const char* name = SDL_GetGamepadName(handle);
	std::cout << "DUALSHOCK: Controller Connected as Player " << slot << " (" << (name ? name : "unknown") << ")" << std::endl;

	int percent = -1;
	bool charging = false;
	readBattery(handle, percent, charging);

	if (percent >= 0) notify(ControllerNotice::Type::Connected, slot, percent);
	else pads.back().connectPending = true; // the battery isn't known yet: the first battery update sends the notice

	checkBattery(pads.back());

	assignMenuPad();
}

// The lowest player number present drives the menus, so player 1 gets them back when they replug
void ControllerInput::assignMenuPad() {
	const Pad* best = nullptr;
	for (const Pad& pad : pads) {
		if (!best || pad.slot < best->slot) best = &pad;
	}

	const SDL_JoystickID newId = best ? best->id : 0;
	if (newId == gamepadId) return;

	gamepad = best ? best->handle : nullptr;
	gamepadId = newId;
	stickX = stickY = 0;
	held = NavInput::None;
}


NavInput ControllerInput::handleButton(Uint8 button) {
	switch (button) {
	case SDL_GAMEPAD_BUTTON_DPAD_UP:        return NavInput::Up;
	case SDL_GAMEPAD_BUTTON_DPAD_DOWN:      return NavInput::Down;
	case SDL_GAMEPAD_BUTTON_DPAD_LEFT:      return NavInput::Left;
	case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:     return NavInput::Right;
	case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:  return NavInput::JumpFirst;
	case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return NavInput::JumpLast;
	case SDL_GAMEPAD_BUTTON_NORTH:          return NavInput::Search;
	case SDL_GAMEPAD_BUTTON_SOUTH:          return NavInput::Select; // Cross on PlayStation, A on Xbox
	case SDL_GAMEPAD_BUTTON_EAST:           return NavInput::Back;    // Circle on PlayStation
	case SDL_GAMEPAD_BUTTON_START:          return NavInput::Options; // Options on PlayStation
	default:                                return NavInput::None;
	}
}


NavInput ControllerInput::handleStickAxis(Uint8 axis, Sint16 value) {
	if (axis == SDL_GAMEPAD_AXIS_LEFTX) {
		const int newX = updateDirection(stickX, value, stickPressThreshold, stickReleaseThreshold);
		if (newX != stickX) {
			const int oldX = stickX;
			stickX = newX;
			if (stickX < 0) return press(NavInput::Left);
			if (stickX > 0) return press(NavInput::Right);
			release(oldX < 0 ? NavInput::Left : NavInput::Right);
		}
	}
	else if (axis == SDL_GAMEPAD_AXIS_LEFTY) {
		const int newY = updateDirection(stickY, value, stickPressThreshold, stickReleaseThreshold);
		if (newY != stickY) {
			const int oldY = stickY;
			stickY = newY;
			if (stickY < 0) return press(NavInput::Up);     // SDL reports up as negative
			if (stickY > 0) return press(NavInput::Down);
			release(oldY < 0 ? NavInput::Up : NavInput::Down);
		}
	}

	return NavInput::None;
}


NavInput ControllerInput::press(NavInput direction) {
	held = direction;
	holdTimer = 0.0f;
	repeating = false;
	return direction;
}


void ControllerInput::release(NavInput direction) {
	if (direction != NavInput::None && direction == held) {
		held = NavInput::None;
		holdTimer = 0.0f;
		repeating = false;
	}
}


NavInput ControllerInput::update(float deltaSeconds) {
	if (held == NavInput::None) return NavInput::None;

	holdTimer += deltaSeconds;

	const float threshold = repeating ? repeatInterval : repeatDelay;
	if (holdTimer < threshold) return NavInput::None;

	// Keep the leftover time so the rhythm stays steady, but cap it so a very short interval can't build up a backlog
	holdTimer = std::min(holdTimer - threshold, repeatInterval);
	repeating = true;
	return held;
}


void ControllerInput::removePad(SDL_JoystickID id) {
	const auto it = std::find_if(pads.begin(), pads.end(), [id](const Pad& pad) { return pad.id == id; });
	if (it == pads.end()) return;

	const int slot = it->slot;

	std::cout << "DUALSHOCK: Controller Disconnected (Player " << slot << ")" << std::endl;
	SDL_CloseGamepad(it->handle);

	pads.erase(it);

	notify(ControllerNotice::Type::Disconnected, slot);

	// If that was the menu pad, the menus go to the lowest player number left, if there is one
	assignMenuPad();
}


std::vector<ControllerInput::ControllerInfo> ControllerInput::getControllers() const {
	std::vector<ControllerInfo> controllers;
	controllers.reserve(pads.size());
	for (const Pad& pad : pads) {
		ControllerInfo info{ pad.slot, -1, false };
		readBattery(pad.handle, info.batteryPercent, info.charging);
		controllers.push_back(info);
	}

	std::sort(controllers.begin(), controllers.end(),
	          [](const ControllerInfo& a, const ControllerInfo& b) { return a.playerNumber < b.playerNumber; });
	return controllers;
}


SDL_JoystickID ControllerInput::idForSlot(int slot) const {
	for (const Pad& pad : pads) {
		if (pad.slot == slot) return pad.id;
	}
	return 0;
}


void ControllerInput::compactSlots() {
	std::sort(pads.begin(), pads.end(), [](const Pad& a, const Pad& b) { return a.slot < b.slot; });

	int slot = 1;
	for (Pad& pad : pads) {
		pad.slot = slot++;
		SDL_SetGamepadPlayerIndex(pad.handle, pad.slot - 1); // lowest first, so a number is always free by the time a pad moves onto it
	}
}

void ControllerInput::notify(ControllerNotice::Type type, int slot, int batteryPercent) {
	if (!onNotice) return;
	onNotice({ type, slot, batteryPercent });
}


void ControllerInput::checkBattery(Pad& pad) {
	int percent = -1;
	bool charging = false;
	readBattery(pad.handle, percent, charging);

	if (percent < 0) return; // wired, or unreadable

	if (charging || percent >= lowBatteryRearmPercent) {
		pad.lowBatteryWarned = false;
		return;
	}

	if (percent <= lowBatteryPercent && !pad.lowBatteryWarned) {
		pad.lowBatteryWarned = true;
		notify(ControllerNotice::Type::LowBattery, pad.slot, percent);
	}
}
