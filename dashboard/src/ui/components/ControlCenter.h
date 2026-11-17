#pragma once

#include <memory>
#include <string>
#include <vector>
#include "ui/tiles/Tile.h"
#include "ui/tiles/GradientTile.h"
#include "ui/tiles/CircleIconTile.h"
#include "ui/tiles/TextTile.h"
#include "gfx/Renderer.h"

// Left to right, the order they appear in
enum class ControlCenterItem {
	Home,
	Switcher,
	DiscChanger,   // only shown while a multi-disc game is loaded
	PostProcessing,
	Sound,
	Accessories,
	Media,
	Trophies,
	Power,
};

// The PS5 style overlay that the PS button's tap brings up: the whole screen dims a little, a black gradient rises
// from the bottom edge, and a row of round icons sits on it. The selected icon fills white and shows its label above it.
//
// It never touches the console itself. Dashboard pauses and resumes the game around open() and close().
class ControlCenter {
public:
	ControlCenter();

	// Same font the menus use. Call before build().
	void setFont(const std::string& fontPath, int size) { m_fontPath = fontPath; m_fontSize = size; }

	// For the icons and labels. Call before build(), and again (followed by build()) when the window's scale changes.
	void setRasterScale(float scale) { m_rasterScale = scale > 0.0f ? scale : 1.0f; }

	// Creates the tiles on the first call and rasterizes everything. Safe to call again to re-rasterize.
	void build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd, SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler);

	// Releases the GPU side. Has to run before the renderer shuts down.
	void release();

	// Whether the Disc Changer icon is in the row. Call before open(), since this moves the other icons.
	void setDiscChangerVisible(bool visible);

	// Always starts on the left most icon
	void open();
	void close(bool immediate = false); // immediate skips the fade out, for when the screen is about to be covered anyway

	// Stops at the ends instead of wrapping. Hidden icons are skipped.
	void moveSelection(int step);
	ControlCenterItem selectedItem() const { return m_entries[m_selected].item; }

	// True from open() until close(). This is what takes the controller and pauses the game.
	bool isOpen() const { return m_open; }

	// True while anything of it is on screen, which includes the fade out after close()
	bool isVisible() const { return m_progress > 0.0f; }

	void update(float deltaSeconds);
	void draw(Renderer::Frame& frame);

private:
	struct Entry {
		ControlCenterItem item;
		bool visible = true;
		std::unique_ptr<CircleIconTile> icon; // draws its own white fill and ring when focused
		std::unique_ptr<TextTile> label;
	};

	void createEntries(SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler);
	void layout();
	void applyVisuals();
	int firstVisibleIndex() const;

	bool m_open = false;
	float m_progress = 0.0f; // 0 = gone, 1 = fully shown
	float m_rasterScale = 1.0f;

	std::string m_fontPath;
	int m_fontSize = 24;

	Tile m_dim;
	std::unique_ptr<GradientTile> m_bar;

	std::vector<Entry> m_entries;
	int m_selected = 0;
};
