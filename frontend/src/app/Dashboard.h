#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "app/FocusManager.h"
#include "app/GameSession.h"
#include "gfx/Renderer.h"
#include "input/ControllerInput.h"
#include "library/GameLibrary.h"
#include "ui/components/AmbientBackground.h"
#include "ui/components/GameBackground.h"
#include "ui/components/NavBar.h"
#include "ui/components/TabFader.h"
#include "ui/layouts/CollectionGrid.h"
#include "ui/layouts/RecentlyPlayedRow.h"
#include "ui/layouts/WidgetRow.h"
#include "ui/screens/EmptyState.h"
#include "ui/tiles/GameTile.h"
#include "ui/tiles/Tile.h"

// The dashboard: the screen with the tabs, the games, the widgets and the background. It owns all of that, what the controller does there,
// and the animation that plays when a game is picked (the tile grows to fill the screen).
//
// It never starts or stops a game, and it doesn't know about the menus that open over it. What it needs to know comes in through the
// constructor (the library, and the session, to tell which game is paused behind it). What it wants done goes out as a Request, and
// App decides what that means.
//
// Created in App's constructor; create() makes the tiles in buildUI(), because they need the renderer's pipelines.
class Dashboard {
public:
	struct Request {
		enum class Type {
			OpenOptions, // open the options menu on `tile`
			ResumeGame,  // the game that is paused behind the dashboard was picked: go back to it
			StartGame,   // the picked game's tile has grown. Fade to black, then call finishLaunch() and start the game described below.
			OpenTrophies, // a trophy icon was picked: show the trophy screen. From the widget, gameId is the game it was showing.
			ReplaceGame,  // a different game than the loaded one was picked (`gameId`). Nothing has changed: App decides what to do about the loaded game.
			OpenSettings // the settings icon was picked: open the settings menu beside `anchor`
		};

		Type type = Type::OpenOptions;
		GameTile* tile = nullptr;               // OpenOptions
		const Tile* anchor = nullptr;           // OpenSettings: the settings icon
		std::string cuePath;                    // StartGame: the disc to start
		std::string gameId;                     // StartGame: the game it belongs to. OpenTrophies: the game the trophy widget was showing (empty from the nav bar's icon).
		std::string gameName;
		std::vector<std::string> discCuePaths;  //            every disc of the game, in order
		bool holdSplash = false;   // StartGame: don't fade. The tile stays up until App calls finishLaunch() (fast boot)		
	};

	Dashboard(Renderer& renderer, const GameLibrary& library, const GameSession& session);

	Dashboard(const Dashboard&) = delete;
	Dashboard& operator=(const Dashboard&) = delete;

	void setOnRequest(std::function<void(const Request&)> callback) { m_onRequest = std::move(callback); }

	// Makes the tiles, from what the library holds now. Call once the renderer is up, after the play history was applied to the library.
	// controllerStatusSource is where the controller widget gets its data on every refresh.
	// trophySummarySource gives the trophy widget a game's trophy counts, or nothing when the game has no trophy list on disk.
	void create(float rasterScale, std::function<std::vector<ControllerStatus>()> controllerStatusSource, std::function<std::optional<TrophySummary>(const std::string& gameId)> trophySummarySource);

	// Releases every tile (and so every GPU texture). Has to happen before the renderer shuts down.
	void release();

	// The library was scanned again (or got its play history applied): builds the rows, the grid and the empty-state message again
	void rebuildLibrary();

	// The order of Recently Played changed. Only that row is built again: rebuilding the grid would throw away its scroll position.
	void rebuildRecentlyPlayed();

	// A game's total time played changed
	void setTimePlayedSeconds(const std::string& gameId, int64_t seconds);

	// The text and icons are rasterized again at the new scale
	void setRasterScale(float scale);

	// A controller was plugged in or removed, or the players were renumbered
	void controllersChanged() { m_widgetRow.requestControllerUpdate(); }

	// The trophy files may have changed (a game was played, trophies synced): the widget reads its game's again on the next update
	void refreshTrophies() { m_trophiesStale = true; }

	// Selects Recently Played and its first game, the way the dashboard is when you come back from a game
	void landOnGame();

	// What a button does here. Back on the settings or trophies icon goes to the games; Select on a tab shows it, and on a game starts it (or goes back to it, if it is the paused one).
	void handleNav(NavInput nav);

