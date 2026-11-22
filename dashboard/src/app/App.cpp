#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include "app/App.h"
#include "core/Constants.h"
#include "core/PlayStation.h"
#include "savedata/MemoryCardFormat.h"
#include "ui/layouts/Layout.h"

using namespace layout;

// Holding left/right on the d-pad or stick
static constexpr float navRepeatDelaySeconds    = 0.35f; // hold this long before it starts scrolling
static constexpr float navRepeatIntervalSeconds = 0.06f; // time per tile while scrolling (smaller = faster)

// The longest step the animations are given. A longer gap between frames was a stall (like dragging the window), not time that passed on screen.
static constexpr float maxDeltaSeconds = 0.05f;

// The bars around a game's 4:3 picture are black. The dashboard uses Renderer::defaultClearColor.
static constexpr SDL_FColor gameClearColor{ 0.0f, 0.0f, 0.0f, 1.0f };

static constexpr float launchGrowSeconds = 0.45f;
static constexpr float launchEndSize = Renderer::designHeight; // the tile ends up a square this big, centred

static constexpr float launchFadeStartFraction = 0.4f; // how far through the grow the black fade begins (1.0 = only after it lands)

static constexpr const char* playHistoryKeyPrefix = "lastPlayed.";
static constexpr const char* playtimeKeyPrefix = "playtime.";

static constexpr size_t maxSwitcherGames = 3;


static float interpolate(float from, float to, float progress) { return from + (to - from) * progress; }

static float easeInOutCubic(float progress) { return progress < 0.5f ? 4.0f * progress * progress * progress : 1.0f - std::pow(-2.0f * progress + 2.0f, 3.0f) / 2.0f; }


App::App() {
	m_gamepad.setRepeat(navRepeatDelaySeconds, navRepeatIntervalSeconds);

	// A tap on the PS button toggles the control center. Holding it goes to the dashboard (or back to the game).
	m_guide.setOnTap([this]() { toggleControlCenter(); });
	m_guide.setOnHold([this]() { toggleGame(); });

	// The session counts the time played and reports it here, to be saved and shown on the tiles
	m_session.setOnPlaytime([this](const std::string& gameId, int64_t seconds) { onPlaytimeCommitted(gameId, seconds); });
}


App::~App() {
	// The console, its audio device and its controller all use SDL, so they have to go before SDL_Quit below
	m_session.stop(); // also writes the play time and the memory card

	m_gamepad.close();

	// The tiles and the game view hold GPU resources, so they go before the renderer does
	if (m_renderer.device()) SDL_WaitForGPUIdle(m_renderer.device());
	m_gameView.release();
	m_navBar.clear();
	m_widgetRow.clear();
	m_collectionGrid.clear();
	m_recentlyPlayedRow.clear();
	m_crashScreen.clear();
	m_emptyState.clear();
	m_controlCenterMenu.reset();
	m_optionsMenu.reset();
	m_savesMenu.reset();
	m_controlCenter.release();
	m_background.reset();

	m_renderer.shutdown();

	TTF_Quit();
	SDL_Quit();
}


bool App::initialize() {
	if (!TTF_Init()) {
		std::cout << "TTF_Init failed: " << SDL_GetError() << std::endl;
		return false;
	}

	// SDL's own Switch controller driver. With it off the Pro controller goes through Apple's GameController framework, which SDL can't send the Home LED command through.
	SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_SWITCH, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_ENHANCED_REPORTS, "1");

	if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
		std::cout << "SDL_Init failed: " << SDL_GetError() << std::endl;
		return false;
	}

	if (!m_renderer.initialize("Echo", 1280, 720)) return false;

	if (!m_gameView.build()) {
		std::cout << "Could not create the game view: " << SDL_GetError() << std::endl;
		return false;
	}

	if (const char* basePath = SDL_GetBasePath()) {
		m_library.loadDatabase(std::string(basePath) + "data/games.db",
		                       std::string(basePath) + "boxart");
	}

	m_prefs.load();
	m_userData.load();

	if (char* preferencesPath = SDL_GetPrefPath(nullptr, "Echo")) {
		m_saveStore.setRootFolder(std::string(preferencesPath) + "saves");
		SDL_free(preferencesPath);
	}

	m_library.scan(m_prefs.getString("gamesFolder"));

	setEmulatorFatalThrows(true);

	buildUI();

	return true;
}


void App::run() {
	m_isRunning = true;
	m_lastFrameNs = SDL_GetTicksNS();

	while (m_isRunning) {
		// The emulator, through the audio queue, paces a running game, so there is nothing to wait for: every pass is a frame
		const bool gameRunning = m_state == AppState::GameRunning && !m_controlCenter.isOpen();

		// With nothing due, wait for something to happen. Otherwise just look at what is already waiting.
		SDL_Event event;
		bool haveEvent;
		if (m_scheduler.mustStep(gameRunning)) {
			haveEvent = SDL_PollEvent(&event);
		}
		else {
			haveEvent = SDL_WaitEventTimeout(&event, waitTimeoutMs());
			m_scheduler.noteSlept();
		}

		// Every event is handled. The first one that needs a frame gives the reason for it.
		const char* reason = nullptr;
		while (haveEvent) {
			const char* why = handleEvent(event);
			if (!reason) reason = why;
			haveEvent = SDL_PollEvent(&event);
		}

		if (m_guide.update() && !reason) reason = "PS button held";
		if (applyPendingRasterRebuild() && !reason) reason = "window resized";
		if (!reason && nextWakeSeconds() <= 0.0f) reason = "timer";

		const char* detail = nullptr;
		reason = m_scheduler.decide(gameRunning, reason, detail);
		if (!reason) continue; // nothing needs drawing: back to waiting

		// Time since the last frame, worked out once for every kind of screen.
		// elapsedSeconds is the real gap, which stepGame() counts play time from (with its own cap).
		// deltaSeconds is what the animations get. It is about one display frame, not the real gap, because the real gap isn't a good
		// measure just after the app wakes up (see FrameScheduler::animationDelta). A running game keeps the real gap, capped so a stall
		// doesn't cause a huge jump.
		const Uint64 nowNs = SDL_GetTicksNS();
		const float frameSeconds = frameIntervalSeconds();
		const bool slept = m_scheduler.takeSlept();
		if (slept) m_lastFrameNs = nowNs - static_cast<Uint64>(frameSeconds * 1.0e9f); // time asleep isn't animation time
		const double elapsedSeconds = static_cast<double>(nowNs - m_lastFrameNs) / 1.0e9;
		const float deltaSeconds = !gameRunning
			? FrameScheduler::animationDelta(static_cast<float>(elapsedSeconds), frameSeconds)
			: std::min(static_cast<float>(elapsedSeconds), maxDeltaSeconds);
		m_lastFrameNs = nowNs;

		m_drewFrame = false;
		if (m_state == AppState::GameRunning) stepGame(deltaSeconds, elapsedSeconds);
		else if (m_state == AppState::Crashed) stepCrash(deltaSeconds);
		else stepDashboard(deltaSeconds);

		// What is still moving, asked after the step, because the step is what starts and finishes movements
		const bool askAnimating = !gameRunning && m_drewFrame;
		const Uint64 doneNs = SDL_GetTicksNS();
		m_scheduler.frameFinished(gameRunning, m_drewFrame, askAnimating ? animatingComponent() : nullptr, doneNs);
	}
}


