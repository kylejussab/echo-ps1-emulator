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
#include "ui/layouts/Layout.h"

using namespace layout;

// Holding left/right on the d-pad or stick
static constexpr float navRepeatDelaySeconds    = 0.35f; // hold this long before it starts scrolling
static constexpr float navRepeatIntervalSeconds = 0.06f; // time per tile while scrolling (smaller = faster)

// The longest step the animations are given. A longer gap between frames was a stall (like dragging the window), not time that passed on screen.
static constexpr float maxDeltaSeconds = 0.05f;

// The bars around a game's 4:3 picture are black. The dashboard uses Renderer::defaultClearColor.
static constexpr SDL_FColor gameClearColor{ 0.0f, 0.0f, 0.0f, 1.0f };

static constexpr float bootFadeOutSeconds = 1.0f; // intro to black (also the audio fade, and BootIntro's endLeadSeconds)
static constexpr float bootFadeInSeconds  = 1.2f; // black to the dashboard
static constexpr float bootAudioFadeSeconds = 0.8f; // keep equal to BootIntro's endLeadSeconds

static constexpr float splashMinSeconds     = 0.4f; // shortest hold, so an instant game doesn't flash the tile
static constexpr float splashTimeoutSeconds = 8.0f; // longest hold, for a game that never draws (black screen, homebrew test)
static constexpr float splashFadeOutSeconds = 0.3f;
static constexpr float splashFadeInSeconds  = 0.4f;


App::App() {
	m_gamepad.setRepeat(navRepeatDelaySeconds, navRepeatIntervalSeconds);

	// A tap on the PS button toggles the control center. Holding it goes to the dashboard (or back to the game).
	m_guide.setOnTap([this]() { toggleControlCenter(); });
	m_guide.setOnHold([this]() { toggleGame(); });

	// The session counts the time played and reports it to the history, which saves it. The history says what changed, and the tiles follow.
	m_session.setOnPlaytime([this](const std::string& gameId, int64_t seconds) { m_history.addPlayTime(gameId, seconds); });
	m_history.setOnPlayTimeChanged([this](const std::string& gameId, int64_t totalSeconds) { m_dashboard.setTimePlayedSeconds(gameId, totalSeconds); });
	m_history.setOnLastPlayedChanged([this](const std::string&) { m_dashboard.rebuildRecentlyPlayed(); });

	// What the dashboard wants done (open the options menu, go back to the paused game, start a game) comes back here
	m_dashboard.setOnRequest([this](const Dashboard::Request& request) { onDashboardRequest(request); });

	// What the options menu wants done (play a disc, close the game) comes back here
	m_optionsMenu.setOnRequest([this](const OptionsMenu::Request& request) { onOptionsMenuRequest(request); });

	// What the control center wants done (pause or resume the game, go home, switch, quit) comes back here
	m_controlCenter.setOnRequest([this](const ControlCenterOverlay::Request& request) { onControlCenterRequest(request); });
}


App::~App() {
	// SDL stays up until every member is gone (see m_runtime), so nothing here races its shutdown. The session still has to be stopped by
	// hand, because that is what writes the play time and the memory card, and it has no destructor that does.
	m_session.stop();

	m_gamepad.close();

	// The tiles and the game view hold GPU resources, so they go before the renderer does
	if (m_renderer.device()) SDL_WaitForGPUIdle(m_renderer.device());
	m_bootIntro.release();
	m_gameView.release();
	m_dashboard.release();
	m_crashScreen.clear();
	m_optionsMenu.release();
	m_controlCenter.release();

	m_renderer.shutdown();
}


bool App::initialize() {
	if (!m_runtime.initialize()) return false;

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
	m_history.load();

	if (char* preferencesPath = SDL_GetPrefPath(nullptr, "Echo")) {
		m_saveStore.setRootFolder(std::string(preferencesPath) + "saves");
		SDL_free(preferencesPath);
	}

	m_library.scan(m_prefs.getString("gamesFolder"));
	m_history.apply(); // the tiles show what it holds

	setEmulatorFatalThrows(true);

	buildUI();

	m_dashboard.setHoldLaunchForGame(fastBootEnabled()); // call again whenever the setting changes

	startBootIntro();

	return true;
}


