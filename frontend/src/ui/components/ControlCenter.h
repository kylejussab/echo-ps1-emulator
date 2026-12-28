#pragma once

#include <memory>
#include <string>
#include <vector>
#include "ui/tiles/Tile.h"
#include "ui/tiles/GradientTile.h"
#include "ui/tiles/CircleIconTile.h"
#include "ui/tiles/TextTile.h"
#include "gfx/Renderer.h"
#include "ui/tiles/GameTile.h"

// Left to right, the order they appear in
enum class ControlCenterItem {
	Home,
	Switcher,
	DiscChanger,   // only shown while a multi-disc game is loaded
	PostProcessing,
	MemoryCard,    // only shown while the loaded game has an imported memory card to swap with
	Sound,
	Controls,      // only shown while the loaded game has a control guide
	Controller,    // only shown while a game is loaded
	Media,
	Trophies,
	Power,
};

// The PS5 style overlay that the PS button's tap brings up: the whole screen dims a little, a black gradient rises
// from the bottom edge, and a row of round icons sits on it. The selected icon fills white and shows its label above it.
//
// It never touches the console itself. App pauses and resumes the game around open() and close().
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

	// Whether the Memory Card icon is in the row (only while the loaded game has a card to swap with). Call before open(), since this moves the other icons.
	void setMemoryCardVisible(bool visible);

	// Whether the Controller icon is in the row (only while a game is loaded, running or suspended). Call before open(), since this moves the other icons.
	void setControllerVisible(bool visible);

	// Whether the Controls icon is in the row (only while the loaded game has a control guide). Call before open(), since this moves the other icons.
	void setControlsVisible(bool visible);

	// Which card is in slot 1, shown as a number on the Memory Card icon: 1 is Echo's own card, 2 is the imported one.
	void setMemoryCardNumber(int number);

	// Whether the green dot is shown on the Controller icon: the analogue sticks are enabled
	void setControllerDot(bool on) { m_controllerDotOn = on; }

	// Always starts on the left most icon
	void open();
	void close(bool immediate = false); // immediate skips the fade out, for when the screen is about to be covered anyway

	// Stops at the ends instead of wrapping. Hidden icons are skipped.
	void moveSelection(int step);
	ControlCenterItem selectedItem() const { return m_entries[m_selected].item; }

	// Where a menu for the selected icon goes: centered on the icon, and the top of its label, so the menu sits above both
	float selectedIconCenterX() const;
	float selectedLabelTop() const;

	// True from open() until close(). This is what takes the controller and pauses the game.
	bool isOpen() const { return m_open; }

	// True while anything of it is on screen, which includes the fade out after close()
	bool isVisible() const { return m_progress > 0.0f; }

	void update(float deltaSeconds);

	// Opening, closing, or the highlight easing onto another icon
	bool isAnimating() const;
	void draw(Renderer::Frame& frame);


	// For the Switcher icon's box art. Call before setSwitcherArt().
	void setBoxArtPipelines(SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* imagePipeline, SDL_GPUSampler* sampler) {
		m_rectanglePipeline = rectanglePipeline;
		m_imagePipeline = imagePipeline;
		m_boxArtSampler = sampler;
	}

	// While a game is loaded, the Switcher icon shows its box art in a circle. A game without box art leaves the normal icon.
	// Loads the art, so it needs an upload command buffer that the caller submits.
	void setSwitcherArt(const GameInfo& game, SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd);
	void clearSwitcherArt();

private:
	struct Entry {
		ControlCenterItem item;
		bool visible = true;
		std::unique_ptr<CircleIconTile> icon; // draws its own white fill and ring when focused
		std::unique_ptr<TextTile> label;
	};

	void createEntries(SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler);
	void createCardBadge(SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler);
	void placeCardBadge(float iconX, float iconTop);
	void createControllerDot();
	void placeControllerDot(float iconX, float iconTop);
	void layout();
	void applyVisuals();
	int firstVisibleIndex() const;
	void setItemVisible(ControlCenterItem item, bool visible);

	bool m_open = false;
	float m_progress = 0.0f; // 0 = gone, 1 = fully shown
	float m_rasterScale = 1.0f;

	std::string m_fontPath;
	int m_fontSize = 24;

	Tile m_dim;
	Tile m_barExtension; // solid black under the bar, for the part of the window below the 16:9 area
	std::unique_ptr<GradientTile> m_bar;

	std::vector<Entry> m_entries;
	int m_selected = 0;


	SDL_GPUGraphicsPipeline* m_rectanglePipeline = nullptr;
	SDL_GPUGraphicsPipeline* m_imagePipeline = nullptr;
	SDL_GPUSampler* m_boxArtSampler = nullptr;
	std::unique_ptr<GameTile> m_switcherArt; // drawn over the Switcher icon. Never update() it: GameTile eases back to where it was constructed.

	// The number on the Memory Card icon: a small dark circle with a white ring at the icon's top right. Both numbers are made up front,
	// so changing the number is only a matter of which one is drawn.
	std::unique_ptr<Tile> m_cardBadge;
	std::unique_ptr<TextTile> m_cardNumbers[2];
	int m_cardNumber = 1;

	// The small green dot at the Controller icon's top right
	std::unique_ptr<Tile> m_controllerDot;
	bool m_controllerDotOn = false;
};
