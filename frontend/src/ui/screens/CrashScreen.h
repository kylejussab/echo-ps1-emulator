#pragma once

#include <memory>
#include <string>
#include <vector>
#include "gfx/Renderer.h"
#include "ui/tiles/Tile.h"

class TextTile;

// Shown when the emulator hits an error it can't continue from: a black screen (the renderer's clear color),
// what happened, and the "Return to Dashboard" button. The button is always focused, since it is the only thing to do.
class CrashScreen {
public:
	explicit CrashScreen(Renderer& renderer) : m_renderer(renderer) {}

	void build(const std::string& gameName, const std::string& message, float rasterScale);
	void clear();

	void update(float deltaSeconds);
	bool isAnimating() const; // the text is still fading in
	void draw(Renderer::Frame& frame);
	void setRasterScale(float rasterScale);

private:
	void addText(const std::string& text, const char* font, int fontSize, float maxWidth, float y, bool isButton, SDL_GPUCommandBuffer* uploadCmd, float startingX = 0.0f);

	Renderer& m_renderer;
	float m_rasterScale = 1.0f;

	std::vector<std::unique_ptr<Tile>> m_tiles; // draw order
};