void App::run() {
	m_isRunning = true;
	m_lastFrameNs = SDL_GetTicksNS();

	while (m_isRunning) {
		// The emulator, through the audio queue, paces a running game, so there is nothing to wait for: every pass is a frame
		const bool gameRunning = m_screen == Screen::Game && !m_controlCenter.isOpen();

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
		if (m_screen == Screen::Game) stepGame(deltaSeconds, elapsedSeconds);
		else if (m_screen == Screen::Boot) stepBoot(deltaSeconds, elapsedSeconds);
		else if (m_screen == Screen::Crash) stepCrash(deltaSeconds);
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
	if (m_screen == Screen::Game && !m_controlCenter.isOpen()) return false;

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
	if (m_screen == Screen::Dashboard) {
		wake = std::min(wake, m_dashboard.secondsUntilWake());
		for (const Overlay* overlay : m_overlays) wake = std::min(wake, overlay->secondsUntilWake());
	}

	return wake;
}


// What is still moving on the screen that is up. It mirrors what that screen's step function updates: a component that isn't
// updated can't finish moving, so asking it would keep the app awake for nothing.
const char* App::animatingComponent() const {
	if (m_fade.isActive()) return "screen fade";
	if (m_screen == Screen::Boot) return "boot intro";
	if (m_gamepad.isHolding()) return "direction held";

	if (m_screen == Screen::Crash) return m_crashScreen.isAnimating() ? "crash screen" : nullptr;

	for (const Overlay* overlay : m_overlays) {
		if (overlay->isAnimating()) return "overlay";
	}

	// A game with the control center open over it: nothing else is on screen
	if (m_screen == Screen::Game) return nullptr;

	// The dashboard
	return m_dashboard.animatingComponent();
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

	if (m_screen == Screen::Boot && !event.key.repeat &&
		(event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN)) {
		m_bootIntro.skip();
	}

	const bool isHotplug = (event.type == SDL_EVENT_GAMEPAD_ADDED || event.type == SDL_EVENT_GAMEPAD_REMOVED);

	if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED){
		m_rasterRebuildAt = SDL_GetTicks() + 150;
	}
	else if (isHotplug){
		m_dashboard.controllersChanged();
	}
	else if (event.type == SDL_EVENT_DROP_FILE){
		handleDroppedPath(event.drop.data);
	}

	// The dashboard's controller input tracks plugging and unplugging all the time, but only reacts to presses while the dashboard is on screen
	// (The control center counts as "on screen" even over a running game: the console is frozen and Circle has to close it)
	const bool wantsNavigation = m_screen != Screen::Game || m_controlCenter.isOpen();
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
	m_dashboard.update(deltaSeconds);
	updateOverlays(deltaSeconds);

	Renderer::Frame frame;
	if (m_renderer.beginFrame(frame, contentClipTop)) {
		m_dashboard.draw(frame);
		drawOverlays(frame);
		m_dashboard.drawLaunch(frame); // over the overlays: a menu that is still fading out goes under the growing tile
		m_fade.draw(frame);

		m_renderer.endFrame(frame);
		frameDrawn();
	}

	m_fade.update(deltaSeconds);

	if (m_pendingLaunch) beginHeldLaunch();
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

	updateOverlays(deltaSeconds); // the control center can still be fading out over the game after being closed
	updateSplash(elapsedSeconds);

	Renderer::Frame frame;
	if (m_renderer.beginFrame(frame, contentClipTop)) {
		frame.draw(m_gameView);
		drawOverlays(frame);
		if (m_splashActive) m_dashboard.drawLaunch(frame);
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
	updateOverlays(deltaSeconds);

	Renderer::Frame frame;
	if (m_renderer.beginFrame(frame, contentClipTop)) {
		frame.draw(m_gameView);
		drawOverlays(frame);
		m_fade.draw(frame);
		m_renderer.endFrame(frame);
		frameDrawn();
	}

	m_fade.update(deltaSeconds);
}


void App::buildUI() {
	m_rasterScale = m_renderer.computeRasterScale();

	m_dashboard.create(m_rasterScale, [this]() {
		std::vector<ControllerStatus> statuses;
		for (const ControllerInput::ControllerInfo& info : m_gamepad.getControllers()) {
			statuses.push_back({ info.playerNumber, info.batteryPercent, info.charging });
		}
		return statuses;
	});

	m_optionsMenu.create(fontRegular, 24, m_rasterScale);

	m_controlCenter.create(fontRegular, m_rasterScale);
}


void App::rebuildRasterTiles() {
	const float newScale = m_renderer.computeRasterScale();
	if (newScale <= 0.0f || std::abs(newScale - m_rasterScale) < 0.001f) return;
	m_rasterScale = newScale;

	m_dashboard.setRasterScale(m_rasterScale);
	m_crashScreen.setRasterScale(m_rasterScale);
	m_optionsMenu.setRasterScale(m_rasterScale); // also rasterizes again whichever of its menus is open
	m_controlCenter.setRasterScale(m_rasterScale); // also rasterizes again the icons, and the menu if it is open
}


void App::navigate(NavInput nav) {
	if (m_screen == Screen::Boot) return;

	if (m_dashboard.isLaunching() || m_fade.isActive()) return; // no input while a transition runs

	// On the crash screen the only thing to do is leave it
	if (m_screen == Screen::Crash) {
		if (nav == NavInput::Select) m_fade.begin([this]() { leaveCrashScreen(); });
		return;
	}

	// An open overlay owns the controller. The list is topmost first, so the control center gets it before any menu does.
	for (Overlay* overlay : m_overlays) {
		if (overlay->handleNav(nav)) return;
	}

	m_dashboard.handleNav(nav);
}


void App::handleDroppedPath(const char* dropped) {
	// Only while the "no games" screen is up
	if (!m_library.empty()) return;

	const std::string folder = GameLibrary::folderFromDroppedPath(dropped);
	if (folder.empty()) return;

	m_prefs.setString("gamesFolder", folder);
	m_prefs.save();

	m_library.scan(folder);
	m_history.apply();
	m_dashboard.rebuildLibrary();
}


// The session starts the console. This gives it the screen, and makes the rest of the app aware of it.
bool App::startGame(const std::string& cuePath, const std::string& gameId, const std::string& gameName, const std::vector<std::string>& discCuePaths, bool holdLaunchTile) {
	EnhancementSettings enhancementSettings;
	enhancementSettings.internalResolutionScale = 3; // temporary: replace with the saved setting once the dashboard has a toggle
	enhancementSettings.fastBoot = fastBootEnabled();

	if (!m_session.start(cuePath, gameId, gameName, discCuePaths, enhancementSettings)) return false;

	// Whoever launched the game is the lowest player present, so close any gap below them: a lone player 2 becomes player 1,
	// in the game and on the dashboard. The widget row shows the new numbers.
	m_gamepad.compactSlots();
	m_dashboard.controllersChanged();

	// The controllers were plugged in before this console existed, so it never saw SDL announce them. Hand it the current players now.
	m_session.syncControllers(m_gamepad);
	showGame();

	m_controlCenter.showGameInSwitcher(gameId);

	std::cout << "Echo: Launching " << cuePath << std::endl;

	if (holdLaunchTile) m_splashPlayedGameId = gameId;
	else m_history.recordPlayed(gameId);

	// Coming back from this game lands on it, first in Recently Played. Its background is put in now, behind the black, so the dashboard doesn't have to swap it in front of the player.
	m_dashboard.snapBackgroundTo(gameId);
	return true;
}


// Switches between the dashboard and the game. This is what holding the PS button does.
void App::toggleGame() {
	if (m_fade.isActive() || m_dashboard.isLaunching() || m_screen == Screen::Crash || m_screen == Screen::Boot) return; // already switching, or nothing to switch

	// If the control center is open over the game it goes away at the black. Pausing first means it doesn't resume the audio on its way out.
	if (m_screen == Screen::Game) {
		m_fade.begin([this]() { pauseGame(); closeAllOverlays(true); });
	}
	else if (m_session.isLoaded()) {
		// A game is paused behind the dashboard
		m_fade.begin([this]() { closeAllOverlays(true); resumeGame(); });
	}
	else {
		// With no game to switch to, this just closes the overlays
		closeAllOverlays(true);
	}
}


void App::toggleControlCenter() {
	if (m_fade.isActive()) return; // a transition is running
	if (m_dashboard.isLaunching() || m_screen == Screen::Crash || m_screen == Screen::Boot) return;

	if (m_controlCenter.isOpen()) m_controlCenter.close();
	else m_controlCenter.open();
}


// What the control center asks the app to do. The overlay has already changed its own state when this runs.
void App::onControlCenterRequest(const ControlCenterOverlay::Request& request) {
	using Type = ControlCenterOverlay::Request::Type;

	switch (request.type) {
		case Type::Opened:
			// Over a running game this is a pause: the same bookkeeping as pauseGame(), but the game stays on screen. Over the dashboard there's nothing to pause.
			if (m_screen == Screen::Game) m_session.pause();
			break;

		case Type::Closed:
			// The game picks up where it stopped. (The overlay fades out over it, which is why that doesn't wait.)
			if (m_screen == Screen::Game) m_session.resume();
			break;

		case Type::GoHome:
			// Over a running game this is the PS button hold. Anywhere else the dashboard is already there, so it only clears the overlays.
			if (m_screen == Screen::Game) {
				toggleGame();
			}
			else {
				closeAllOverlays(false);
			}
			break;

		case Type::SwitchDisc:
			switchDisc(request.discIndex);
			break;

		case Type::SwitchGame:
			switchGame(request.game);
			break;

		case Type::Quit:
			m_isRunning = false; // the destructor saves the play time and the memory card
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
		// Stopping first means the control center doesn't resume the game on its way out. The overlays are closed before the new game starts,
		// because that rebuilds the tiles, and a menu left open on one of them would point at a tile that is gone.
		stopGame();
		closeAllOverlays(true);

		startGame(cuePath, gameId, gameName, discCuePaths);
	});
}


