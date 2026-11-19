#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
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
static constexpr double longestCountedFrameSeconds = 0.25; // a longer gap between frames was a stall (like the console starting up), not play
static constexpr double playtimeAutosaveSeconds = 60.0;
static constexpr double cardSaveDelaySeconds = 2.0; // how long after a game first writes to its memory card the card is saved to disk

static constexpr size_t maxSwitcherGames = 3;


static float interpolate(float from, float to, float progress) { return from + (to - from) * progress; }

static float easeInOutCubic(float progress) { return progress < 0.5f ? 4.0f * progress * progress * progress : 1.0f - std::pow(-2.0f * progress + 2.0f, 3.0f) / 2.0f; }


App::App() {
	m_gamepad.setRepeat(navRepeatDelaySeconds, navRepeatIntervalSeconds);

	// A tap on the PS button toggles the control center. Holding it goes to the dashboard (or back to the game).
	m_guide.setOnTap([this]() { toggleControlCenter(); });
	m_guide.setOnHold([this]() { toggleGame(); });
}


App::~App() {
	// The console, its audio device and its controller all use SDL, so they have to go before SDL_Quit below
	commitPlaytime();
	commitSaves();
	m_audio.close();
	m_game.reset();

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
		SDL_Event event;
		while (SDL_PollEvent(&event)) {
			handleEvent(event);
		}

		m_guide.update();
		applyPendingRasterRebuild();

		// Time since the last frame, worked out once for every kind of screen.
		// deltaSeconds is what the animations get, capped so a stall doesn't cause a huge jump.
		// elapsedSeconds is the real gap, which stepGame() counts play time from (with its own cap).
		const Uint64 nowNs = SDL_GetTicksNS();
		const double elapsedSeconds = static_cast<double>(nowNs - m_lastFrameNs) / 1.0e9;
		const float deltaSeconds = std::min(static_cast<float>(elapsedSeconds), maxDeltaSeconds);
		m_lastFrameNs = nowNs;

		if (m_state == AppState::GameRunning) stepGame(deltaSeconds, elapsedSeconds);
		else if (m_state == AppState::Crashed) stepCrash(deltaSeconds);
		else stepDashboard(deltaSeconds);
	}
}


// The window was resized a moment ago (see handleEvent). Once it has settled, the text and icons are rasterized again at the new scale.
// While a running game has the screen there is nothing on it that is rasterized at that scale, so the rebuild waits until the dashboard,
// the crash screen or the control center is up.
void App::applyPendingRasterRebuild() {
	if (m_rasterRebuildAt == 0 || SDL_GetTicks() < m_rasterRebuildAt) return;
	if (m_state == AppState::GameRunning && !m_controlCenter.isOpen()) return;

	m_rasterRebuildAt = 0;
	rebuildRasterTiles();
}


