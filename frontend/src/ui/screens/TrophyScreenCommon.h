#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <SDL3/SDL.h>
#include "gfx/Renderer.h"
#include "ui/tiles/IconTile.h"
#include "ui/tiles/TextTile.h"
#include "ui/tiles/Tile.h"

// What the two trophy screens (the list of games, and one game's trophies) share: where the list sits, what the header's trophy totals look like,
// and the little functions that make their tiles. Everything is in design units (see Renderer::designWidth), taken from the 1920x1080 mockups.
namespace trophyscreen {

inline constexpr SDL_FColor transparent{ 0.0f, 0.0f, 0.0f, 0.0f };
inline constexpr SDL_FColor white{ 1.0f, 1.0f, 1.0f, 1.0f };

// The header: the title at the left, and a trophy icon and a number for each tier at the right
inline constexpr float headerTitleCenterY = 96.0f;
inline constexpr int headerTitleFontSize = 40;

inline constexpr float elementGap = 30.0f; // the default gap between elements

inline constexpr float headerIconTop = 66.0f;
inline constexpr float headerIconWidth = 48.0f;
inline constexpr float headerIconHeight = 48.0f;
inline constexpr float headerIconToCountGap = 12.0f; // a trophy icon's right edge to its number
inline constexpr float headerIconLeft[4] = { 1241.0f, 1399.0f, 1556.0f, 1713.0f }; // platinum, gold, silver, bronze (the game's header has its own platinum)
inline constexpr float headerTotalOffsetX = 78.0f; // icon's left edge to its number
inline constexpr float headerTotalCenterY = 105.0f;
inline constexpr int headerTotalFontSize = 32;

// The list: rows of the same size, five of which fill the screen, and an outline round the selected one
inline constexpr float listTop = 160.0f;
inline constexpr float listLeft = 120.0f;   // 120 from the left of the screen, and 120 from the right
inline constexpr float rowWidth = 1680.0f;  // 1920 - 240
inline constexpr float rowHeight = 175.0f;
inline constexpr float selectorCornerRadius = 24.0f;
inline constexpr float selectorBorderWidth = 2.0f;
inline constexpr SDL_FColor selectorColor{ 0.80f, 0.80f, 0.80f, 1.0f };

inline constexpr const char* trophyIcon = "icons/trophy.svg";
inline constexpr const char* platinumTrophyIcon = "icons/platinumtrophy.svg";


// <app data folder>/trophies/<account>. Achievements.cpp keeps the files there too (trophiesFolderPath), so the two have to agree.
// Empty when there is no account (nobody is signed in) or no app data folder. Nothing is shown then, so one account's trophies are never shown to another.
inline std::filesystem::path accountFolder(const std::string& username) {
	if (username.empty()) return std::filesystem::path();

	char* preferencesPath = SDL_GetPrefPath(nullptr, "Echo");
	if (!preferencesPath) return std::filesystem::path();

	const std::filesystem::path folder = std::filesystem::path(std::string(preferencesPath)) / "trophies" / username;
	SDL_free(preferencesPath);
	return folder;
}


// Text with no background, ready to build. clipped tiles are cut off above the content line, so they slide under the header.
inline std::unique_ptr<TextTile> makeText(Renderer& renderer, const std::string& text, const char* font, int fontSize, float rasterScale, bool clipped) {
	auto tile = std::make_unique<TextTile>(0.0f, 0.0f, renderer.textPipeline(), renderer.sampler());
	tile->setRasterScale(rasterScale);
	tile->setText(text)->setFont(font, fontSize);
	tile->setBackgroundColor(transparent); // tiles default to light grey
	tile->setInteractable(false);
	tile->setClippedToContent(clipped);
	return tile;
}


inline std::unique_ptr<IconTile> makeIcon(Renderer& renderer, const char* svgPath, float width, float height, SDL_FColor color, float rasterScale, bool clipped) {
	auto tile = std::make_unique<IconTile>(0.0f, 0.0f, renderer.textPipeline(), renderer.sampler());
	tile->setRasterScale(rasterScale);
	tile->setSvg(svgPath)->setIconSize(width, height)->setIconColor(color);
	tile->setBackgroundColor(transparent);
	tile->setInteractable(false);
	tile->setClippedToContent(clipped);
	return tile;
}


inline std::unique_ptr<IconTile> makeTrophyIcon(Renderer& renderer, float width, float height, SDL_FColor color, float rasterScale, bool clipped, bool isPlatinum = false) {
	if (!isPlatinum){
		return makeIcon(renderer, trophyIcon, width, height, color, rasterScale, clipped);
	}
	else {
		return makeIcon(renderer, platinumTrophyIcon, width, height, color, rasterScale, clipped);
	}
	
}

// Fades one tile. Text has an opacity of its own as well (GameBackground sets both on its credit), so it gets both.
inline void setTileOpacity(Tile& tile, float opacity) {
	tile.setDrawOpacity(opacity);
	if (auto* text = dynamic_cast<TextTile*>(&tile)) text->setOpacity(opacity);
}

} // namespace trophyscreen
