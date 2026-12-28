#pragma once

#include <array>
#include "achievements/Trophy.h"
#include "ui/tiles/WidgetTile.h"

class IconTile;
class TextTile;

// The trophy widget on the dashboard: the game's trophy progress (a percentage and a bar) and how many trophies of each tier it has earned.
// It shows whatever summary it is given (setSummary()) and knows nothing about games or files. Dashboard picks the game and App reads the file.
// All zeros is a game with no trophy list.
class TrophyWidget : public WidgetTile {
public:
	TrophyWidget(float x, float y, float width, float height,
	             SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler);

	// What the widget shows. Takes effect on the next update(), and only the numbers that changed are rasterized again.
	TrophyWidget* setSummary(const TrophySummary& summary);

protected:
	void refresh(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) override;
	void layoutChildren() override;

private:
	IconTile* makeIcon(const char* svg, float w, float h);
	TextTile* makeText(const char* font, int fontSize, const char* text);

	SDL_GPUGraphicsPipeline* m_textPipeline;
	SDL_GPUSampler* m_sampler;

	TrophySummary m_summary; // what it should show
	TrophySummary m_shown;   // what the textures say now. Starts as zeros, like the text the children are made with.

	IconTile* m_headerIcon = nullptr;
	TextTile* m_title = nullptr;
	TextTile* m_subtitle = nullptr;
	TextTile* m_percent = nullptr;
	std::array<IconTile*, 4> m_tierIcons = {};  // platinum, gold, silver, bronze
	std::array<TextTile*, 4> m_tierCounts = {};
	Tile* m_barTrack = nullptr;
	Tile* m_barFill = nullptr;
};
