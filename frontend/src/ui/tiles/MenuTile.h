#pragma once

#include "ui/tiles/Tile.h"
#include "ui/tiles/IconTile.h"
#include "ui/tiles/TextTile.h"
#include <memory>
#include <string>
#include <vector>
#include <optional>
#include "library/GameInfo.h"

// What a row does when it is picked. App decides what each one means.
enum class MenuAction {
    CloseGame,
	PlayDisc,
	ManageSaves,
    ViewTrophies,
	GameInformation,
	ToggleFavorite,
	SwitchDisc,
	QuitEcho,
	SwitchGame,
	SwapMemoryCards,
	ChooseDisc,
	ToggleStickDpad,
	ToggleAnalogMode,
	SettingsVideo,
	SettingsControls,
	SettingsInterface,
	SettingsRetroAchievements,
	SettingsSystem
};

struct MenuRowInfo {
	MenuAction action;
	std::string label;
	std::string iconPath;                                // svg, relative to the app's base path. Empty for a row with text only.
	SDL_FColor iconColor = { 1.0f, 1.0f, 1.0f, 1.0f };
	int argument = 0;                                    // for rows that need a number, like which disc to play
	std::optional<GameInfo> game; // a row for a game: its icon is the game's box art, and the action gets the game back

};

class MenuTile : public Tile {
public:
	MenuTile(SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler);

	// Call before setRows(), the rows pick the font up when they are created
	MenuTile* setFont(const std::string& fontPath, int fontSize);

	// The pipeline that draws box art. Only needed for rows that have a game. Call before setRows().
	MenuTile* setImagePipeline(SDL_GPUGraphicsPipeline* imagePipeline);

	// Replaces every row and resizes the menu to fit them. The selection goes back to the first row.
	// Call build() afterwards so the icons and text get rasterized.
	// keepSelection: stay on the same row when possible (after a row changes its label). Otherwise the selection goes back to the first row.
	MenuTile* setRows(std::vector<MenuRowInfo> rowInfos, bool keepSelection = false);

	// Places the menu to the right of the anchor tile, or to the left if there is no room.
	// Use this instead of setPosition(), because the rows have to move with the menu.
	void openBeside(const Tile& anchor);

	// For a sub menu: lined up with rowTop, the row of the anchor that opens it, and a small gap away from it
	void openBeside(const Tile& anchor, float rowTop);

	// Whether a sub menu would open on the left of the anchor (no room on the right). Lets the controls be mirrored before it is opened.
	bool wouldOpenLeftOf(const Tile& anchor) const;

	bool hasNoRoomOnRight(const Tile& anchor, float gap) const;
	void placeBeside(const Tile& anchor, float top, float gap);

	// Whether the menu is on the left of the anchor
	bool opensLeftOfAnchor() const { return m_opensLeftOfAnchor; }

	// Places the menu centered above the given x, with its bottom edge a gap above bottomY. Used by the control center.
	void openAbove(float centerX, float bottomY);

	// Moves the selection up (negative) or down (positive). Stops at the first and last row.
	void moveSelection(int step);

	// The row that is selected, or nullptr when there are no rows
	const MenuRowInfo* selectedRow() const;

	// The top edge of the selected row, in design units. Used to line a sub menu up with it.
	float selectedRowTop() const;

	// Hides or shows the highlight on the selected row. The selection stays where it is. Used while a sub menu has the controller.
	void setSelectionVisible(bool visible);

	void build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) override;
	void setRasterScale(float scale) override;
	void update(float deltaSeconds) override;
	void Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth = 1920.0f, float designHeight = 1080.0f) const override;

private:
	struct Row {
		MenuRowInfo info;
		std::unique_ptr<Tile> highlight; // fill and focus border, only drawn while the row is selected
		std::unique_ptr<TextTile> label;
		std::unique_ptr<Tile> icon;      // an IconTile for an svg, a GameTile for box art, null for a text only row
	};

	void layout();
	void applySelection();

	SDL_GPUGraphicsPipeline* m_rectanglePipeline;
	SDL_GPUGraphicsPipeline* m_textPipeline;
	SDL_GPUGraphicsPipeline* m_imagePipeline = nullptr;
	SDL_GPUSampler* m_sampler;

	std::string m_fontPath;
	int m_fontSize = 24;
	float m_rasterScale = 1.0f;

	std::vector<Row> m_rows;
	int m_selectedIndex = 0;

	bool m_selectionVisible = true;
	bool m_opensLeftOfAnchor = false;
};