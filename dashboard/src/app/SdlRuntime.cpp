#include "app/SdlRuntime.h"
#include <iostream>
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

bool SdlRuntime::initialize() {
	if (!TTF_Init()) {
		std::cout << "TTF_Init failed: " << SDL_GetError() << std::endl;
		return false;
	}
	m_ttfStarted = true;

	// SDL's own Switch controller driver. With it off the Pro controller goes through Apple's GameController framework, which SDL can't send the Home LED command through.
	SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_SWITCH, "1");
	SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "1");
	SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5, "1");
	SDL_SetHint(SDL_HINT_JOYSTICK_ENHANCED_REPORTS, "1");

	if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
		std::cout << "SDL_Init failed: " << SDL_GetError() << std::endl;
		return false;
	}
	m_sdlStarted = true;

	return true;
}


SdlRuntime::~SdlRuntime() {
	if (m_ttfStarted) TTF_Quit();
	if (m_sdlStarted) SDL_Quit();
}