void App::pauseGame() {
	if (m_screen != Screen::Game) return;

	// runFrame() simply stops being called. The session writes the play time and the memory card, and pauses the audio.
	m_session.pause();

	// Coming back from a game always lands on that game
	showDashboard(true);
}


void App::resumeGame() {
	if (m_screen != Screen::Dashboard || !m_session.isLoaded()) return; // only a game paused behind the dashboard

	m_session.resume();
	showGame();
}


void App::stopGame() {
	// Writes the play time and the memory card, powers the console off and closes its audio
	m_session.stop();
	m_controlCenter.clearSwitcherArt();

	std::cout << "Echo: Game closed" << std::endl;

	showDashboard(false);
}


// The dashboard takes the screen back, from a game or from the crash screen
void App::showDashboard(bool landOnGame) {
	m_screen = Screen::Dashboard;
	m_renderer.setClearColor(Renderer::defaultClearColor);
	updateWindowTitle();

	if (landOnGame) m_dashboard.landOnGame();
}


// The game takes the screen. The console is already running (it was just started, or it was paused behind the dashboard).
void App::showGame() {
	m_screen = Screen::Game;
	m_renderer.setClearColor(gameClearColor);
	updateWindowTitle();
}


// What the dashboard asks the app to do
void App::onDashboardRequest(const Dashboard::Request& request) {
	using Type = Dashboard::Request::Type;

	switch (request.type) {
		case Type::OpenOptions:
			m_optionsMenu.open(request.tile);
			break;

		case Type::ResumeGame:
			m_fade.begin([this]() { resumeGame(); });
			break;

		case Type::StartGame:
			if (request.holdSplash) {
				m_pendingLaunch = request; // started after this frame is drawn, so the tile is on screen at full size first
				break;
			}

			// The picked tile has grown. The screen fades to black, and once nobody can see it the tile goes back and the console starts.
			// If the game can't start, the dashboard is still the screen.
			m_fade.begin([this, request]() {
				m_dashboard.finishLaunch();
				startGame(request.cuePath, request.gameId, request.gameName, request.discCuePaths);
			});
			break;
	}
}