// The window was resized a moment ago (see handleEvent). Once it has settled, the text and icons are rasterized again at the new scale.
// While a running game has the screen there is nothing on it that is rasterized at that scale, so the rebuild waits until the dashboard,
// the crash screen or the control center is up. Returns whether it rebuilt.
bool App::applyPendingRasterRebuild() {
	if (m_rasterRebuildAt == 0 || SDL_GetTicks() < m_rasterRebuildAt) return false;
	if (m_state == AppState::GameRunning && !m_controlCenter.isOpen()) return false;

	m_rasterRebuildAt = 0;
	rebuildRasterTiles();
	return true;
}


// How long one frame lasts on the display the window is on: 1/120 s on a ProMotion screen
float App::frameIntervalSeconds() const {
	const SDL_DisplayID display = SDL_GetDisplayForWindow(m_renderer.window());
	const SDL_DisplayMode* mode = display ? SDL_GetCurrentDisplayMode(display) : nullptr;
	const float hz = (mode && mode->refresh_rate >= 24.0f) ? mode->refresh_rate : 60.0f;
	return 1.0f / hz;
}


// How long the main loop may sleep waiting for an event: until the nearest thing that happens on a clock
int App::waitTimeoutMs() const {
	const float wake = nextWakeSeconds();

	if (std::isinf(wake)) return -1;
	return std::max(1, static_cast<int>(std::ceil(wake * 1000.0f)));
}


// Seconds until the nearest thing that needs a frame without anyone pressing anything: the PS button's hold time, the window resize
// settling, a frame that couldn't be drawn being tried again, and what the dashboard keeps on a clock (the controller widget's refresh,
// the save icons flipping through their frames)
float App::nextWakeSeconds() const {
	float wake = m_guide.secondsUntilHold();

	if (m_rasterRebuildAt != 0) {
		const Uint64 nowMs = SDL_GetTicks();
		wake = std::min(wake, m_rasterRebuildAt > nowMs ? static_cast<float>(m_rasterRebuildAt - nowMs) / 1000.0f : 0.0f);
	}

	wake = std::min(wake, m_scheduler.secondsUntilRetry(SDL_GetTicksNS()));

	// Only what is updated on the screen that is up counts: the others would be due forever
	if (m_state == AppState::Dashboard || m_state == AppState::GameIdle || m_state == AppState::Launching) {
		wake = std::min(wake, m_widgetRow.secondsUntilWake());
		if (m_savesMenuOpen) wake = std::min(wake, m_savesMenu->secondsUntilWake());
	}

	return wake;
}


// What is still moving on the screen that is up. It mirrors what that screen's step function updates: a component that isn't
// updated can't finish moving, so asking it would keep the app awake for nothing.
const char* App::animatingComponent() const {
	if (m_fade.isActive()) return "screen fade";
	if (m_gamepad.isHolding()) return "direction held";

	if (m_state == AppState::Crashed) return m_crashScreen.isAnimating() ? "crash screen" : nullptr;

	if (m_controlCenter.isAnimating()) return "control center";
	if (m_controlCenterMenuOpen && m_controlCenterMenu->isAnimating()) return "control center menu";

	// A game with the control center open over it: nothing else is on screen
	if (m_state == AppState::GameRunning) return nullptr;

	// The dashboard. (The empty-state text never animates, so it isn't asked.)
	if (m_state == AppState::Launching) return "launch animation";
	if (m_tabs.isAnimating()) return "tab fade";
	if (m_background && m_background->isAnimating()) return "background";
	if (m_navBar.isAnimating()) return "nav bar";
	if (m_widgetRow.isAnimating()) return "widgets";
	if (m_collectionGrid.isAnimating()) return "collection grid";
	if (m_recentlyPlayedRow.isAnimating()) return "recently played row";
	if (m_optionsMenuOpen && m_optionsMenu->isAnimating()) return "options menu";
	if (m_savesMenuOpen && m_savesMenu->isAnimating()) return "saves menu";

	return nullptr;
}


void App::frameDrawn() {
	m_drewFrame = true;
}


// Whether an event can have changed what's on screen, and what to call it if so. Anything not listed here (a stick drifting, the mouse moving,
// a controller reporting its battery) never causes a frame. A stick that is pushed far enough to navigate does: that comes back from
// m_gamepad.handleEvent() in handleEvent().
static const char* reasonForEvent(const SDL_Event& event) {
	const Uint32 type = event.type;

	if (type >= SDL_EVENT_WINDOW_FIRST && type <= SDL_EVENT_WINDOW_LAST) return "window";
	if (type >= SDL_EVENT_DISPLAY_FIRST && type <= SDL_EVENT_DISPLAY_LAST) return "display";

	switch (type) {
		case SDL_EVENT_KEY_DOWN:
		case SDL_EVENT_KEY_UP:
			return "keyboard";

		case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
		case SDL_EVENT_GAMEPAD_BUTTON_UP:
			return "gamepad button";

		case SDL_EVENT_GAMEPAD_ADDED:
		case SDL_EVENT_GAMEPAD_REMOVED:
		case SDL_EVENT_GAMEPAD_REMAPPED:
			return "gamepad connected or removed";

		case SDL_EVENT_DROP_BEGIN:
		case SDL_EVENT_DROP_FILE:
		case SDL_EVENT_DROP_TEXT:
		case SDL_EVENT_DROP_POSITION:
		case SDL_EVENT_DROP_COMPLETE:
			return "file drop";

		default:
			return nullptr;
	}
}