void App::handleEvent(const SDL_Event& event) {
	if (event.type == SDL_EVENT_QUIT) {
		m_isRunning = false;
		return;
	}

	// The PS button (and F1, its stand-in) belongs to Echo: it is caught before anything else and never reaches the emulated controller
	// or the dashboard navigation. (The Select + Start hold still toggles the emulated controller's analog mode.)
	// A tap toggles the control center and a hold goes to the dashboard. GuideButton works out which, and reports through the
	// callbacks set in the constructor.
	if (m_guide.handleEvent(event)) return;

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
		if (wantsNavigation) navigate(padInput);
	}

	// The console's controller ports follow the dashboard's player slots. This runs in every state, so a game idling
	// behind the dashboard doesn't miss a replug. It has to come after m_gamepad has seen the event.
	if (isHotplug && m_game) syncGameControllers();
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
	const bool isFeaturedGameSuspended = m_state == AppState::GameIdle && featuredGame && featuredGame->id == m_playingGameId;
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
		m_frameStats.frameDrawn("dashboard");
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

	m_pendingPlaySeconds += std::min(elapsedSeconds, longestCountedFrameSeconds);
	if (m_pendingPlaySeconds >= playtimeAutosaveSeconds) commitPlaytime();

	SDL_UpdateGamepads();

	try {
		m_game->runFrame();
	}
	catch (const EmulatorFatalError& error) {
		showCrashScreen(error.what());
		return;
	}

	// Save the memory card a moment after the game wrote to it, so a multi-sector save finishes first
	if (m_game->getMemoryCard().hasUnsavedChanges()) {
		m_cardUnsavedSeconds += deltaSeconds;
		if (m_cardUnsavedSeconds >= cardSaveDelaySeconds) commitSaves();
	}

	m_game->drainAudio(m_audioScratch);
	m_audio.queue(m_audioScratch);

	// The upload is its own copy pass, so it happens before the frame's render pass begins
	m_gameView.upload(m_game->getDisplayFrame());

	m_controlCenter.update(deltaSeconds); // it can still be fading out over the game after being closed

	Renderer::Frame frame;
	if (m_renderer.beginFrame(frame, contentClipTop)) {
		frame.draw(m_gameView);
		m_controlCenter.draw(frame);
		m_fade.draw(frame);
		m_renderer.endFrame(frame);
		m_frameStats.frameDrawn("game");
	}

	m_fade.update(deltaSeconds);

	// Frame pacing. The audio queue does the waiting, so this only matters when there's no sound.
	if (!m_audio.isOpen()) {
		const Uint64 frameBudgetMs = Hardware::MILLISECONDS_PER_FRAME;
		const Uint64 elapsedMs = SDL_GetTicks() - frameStartMs;
		if (elapsedMs < frameBudgetMs) {
			SDL_Delay(static_cast<Uint32>(frameBudgetMs - elapsedMs));
		}
	}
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
		m_frameStats.frameDrawn("game (frozen)");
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
			else if (cuePath == m_gameCuePath) {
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


bool App::startGame(const std::string& cuePath, const std::string& gameId) {
	if (m_game) return false; // one game at a time

	const char* basePath = SDL_GetBasePath();
	if (!basePath) return false;

	// The BIOS is copied next to the executable by CMake, so this works from any working directory
	const std::string biosPath = std::string(basePath) + "assets/SCPH1001.BIN";

	EnhancementSettings enhancementSettings;
	enhancementSettings.internalResolutionScale = 3; // temporary: replace with the saved setting once the dashboard has a toggle

	std::unique_ptr<PlayStation> game = std::make_unique<PlayStation>(enhancementSettings);
	if (!game->powerOn(biosPath, cuePath)) {
		std::cout << "Echo: Could not power on the console. Check the BIOS (" << biosPath << ") and the disc (" << cuePath << ")." << std::endl;
		return false;
	}

	// Slot 1 holds this game's own memory card. A game with none yet gets a blank formatted one.
	const std::vector<uint8_t> cardImage = m_saveStore.loadCard(gameId);
	game->getMemoryCard().loadImage(cardImage.data(), cardImage.size());
	m_cardUnsavedSeconds = 0.0;

	// No sound is not fatal, the game just runs without it
	m_audio.open();

	m_game = std::move(game);

	// Whoever launched the game is the lowest player present, so close any gap below them: a lone player 2 becomes player 1,
	// in the game and on the dashboard. The widget row shows the new numbers.
	m_gamepad.compactSlots();
	m_widgetRow.requestControllerUpdate();

	// The controllers were plugged in before this console existed, so it never saw SDL announce them. Hand it the current players now.
	syncGameControllers();
	m_gameCuePath = cuePath;
	m_state = AppState::GameRunning;
	m_renderer.setClearColor(gameClearColor);

	showGameInSwitcher(gameId);

	std::cout << "Echo: Launching " << cuePath << std::endl;
	return true;
}


void App::syncGameControllers() {
	if (!m_game) return;

	// Player 1 is port 1 and player 2 is port 2. A port with nobody on it gets 0, which leaves it without a host gamepad.
	for (int port = 0; port < PlayStation::controllerPortCount; ++port) {
		m_game->setController(port, m_gamepad.idForSlot(port + 1));
	}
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
		commitPlaytime();
		commitSaves();
		m_audio.pause();
	}

	m_controlCenter.setDiscChangerVisible(m_game && m_playingDiscCuePaths.size() > 1);
	m_controlCenter.open();
}


void App::closeControlCenter(bool immediate) {
	if (!m_controlCenter.isOpen() && !(immediate && m_controlCenter.isVisible())) return;

	closeControlCenterMenu();

	const bool wasOpen = m_controlCenter.isOpen();
	m_controlCenter.close(immediate);

	// The game picks up where it stopped. (The overlay fades out over it, which is why that doesn't wait.)
	if (wasOpen && m_state == AppState::GameRunning) m_audio.resume();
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
	for (int index = 0; index < static_cast<int>(m_playingDiscCuePaths.size()); ++index) {
		if (m_playingDiscCuePaths[index] == m_gameCuePath) continue; // that disc is already in the console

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
	if (discIndex < 0 || discIndex >= static_cast<int>(m_playingDiscCuePaths.size())) return;

	switchToDisc(m_playingDiscCuePaths[discIndex], m_playingGameId, m_playingGameName, m_playingDiscCuePaths);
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

		if (startGame(cuePath, gameId)) {
			m_playingGameName = gameName;
			m_playingDiscCuePaths = discCuePaths;
			recordPlayed(gameId);
			updateWindowTitle();
		}
	});
}


