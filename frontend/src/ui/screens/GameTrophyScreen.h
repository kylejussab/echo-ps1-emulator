#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "achievements/Trophy.h"
#include "achievements/Achievements.h"
#include "gfx/Renderer.h"
#include "input/ControllerInput.h"
#include "library/GameLibrary.h"
#include "ui/components/RowScroller.h"
#include "ui/tiles/BadgeTile.h"
#include "ui/tiles/GameTile.h"
#include "ui/tiles/IconTile.h"
#include "ui/tiles/TextTile.h"
#include "ui/tiles/Tile.h"

// One game's trophies: a fixed header (the game, how far along it is, and the trophies earned of each tier) over a list that scrolls, with one
// row for every trophy and Echo's platinum on top.
//
// A row shows the trophy's picture (its badge once it is earned, a locked trophy before that), its title, tier and rarity, the date it was
// earned, and what it takes to earn it. The platinum is earned along with the last of the others, and shows the game's box art.
//
// It only reads the game's trophy file (see GameTrophies) and shows it. App opens it, sends it the controller and leaves it.
// Up and Down move the selection and nothing else does anything yet.
class GameTrophyScreen {
public:
	GameTrophyScreen(Renderer& renderer, const GameLibrary& library);
	~GameTrophyScreen();

	GameTrophyScreen(const GameTrophyScreen&) = delete;
	GameTrophyScreen& operator=(const GameTrophyScreen&) = delete;

	// Reads the game's trophy file for the account (see TrophyScreen::open() for the username) and makes the tiles. Returns false when there is
	// no such file, and then nothing is open. Always starts at the top of the list. Call clear() when leaving.
	bool open(const std::string& username, uint32_t retroAchievementsId, float rasterScale, const std::vector<AchievementLiveState>& liveStates = {});

	// Releases every tile (and so every GPU texture). Has to happen before the renderer shuts down.
	void clear();

	bool isOpen() const { return m_open; }

	// The text, icons and pictures are rasterized again at the new scale
	void setRasterScale(float rasterScale);

	// Up and Down move the selection and stop at the ends. Everything else is ignored.
	void handleNav(NavInput nav);

	void update(float deltaSeconds);

	// The selection or the scroll is still easing
	bool isAnimating() const;

	void draw(Renderer::Frame& frame);

	// The badges of earned trophies that aren't on disk yet (trophies that were earned before this install, on another machine, or in another
	// emulator). The app downloads them (Achievements::downloadBadges) and calls badgeDownloaded() for each that arrives.
	std::vector<std::string> missingBadgeUrls() const;
	void badgeDownloaded(const std::string& imageUrl, const std::string& path);

	// Fades everything on the screen at once, 0 to 1 (see App's trophy switch)
	void setOpacity(float opacity);

private:
	// One trophy, or the platinum. The numbers and text are worked out when the file is read; the tiles are made afterwards.
	struct Row {
		bool platinum = false;
		std::string title;
		std::string description;
		std::string badgeUrl; // not the platinum's
		uint32_t id = 0; // RetroAchievements' id, 0 for the platinum
		TrophyTier tier = TrophyTier::Bronze;
		int64_t earnedTime = 0; // 0 while it isn't earned
		float rarity = -1.0f;   // percent of players who have earned it, -1 when it isn't known

		std::unique_ptr<Tile> well;             // the dark square the picture sits on
		std::unique_ptr<Tile> picture;          // the badge, or the game's box art for the platinum. None while it isn't earned.
		BadgeTile* badge = nullptr;             // picture, when it is a badge
		GameTile* boxArt = nullptr;             // picture, when it is box art
		std::unique_ptr<IconTile> placeholder;  // the locked trophy while it isn't earned, a plain one while the picture is missing

		std::unique_ptr<TextTile> titleText;
		std::unique_ptr<IconTile> tierIcon;
		std::unique_ptr<TextTile> tierText;
		std::unique_ptr<IconTile> rarityIcon;   // only when the rarity is known
		std::unique_ptr<TextTile> rarityText;
		std::unique_ptr<TextTile> dateText;     // only when it is earned
		std::string statusText;               // a locked trophy that is measuring something or is a challenge right now: "42/100", "Challenge active"
		float measuredPercent = -1.0f;        // 0 to 100, -1 when it doesn't measure anything
		std::unique_ptr<TextTile> statusTextTile;
		std::unique_ptr<Tile> progressTrack;  // the thin bar under the status text, only with a measuredPercent
		std::unique_ptr<Tile> progressFill;
		std::unique_ptr<Tile> divider;
		std::unique_ptr<TextTile> descriptionText;

		bool earned() const { return earnedTime != 0; }
	};

	void forEachHeaderTile(const std::function<void(Tile&)>& visit);
	void forEachRowTile(Row& row, const std::function<void(Tile&)>& visit);
	void buildRows(int upTo); // rasterizes rows [m_builtRows, upTo)
	int m_builtRows = 0;      // rows are built in order, so the first m_builtRows of them have their text and pictures

	bool readRows(const std::string& username, uint32_t retroAchievementsId);
	void createTiles();
	void rasterize();
	void forEachTile(const std::function<void(Tile&)>& visit);
	void refreshPlaceholders();

	void layoutHeader();
	void layoutRows();
	float rowTop(float index) const; // on screen, with the scroll applied

	Renderer& m_renderer;
	const GameLibrary& m_library;
	float m_rasterScale = 1.0f;
	bool m_open = false;

	uint32_t m_retroAchievementsId = 0;
	std::string m_gameTitle;
	int m_gold = 0;   // earned, per tier
	int m_silver = 0;
	int m_bronze = 0;
	int m_earnedCount = 0; // including the platinum
	int m_totalCount = 0;  // including the platinum
	int m_percent = 0;

	std::vector<Row> m_rows; // the platinum first
	std::vector<AchievementLiveState> m_liveStates;
	RowScroller m_scroller;
	std::unique_ptr<Tile> m_selector;
	std::unique_ptr<IconTile> m_rowBackground; // one picture for every row, moved and tinted for each row as it is drawn

	std::unique_ptr<Tile> m_headerCover;
	std::unique_ptr<TextTile> m_headerTitle;
	std::unique_ptr<IconTile> m_headerPlatinum;
	std::unique_ptr<TextTile> m_headerCount;   // "5/47"
	std::unique_ptr<TextTile> m_headerPercent;
	std::unique_ptr<Tile> m_headerBarTrack;
	std::unique_ptr<Tile> m_headerBarFill;
	std::array<std::unique_ptr<IconTile>, 3> m_headerIcons; // gold, silver, bronze
	std::array<std::unique_ptr<TextTile>, 3> m_headerTotals;
};