const char* App::handleEvent(const SDL_Event& event) {
	if (event.type == SDL_EVENT_QUIT) {
		m_isRunning = false;
		return nullptr;
	}

	// The PS button (and F1, its stand-in) belongs to Echo: it is caught before anything else and never reaches the emulated controller
	// or the dashboard navigation. (The Select + Start hold still toggles the emulated controller's analog mode.)
	// A tap toggles the control center and a hold goes to the dashboard. GuideButton works out which, and reports through the
	// callbacks set in the constructor.
	if (m_guide.handleEvent(event)) return "PS button";

	const char* reason = reasonForEvent(event);

	const bool isHotplug = (event.type == SDL_EVENT_GAMEPAD_ADDED || event.type == SDL_EVENT_GAMEPAD_REMOVED);

	if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED){
		m_rasterRebuildAt = SDL_GetTicks() + 150;
	}
	else if (isHotplug){
		m_widgetRow.requestControllerUpdate();
	}
	else if (event.type == SDL_EVENT_DROP_FILE){
		handleDroppedPath(event.drop.data);
	}

	// The dashboard's controller input tracks plugging and unplugging all the time, but only reacts to presses while the dashboard is on screen
	// (The control center counts as "on screen" even over a running game: the console is frozen and Circle has to close it)
	const bool wantsNavigation = m_state != AppState::GameRunning || m_controlCenter.isOpen();
	if (wantsNavigation || isHotplug) {
		const NavInput padInput = m_gamepad.handleEvent(event);
		if (wantsNavigation) {
			navigate(padInput);
			if (padInput != NavInput::None) reason = "navigation";
		}
	}

	// The console's controller ports follow the dashboard's player slots. This runs in every state, so a game idling
	// behind the dashboard doesn't miss a replug. It has to come after m_gamepad has seen the event.
	if (isHotplug && m_session.isLoaded()) m_session.syncControllers(m_gamepad);

	return reason;
}


void App::stepDashboard(float deltaSeconds) {
	navigate(m_gamepad.update(deltaSeconds));
	updateLaunch(deltaSeconds);

	m_tabs.update(deltaSeconds);
	applyTabVisibility();

	const GameInfo* featuredGame = m_recentlyPlayedRow.selectedGame();
	m_background->setGame(featuredGame ? featuredGame->id : std::string());
	m_background->update(deltaSeconds);

	m_navBar.update(deltaSeconds);
	m_widgetRow.update(deltaSeconds);

	m_collectionGrid.update(deltaSeconds);

	// The featured game is suspended when it is the loaded game and the console is paused behind the dashboard
	const bool isFeaturedGameSuspended = m_state == AppState::GameIdle && featuredGame && featuredGame->id == m_session.gameId();
	m_recentlyPlayedRow.setSuspended(isFeaturedGameSuspended);

	m_recentlyPlayedRow.update(deltaSeconds);
	m_emptyState.update(deltaSeconds);

	if (m_optionsMenuOpen) m_optionsMenu->update(deltaSeconds);
	if (m_savesMenuOpen) m_savesMenu->update(deltaSeconds);
	if (m_controlCenterMenuOpen) m_controlCenterMenu->update(deltaSeconds);
	m_controlCenter.update(deltaSeconds);

	Renderer::Frame frame;
	if (m_renderer.beginFrame(frame, contentClipTop)) {
		frame.draw(*m_background);
		m_navBar.draw(frame);
		m_widgetRow.draw(frame);
		m_collectionGrid.draw(frame);
		m_recentlyPlayedRow.draw(frame);
		m_emptyState.draw(frame);

		if (m_optionsMenuOpen) frame.draw(*m_optionsMenu);
		if (m_savesMenuOpen) frame.draw(*m_savesMenu);
		m_controlCenter.draw(frame);
		if (m_controlCenterMenuOpen) frame.draw(*m_controlCenterMenu);
		if (m_state == AppState::Launching) drawLaunch(frame);
		m_fade.draw(frame);

		m_renderer.endFrame(frame);
		frameDrawn();
	}

	m_fade.update(deltaSeconds);
}


void App::stepGame(float deltaSeconds, double elapsedSeconds) {
	const Uint64 frameStartMs = SDL_GetTicks();

	// The control center freezes the console: no frames run, no play time counts and the audio stays paused
	if (m_controlCenter.isOpen()) {
		stepGameFrozen(deltaSeconds);
		return;
	}

	try {
		m_session.runFrame(deltaSeconds, elapsedSeconds);
	}
	catch (const EmulatorFatalError& error) {
		showCrashScreen(error.what());
		return;
	}

	// The upload is its own copy pass, so it happens before the frame's render pass begins
	m_gameView.upload(m_session.displayFrame());

	m_controlCenter.update(deltaSeconds); // it can still be fading out over the game after being closed

	Renderer::Frame frame;
	if (m_renderer.beginFrame(frame, contentClipTop)) {
		frame.draw(m_gameView);
		m_controlCenter.draw(frame);
		m_fade.draw(frame);
		m_renderer.endFrame(frame);
		frameDrawn();
	}

	m_fade.update(deltaSeconds);

	// With no audio to pace the console, the session waits out the rest of the frame
	m_session.paceFrame(frameStartMs);
}


// A game is loaded but the control center is open over it. The last frame stays on screen (the game view keeps its texture), dimmed.
void App::stepGameFrozen(float deltaSeconds) {
	navigate(m_gamepad.update(deltaSeconds));
	m_controlCenter.update(deltaSeconds);
	if (m_controlCenterMenuOpen) m_controlCenterMenu->update(deltaSeconds);

	Renderer::Frame frame;
	if (m_renderer.beginFrame(frame, contentClipTop)) {
		frame.draw(m_gameView);
		m_controlCenter.draw(frame);
		if (m_controlCenterMenuOpen) frame.draw(*m_controlCenterMenu);
		m_fade.draw(frame);
		m_renderer.endFrame(frame);
		frameDrawn();
	}

	m_fade.update(deltaSeconds);
}