	// Starts the launch animation: the tile grows to the middle of the screen. When it is big enough a StartGame request goes out.
	// Input should be ignored until it is over (isLaunching()).
	void beginLaunch(const std::string& cuePath, GameTile* tile);


	// The selected tile, if it is this game's. nullptr when the selection moved on or the row was rebuilt since the game was picked.
	GameTile* selectedTileOf(const std::string& gameId);


	// Called once the screen is black after StartGame. Puts the tile back where it belongs, so the game can take its time starting.
	void finishLaunch();

	bool isLaunching() const { return m_launchTile != nullptr; }

	void update(float deltaSeconds);
	void draw(Renderer::Frame& frame);

	// The grown tile and the dim layer under it. Drawn after the overlays, so a menu that is still fading out is under it.
	void drawLaunch(Renderer::Frame& frame);

	// What is still moving (a name, for the frame scheduler's reasons), or nullptr. Mirrors what update() runs.
	const char* animatingComponent() const;

	// The widgets refresh themselves on a clock, and the saves menu is not here: this is only the dashboard's own timers
	float secondsUntilWake() const;

	// Makes the background the one of this game right away, with no fade. For when the screen is black, so coming back to the dashboard
	// doesn't show the old background changing.
	void snapBackgroundTo(const std::string& gameId);


	// Fast boot: the tile grows fully and the StartGame request goes out when it lands, instead of partway through
	void setHoldLaunchForGame(bool hold) { m_holdLaunch = hold; }

	void snapBackgroundTo(const std::string& gameId, const std::string& cuePath);

	// The orbs behind the dashboard. The trophy screens sit on the same ones, so the orbs carry on from one screen to the next.
	void updateAmbient(float deltaSeconds); // shown fully
	void drawAmbient(Renderer::Frame& frame);
	float ambientSecondsUntilWake() const;

private:
	void setActiveTab(Tab tab);
	void applyTabVisibility();
	void updateLaunch(float deltaSeconds);
	void updateTrophyWidget(const GameInfo* featuredGame);
	void send(const Request& request) const;

	Renderer& m_renderer;
	const GameLibrary& m_library;
	const GameSession& m_session;
	std::function<void(const Request&)> m_onRequest;

	std::unique_ptr<AmbientBackground> m_ambient;
float m_ambientAmount = 1.0f; // how much of the orbs the current game's background leaves showing, eased

	std::function<std::optional<TrophySummary>(const std::string&)> m_trophySummarySource;
	std::string m_trophyWidgetGameId;  // the game the trophy widget was last set for
	bool m_trophiesStale = true;       // look at the file again even if the game is the same
	bool m_trophyEvaluated = false;    // the first look has happened (it doesn't animate)
	bool m_trophyWidgetShown = true;   // the game that was landed on has a trophy list
	std::string m_trophyLandingId;     // the game the selection is on
	bool m_trophyWaiting = false;      // the selection moved and hasn't stayed long enough yet
	Uint64 m_trophyLandAtNs = 0;       // wall clock, so the wait doesn't depend on how many frames were drawn

	float m_rasterScale = 1.0f;

	EmptyState m_emptyState{ m_renderer };
	RecentlyPlayedRow m_recentlyPlayedRow{ m_renderer };
	CollectionGrid m_collectionGrid{ m_renderer };
	TabFader m_tabs;
	FocusManager m_focus;
	NavBar m_navBar{ m_renderer };
	WidgetRow m_widgetRow{ m_renderer };
	std::unique_ptr<GameBackground> m_background; // created in create(), because it needs the renderer's pipelines

	// Launch animation
	GameTile* m_launchTile = nullptr; // set for as long as the launch runs
	std::string m_launchCuePath;
	SDL_FRect m_launchStartRect{};
	bool m_launchWasClipped = false;
	bool m_launchWasFocused = false;
	float m_launchStartCornerRadius = 0.0f;
	float m_launchSeconds = 0.0f;
	bool m_launchFadeRequested = false; // the StartGame request has gone out
	Tile m_launchDim{ 0.0f, 0.0f, Renderer::designWidth, Renderer::designHeight, Renderer::defaultClearColor };

	bool m_holdLaunch = false;
};
