#pragma once

#include "ui/tiles/Tile.h"
#include "ui/tiles/IconTile.h"
#include "ui/tiles/TextTile.h"
#include "library/GameInfo.h"
#include <memory>
#include <string>
#include <vector>

// The Game Information sub menu: a read-only card with the game's title, serial, synopsis, developer, region, release date,
// genres, player count and rating. It opens beside the options menu, like the Manage Saves menu does.
//
// The card's height depends on how the text wraps, and that is only known once the text is rasterized. So the card is the right
// size, and in its final spot on screen, after build(), not after setGame().
class GameInfoMenuTile : public Tile {
public:
	GameInfoMenuTile(SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler);

	// Replaces the content with this game's information. Call build() afterwards.
	// A field that games.db left blank (0 or empty in GameInfo) has no row, and the card gets shorter.
	GameInfoMenuTile* setGame(const GameInfo& info);

	// Releases every piece of text and every star (and so every texture)
	void clear();

	// Places the card to the right of the anchor (or the left if there is no room) with its top at rowTop, kept on screen.
	// Use this instead of setPosition(), because the content has to move with the card.
	void openBeside(const Tile& anchor, float rowTop);

	// Whether the card would open on the left of the anchor (no room on the right). Lets the controls be mirrored before it is opened.
	bool wouldOpenLeftOf(const Tile& anchor) const;

	// Whether the card is on the left of the anchor
	bool opensLeftOfAnchor() const { return m_opensLeftOfAnchor; }

	void build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) override;
	void setRasterScale(float scale) override;
	void update(float deltaSeconds) override;
	void Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth = 1920.0f, float designHeight = 1080.0f) const override;

private:
	struct Text {
		std::unique_ptr<TextTile> tile;
		float opacity = 1.0f; // before the card's own fade is applied
	};

	// Pieces of text placed side by side on one line, like "North America", "•", "November 14, 1996". Empty when there is nothing to show.
	struct Line {
		std::vector<TextTile*> parts; // owned by m_texts
		bool empty() const { return parts.empty(); }
	};

	TextTile* addText(const std::string& text, const char* fontPath, int fontSize, float wrapWidth, float opacity);
	Line makeLine(const std::string& first, const char* firstFont, const std::string& second, const char* secondFont, float opacity);
	void addStars(float rating);

	float placeLine(const Line& line, float left, float top);
	float arrange(float top);
	float clampedTop() const;
	bool hasNoRoomOnRight(const Tile& anchor) const;
	void layout();

	SDL_GPUGraphicsPipeline* m_rectanglePipeline;
	SDL_GPUGraphicsPipeline* m_textPipeline;
	SDL_GPUSampler* m_sampler;

	std::unique_ptr<Tile> m_border; // the focus border, drawn over the card the way a selected row's is. It does nothing, it just marks the card.

	float m_rasterScale = 1.0f;
	float m_requestedTop = 0.0f;
	bool m_opensLeftOfAnchor = false;

	std::vector<Text> m_texts;                  // everything that is text, in draw order
	std::vector<std::unique_ptr<IconTile>> m_stars;

	TextTile* m_title = nullptr;
	Line m_serialLine;      // "SLUS-00152 • 1 Disc"
	TextTile* m_synopsis = nullptr;
	Line m_developerLine;   // "Core Design"
	Line m_regionLine;      // "North America • November 14, 1996"
	Line m_genreLine;       // "Action, Adventure • 1 Player"
	TextTile* m_ratingLabel = nullptr; // "4.1/5.0", above the stars
};
