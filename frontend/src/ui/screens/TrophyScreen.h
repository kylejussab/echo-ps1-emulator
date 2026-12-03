#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "gfx/Renderer.h"
#include "input/ControllerInput.h"
#include "library/GameLibrary.h"
#include "ui/components/RowScroller.h"
#include "ui/tiles/IconTile.h"
#include "ui/tiles/TextTile.h"
#include "ui/tiles/Tile.h"

// The list of every game that has trophies: a fixed header (the title, and the totals of everything listed) over a list that scrolls.
// One row per game, and a game has a row when its trophy file exists in <app data folder>/trophies/<RA account>/<RetroAchievements game id>.txt.
//
// It only reads those files (see GameTrophies) and shows them. It knows nothing about the rest of the app: App opens it, sends it the controller
// and leaves it. Up and Down move the selection and Select asks for the game's own list (GameTrophyScreen); Circle (Back) is App's.
//
// Each row is a game, and knows its RetroAchievements id, so the per-game trophy lists can open from here later (see selectedRetroAchievementsId()).
class TrophyScreen {
public:
	TrophyScreen(Renderer& renderer, const GameLibrary& library);
	~TrophyScreen();

	TrophyScreen(const TrophyScreen&) = delete;
	TrophyScreen& operator=(const TrophyScreen&) = delete;

	// Reads the account's trophy files and makes the tiles. username is the RetroAchievements account (Achievements::username()); when it is
	// empty (not logged in, or the login hasn't answered), the account folder that was written to most recently is used.
	// Always starts at the top of the list. Call clear() when leaving.
	void open(const std::string& username, float rasterScale);

	// Releases every tile (and so every GPU texture). Has to happen before the renderer shuts down.
	void clear();

	// The text and icons are rasterized again at the new scale
	void setRasterScale(float rasterScale);

	// Up and Down move the selection and stop at the ends. Select opens the selected game's own list (see setOnOpenGame()). Everything else is ignored.
	void handleNav(NavInput nav);

	// Called with the RetroAchievements id of the selected game when Select is pressed. The app opens that game's trophies.
	void setOnOpenGame(std::function<void(uint32_t)> callback) { m_onOpenGame = std::move(callback); }

	void update(float deltaSeconds);

	// The selection or the scroll is still easing
	bool isAnimating() const;

	void draw(Renderer::Frame& frame);

	// For opening a game's own list later. 0 when the list is empty.
	uint32_t selectedRetroAchievementsId() const;

	// Fades everything on the screen at once, 0 to 1 (see App's trophy switch)
	void setOpacity(float opacity);

private:
	// One game. The numbers are worked out when the file is read; the tiles are made afterwards.
	struct Row {
		uint32_t retroAchievementsId = 0;
		std::string title;
		Region region = Region::Unknown;
		int earned = 0;
		int total = 0;
		int percent = 0;
		int gold = 0;    // earned, per tier
		int silver = 0;
		int bronze = 0;
		bool platinum = false;
		int64_t lastEarned = 0; // Unix time of the newest earned trophy, 0 if there is none

		std::unique_ptr<Tile> cover; // the game's box art when the library has the game, a plain block otherwise
		std::unique_ptr<TextTile> titleText;
		std::unique_ptr<TextTile> regionBadge;
		std::unique_ptr<TextTile> percentText;
		std::unique_ptr<Tile> barTrack;
		std::unique_ptr<Tile> barFill;
		std::unique_ptr<IconTile> platinumIcon; // only when the platinum is earned
		std::array<std::unique_ptr<IconTile>, 3> countIcons;  // gold, silver, bronze
		std::array<std::unique_ptr<TextTile>, 3> countTexts;
	};

	void forEachHeaderTile(const std::function<void(Tile&)>& visit);
	void forEachRowTile(Row& row, const std::function<void(Tile&)>& visit);
	void buildRows(int upTo); // rasterizes rows [m_builtRows, upTo)
	int m_builtRows = 0;      // rows are built in order, so the first m_builtRows of them have their text and pictures

	void readRows(const std::string& username);
	void createTiles();
	void rasterize();
	void forEachTile(const std::function<void(Tile&)>& visit);

	void layoutHeader();
	void layoutRows();
	float rowTop(float index) const; // on screen, with the scroll applied

	Renderer& m_renderer;
	const GameLibrary& m_library;
	float m_rasterScale = 1.0f;

	std::vector<Row> m_rows;
	RowScroller m_scroller; // which row is selected and how the list has moved
	std::function<void(uint32_t)> m_onOpenGame;

	std::unique_ptr<Tile> m_selector;

	std::unique_ptr<TextTile> m_headerTitle;
	std::array<std::unique_ptr<IconTile>, 4> m_headerIcons;  // platinum, gold, silver, bronze
	std::array<std::unique_ptr<TextTile>, 4> m_headerTotals;
	std::unique_ptr<TextTile> m_emptyMessage; // only when there are no rows
};
