#pragma once

#include "ui/tiles/Tile.h"
#include "ui/tiles/IconTile.h"
#include "ui/tiles/TextTile.h"
#include "ui/tiles/SaveIconTile.h"
#include "savedata/MemoryCardFormat.h"
#include <memory>
#include <string>
#include <vector>
#include <optional>

enum class SavesMenuAction {
	None,
	DeleteSave,
	ImportExport
};

// What the player picked. firstBlock is only set for DeleteSave (MemoryCardFormat::SaveEntry::firstBlock).
struct SavesMenuChoice {
	SavesMenuAction action = SavesMenuAction::None;
	int firstBlock = 0;
};

// One save to show: what is on the card, and when it was last saved (empty if unknown)
struct SavesMenuEntry {
	MemoryCardFormat::SaveEntry save;
	std::optional<int64_t> lastSavedSeconds;
};

// The Manage Saves sub menu: up to maxSaveRows saves, then always one "Import / Export Saves" row at the bottom.
// A save row has two focusable cells (the save itself, then its delete icon). The import row has one.
class SavesMenuTile : public Tile {
public:
	static constexpr size_t maxSaveRows = 4;

	SavesMenuTile(SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUGraphicsPipeline* imagePipeline, SDL_GPUSampler* sampler, SDL_GPUSampler* pixelSampler);

	// Call before setSaves(), the rows pick the font up when they are created
	SavesMenuTile* setFont(const std::string& fontPath, int fontSize);

	// Replaces every row (the first maxSaveRows saves, then the import row) and resizes the menu. Call build() afterwards.
	// keepSelection: stay on the same row and cell when possible (after a delete). Otherwise the selection goes to the first row.
    SavesMenuTile* setSaves(const std::vector<SavesMenuEntry>& entries, bool keepSelection);

	// Releases every row (and so every texture)
	void clear();

	// Places the menu to the right of the anchor (or the left if there is no room) with its top at rowTop, kept on screen.
	// Use this instead of setPosition(), because the rows have to move with the menu.
	void openBeside(const Tile& anchor, float rowTop);

	void moveRow(int step);

	// Returns false if the selection was already at that end of the row
	bool moveColumn(int step);

	// Whether the menu would open on the left of the anchor (no room on the right). Lets the controls be mirrored before the menu is opened.
	bool wouldOpenLeftOf(const Tile& anchor) const;

	// Whether the menu is on the left of the anchor
	bool opensLeftOfAnchor() const { return m_opensLeftOfAnchor; }

	// True on the first row's cell that is next to the anchor. Pushing towards the anchor from here closes the menu.
	bool isAtTopRowEdgeNextToAnchor() const;

	// What picking the selected cell means. Nothing for the save cells themselves, for now.
	SavesMenuChoice activate() const;

	void build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) override;
	void setRasterScale(float scale) override;
	void update(float deltaSeconds) override;
	float secondsUntilWake() const override; // the save icons flip through their frames on a clock
	void Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth = 1920.0f, float designHeight = 1080.0f) const override;

private:
	struct Row {
		bool isImportRow = false;
		int firstBlock = 0;                           // save rows only
		std::unique_ptr<Tile> contentHighlight;       // the save (or the whole import row)
		std::unique_ptr<Tile> deleteHighlight;        // save rows only
		std::unique_ptr<SaveIconTile> saveIcon;       // save rows only
		std::unique_ptr<TextTile> label;
		std::unique_ptr<TextTile> detail;             // save rows only
		std::unique_ptr<IconTile> deleteIcon;         // save rows only
	};

	Row makeSaveRow(const SavesMenuEntry& entry, size_t number) const;
	Row makeImportRow() const;
	static int columnCount(const Row& row) { return row.isImportRow ? 1 : 2; }
	float clampedTop() const;
	void layout();
	void applySelection();

	SDL_GPUGraphicsPipeline* m_rectanglePipeline;
	SDL_GPUGraphicsPipeline* m_textPipeline;
	SDL_GPUSampler* m_sampler;
    SDL_GPUGraphicsPipeline* m_imagePipeline;
	SDL_GPUSampler* m_pixelSampler;

	std::string m_fontPath;
	int m_fontSize = 24;
	float m_rasterScale = 1.0f;
	float m_requestedTop = 0.0f;

	std::vector<Row> m_rows;
	int m_selectedRow = 0;
	int m_selectedColumn = 0;
	bool m_opensLeftOfAnchor = false;
};
