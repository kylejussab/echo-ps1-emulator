#pragma once

#include <functional>
#include "gfx/Renderer.h"
#include "ui/tiles/Tile.h"

// A fade to black and back over the whole screen.
// When the screen is fully black the callback runs. That is where the real switch happens (the game starts, the screen changes),
// while nobody can see it.
class ScreenFade {
public:
	// Starts fading out. atBlack runs once, when the screen is fully black, and then the fade goes back in.
	// The durations are optional: the defaults are what every transition uses, and the boot intro passes longer ones.
	void begin(std::function<void()> atBlack, float outSeconds = defaultOutSeconds, float inSeconds = defaultInSeconds);

	void update(float deltaSeconds);

	// Draws the black overlay, if a fade is running
	void draw(Renderer::Frame& frame);

	// True from begin() until the screen is back to normal. The app ignores input meanwhile.
	bool isActive() const { return m_phase != Phase::None; }

private:
	static constexpr float defaultOutSeconds = 0.25f;
	static constexpr float defaultInSeconds = 0.25f;

	enum class Phase { None, Out, In };

	Phase m_phase = Phase::None;
	float m_seconds = 0.0f;
	float m_outSeconds = defaultOutSeconds;
	float m_inSeconds = defaultInSeconds;
	std::function<void()> m_atBlack;
	Tile m_overlay{ 0.0f, 0.0f, Renderer::designWidth, Renderer::designHeight, SDL_FColor{ 0.0f, 0.0f, 0.0f, 1.0f } };
};