std::vector<MenuRowInfo> App::switcherRows() const {
	std::vector<MenuRowInfo> rows;

	// The loaded game was played last, so it comes first in this order. One extra is asked for to make up for skipping it.
	for (const std::string& id : m_library.recentlyPlayed(maxSwitcherGames + 1)) {
		if (id == m_playingGameId) continue;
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

	commitPlaytime();
	commitSaves();

	// runFrame() simply stops being called, and the audio stops with it
	m_audio.pause();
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

	m_audio.resume();
	m_state = AppState::GameRunning;
	updateWindowTitle();
	m_renderer.setClearColor(gameClearColor);
}


void App::stopGame() {
	commitPlaytime();
	commitSaves();
	m_audio.close();
	m_game.reset();
	m_gameCuePath.clear();
	m_controlCenter.clearSwitcherArt();

	m_state = AppState::Dashboard;
	m_renderer.setClearColor(Renderer::defaultClearColor);

	std::cout << "Echo: Game closed" << std::endl;

	m_playingGameId.clear();
	m_playingGameName.clear();
	m_playingDiscCuePaths.clear();
	updateWindowTitle();
	m_pendingPlaySeconds = 0.0;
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

	if (startGame(m_launchCuePath, gameId)) {
		m_playingGameName = gameName;
		m_playingDiscCuePaths = discCuePaths;
		recordPlayed(gameId);
		updateWindowTitle();
	}
	else m_state = AppState::Dashboard;
}


// Copies the saved timestamps onto the games. Has to run after every scan, because a scan starts from fresh GameInfo.
void App::applyPlayHistory() {
	for (const std::string& id : m_library.allGames()) {
		if (const std::optional<int64_t> lastPlayed = m_userData.lastPlayed(id)) m_library.setLastPlayed(id, *lastPlayed);
		m_library.setTimePlayedSeconds(id, m_userData.timePlayedSeconds(id));
	}
}


void App::recordPlayed(const std::string& gameId) {
	m_playingGameId = gameId;
	m_pendingPlaySeconds = 0.0;

	SDL_Time now = 0;
	SDL_GetCurrentTime(&now); // nanoseconds since 1970
	const int64_t timestamp = now / SDL_NS_PER_SECOND;

	m_userData.setLastPlayed(gameId, timestamp);
	m_userData.save(); // right away, so a crash during the game doesn't lose it

	// Only Recently Played is rebuilt. Rebuilding the Collection grid would throw away its scroll position.
	m_library.setLastPlayed(gameId, timestamp);
	m_recentlyPlayedRow.build(m_library, m_rasterScale);
}

// Adds the time played since the last commit to the saved total and tells everything that shows it
void App::commitPlaytime() {
	const int64_t wholeSeconds = static_cast<int64_t>(m_pendingPlaySeconds);
	if (m_playingGameId.empty() || wholeSeconds <= 0) return;

	m_pendingPlaySeconds -= static_cast<double>(wholeSeconds); // the fraction carries over to the next commit

	const int64_t total = m_userData.addTimePlayedSeconds(m_playingGameId, wholeSeconds);
	m_userData.save();

	m_library.setTimePlayedSeconds(m_playingGameId, total);
	m_recentlyPlayedRow.setTimePlayedSeconds(m_playingGameId, total);
	m_collectionGrid.setTimePlayedSeconds(m_playingGameId, total);
}


// Writes the console's memory card to disk if the game changed it. Safe to call at any time.
void App::commitSaves() {
	m_cardUnsavedSeconds = 0.0;
	if (!m_game || m_playingGameId.empty()) return;

	MemoryCard& card = m_game->getMemoryCard();
	if (!card.hasUnsavedChanges()) return;

	if (m_saveStore.saveCard(m_playingGameId, card.getImage(), MemoryCard::kImageSize)) card.markSaved();
	else std::cout << "Echo: Could not save the memory card for " << m_playingGameId << std::endl;
}


std::vector<MenuRowInfo> App::optionsMenuRows(const GameInfo& info) const {
	std::vector<MenuRowInfo> rows;

	const bool isMultiDisc = info.discs.size() > 1;
	const bool isLoadedGame = m_game && m_playingGameId == info.id;

	// Which disc of this game is in the console, or -1 when this game isn't the loaded one
	int loadedDiscIndex = -1;
	if (isLoadedGame) {
		for (int index = 0; index < static_cast<int>(info.discs.size()); ++index) {
			if (info.discs[index].cuePath == m_gameCuePath) loadedDiscIndex = index;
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
		if (m_game) stopGame();
		break;

	case MenuAction::PlayDisc: {
		if (!tile) break;

		const GameInfo& info = tile->getInfo();
		if (argument < 0 || argument >= static_cast<int>(info.discs.size())) break;
		const std::string cuePath = info.discs[argument].cuePath;

		// Switching discs is a close followed by a launch. Nothing else is rebuilt in between, so the tile is still valid.
		if (m_game) stopGame();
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
	const bool showGameName = m_state == AppState::GameRunning && !m_playingGameName.empty();
	SDL_SetWindowTitle(m_renderer.window(), showGameName ? m_playingGameName.c_str() : "Echo");
}


void App::showCrashScreen(const std::string& message) {
	std::cout << "FATAL: " << message << std::endl; // the console keeps the same line as before

	const std::string gameName = m_playingGameName; // stopGame clears it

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
		m_frameStats.frameDrawn("crash");
	}

	m_fade.update(deltaSeconds);
}


void App::buildControlCenter() {
	m_renderer.uploadNow([this](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		m_controlCenter.build(device, uploadCmd, m_renderer.textPipeline(), m_renderer.sampler());
	});
}