void App::buildUI() {
	m_rasterScale = m_renderer.computeRasterScale();

	m_background = std::make_unique<GameBackground>(m_renderer.device(), m_renderer.rectanglePipeline(), m_renderer.imagePipeline(), m_renderer.textPipeline(), m_renderer.sampler());
	m_background->setCreditFont(fontItalic, 20);
	m_background->setRasterScale(m_rasterScale);

	m_focus.setComponent(FocusManager::RowCollection, &m_collectionGrid);
	m_focus.setComponent(FocusManager::RowGames, &m_recentlyPlayedRow);

	m_focus.setOnChanged([this]() {
		// Landing on a tab selects it, no press needed
		if (const std::optional<Tab> tab = m_navBar.tabOf(m_focus.focusedTile())) setActiveTab(*tab);
	});

	rebuildLibrary();

	m_navBar.build(m_rasterScale);
	m_focus.addTile(FocusManager::RowNav, m_navBar.recentlyPlayedTab());
	m_focus.addTile(FocusManager::RowNav, m_navBar.collectionTab());
	m_focus.addTile(FocusManager::RowNav, m_navBar.searchIcon());
	m_focus.addTile(FocusManager::RowNav, m_navBar.trophiesIcon());

	// Moving up out of a tab's content lands on that tab, whichever tile was selected
	m_focus.setLeaveTarget(FocusManager::RowGames, m_navBar.recentlyPlayedTab());
	m_focus.setLeaveTarget(FocusManager::RowCollection, m_navBar.collectionTab());

	m_widgetRow.build(m_rasterScale, [this]() {
		std::vector<ControllerStatus> statuses;
		for (const ControllerInput::ControllerInfo& info : m_gamepad.getControllers()) {
			statuses.push_back({ info.playerNumber, info.batteryPercent, info.charging });
		}
		return statuses;
	});
	m_focus.addTile(FocusManager::RowWidgets, m_widgetRow.trophiesTile());

	applyTabVisibility();

	// Start on the games row, or on the nav row when there are no games to focus
	m_focus.focusRow(m_recentlyPlayedRow.empty() ? FocusManager::RowNav : FocusManager::RowGames, false);

	m_optionsMenu = std::make_unique<MenuTile>(m_renderer.rectanglePipeline(), m_renderer.textPipeline(), m_renderer.sampler());
	m_optionsMenu->setFont(fontRegular, 24);
	m_optionsMenu->setRasterScale(m_rasterScale);

	m_savesMenu = std::make_unique<SavesMenuTile>(m_renderer.rectanglePipeline(), m_renderer.textPipeline(), m_renderer.imagePipeline(), m_renderer.sampler(), m_renderer.pixelSampler());
	m_savesMenu->setFont(fontRegular, 24);
	m_savesMenu->setRasterScale(m_rasterScale);

	m_controlCenterMenu = std::make_unique<MenuTile>(m_renderer.rectanglePipeline(), m_renderer.textPipeline(), m_renderer.sampler());
	m_controlCenterMenu->setFont(fontRegular, 24);
	m_controlCenterMenu->setRasterScale(m_rasterScale);
	m_controlCenterMenu->setImagePipeline(m_renderer.imagePipeline());

	m_controlCenter.setFont(fontRegular, 20);
	m_controlCenter.setRasterScale(m_rasterScale);
	m_controlCenter.setBoxArtPipelines(m_renderer.rectanglePipeline(), m_renderer.imagePipeline(), m_renderer.sampler());
	buildControlCenter();
}


void App::rebuildRasterTiles() {
	const float newScale = m_renderer.computeRasterScale();
	if (newScale <= 0.0f || std::abs(newScale - m_rasterScale) < 0.001f) return;
	m_rasterScale = newScale;

	m_navBar.setRasterScale(m_rasterScale);
	m_widgetRow.setRasterScale(m_rasterScale);
	m_collectionGrid.setRasterScale(m_rasterScale);
	m_recentlyPlayedRow.setRasterScale(m_rasterScale);
	m_crashScreen.setRasterScale(m_rasterScale);
	m_emptyState.setRasterScale(m_rasterScale);
	m_optionsMenu->setRasterScale(m_rasterScale);
	m_savesMenu->setRasterScale(m_rasterScale);
	m_controlCenter.setRasterScale(m_rasterScale);
	m_controlCenterMenu->setRasterScale(m_rasterScale);
	m_background->setRasterScale(m_rasterScale);
	if (m_optionsMenuOpen) buildOptionsMenu();
	if (m_savesMenuOpen) buildSavesMenu();
	if (m_controlCenterMenuOpen) buildControlCenterMenu();
	buildControlCenter();
}


void App::navigate(NavInput nav) {
	if (m_state == AppState::Launching || m_fade.isActive()) return; // no input while a transition runs

	// On the crash screen the only thing to do is leave it
	if (m_state == AppState::Crashed) {
		if (nav == NavInput::Select) m_fade.begin([this]() { leaveCrashScreen(); });
		return;
	}

	// The control center sits on top of everything, so it gets the controller before any menu does
	if (m_controlCenter.isOpen()) {
		if (m_controlCenterMenuOpen) navigateControlCenterMenu(nav);
		else navigateControlCenter(nav);
		return;
	}

	// The saves menu sits on top of the options menu, so it gets the controller first
	if (m_savesMenuOpen) {
		navigateSavesMenu(nav);
		return;
	}

	// The options menu owns the controller while it is open
	if (m_optionsMenuOpen) {
		navigateOptionsMenu(nav);
		return;
	}

	if (nav == NavInput::Back) return;

	if (nav == NavInput::Options) {
		GameTile* tile = nullptr;
		if (m_focus.currentRow() == FocusManager::RowGames) tile = m_recentlyPlayedRow.selectedTile();
		else if (m_focus.currentRow() == FocusManager::RowCollection) tile = m_collectionGrid.selectedTile();

		if (tile) openOptionsMenu(tile);
		return;
	}

	// X on a game starts it (or, if it's the game that's idling, goes back to it). Everywhere else Select behaves as before.
	if (nav == NavInput::Select) {
		const GameInfo* game = nullptr;
		GameTile* tile = nullptr;
		if (m_focus.currentRow() == FocusManager::RowGames) {
			game = m_recentlyPlayedRow.selectedGame();
			tile = m_recentlyPlayedRow.selectedTile();
		}
		else if (m_focus.currentRow() == FocusManager::RowCollection) {
			game = m_collectionGrid.selectedGame();
			tile = m_collectionGrid.selectedTile();
		}

		// Disc 1 for now. Picking a disc for multi-disc games comes later.
		if (game && !game->discs.empty()) {
			const std::string& cuePath = game->discs.front().cuePath;

			if (m_state == AppState::Dashboard) {
				beginLaunch(cuePath, tile);
			}
			else if (cuePath == m_session.cuePath()) {
				m_fade.begin([this]() { resumeGame(); });
			}
			else {
				// One game at a time. Closing the idle game from the dashboard comes with the notification overlay.
				std::cout << "Echo: A game is already loaded. Press the PS button (or F1) to go back to it, Escape closes it." << std::endl;
			}
			return;
		}
	}

	if (nav == NavInput::Search) m_focus.focusTile(m_navBar.searchIcon());
	else m_focus.navigate(nav);
}


