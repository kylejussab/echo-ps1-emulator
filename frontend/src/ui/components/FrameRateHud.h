#pragma once

#include <memory>
#include <string>
#include "gfx/Renderer.h"
#include "ui/tiles/TextTile.h"
#include "ui/tiles/Tile.h"

// The frame rate counter: two lines in the top left corner of the window, drawn over the game.
//   Emulator  59.90 / 59.82   how fast the console really runs, and (after the slash) what it should run at: ~59.82 NTSC, ~49.76 PAL
//   Display   60.00           how often Echo really draws a frame
// While nothing is wrong the emulator rate sits on the console's rate. A game that is too heavy for the machine drops below it.
//
// Off until setVisible(true). While it is off it does no work and holds no GPU textures.
// The text is only rasterized again when a number changes, which is about once a second, so it must be fed from update() outside the render pass.
// Main thread only.
class FrameRateHud {
public:
	explicit FrameRateHud(Renderer& renderer) : m_renderer(renderer) {}

	// Shows or hides it. Hiding releases the text, so a counter that is off costs nothing.
	void setVisible(bool visible);
	bool isVisible() const { return m_visible; }

	// Text is rasterized at this scale. Rasterizes again what is on screen.
	void setRasterScale(float scale);

	// Releases the GPU side. Has to run before the renderer shuts down.
	void release();

	// The three rates in frames per second (0 means "not known yet", and shows as dashes). Does nothing while hidden.
	// Call before the frame's render pass begins: new text is uploaded here.
	void update(double emulatorFps, double consoleFps, double displayFps);

	void draw(Renderer::Frame& frame);

private:
	std::unique_ptr<TextTile> makeText();
	void buildText(TextTile& tile);
	void arrange();

	Renderer& m_renderer;
	float m_rasterScale = 1.0f;
	bool m_visible = false;

	std::unique_ptr<Tile> m_backing;
	std::unique_ptr<TextTile> m_emulatorText;
	std::unique_ptr<TextTile> m_displayText;
	std::string m_emulatorShown; // what each tile shows right now, so nothing is rasterized again for the same text
	std::string m_displayShown;
};