void App::updateOverlays(float deltaSeconds) {
	for (Overlay* overlay : m_overlays) overlay->update(deltaSeconds);
}


// The list is topmost first, so it is drawn backwards: the bottom one first
void App::drawOverlays(Renderer::Frame& frame) {
	for (auto overlay = m_overlays.rbegin(); overlay != m_overlays.rend(); ++overlay) (*overlay)->draw(frame);
}


void App::closeAllOverlays(bool immediate) {
	for (Overlay* overlay : m_overlays) overlay->close(immediate);
}


// What the options menu asks the app to do. The menu is already closed when this runs.
void App::onOptionsMenuRequest(const OptionsMenu::Request& request) {
	switch (request.type) {
	case OptionsMenu::Request::Type::CloseGame:
		// The same thing Escape does while a game is running
		if (m_session.isLoaded()) stopGame();
		break;

	case OptionsMenu::Request::Type::PlayDisc: {
		GameTile* tile = request.tile;
		if (!tile) break;

		const GameInfo& info = tile->getInfo();
		if (request.discIndex < 0 || request.discIndex >= static_cast<int>(info.discs.size())) break;
		const std::string cuePath = info.discs[request.discIndex].cuePath;

		// Switching discs is a close followed by a launch. Nothing else is rebuilt in between, so the tile is still valid.
		if (m_session.isLoaded()) stopGame();
		m_dashboard.beginLaunch(cuePath, tile);
		break;
	}
	}
}