void App::setActiveTab(Tab tab) {
	if (!m_tabs.setActive(tab)) return;

	m_navBar.setActiveTab(tab);

	// Each row belongs to one tab
	const bool recent = (tab == Tab::RecentlyPlayed);
	m_focus.setRowEnabled(FocusManager::RowCollection, !recent);
	m_focus.setRowEnabled(FocusManager::RowGames, recent);
	m_focus.setRowEnabled(FocusManager::RowWidgets, recent);

	applyTabVisibility();
}


void App::applyTabVisibility() {
	const float recentOpacity = m_tabs.opacity(Tab::RecentlyPlayed);

	m_recentlyPlayedRow.setOpacity(recentOpacity);
	m_collectionGrid.setOpacity(m_tabs.opacity(Tab::Collection));

	// The widgets sit with the Recently Played tab
	m_widgetRow.setOpacity(recentOpacity);

	m_background->setOpacity(recentOpacity);
}


void App::handleDroppedPath(const char* dropped) {
	// Only while the "no games" screen is up
	if (!m_library.empty()) return;

	const std::string folder = GameLibrary::folderFromDroppedPath(dropped);
	if (folder.empty()) return;

	m_prefs.setString("gamesFolder", folder);
	m_prefs.save();

	m_library.scan(folder);
	rebuildLibrary();
}


void App::rebuildLibrary() {
	applyPlayHistory();
	m_recentlyPlayedRow.build(m_library, m_rasterScale);
	m_collectionGrid.build(m_library, m_rasterScale);
	m_emptyState.build(m_library, m_rasterScale);

	applyTabVisibility();
}


// The session starts the console. This gives it the screen, and makes the rest of the app aware of it.
bool App::startGame(const std::string& cuePath, const std::string& gameId, const std::string& gameName, const std::vector<std::string>& discCuePaths) {
	EnhancementSettings enhancementSettings;
	enhancementSettings.internalResolutionScale = 3; // temporary: replace with the saved setting once the dashboard has a toggle

	if (!m_session.start(cuePath, gameId, gameName, discCuePaths, enhancementSettings)) return false;

	// Whoever launched the game is the lowest player present, so close any gap below them: a lone player 2 becomes player 1,
	// in the game and on the dashboard. The widget row shows the new numbers.
	m_gamepad.compactSlots();
	m_widgetRow.requestControllerUpdate();

	// The controllers were plugged in before this console existed, so it never saw SDL announce them. Hand it the current players now.
	m_session.syncControllers(m_gamepad);
	m_state = AppState::GameRunning;
	m_renderer.setClearColor(gameClearColor);

	showGameInSwitcher(gameId);

	std::cout << "Echo: Launching " << cuePath << std::endl;

	recordPlayed(gameId);
	updateWindowTitle();
	return true;
}


// Switches between the dashboard and the game. This is what holding the PS button does.
void App::toggleGame() {
	if (m_fade.isActive()) return; // already switching

	// With no game to switch to, this just closes the control center and the menus (the saves menu closes with the options menu)
	if (m_state == AppState::Dashboard) {
		closeControlCenter(true);
		closeOptionsMenu();
		return;
	}

	// If the control center is open over the game it goes away at the black. Pausing first means it doesn't resume the audio on its way out.
	if (m_state == AppState::GameRunning) m_fade.begin([this]() { pauseGame(); closeControlCenter(true); });
	else if (m_state == AppState::GameIdle) m_fade.begin([this]() { closeControlCenter(true); closeOptionsMenu(); resumeGame(); });
}


void App::toggleControlCenter() {
	if (m_fade.isActive()) return; // a transition is running
	if (m_state == AppState::Launching || m_state == AppState::Crashed) return;

	if (m_controlCenter.isOpen()) closeControlCenter();
	else openControlCenter();
}


void App::openControlCenter() {
	if (m_controlCenter.isOpen()) return;

	// Over a running game this is a pause: the same bookkeeping as pauseGame(), but the game stays on screen. Over the dashboard there's nothing to pause.
	if (m_state == AppState::GameRunning) {
		m_session.pause();
	}

	m_controlCenter.setDiscChangerVisible(m_session.isLoaded() && m_session.discCuePaths().size() > 1);
	m_controlCenter.open();
}


void App::closeControlCenter(bool immediate) {
	if (!m_controlCenter.isOpen() && !(immediate && m_controlCenter.isVisible())) return;

	closeControlCenterMenu();

	const bool wasOpen = m_controlCenter.isOpen();
	m_controlCenter.close(immediate);

	// The game picks up where it stopped. (The overlay fades out over it, which is why that doesn't wait.)
	if (wasOpen && m_state == AppState::GameRunning) m_session.resume();
}


void App::navigateControlCenter(NavInput nav) {
	switch (nav) {
		case NavInput::Back:
			closeControlCenter();
			break;

		case NavInput::Left:
			m_controlCenter.moveSelection(-1);
			break;

		case NavInput::Right:
			m_controlCenter.moveSelection(1);
			break;

		case NavInput::Select:
			selectControlCenterItem();
			break;

		default:
			break;
	}
}


void App::selectControlCenterItem() {
	switch (m_controlCenter.selectedItem()) {
		case ControlCenterItem::Home:
			// Over a running game this is the PS button hold. Anywhere else the dashboard is already there, so it only clears the overlays.
			if (m_state == AppState::GameRunning) {
				toggleGame();
			}
			else {
				closeControlCenter();
				closeOptionsMenu();
			}
			break;

		case ControlCenterItem::DiscChanger:
			openControlCenterMenu(discChangerRows());
			break;

		case ControlCenterItem::Power:
			openControlCenterMenu({ { MenuAction::QuitEcho, "Quit Echo", "" } });
			break;
		
		case ControlCenterItem::Switcher:
			openControlCenterMenu(switcherRows());
			break;

		default:
			break; // the other icons come later
	}
}


std::vector<MenuRowInfo> App::discChangerRows() const {
	std::vector<MenuRowInfo> rows;
	for (int index = 0; index < static_cast<int>(m_session.discCuePaths().size()); ++index) {
		if (m_session.discCuePaths()[index] == m_session.cuePath()) continue; // that disc is already in the console

		rows.push_back({ MenuAction::SwitchDisc, "Disc " + std::to_string(index + 1), "", SDL_FColor{ 1.0f, 1.0f, 1.0f, 1.0f }, index });
	}
	return rows;
}


void App::openControlCenterMenu(std::vector<MenuRowInfo> rows) {
	if (rows.empty()) return;
	m_controlCenterMenu->setRows(std::move(rows));
	buildControlCenterMenu();
	m_controlCenterMenu->openAbove(m_controlCenter.selectedIconCenterX(), m_controlCenter.selectedLabelTop());

	m_controlCenterMenuOpen = true;
}


