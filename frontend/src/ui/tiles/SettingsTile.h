#pragma once

#include <memory>
#include <string>
#include <vector>
#include "ui/tiles/Tile.h"
#include "ui/tiles/TextTile.h"

// What a row of the settings list is
enum class SettingsRowType {
	Action, // Select does something (Sync, Sign Out). What, is up to the menu that owns the tile.
	Toggle, // Select flips it. Its value reads On or Off on the right, or its own two words (onText, offText).
	Cycle,  // Select or Right goes to the next option, Left to the previous one, and both wrap around. The current option reads on the right.
	Info    // text only. The selection skips it.
	// Slider joins here later. Like a toggle and a cycle, it shows its value on the right (see valueTextOf() in the .cpp).
};

struct SettingsRowInfo {
	std::string id;                                 // which setting this is (see SettingKeys.h). The menu matches on it when the row is picked.
	SettingsRowType type = SettingsRowType::Action;
	std::string label;
	std::string detail;                             // a smaller second line under the label. Empty for none.
	bool on = false;                                // Toggle: its value
	std::string onText, offText;   // Toggle: what the value reads instead of On and Off, for a choice between two named things. Empty for On / Off.
	std::vector<std::string> options;               // Cycle: what it can be, in order
	int option = 0;                                 // Cycle: the index in options of the current one
	std::string value; // Action: text on the right (what it holds right now). Empty for none.
};

// One page of settings: a panel of rows, each a label with an optional smaller line under it and a value on the right.
// The settings menu opens it beside the category list, the way the options menu opens its sub menus.
//
// This is a different tile from MenuTile on purpose: its rows are settings (toggles and cycles, later sliders), not icon and label choices.
class SettingsTile : public Tile {
public:
	SettingsTile(SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler);

	// Call before setRows(), the rows pick the font up when they are created. The smaller line under a label is a bit smaller than this.
	SettingsTile* setFont(const std::string& fontPath, int fontSize);

	// Replaces every row and resizes the panel to fit them. Call build() afterwards so the text gets rasterized.
	// keepSelection: stay on the row with the same id when it is still there (after a row changes its value). Otherwise the selection goes to the first selectable row.
	SettingsTile* setRows(std::vector<SettingsRowInfo> rowInfos, bool keepSelection = false);

	// Lined up with rowTop (the row of the anchor that opens this one), a small gap beside the anchor: on the right, or on the left if there is no room
	void openBeside(const Tile& anchor, float rowTop);

	// Whether it would open on the left of the anchor. Lets the controls be mirrored before it is opened.
	bool wouldOpenLeftOf(const Tile& anchor) const;

	// Whether the panel is on the left of the anchor
	bool opensLeftOfAnchor() const { return m_opensLeftOfAnchor; }

	// Moves the selection up (negative) or down (positive), over the rows that can be selected. Stops at the first and last.
	void moveSelection(int step);

	// The selected row, or nullptr when there is none to select
	const SettingsRowInfo* selectedRow() const;

	// Hides or shows the highlight. The selection stays where it is. Used while something else has the controller.
	void setSelectionVisible(bool visible);

	void build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) override;
	void setRasterScale(float scale) override;
	void update(float deltaSeconds) override;
	void Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth = 1920.0f, float designHeight = 1080.0f) const override;

private:
	struct Row {
		SettingsRowInfo info;
		std::unique_ptr<Tile> highlight;     // fill and focus border, only drawn while the row is selected
		std::unique_ptr<TextTile> label;
		std::unique_ptr<TextTile> detail;    // null for a row without a second line
		std::unique_ptr<TextTile> value;     // null for a row that has no value to show
	};

	void layout();
	void applySelection();
	bool hasNoRoomOnRight(const Tile& anchor) const;

	SDL_GPUGraphicsPipeline* m_rectanglePipeline;
	SDL_GPUGraphicsPipeline* m_textPipeline;
	SDL_GPUSampler* m_sampler;

	std::string m_fontPath;
	int m_fontSize = 24;
	float m_rasterScale = 1.0f;

	std::vector<Row> m_rows;
	int m_selectedIndex = 0;

	bool m_selectionVisible = true;
	bool m_opensLeftOfAnchor = false;
};