// The title shows the game's name only while the game owns the screen. On the dashboard (even with a game paused behind it) it is "Echo".
void App::updateWindowTitle() {
	const bool showGameName = m_screen == Screen::Game && !m_session.gameName().empty();
	SDL_SetWindowTitle(m_renderer.window(), showGameName ? m_session.gameName().c_str() : "Echo");
}


void App::showCrashScreen(const std::string& message) {
	endSplash();
	
	std::cout << "FATAL: " << message << std::endl; // the console keeps the same line as before

	const std::string gameName = m_session.gameName(); // stopGame clears it

	// Same teardown as closing the game: the play time up to the crash is saved, the audio closes, the console goes away
	stopGame();

	m_screen = Screen::Crash;
	m_renderer.setClearColor(gameClearColor); // the black background

	m_crashScreen.build(gameName, message, m_rasterScale);
}


void App::leaveCrashScreen() {
	m_crashScreen.clear();

	// Same landing as coming back from a game: Recently Played, with the game that crashed first in the row
	showDashboard(true);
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


void App::startBootIntro() {
    if (m_prefs.getString("bootIntro") == "off") return; // placeholder pref, see below

    const char* basePath = SDL_GetBasePath();
    if (!basePath) return;

    // No file: nothing changes, the dashboard shows as it does today
    if (!m_bootIntro.open(std::string(basePath) + "data/boot/remaster.mpg")) return;

    m_renderer.setClearColor(gameClearColor); // showDashboard() puts the dashboard color back
    m_screen = Screen::Boot;
}


void App::stepBoot(float deltaSeconds, double elapsedSeconds) {
    navigate(m_gamepad.update(deltaSeconds));
    m_bootIntro.update(elapsedSeconds);

    // The clip is about to end, or a button skipped it: fade to black, and switch to the dashboard once it is black
    if (m_bootIntro.finished() && !m_fade.isActive()) {
		m_bootIntro.fadeOutAudio(bootAudioFadeSeconds);
		m_fade.begin([this]() { m_bootIntro.close(); showDashboard(false); }, bootFadeOutSeconds, bootFadeInSeconds);
	}

    m_bootIntro.upload(); // its own copy pass, so before beginFrame

    Renderer::Frame frame;
    if (m_renderer.beginFrame(frame, contentClipTop)) {
        frame.draw(m_bootIntro);
        m_fade.draw(frame);
        m_renderer.endFrame(frame);
        frameDrawn();
    }

    m_fade.update(deltaSeconds);
}


// One place for the setting, so the dashboard and the console agree. Replace with the saved setting.
bool App::fastBootEnabled() const { return true; }


void App::beginHeldLaunch() {
	const Dashboard::Request request = *m_pendingLaunch;
	m_pendingLaunch.reset();

	m_splashActive = true;
	m_splashSeconds = 0.0f;
	m_splashFadeStarted = false;

	if (!startGame(request.cuePath, request.gameId, request.gameName, request.discCuePaths, true)) {
		// Couldn't start: the dashboard is still the screen. Go through black so the tile doesn't pop back.
		m_splashActive = false;
		m_fade.begin([this]() { m_dashboard.finishLaunch(); });
	}
}


void App::updateSplash(double elapsedSeconds) {
	if (!m_splashActive || m_splashFadeStarted) return;

	m_splashSeconds += static_cast<float>(elapsedSeconds); // real time: a console running slower than real time must not stretch the timeout

	const bool ready = m_splashSeconds >= splashMinSeconds && m_session.firstFrameReady();
	const bool timedOut = m_splashSeconds >= splashTimeoutSeconds;
	if (!ready && !timedOut) return;

	m_splashFadeStarted = true;
	m_fade.begin([this]() { endSplash(); }, splashFadeOutSeconds, splashFadeInSeconds);
}


// Idempotent. Runs at black, or straight away if the game crashed.
void App::endSplash() {
	if (!m_splashActive) return;
	m_splashActive = false;

	m_dashboard.finishLaunch(); // the tile goes back first, because recordPlayed() rebuilds the row it belongs to

	if (!m_splashPlayedGameId.empty()) m_history.recordPlayed(m_splashPlayedGameId);
	m_splashPlayedGameId.clear();
}