void App::closeControlCenterMenu() {
	if (!m_controlCenterMenuOpen) return;
	m_controlCenterMenuOpen = false;

	// No rows means the text textures are released while the menu is closed
	m_controlCenterMenu->setRows({});
}


void App::buildControlCenterMenu() {
	m_renderer.uploadNow([this](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		m_controlCenterMenu->build(device, uploadCmd);
	});
}


void App::navigateControlCenterMenu(NavInput nav) {
	switch (nav) {
	case NavInput::Up:
		m_controlCenterMenu->moveSelection(-1);
		break;

	case NavInput::Down:
		m_controlCenterMenu->moveSelection(1);
		break;

	case NavInput::Back:
		closeControlCenterMenu();
		break;

	case NavInput::Select: {
		const MenuRowInfo* selected = m_controlCenterMenu->selectedRow();
		if (!selected) break;

		// Closing clears the rows, so the row is copied first
		const MenuRowInfo row = *selected;
		closeControlCenterMenu();

		runControlCenterMenuAction(row);
		break;
	}

	default:
		break; // everything else is locked out while the menu is open
	}
}


void App::runControlCenterMenuAction(const MenuRowInfo& row) {
	switch (row.action) {
	case MenuAction::SwitchDisc:
		switchDisc(row.argument);
		break;

	case MenuAction::SwitchGame:
		switchGame(*row.game);
		break;

	case MenuAction::QuitEcho:
		m_isRunning = false; // the destructor saves the play time and the memory card
		break;

	default:
		break;
	}
}


// Same as Play Disc in the options menu: the console is closed and started again on the other disc, behind a fade
void App::switchDisc(int discIndex) {
	if (discIndex < 0 || discIndex >= static_cast<int>(m_session.discCuePaths().size())) return;

	switchToDisc(m_session.discCuePaths()[discIndex], m_session.gameId(), m_session.gameName(), m_session.discCuePaths());
}


void App::switchGame(const GameInfo& game) {
	if (game.discs.empty()) return;

	std::vector<std::string> discCuePaths;
	for (const auto& disc : game.discs) discCuePaths.push_back(disc.cuePath);

	// Disc 1, like picking the game on the dashboard
	switchToDisc(discCuePaths.front(), game.id, game.name, discCuePaths);
}


// Closes whatever is loaded and starts this disc, behind a fade. The arguments are copies because stopGame() clears the loaded game's details.
void App::switchToDisc(std::string cuePath, std::string gameId, std::string gameName, std::vector<std::string> discCuePaths) {
	m_fade.begin([this, cuePath, gameId, gameName, discCuePaths]() {
		closeOptionsMenu(); // recordPlayed() rebuilds the tiles, so a menu left open on one of them would point at a tile that is gone
		stopGame();
		closeControlCenter(true);

		startGame(cuePath, gameId, gameName, discCuePaths);
	});
}


std::vector<MenuRowInfo> App::switcherRows() const {
	std::vector<MenuRowInfo> rows;

	// The loaded game was played last, so it comes first in this order. One extra is asked for to make up for skipping it.
	for (const std::string& id : m_library.recentlyPlayed(maxSwitcherGames + 1)) {
		if (id == m_session.gameId()) continue;
		if (rows.size() == maxSwitcherGames) break;

		const GameInfo& info = m_library.at(id);
		rows.push_back({ MenuAction::SwitchGame, info.name, "", SDL_FColor{ 1.0f, 1.0f, 1.0f, 1.0f }, 0, info });
	}
	return rows;
}


void App::showGameInSwitcher(const std::string& gameId) {
	const GameInfo game = m_library.at(gameId);

	m_renderer.uploadNow([&](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		m_controlCenter.setSwitcherArt(game, device, uploadCmd);
	});
}


void App::pauseGame() {
	if (m_state != AppState::GameRunning) return;

	// runFrame() simply stops being called. The session writes the play time and the memory card, and pauses the audio.
	m_session.pause();
	m_state = AppState::GameIdle;
	updateWindowTitle();
	m_renderer.setClearColor(Renderer::defaultClearColor);

	// Coming back from a game always lands on that game: the first tile of Recently Played
	setActiveTab(Tab::RecentlyPlayed);
	m_recentlyPlayedRow.jumpToFirst();
	m_focus.focusRow(FocusManager::RowGames, false);
}


void App::resumeGame() {
	if (m_state != AppState::GameIdle) return;

	m_session.resume();
	m_state = AppState::GameRunning;
	updateWindowTitle();
	m_renderer.setClearColor(gameClearColor);
}


void App::stopGame() {
	// Writes the play time and the memory card, powers the console off and closes its audio
	m_session.stop();
	m_controlCenter.clearSwitcherArt();

	m_state = AppState::Dashboard;
	m_renderer.setClearColor(Renderer::defaultClearColor);

	std::cout << "Echo: Game closed" << std::endl;

	updateWindowTitle();
}


void App::beginLaunch(const std::string& cuePath, GameTile* tile) {
	m_launchTile = tile;
	m_launchCuePath = cuePath;
	m_launchSeconds = 0.0f;
	m_launchStartRect = SDL_FRect{ tile->getX(), tile->getY(), tile->getWidth(), tile->getHeight() };
	m_launchWasClipped = tile->isClippedToContent();
	m_launchStartCornerRadius = tile->getCornerRadius();
	m_launchWasFocused = tile->isFocused();
	tile->setFocused(false); // no focus border while it grows
	m_launchDim.setDrawOpacity(0.0f);

	tile->setDriven(true);
	tile->setClippedToContent(false); // the grid cuts tiles off above the navigation, and a growing tile must not be cut
	m_state = AppState::Launching;
}


void App::updateLaunch(float deltaSeconds) {
	if (m_state != AppState::Launching || !m_launchTile) return;

	m_launchSeconds = std::min(m_launchSeconds + deltaSeconds, launchGrowSeconds);
	const float progress = easeInOutCubic(m_launchSeconds / launchGrowSeconds);

	const float endX = (Renderer::designWidth - launchEndSize) * 0.5f;
	const float endY = (Renderer::designHeight - launchEndSize) * 0.5f;
	m_launchTile->placeAt(interpolate(m_launchStartRect.x, endX, progress),
	                      interpolate(m_launchStartRect.y, endY, progress),
	                      interpolate(m_launchStartRect.w, launchEndSize, progress),
	                      interpolate(m_launchStartRect.h, launchEndSize, progress));
	
	m_launchTile->setCornerRadius(interpolate(m_launchStartCornerRadius, 0.0f, progress));

	// Everything else on the dashboard melts into the background while the tile grows
	m_launchDim.setDrawOpacity(progress);

	// Once it has grown, the tile sits there while the black fade runs over it
	if (!m_fade.isActive() && m_launchSeconds >= launchGrowSeconds * launchFadeStartFraction) {
		m_fade.begin([this]() { finishLaunch(); });
	}
}


void App::drawLaunch(Renderer::Frame& frame) {
	frame.draw(m_launchDim);
	if (m_launchTile) frame.draw(*m_launchTile); // on top of the dim layer, so it isn't dimmed itself
}


void App::finishLaunch() {
	const std::string gameId = m_launchTile->getInfo().id;
	const std::string gameName = m_launchTile->getGameName();

	std::vector<std::string> discCuePaths;
	for (const auto& disc : m_launchTile->getInfo().discs) discCuePaths.push_back(disc.cuePath);

	// The screen is black, so the tile can go back where it belongs and the console can take its time starting
	m_launchTile->setDriven(false);
	m_launchTile->snapToTarget();
	m_launchTile->setCornerRadius(m_launchStartCornerRadius);
	m_launchTile->setFocused(m_launchWasFocused);
	m_launchTile->setClippedToContent(m_launchWasClipped);
	m_launchTile = nullptr;
	m_launchDim.setDrawOpacity(0.0f);

	if (!startGame(m_launchCuePath, gameId, gameName, discCuePaths)) m_state = AppState::Dashboard;
}


// Copies the saved timestamps onto the games. Has to run after every scan, because a scan starts from fresh GameInfo.
void App::applyPlayHistory() {
	for (const std::string& id : m_library.allGames()) {
		if (const std::optional<int64_t> lastPlayed = m_userData.lastPlayed(id)) m_library.setLastPlayed(id, *lastPlayed);
		m_library.setTimePlayedSeconds(id, m_userData.timePlayedSeconds(id));
	}
}


void App::recordPlayed(const std::string& gameId) {
	SDL_Time now = 0;
	SDL_GetCurrentTime(&now); // nanoseconds since 1970
	const int64_t timestamp = now / SDL_NS_PER_SECOND;

	m_userData.setLastPlayed(gameId, timestamp);
	m_userData.save(); // right away, so a crash during the game doesn't lose it

	// Only Recently Played is rebuilt. Rebuilding the Collection grid would throw away its scroll position.
	m_library.setLastPlayed(gameId, timestamp);
	m_recentlyPlayedRow.build(m_library, m_rasterScale);
}

// The session counted play time. Add it to the saved total and tell everything that shows it.
void App::onPlaytimeCommitted(const std::string& gameId, int64_t seconds) {
	const int64_t total = m_userData.addTimePlayedSeconds(gameId, seconds);
	m_userData.save();

	m_library.setTimePlayedSeconds(gameId, total);
	m_recentlyPlayedRow.setTimePlayedSeconds(gameId, total);
	m_collectionGrid.setTimePlayedSeconds(gameId, total);
}


std::vector<MenuRowInfo> App::optionsMenuRows(const GameInfo& info) const {
	std::vector<MenuRowInfo> rows;

	const bool isMultiDisc = info.discs.size() > 1;
	const bool isLoadedGame = m_session.isLoaded() && m_session.gameId() == info.id;

	// Which disc of this game is in the console, or -1 when this game isn't the loaded one
	int loadedDiscIndex = -1;
	if (isLoadedGame) {
		for (int index = 0; index < static_cast<int>(info.discs.size()); ++index) {
			if (info.discs[index].cuePath == m_session.cuePath()) loadedDiscIndex = index;
		}
	}

	// Close is always first, and only on the game that is loaded
	if (isLoadedGame) {
		const std::string closeLabel = (isMultiDisc && loadedDiscIndex >= 0) ? "Close Disc " + std::to_string(loadedDiscIndex + 1) : "Close Game";
		rows.push_back({ MenuAction::CloseGame, closeLabel, "icons/close.svg", SDL_FColor{ 0.75f, 0.30f, 0.30f, 1.0f } });
	}

	// Play is offered for every disc except the one that is in the console. On any other game, loadedDiscIndex is -1, so every disc shows.
	for (int index = 0; index < static_cast<int>(info.discs.size()); ++index) {
		if (index == loadedDiscIndex) continue;

		const std::string playLabel = isMultiDisc ? "Play Disc " + std::to_string(index + 1) : "Play Game";
		rows.push_back({ MenuAction::PlayDisc, playLabel, "icons/disc.svg", SDL_FColor{ 1.0f, 1.0f, 1.0f, 1.0f }, index });
	}

	// The loaded game's card is in the console, so its saves can't be edited from here until it is closed
	if (!isLoadedGame) rows.push_back({ MenuAction::ManageSaves, "Manage Saves", "icons/memorycard.svg" });

	rows.push_back({ MenuAction::ViewTrophies,    "View Echo Trophies", "icons/trophy.svg" });
	rows.push_back({ MenuAction::GameInformation, "Game Information",   "icons/info.svg" });
	rows.push_back({ MenuAction::ToggleFavorite,  "Add to Favorites",   "icons/bookmark.svg" });

	return rows;
}


void App::openOptionsMenu(GameTile* tile) {
	m_optionsGameId = tile->getInfo().id;
	m_optionsTile = tile;

	m_optionsMenu->setRows(optionsMenuRows(tile->getInfo()));
	buildOptionsMenu();
	m_optionsMenu->openBeside(*tile);

	m_optionsMenuOpen = true;
}


void App::closeOptionsMenu() {
	if (!m_optionsMenuOpen) return;
	closeSavesMenu();
	m_optionsTile = nullptr;
	m_optionsMenuOpen = false;

	// No rows means the icon and text textures are released while the menu is closed
	m_optionsMenu->setRows({});
}


void App::buildOptionsMenu() {
	m_renderer.uploadNow([this](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		m_optionsMenu->build(device, uploadCmd);
	});
}


void App::navigateOptionsMenu(NavInput nav) {
	switch (nav) {
	case NavInput::Up:
		m_optionsMenu->moveSelection(-1);
		break;

	case NavInput::Down:
		m_optionsMenu->moveSelection(1);
		break;

	case NavInput::Back:
		closeOptionsMenu();
		break;

	case NavInput::Select: {
		const MenuRowInfo* row = m_optionsMenu->selectedRow();
		if (!row) break;

		// Manage Saves opens a sub menu next to this one instead of closing it
		if (row->action == MenuAction::ManageSaves) {
			openSavesMenu();
			break;
		}

		// Closing clears the rows and the tile, so take what is needed before that
		const MenuAction action = row->action;
		const int argument = row->argument;
		GameTile* tile = m_optionsTile;
		closeOptionsMenu();

		runOptionsAction(action, argument, tile);
		break;
	}

	case NavInput::Left:
	case NavInput::Right: {
		// The saves menu opens towards whichever side has room, so that is the direction that opens it
		const bool towardsSavesMenu = (nav == NavInput::Left) == m_savesMenu->wouldOpenLeftOf(*m_optionsMenu);

		const MenuRowInfo* row = m_optionsMenu->selectedRow();
		if (row && row->action == MenuAction::ManageSaves && towardsSavesMenu) openSavesMenu();
		break;
	}

	default:
		break; // everything else is locked out while the menu is open
	}
}


void App::runOptionsAction(MenuAction action, int argument, GameTile* tile) {
	switch (action) {
	case MenuAction::CloseGame:
		// The same thing Escape does while a game is running
		if (m_session.isLoaded()) stopGame();
		break;

	case MenuAction::PlayDisc: {
		if (!tile) break;

		const GameInfo& info = tile->getInfo();
		if (argument < 0 || argument >= static_cast<int>(info.discs.size())) break;
		const std::string cuePath = info.discs[argument].cuePath;

		// Switching discs is a close followed by a launch. Nothing else is rebuilt in between, so the tile is still valid.
		if (m_session.isLoaded()) stopGame();
		beginLaunch(cuePath, tile);
		break;
	}

	default:
		break; // the other rows come later
	}
}


void App::openSavesMenu() {
	const std::vector<uint8_t> image = m_saveStore.loadCard(m_optionsGameId);

	m_savesMenu->setSaves(savesMenuEntries(image), false);
	m_savesMenu->openBeside(*m_optionsMenu, m_optionsMenu->selectedRowTop());
	buildSavesMenu();

	m_optionsMenu->setSelectionVisible(false);

	m_savesMenuOpen = true;
}


void App::closeSavesMenu() {
	if (!m_savesMenuOpen) return;
	m_optionsMenu->setSelectionVisible(true);
	m_savesMenuOpen = false;

	// No rows means the icon and text textures are released while the menu is closed
	m_savesMenu->clear();
}


void App::buildSavesMenu() {
	m_renderer.uploadNow([this](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		m_savesMenu->build(device, uploadCmd);
	});
}


void App::navigateSavesMenu(NavInput nav) {
	switch (nav) {
	case NavInput::Up:
		m_savesMenu->moveRow(-1);
		break;

	case NavInput::Down:
		m_savesMenu->moveRow(1);
		break;

	case NavInput::Left:
	case NavInput::Right: {
		const int step = (nav == NavInput::Right) ? 1 : -1;

		// Pushing towards the options menu from the top row's edge cell closes this menu: Left when it is on the right, Right when it is on the left
		const bool towardsOptionsMenu = (nav == NavInput::Left) != m_savesMenu->opensLeftOfAnchor();

		if (!m_savesMenu->moveColumn(step) && towardsOptionsMenu && m_savesMenu->isAtTopRowEdgeNextToAnchor()) closeSavesMenu();
		break;
	} 

	case NavInput::Back:
		closeSavesMenu(); // the options menu is still open underneath, on the Manage Saves row
		break;

	case NavInput::Select: {
		const SavesMenuChoice choice = m_savesMenu->activate();
		if (choice.action == SavesMenuAction::DeleteSave) deleteSaveFromCard(choice.firstBlock);
		// ImportExport comes with its own screen later
		break;
	}

	default:
		break;
	}
}


void App::deleteSaveFromCard(int firstBlock) {
	std::vector<uint8_t> image = m_saveStore.loadCard(m_optionsGameId);

	if (MemoryCardFormat::deleteSave(image, firstBlock) && !m_saveStore.saveCard(m_optionsGameId, image.data(), image.size())) {
		std::cout << "Echo: Could not save the memory card for " << m_optionsGameId << std::endl;
		image = m_saveStore.loadCard(m_optionsGameId); // show what is really on disk
	}

	// Stay on the same row, so deleting several saves in a row doesn't send the cursor back to the top
	m_savesMenu->setSaves(savesMenuEntries(image), true);
	buildSavesMenu();
}


std::vector<SavesMenuEntry> App::savesMenuEntries(const std::vector<uint8_t>& image) const {
	std::vector<SavesMenuEntry> entries;
	for (const MemoryCardFormat::SaveEntry& save : MemoryCardFormat::listSaves(image)) {
		entries.push_back({ save, m_saveStore.lastSavedSeconds(m_optionsGameId, save.filename) });
	}
	return entries;
}


// The title shows the game's name only while the game owns the screen. On the dashboard (even with a game paused behind it) it is "Echo".
void App::updateWindowTitle() {
	const bool showGameName = m_state == AppState::GameRunning && !m_session.gameName().empty();
	SDL_SetWindowTitle(m_renderer.window(), showGameName ? m_session.gameName().c_str() : "Echo");
}


void App::showCrashScreen(const std::string& message) {
	std::cout << "FATAL: " << message << std::endl; // the console keeps the same line as before

	const std::string gameName = m_session.gameName(); // stopGame clears it

	// Same teardown as closing the game: the play time up to the crash is saved, the audio closes, the console goes away
	stopGame();

	m_state = AppState::Crashed;
	m_renderer.setClearColor(gameClearColor); // the black background

	m_crashScreen.build(gameName, message, m_rasterScale);
}


void App::leaveCrashScreen() {
	m_crashScreen.clear();

	m_state = AppState::Dashboard;
	m_renderer.setClearColor(Renderer::defaultClearColor);

	// Same landing as coming back from a game: Recently Played, with the game that crashed first in the row
	setActiveTab(Tab::RecentlyPlayed);
	m_recentlyPlayedRow.jumpToFirst();
	m_focus.focusRow(FocusManager::RowGames, false);
}


void App::stepCrash(float deltaSeconds) {
	navigate(m_gamepad.update(deltaSeconds));
	m_crashScreen.update(deltaSeconds);

	Renderer::Frame frame;
	if (m_renderer.beginFrame(frame, contentClipTop)) {
		m_crashScreen.draw(frame);
		m_fade.draw(frame);
		m_renderer.endFrame(frame);
		frameDrawn();
	}

	m_fade.update(deltaSeconds);
}


void App::buildControlCenter() {
	m_renderer.uploadNow([this](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		m_controlCenter.build(device, uploadCmd, m_renderer.textPipeline(), m_renderer.sampler());
	});
}
