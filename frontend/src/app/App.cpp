#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include "app/App.h"
#include "app/SettingKeys.h"
#include "core/Constants.h"
#include "core/PlayStation.h"
#include "ui/layouts/Layout.h"
#include "achievements/Trophy.h"
#include "achievements/GameTrophies.h"
#include <filesystem>
#include "ui/screens/TrophyScreenCommon.h"
#include "ui/tiles/TextTile.h"
#include "app/EnhancementPreferences.h"
#include "app/PicturePreferences.h"
#include "app/Release.h"

using namespace layout;
namespace fs = std::filesystem;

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

static constexpr float trophySwitchSeconds = 0.12f; // each half: out, then in
static constexpr float trophySwitchMaxStepSeconds = 1.0f / 30.0f; // a hitch must not eat the fade

static constexpr Uint64 startupQuietMilliseconds = 2000; // pads already plugged in at launch report as connected: no cards for those


App::App() {
	m_gamepad.setRepeat(navRepeatDelaySeconds, navRepeatIntervalSeconds);

	// A controller connects, disconnects or runs low on battery: its notification shows. (Called from inside m_gamepad.handleEvent().)
	m_gamepad.setOnNotice([this](const ControllerNotice& notice) { postControllerNotice(notice); });

	// A tap on the PS button toggles the control center. Holding it goes to the dashboard (or back to the game).
	m_guide.setOnTap([this]() { toggleControlCenter(); });
	m_guide.setOnHold([this]() { 
		m_notifications.collapse();
		toggleGame(); 
	});

	// The session counts the time played and reports it to the history, which saves it. The history says what changed, and the tiles follow.
	m_session.setOnPlaytime([this](const std::string& gameId, int64_t seconds) { m_history.addPlayTime(gameId, seconds); });

	// A game that only reads memory card 1 will never see the imported card in slot 2: tell the player. (Called from inside m_session.runFrame().)
	m_session.setOnImportedCardIgnored([this]() { postImportedCardIgnoredNotice(); });

	m_history.setOnPlayTimeChanged([this](const std::string& gameId, int64_t totalSeconds) { m_dashboard.setTimePlayedSeconds(gameId, totalSeconds); });
	m_history.setOnLastPlayedChanged([this](const std::string&) { m_dashboard.rebuildRecentlyPlayed(); });

	m_session.setAchievements(&m_achievements);

	// An achievement unlocks: it is a trophy, and its notification shows. (Called from inside the achievements' doFrame() or update().)
	m_achievements.setOnTrophyEarned([this](const Trophy& trophy) { postTrophyNotification(trophy); });
	m_achievements.setOnNotice([this](AchievementsNotice notice) { postAchievementsNotice(notice); });
	m_achievements.setOnLeaderboardEvent([this](const AchievementsLeaderboardEvent& event) { postLeaderboardEvent(event); });

	// RetroAchievements identified the game: its library entry is linked to it, so the trophy screens can find its trophies
	m_achievements.setOnGameIdentified([this](const std::string& gameId, uint32_t retroAchievementsId) {
		m_history.setRetroAchievementsGameId(gameId, retroAchievementsId);
	});

	m_achievements.setOnLoginSucceeded([this](const std::string& username, const std::string& token) {
		// The token is kept, never the password. A token login reports the same token back, so only write what changed.
		if (m_prefs.getString(setting::raUsername) != username || m_prefs.getString(setting::raToken) != token) {
			m_prefs.setString(setting::raUsername, username);
			m_prefs.setString(setting::raToken, token);
			m_prefs.save();
		}
		if (m_screen == Screen::SignIn) {
			m_signInServer.setLoginState(SignInServer::LoginState::Succeeded);
			m_signInScreen.setState(SignInScreen::State::SignedIn, username);
		}
		m_backgroundChange = "signed in";
	});

	m_achievements.setOnLoginFailed([this](const std::string& reason) {
		if (m_screen == Screen::SignIn && m_signInScreen.state() == SignInScreen::State::SigningIn) {
			m_signInServer.setLoginState(SignInServer::LoginState::Failed, reason);
			m_signInScreen.setState(SignInScreen::State::Failed, reason);
		}
		m_backgroundChange = "sign in failed";
	});

	m_achievements.setOnStoredTokenRejected([this]() {
		m_prefs.remove(setting::raUsername);
		m_prefs.remove(setting::raToken);
		m_prefs.save();
	});

	// Select on a game in the trophy list opens that game's trophies
	m_trophyScreen.setOnOpenGame([this](uint32_t retroAchievementsId) { openGameTrophies(retroAchievementsId); });

	// What the dashboard wants done (open the options menu, go back to the paused game, start a game) comes back here
	m_dashboard.setOnRequest([this](const Dashboard::Request& request) { onDashboardRequest(request); });

	// What the options menu wants done (play a disc, close the game) comes back here
	m_optionsMenu.setOnRequest([this](const OptionsMenu::Request& request) { onOptionsMenuRequest(request); });

	m_settingsMenu.setOnRequest([this](const SettingsMenu::Request& request) { onSettingsMenuRequest(request); });

	// Every sync ends here, the one after a login too: remember when, and let what shows trophies know
	m_achievements.setOnSyncFinished([this](bool succeeded, uint32_t /*gamesChanged*/) {
		if (succeeded) {
			m_prefs.setInt(setting::raLastSync, static_cast<int64_t>(std::time(nullptr)));
			m_prefs.save();
		}
		m_dashboard.refreshTrophies();
		m_settingsMenu.refresh();
		m_backgroundChange = "sync finished";
	});

	m_achievements.setOnIndicator([this](const AchievementsIndicator& indicator) {
		// A switched off indicator is never shown. Taking one off the screen always goes through.
		const char* key = setting::raChallengeIndicators;
		if (indicator.type == AchievementsIndicator::Type::Progress) key = setting::raProgressIndicators;
		else if (indicator.type == AchievementsIndicator::Type::LeaderboardTracker) key = setting::raLeaderboardIndicators;
		if (indicator.visible && !setting::enabled(m_prefs, key)) return;

		switch (indicator.type) {
			case AchievementsIndicator::Type::Challenge:
				m_achievementsHud.setChallenge(indicator.id, indicator.badgeUrl, indicator.visible);
				break;
			case AchievementsIndicator::Type::Progress:
				m_achievementsHud.setProgress(indicator.id, indicator.badgeUrl, indicator.text, indicator.visible);
				break;
			case AchievementsIndicator::Type::LeaderboardTracker:
				m_achievementsHud.setTracker(indicator.id, indicator.text, indicator.visible);
				break;
		}
	});

	// An expanded notification takes the controller, so the game stops for as long as it is open, the same as with the control center
	m_notifications.setOnExpandedChanged([this](bool expanded) {
		if (m_screen != Screen::Game) return;
		if (expanded) m_session.pause();
		else m_session.resume();
	});

	// "View Echo Trophies" is only offered for a game whose trophy file is on disk
	m_optionsMenu.setHasTrophies([this](const std::string& gameId) { return hasTrophyFile(m_library.at(gameId).retroAchievementsId); });

	// Which way the Favorites row reads when the options menu opens
	m_optionsMenu.setIsFavorite([this](const std::string& gameId) { return m_history.isFavorite(gameId); });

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
	m_gameTrophyScreen.clear();
	m_trophyScreen.clear();
	m_signInScreen.clear();
	m_pictureScreen.clear();
	m_optionsMenu.release();
	m_settingsMenu.release();
	m_controlCenter.release();
	m_achievementsHud.release();
	m_frameRateHud.release();
	m_notifications.release();
	TextTile::clearFontCache();

	m_renderer.shutdown();
}


bool App::initialize() {
	if (!m_runtime.initialize()) return false;

	m_signInWakeEvent = SDL_RegisterEvents(1);

	// Server responses arrive on the HTTP thread. This wakes the main loop, which can sleep indefinitely waiting for input, so they get delivered.
	const Uint32 achievementsWakeEvent = SDL_RegisterEvents(1);
	if (achievementsWakeEvent != 0) {
		m_achievements.setWakeCallback([achievementsWakeEvent]() {
			SDL_Event event;
			SDL_zero(event);
			event.type = achievementsWakeEvent;
			SDL_PushEvent(&event);
		});
	}

	if (!m_renderer.initialize(release::displayName, 1280, 720)) return false;

	if (!m_gameView.build()) {
		std::cout << "Could not create the game view: " << SDL_GetError() << std::endl;
		return false;
	}

	if (const char* basePath = SDL_GetBasePath()) {
		m_library.loadDatabase(std::string(basePath) + "data/games.db");
	}

	m_prefs.load();
	m_enhancements = enhancementPrefs::load(m_prefs);
	m_gameView.setPicture(picturePrefs::load(m_prefs));

	const std::string savedUsername = m_prefs.getString(setting::raUsername);
	const std::string savedToken = m_prefs.getString(setting::raToken);
	if (!savedUsername.empty() && !savedToken.empty()) m_achievements.beginLoginWithToken(savedUsername, savedToken);

	m_history.load();

	if (char* preferencesPath = SDL_GetPrefPath(nullptr, "Echo")) {
		m_saveStore.setRootFolder(std::string(preferencesPath) + "saves");
		SDL_free(preferencesPath);
	}

	m_library.scan(m_prefs.getString("gamesFolder"));
	m_history.apply(); // the tiles show what it holds

	importCardsFromGameFolders();

	setEmulatorFatalThrows(true);

	buildUI();

	m_dashboard.setHoldLaunchForGame(m_enhancements.fastBoot);

	startBootIntro();

	return true;
}


void App::run() {
	m_isRunning = true;
	m_lastFrameNs = SDL_GetTicksNS();

	while (m_isRunning) {
		// The emulator, through the audio queue, paces a running game, so there is nothing to wait for: every pass is a frame
		const bool gameRunning = m_screen == Screen::Game && !gameIsFrozen();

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

		m_achievements.update();

		if (pollSignIn() && !reason) reason = "sign in";
		if (m_backgroundChange) {
			if (!reason) reason = m_backgroundChange;
			m_backgroundChange = nullptr;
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
		else if (m_screen == Screen::SignIn) stepSignIn(deltaSeconds);
		else if (m_screen == Screen::Picture) stepPicture(deltaSeconds);
		else if (onTrophyScreen()) stepTrophies(deltaSeconds);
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
	if (m_screen == Screen::Game && !gameIsFrozen()) return false;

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
	wake = std::min(wake, m_achievements.secondsUntilWake());


	// Only what is updated on the screen that is up counts: the others would be due forever
	if (m_screen == Screen::Dashboard) {
		wake = std::min(wake, m_dashboard.secondsUntilWake());
		for (const Overlay* overlay : m_overlays) wake = std::min(wake, overlay->secondsUntilWake());
	}

	// Drawn over the dashboard, and over a game with the control center open
	if (m_screen == Screen::Dashboard || m_screen == Screen::Game || onTrophyScreen() || m_screen == Screen::SignIn || m_screen == Screen::Picture) wake = std::min(wake, m_notifications.secondsUntilWake());

	if (m_screen == Screen::SignIn) {
		wake = std::min(wake, m_signInScreen.secondsUntilWake());
		wake = std::min(wake, m_dashboard.ambientSecondsUntilWake());
	}

	if (m_screen == Screen::Picture) wake = std::min(wake, m_dashboard.ambientSecondsUntilWake());

	if (onTrophyScreen()) wake = std::min(wake, m_dashboard.ambientSecondsUntilWake());

	return wake;
}


// What is still moving on the screen that is up. It mirrors what that screen's step function updates: a component that isn't
// updated can't finish moving, so asking it would keep the app awake for nothing.
const char* App::animatingComponent() const {
	if (m_fade.isActive()) return "screen fade";
	if (m_trophySwitchPhase != TrophySwitch::None) return "trophy switch";
	if (m_screen == Screen::Boot) return "boot intro";
	if (m_gamepad.isHolding()) return "direction held";

	if (m_screen == Screen::Crash) return m_crashScreen.isAnimating() ? "crash screen" : nullptr;

	if (m_notifications.isAnimating()) return "notifications";

	for (const Overlay* overlay : m_overlays) {
		if (overlay->isAnimating()) return "overlay";
	}

	// A game with the control center open over it: nothing else is on screen
	if (m_screen == Screen::Game) return nullptr;

	if (m_screen == Screen::Game) return m_achievementsHud.isAnimating() ? "achievements hud" : nullptr;

	if (m_screen == Screen::Trophies) return m_trophyScreen.isAnimating() ? "trophy screen" : nullptr;
	if (m_screen == Screen::GameTrophies) return m_gameTrophyScreen.isAnimating() ? "game trophy screen" : nullptr;

	if (m_screen == Screen::SignIn) return m_signInScreen.isAnimating() ? "sign in screen" : nullptr;

	if (m_screen == Screen::Picture) return nullptr;

	// The dashboard
	return m_dashboard.animatingComponent();
}


void App::frameDrawn() {
	m_displayFrameRate.tick();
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
	const bool isBattery = (event.type == SDL_EVENT_JOYSTICK_BATTERY_UPDATED);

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
	const bool wantsNavigation = m_screen != Screen::Game || gameIsFrozen();
	if (wantsNavigation || isHotplug || isBattery) {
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

	m_notifications.update(deltaSeconds);

	Renderer::Frame frame;
	if (m_renderer.beginFrame(frame, contentClipTop)) {
		m_dashboard.draw(frame);
		drawOverlays(frame);
		m_dashboard.drawLaunch(frame); // over the overlays: a menu that is still fading out goes under the growing tile
		m_fade.draw(frame);
		m_notifications.draw(frame);

		m_renderer.endFrame(frame);
		frameDrawn();
	}

	m_fade.update(deltaSeconds);

	if (m_pendingLaunch) beginHeldLaunch();
}


void App::stepGame(float deltaSeconds, double elapsedSeconds) {
	const Uint64 frameStartMs = SDL_GetTicks();

	// The control center freezes the console: no frames run, no play time counts and the audio stays paused
	if (gameIsFrozen()) {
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

	m_notifications.update(deltaSeconds);
	m_achievementsHud.update(deltaSeconds);
	m_frameRateHud.update(m_session.emulatorFramesPerSecond(), m_session.consoleFramesPerSecond(), m_displayFrameRate.ticksPerSecond());

	Renderer::Frame frame;
	if (m_renderer.beginFrame(frame, contentClipTop)) {
		frame.draw(m_gameView);
		m_achievementsHud.draw(frame);
		m_frameRateHud.draw(frame);
		drawOverlays(frame);
		if (m_splashActive) m_dashboard.drawLaunch(frame);
		m_fade.draw(frame);
		m_notifications.draw(frame);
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

	m_notifications.update(deltaSeconds);
	m_achievementsHud.update(deltaSeconds);

	Renderer::Frame frame;
	if (m_renderer.beginFrame(frame, contentClipTop)) {
		frame.draw(m_gameView);
		m_achievementsHud.draw(frame);
		drawOverlays(frame);
		m_fade.draw(frame);
		m_notifications.draw(frame);
		m_renderer.endFrame(frame);
		frameDrawn();
	}

	m_fade.update(deltaSeconds);
	m_displayFrameRate.reset(); // frozen frames aren't game frames: the count starts again when the game does
}


void App::buildUI() {
	m_rasterScale = m_renderer.computeRasterScale();

	m_dashboard.create(m_rasterScale, [this]() {
		std::vector<ControllerStatus> statuses;
		for (const ControllerInput::ControllerInfo& info : m_gamepad.getControllers()) {
			statuses.push_back({ info.playerNumber, info.batteryPercent, info.charging });
		}
		return statuses;
	}, [this](const std::string& gameId) { return trophySummaryOf(gameId); });

	m_optionsMenu.create(fontRegular, 24, m_rasterScale);

	m_settingsMenu.create(fontRegular, 24, m_rasterScale);

	m_controlCenter.create(fontRegular, m_rasterScale);

	m_notifications.setRasterScale(m_rasterScale);

	m_achievementsHud.setRasterScale(m_rasterScale);

	m_frameRateHud.setRasterScale(m_rasterScale);
	m_frameRateHud.setVisible(setting::showFrameRate(m_prefs));
}


void App::rebuildRasterTiles() {
	const float newScale = m_renderer.computeRasterScale();
	if (newScale <= 0.0f || std::abs(newScale - m_rasterScale) < 0.001f) return;
	m_rasterScale = newScale;
	TextTile::clearFontCache(); // the fonts were opened at the old size

	m_dashboard.setRasterScale(m_rasterScale);
	m_crashScreen.setRasterScale(m_rasterScale);
	m_trophyScreen.setRasterScale(m_rasterScale);
	m_gameTrophyScreen.setRasterScale(m_rasterScale);
	m_signInScreen.setRasterScale(m_rasterScale);
	m_pictureScreen.setRasterScale(m_rasterScale);
	m_optionsMenu.setRasterScale(m_rasterScale); // also rasterizes again whichever of its menus is open
	m_settingsMenu.setRasterScale(m_rasterScale);
	m_controlCenter.setRasterScale(m_rasterScale); // also rasterizes again the icons, and the menu if it is open
	m_notifications.setRasterScale(m_rasterScale);
	m_achievementsHud.setRasterScale(m_rasterScale);
	m_frameRateHud.setRasterScale(m_rasterScale);
}


void App::navigate(NavInput nav) {
	if (m_screen == Screen::Boot) return;

	if (m_dashboard.isLaunching() || m_fade.isActive() || m_trophySwitchPhase != TrophySwitch::None) return;

	// On the crash screen the only thing to do is leave it
	if (m_screen == Screen::Crash) {
		if (nav == NavInput::Select) m_fade.begin([this]() { leaveCrashScreen(); });
		return;
	}

	// An expanded notification owns the controller before anything else does
	if (m_notifications.handleNav(nav)) return;

	// An open overlay owns the controller. The list is topmost first, so the control center gets it before any menu does.
	for (Overlay* overlay : m_overlays) {
		if (overlay->handleNav(nav)) return;
	}

	// The trophy list: Up and Down and Select are its own. Circle goes back to the dashboard.
	if (m_screen == Screen::Trophies) {
		if (nav == NavInput::Back) m_fade.begin([this]() { leaveTrophyScreen(); });
		else m_trophyScreen.handleNav(nav);
		return;
	}

	// One game's trophies: Circle goes back to the list, which kept its place
	if (m_screen == Screen::GameTrophies) {
		if (nav != NavInput::Back) {
			m_gameTrophyScreen.handleNav(nav);
		}
		else if (m_gameTrophiesOrigin == GameTrophiesOrigin::List) {
			beginTrophySwitch([this]() {
				m_gameTrophyScreen.clear();
				m_screen = Screen::Trophies;
			});
		}
		else if (m_gameTrophiesOrigin == GameTrophiesOrigin::Game) {
			m_fade.begin([this]() { leaveTrophyScreen(); resumeGame(); }); // the same as the PS button's hold
		}
		else {
			m_fade.begin([this]() { leaveTrophyScreen(); });
		}
		return;
	}

	if (m_screen == Screen::SignIn) {
		if (nav == NavInput::Back) {
			// From the code, Back closes. From anywhere else it goes back to a fresh code.
			if (m_signInScreen.backShowsCode()) m_fade.begin([this]() { showSignIn(); });
			else m_fade.begin([this]() { leaveSignIn(); });
		}
		return;
	}

	if (m_screen == Screen::Picture) {
		if (nav == NavInput::Back) m_fade.begin([this]() { leavePictureScreen(); });
		else m_pictureScreen.handleNav(nav);
		return;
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
	importCardsFromGameFolders();
	m_dashboard.rebuildLibrary();
}


// The session starts the console. This gives it the screen, and makes the rest of the app aware of it.
bool App::startGame(const std::string& cuePath, const std::string& gameId, const std::string& gameName, const std::vector<std::string>& discCuePaths, bool holdLaunchTile) {
	if (!m_session.start(cuePath, gameId, gameName, discCuePaths, m_enhancements)) return false;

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
	// The art lives next to disc 1, whichever disc is starting.
	m_dashboard.snapBackgroundTo(gameId, discCuePaths.empty() ? cuePath : discCuePaths.front());

	return true;
}


// Switches between the dashboard and the game. This is what holding the PS button does.
void App::toggleGame() {
	if (m_fade.isActive() || m_dashboard.isLaunching() || m_screen == Screen::Crash || m_screen == Screen::Boot || m_screen == Screen::SignIn || m_screen == Screen::Picture) return; // already switching, or nothing to switch

	// If the control center is open over the game it goes away at the black. Pausing first means it doesn't resume the audio on its way out.
	if (m_screen == Screen::Game) {
		m_fade.begin([this]() { pauseGame(); closeAllOverlays(true); });
	}
	else if (m_session.isLoaded()) {
		// A game is paused behind the dashboard (or behind the trophy screen, which goes first)
		m_fade.begin([this]() {
			closeAllOverlays(true);
			if (onTrophyScreen()) leaveTrophyScreen();
			resumeGame();
		});
	}
	else if (onTrophyScreen()) {
		m_fade.begin([this]() { closeAllOverlays(true); leaveTrophyScreen(); });
	}
	else {
		// With no game to switch to, this just closes the overlays
		closeAllOverlays(true);
	}
}


void App::toggleControlCenter() {
	if (m_fade.isActive()) return; // a transition is running
	if (m_dashboard.isLaunching() || m_screen == Screen::Crash || m_screen == Screen::Boot || m_screen == Screen::SignIn || m_screen == Screen::Picture) return;

	// A tap closes an expanded notification
	if (m_notifications.isExpanded()) {
		m_notifications.collapse();
		return;
	}

	// With nothing else open, a tap expands a notification that has buttons instead of opening the control center
	if (!m_controlCenter.isOpen() && !m_optionsMenu.isOpen() && !m_settingsMenu.isOpen() && m_notifications.expand()) return;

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
			else if (onTrophyScreen()) {
				m_fade.begin([this]() { closeAllOverlays(true); leaveTrophyScreen(); });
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

		case Type::OpenTrophies:
			openControlCenterTrophies();
			break;
			
		case Type::SwapCards:
			swapMemoryCards(); // the console is already stopped behind the control center, and the overlay updates its own number afterwards
			break;
		
		case Type::ToggleStickDpad:
			toggleStickDpad();
			break;
		
		case Type::ToggleAnalogMode:
			toggleAnalogMode();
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
	for (const auto& disc : game.discs) discCuePaths.push_back(disc.discPath);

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
	m_achievementsHud.clear();
	m_controlCenter.clearSwitcherArt();

	std::cout << "Echo: Game closed" << std::endl;

	showDashboard(false);
}


// The dashboard takes the screen back, from a game or from the crash screen
void App::showDashboard(bool landOnGame) {
	m_screen = Screen::Dashboard;
	m_renderer.setClearColor(Renderer::defaultClearColor);
	updateWindowTitle();
	m_dashboard.refreshTrophies(); // trophies may have synced or been earned while the dashboard was away

	if (landOnGame) m_dashboard.landOnGame();
}


// The game takes the screen. The console is already running (it was just started, or it was paused behind the dashboard).
void App::showGame() {
	m_displayFrameRate.reset();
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
		
		case Type::OpenSettings:
			m_settingsMenu.open(*request.anchor);
			break;

		case Type::OpenTrophies: {
			// The widget opens its game's trophies. The nav bar's icon, or a game with no trophy file yet, opens the list.
			const uint32_t retroAchievementsId = request.gameId.empty() ? 0 : m_library.at(request.gameId).retroAchievementsId;
			if (hasTrophyFile(retroAchievementsId)) openTrophiesOfGame(retroAchievementsId);
			else openTrophyScreen();
			break;
		}

		case Type::ReplaceGame:
			postReplaceGameNotice(request.gameId);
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
			const std::string cuePath = info.discs[request.discIndex].discPath;

			// Switching discs is a close followed by a launch. Nothing else is rebuilt in between, so the tile is still valid.
			if (m_session.isLoaded()) stopGame();
			m_dashboard.beginLaunch(cuePath, tile);
			break;
		}

		case OptionsMenu::Request::Type::ViewTrophies: {
			if (!request.tile) break;

			const uint32_t retroAchievementsId = m_library.at(request.tile->getInfo().id).retroAchievementsId;
			if (hasTrophyFile(retroAchievementsId)) openTrophiesOfGame(retroAchievementsId);
			break;
		}

		case OptionsMenu::Request::Type::SetFavorite:
			if (request.tile) m_history.setFavorite(request.tile->getInfo().id, request.favorite);
			break;

		case OptionsMenu::Request::Type::SavesExported: {
			Notification notification;
			notification.headingIconPath = "icons/memorycard.svg";
			notification.heading = "Saves exported";
			notification.subheading = request.tile->getInfo().name;
			m_notifications.post(std::move(notification));
			break;
		}

		case OptionsMenu::Request::Type::SavesExportFailed: {
			Notification notification;
			notification.headingIconPath = "icons/memorycard.svg";
			notification.heading = "Could not export saves";
			notification.subheading = request.tile->getInfo().name;
			m_notifications.post(std::move(notification));
			break;
		}

		case OptionsMenu::Request::Type::CardsSwapped: {
			Notification notification;
			notification.headingIconPath = "icons/memorycard.svg";
			notification.heading = "Memory cards swapped";
			notification.subheading = request.tile->getInfo().name;
			m_notifications.post(std::move(notification));
			break;
		}

		case OptionsMenu::Request::Type::CardsUnswapped: {
			Notification notification;
			notification.headingIconPath = "icons/memorycard.svg";
			notification.heading = "Memory cards restored";
			notification.subheading = request.tile->getInfo().name;
			m_notifications.post(std::move(notification));
			break;
		}
	}
}


// The title shows the game's name only while the game owns the screen. On the dashboard (even with a game paused behind it) it is release::displayName (Echo Emulator currently).
void App::updateWindowTitle() {
	const bool showGameName = m_screen == Screen::Game && !m_session.gameName().empty();
	SDL_SetWindowTitle(m_renderer.window(), showGameName ? m_session.gameName().c_str() : release::displayName);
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


void App::stepTrophies(float deltaSeconds) {
	navigate(m_gamepad.update(deltaSeconds));
	updateTrophySwitch(deltaSeconds); // before the two screens are told apart: the switch changes which one is up

	const bool gameScreen = m_screen == Screen::GameTrophies;
	if (gameScreen) m_gameTrophyScreen.update(deltaSeconds);
	else m_trophyScreen.update(deltaSeconds);

	m_dashboard.updateAmbient(deltaSeconds);
	updateOverlays(deltaSeconds); // the control center can be opened over it
	m_notifications.update(deltaSeconds);

	Renderer::Frame frame;
	if (m_renderer.beginFrame(frame, contentClipTop)) {
		m_dashboard.drawAmbient(frame); // first: it is the same orbs the dashboard has
		if (gameScreen) m_gameTrophyScreen.draw(frame);
		else m_trophyScreen.draw(frame);
		drawOverlays(frame);
		m_fade.draw(frame);
		m_notifications.draw(frame);
		m_renderer.endFrame(frame);
		frameDrawn();
	}

	m_fade.update(deltaSeconds);
}

// From the control center or the dashboard. The screen fades to black, and the switch happens there.
void App::openTrophyScreen() {
	if (m_fade.isActive() || m_dashboard.isLaunching() || m_screen == Screen::Crash || m_screen == Screen::Boot) return;

	// Already here, with the control center open over it: it just closes
	if (m_screen == Screen::Trophies) {
		closeAllOverlays(false);
		return;
	}

	// On one game's trophies, the Trophies icon goes to the list
	if (m_screen == Screen::GameTrophies) {
		closeAllOverlays(true);
		beginTrophySwitch([this]() {
			m_gameTrophyScreen.clear();
			if (m_gameTrophiesOrigin != GameTrophiesOrigin::List) m_trophyScreen.open(trophyAccount(), m_rasterScale);
			m_screen = Screen::Trophies;
		});
		return;
	}

	m_fade.begin([this]() {
		// From a game, the game stays loaded and paused behind the dashboard, as with the PS button's hold. This comes before the overlays
		// close, so the control center doesn't resume the game on its way out.
		if (m_screen == Screen::Game) pauseGame();
		closeAllOverlays(true);
		showTrophies();
	});
}


void App::showTrophies() {
	m_screen = Screen::Trophies;
	m_renderer.setClearColor(Renderer::defaultClearColor);
	updateWindowTitle();

	m_trophyScreen.open(trophyAccount(), m_rasterScale);
}


// Select on a game of the trophy list. The list stays loaded behind the game's screen, so Circle finds it as it was left.
void App::openGameTrophies(uint32_t retroAchievementsId) {
	if (m_fade.isActive() || m_screen != Screen::Trophies || m_trophySwitchPhase != TrophySwitch::None) return;

	beginTrophySwitch([this, retroAchievementsId]() {
		// No trophy file for it (it was deleted since the list was made): stay on the list, which fades back in
		if (!m_gameTrophyScreen.open(trophyAccount(), retroAchievementsId, m_rasterScale, m_achievements.liveStates())) return;

		m_screen = Screen::GameTrophies;
		m_gameTrophiesOrigin = GameTrophiesOrigin::List;
		downloadMissingBadges();
	});
}


bool App::hasTrophyFile(uint32_t retroAchievementsId) {
	if (retroAchievementsId == 0) return false;

	const fs::path folder = trophyscreen::accountFolder(trophyAccount());
	if (folder.empty()) return false;

	GameTrophies trophies;
	return trophies.load((folder / (std::to_string(retroAchievementsId) + ".txt")).string()); // a file that isn't genuine is no file
}


std::optional<TrophySummary> App::trophySummaryOf(const std::string& gameId) {
	const uint32_t retroAchievementsId = m_library.at(gameId).retroAchievementsId;
	if (retroAchievementsId == 0) return std::nullopt;

	const fs::path folder = trophyscreen::accountFolder(trophyAccount());
	if (folder.empty()) return std::nullopt;

	GameTrophies trophies;
	if (!trophies.load((folder / (std::to_string(retroAchievementsId) + ".txt")).string())) return std::nullopt;
	return trophies.summary();
}


// The control center's Trophies icon. Over the running game it opens that game's trophies (the game has no trophy file yet: the list). Anywhere else it opens the list.
void App::openControlCenterTrophies() {
	if (m_screen == Screen::Game) {
		const uint32_t retroAchievementsId = m_library.at(m_session.gameId()).retroAchievementsId;
		if (hasTrophyFile(retroAchievementsId)) {
			openTrophiesOfGame(retroAchievementsId);
			return;
		}
	}

	openTrophyScreen();
}


// One game's trophies, from the options menu or the control center over the running game. The screen fades to black, and the switch happens there.
void App::openTrophiesOfGame(uint32_t retroAchievementsId) {
	if (m_fade.isActive() || m_dashboard.isLaunching() || m_screen == Screen::Crash || m_screen == Screen::Boot) return;

	m_fade.begin([this, retroAchievementsId]() {
		// Read before the game is paused: this is what Circle goes back to
		m_gameTrophiesOrigin = m_screen == Screen::Game ? GameTrophiesOrigin::Game : GameTrophiesOrigin::Dashboard;

		// Same order as openTrophyScreen(): the game is paused before the overlays close, so the control center doesn't resume it
		if (m_screen == Screen::Game) pauseGame();
		closeAllOverlays(true);
		showGameTrophies(retroAchievementsId);
	});
}


void App::showGameTrophies(uint32_t retroAchievementsId) {
	if (!m_gameTrophyScreen.open(trophyAccount(), retroAchievementsId, m_rasterScale, m_achievements.liveStates())) {
		showTrophies(); // the file went away since it was checked
		return;
	}

	m_screen = Screen::GameTrophies;
	m_renderer.setClearColor(Renderer::defaultClearColor);
	updateWindowTitle();
	downloadMissingBadges();
}


// Trophies earned before this install (on the server, or on another machine) have no picture on disk. They are fetched, and show up as they arrive.
void App::downloadMissingBadges() {
	m_achievements.downloadBadges(m_gameTrophyScreen.missingBadgeUrls(), [this](const std::string& imageUrl, const std::string& path) {
		m_gameTrophyScreen.badgeDownloaded(imageUrl, path); // does nothing when the screen was left in the meantime
	});
}


// Back to the dashboard. Where the dashboard's focus is was left alone, so it is wherever it was.
void App::leaveTrophyScreen() {
	m_gameTrophyScreen.clear();
	m_trophySwitchStalled = false;
	m_trophyScreen.clear();
	m_trophySwitchPhase = TrophySwitch::None;
	m_trophySwitchAction = nullptr;
	m_trophyOpacity = 1.0f;
	showDashboard(false);
}


// Whose trophies the screens show: the account that is signed in. Before the sign-in has been answered (the first moments after launch, or a launch with no network) that is the account whose token is saved. Signing out removes the saved token, so then it is nobody.
std::string App::trophyAccount() const {
	const std::string username = m_achievements.username();
	return username.empty() ? m_prefs.getString(setting::raUsername) : username;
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


void App::onSettingsMenuRequest(const SettingsMenu::Request& request) {
	using Type = SettingsMenu::Request::Type;

	switch (request.type) {
		case Type::EnhancementsChanged:
			m_enhancements = enhancementPrefs::load(m_prefs);
			m_dashboard.setHoldLaunchForGame(m_enhancements.fastBoot); // a launch holds its tile only when fast boot is on
			break;
		
		case Type::FrameRateChanged:
			m_frameRateHud.setVisible(setting::showFrameRate(m_prefs));
			break;

		case Type::SyncRetroAchievements:
			// false means one is already running, which the row shows the same way. The end of any sync comes back through setOnSyncFinished.
			m_achievements.syncAllTrophies();
			m_settingsMenu.refresh(); // the row reads "Syncing..." now
			break;

		case Type::SignIn: openSignIn(); break;

		case Type::SignOut: signOut(); break;

		case Type::OpenPictureScreen: openPictureScreen(); break;
	}
}


void App::openSignIn() {
	if (m_fade.isActive() || m_screen != Screen::Dashboard) return;
	m_fade.begin([this]() {
		closeAllOverlays(true); // the settings menu
		showSignIn();
	});
}


void App::showSignIn() {
		m_signInServer.stop(); // when coming back to the code, the server is still running (or already stopped by the expiry)
	m_screen = Screen::SignIn;
	m_renderer.setClearColor(Renderer::defaultClearColor);
	updateWindowTitle();

	const Uint32 wakeEvent = m_signInWakeEvent;
	std::string error;
	const bool started = m_signInServer.start([wakeEvent]() {
		SDL_Event event;
		SDL_zero(event);
		event.type = wakeEvent;
		SDL_PushEvent(&event);
	}, error);

	if (started) m_signInScreen.open(m_signInServer.url(), m_rasterScale);
	else m_signInScreen.openUnavailable(error, m_rasterScale);
}


void App::leaveSignIn() {
	m_signInServer.stop();
	m_signInScreen.clear();
	showDashboard(false);
}


void App::stepSignIn(float deltaSeconds) {
	navigate(m_gamepad.update(deltaSeconds));
	m_signInScreen.update(deltaSeconds);

	// The screen's own clocks: the code expired, or "Signed in" was up long enough
	if (m_signInScreen.takeExpired()) m_signInServer.stop();
	if (m_signInScreen.isDone() && !m_fade.isActive()) m_fade.begin([this]() { leaveSignIn(); });

	m_dashboard.updateAmbient(deltaSeconds);
	m_notifications.update(deltaSeconds);

	Renderer::Frame frame;
	if (m_renderer.beginFrame(frame, contentClipTop)) {
		m_dashboard.drawAmbient(frame);
		m_signInScreen.draw(frame);
		m_fade.draw(frame);
		m_notifications.draw(frame);
		m_renderer.endFrame(frame);
		frameDrawn();
	}
	m_fade.update(deltaSeconds);
}


bool App::pollSignIn() {
	if (m_screen != Screen::SignIn) return false;

	bool changed = false;
	for (const SignInServer::Event& event : m_signInServer.takeEvents()) {
		changed = true;
		if (event.type == SignInServer::Event::Type::PhoneConnected) {
			if (m_signInScreen.state() == SignInScreen::State::ShowingCode) m_signInScreen.setState(SignInScreen::State::PhoneConnected);
		}
		else {
			m_signInScreen.setState(SignInScreen::State::SigningIn);
			m_achievements.beginLogin(event.username, event.password);
		}
	}
	return changed;
}


void App::signOut() {
	m_achievements.logout();

	m_prefs.remove(setting::raUsername);
	m_prefs.remove(setting::raToken);
	m_prefs.remove(setting::raLastSync);
	m_prefs.save();

	m_dashboard.refreshTrophies();
	m_settingsMenu.refresh(); // the page is the signed-out one now
}


void App::openPictureScreen() {
	if (m_fade.isActive() || m_screen != Screen::Dashboard) return;
	m_fade.begin([this]() {
		closeAllOverlays(true); // the settings menu
		showPictureScreen();
	});
}


void App::showPictureScreen() {
	m_screen = Screen::Picture;
	m_renderer.setClearColor(Renderer::defaultClearColor);
	updateWindowTitle();
	m_pictureScreen.open(picturePrefs::load(m_prefs), m_rasterScale);
}


void App::leavePictureScreen() {
	const PictureSettings settings = m_pictureScreen.settings();
	picturePrefs::save(m_prefs, settings); // saved once, on the way out, so holding an arrow doesn't write the file at every step
	m_prefs.save();
	m_gameView.setPicture(settings);       // takes effect on the game's picture at once, even a paused one
	m_pictureScreen.clear();
	showDashboard(false);
}


void App::stepPicture(float deltaSeconds) {
	navigate(m_gamepad.update(deltaSeconds));
	m_dashboard.updateAmbient(deltaSeconds);
	m_notifications.update(deltaSeconds);

	Renderer::Frame frame;
	if (m_renderer.beginFrame(frame, contentClipTop)) {
		m_dashboard.drawAmbient(frame);
		m_pictureScreen.draw(frame);
		m_fade.draw(frame);
		m_notifications.draw(frame);
		m_renderer.endFrame(frame);
		frameDrawn();
	}
	m_fade.update(deltaSeconds);
}


// A trophy's card: the trophy's own picture when it has one (the trophy icon stands in otherwise), and the trophy icon in the tier's color by the heading
void App::postTrophyNotification(const Trophy& trophy) {
	if (!setting::enabled(m_prefs, setting::raPopups)) return;

	const bool platinum = trophy.tier == TrophyTier::Platinum;
	const char* trophyIcon = platinum ? "icons/platinumtrophy.svg" : "icons/trophy.svg";

	Notification notification;
	notification.iconPath = trophyIcon;
	notification.imagePath = trophy.badgeImagePath;
	notification.headingIconPath = trophyIcon;
	notification.headingIconColor = trophyTierColor(trophy.tier);
	notification.heading = trophy.title;
	notification.subheading = platinum ? "Platinum trophy earned!" : "Trophy earned!";
	m_notifications.post(std::move(notification));
}

// RetroAchievements telling the player about the connection or the trophy list: a cloud as the big icon, no heading icon
void App::postAchievementsNotice(AchievementsNotice notice) {
	Notification notification;
	notification.heading = "Retro Achievements";

	switch (notice) {
		case AchievementsNotice::TrophiesAdded:
			notification.iconPath = "icons/cloudadded.svg";
			notification.subheading = "Trophies added";
			break;

		case AchievementsNotice::TrophiesSynced:
			notification.iconPath = "icons/cloudsync.svg";
			notification.subheading = "Synced trophies";
			break;

		case AchievementsNotice::TrophyListNotFound:
			notification.iconPath = "icons/cloudnone.svg";
			notification.subheading = "No trophies found";
			break;

		case AchievementsNotice::ConnectionLost:
			notification.iconPath = "icons/cloudoff.svg";
			notification.subheading = "Lost connection";
			break;

		case AchievementsNotice::ConnectionRestored:
			notification.iconPath = "icons/cloudcheck.svg";
			notification.subheading = "Reconnected";
			break;
		
		case AchievementsNotice::HardcoreMode:
			notification.iconPath = "icons/trophyhardcore.svg";
			notification.subheading = "Hardcore mode enabled";
			break;

		case AchievementsNotice::UnknownEmulator:
			notification.iconPath = "icons/trophyunknown.svg";
			notification.subheading = "Echo is unverified, using Casual mode";
			break;
		
		case AchievementsNotice::OfflineUnlocksSent:
			notification.iconPath = "icons/cloudcheck.svg"; // placeholder: swap for your own icon
			notification.subheading = "Offline unlocks sent";
			break;
	}

	m_notifications.post(std::move(notification));
}


void App::postLeaderboardEvent(const AchievementsLeaderboardEvent& event) {
	Notification notification;
	notification.subheading = event.title;

	switch (event.type) {
		case AchievementsLeaderboardEvent::Type::Started:
			notification.iconPath = "icons/leaderboard.svg";
			notification.heading = "Leaderboard started";
			notification.durationSeconds = 3.0f;
			break;

		case AchievementsLeaderboardEvent::Type::Failed:
			notification.iconPath = "icons/leaderboardfailed.svg";
			notification.heading = "Leaderboard failed";
			break;

		case AchievementsLeaderboardEvent::Type::Submitted:
			notification.iconPath = "icons/leaderboardsubmitted.svg";
			notification.heading = "Submitted: " + event.value;
			break;

		case AchievementsLeaderboardEvent::Type::Scoreboard:
			notification.iconPath = "icons/leaderboardscoreboard.svg";
			notification.heading = "Rank " + std::to_string(event.rank) + " of " + std::to_string(event.entries);
			break;
	}

	m_notifications.post(std::move(notification));
}


// The imported card is in slot 2 but the game is only using slot 1. The PS button expands it: one button swaps the cards, the other turns this off for the game.
void App::postImportedCardIgnoredNotice() {
	Notification notification;
	notification.headingIconPath = "icons/memorycard.svg";
	notification.heading = "Imported save not in use";
	notification.subheading = "Only memory card 1 is being used";
	notification.durationSeconds = 8.0f; // long enough to notice it and press the PS button

	NotificationButton swap;
	swap.label = "Swap Memory Cards";
	swap.onPress = [this]() { swapMemoryCards(); };
	notification.buttons.push_back(std::move(swap));

	NotificationButton mute;
	mute.label = "Never Show for This Game";
	mute.onPress = [this]() { muteCardNotice(); };
	notification.buttons.push_back(std::move(mute));

	m_notifications.post(std::move(notification));
}


// A game is loaded behind the dashboard and the player picked another one. Nothing starts until they say so: the PS button expands this, and its button closes the loaded game for the picked one.
void App::postReplaceGameNotice(const std::string& gameId) {
	Notification notification;
	notification.headingIconPath = "icons/disc.svg";
	notification.heading = "Another game is open";
	// notification.subheading = "Unsaved progress will be lost";
	notification.subheading = "Closing it will lose unsaved progress";
	notification.durationSeconds = 6.0f; // long enough to notice it and press the PS button

	NotificationButton openAnyway;
	openAnyway.label = "Open Anyway";
	openAnyway.onPress = [this, gameId]() { replaceLoadedGame(gameId); };
	notification.buttons.push_back(std::move(openAnyway));

	m_notifications.post(std::move(notification));
}


void App::replaceLoadedGame(const std::string& gameId) {
	const GameInfo& game = m_library.at(gameId);
	if (game.discs.empty()) return;

	// The picked tile is still selected: close the loaded game and grow it, the same as Play Game in the options menu
	GameTile* tile = m_dashboard.selectedTileOf(gameId);
	if (tile) {
		stopGame();
		m_dashboard.beginLaunch(game.discs.front().discPath, tile);
		return;
	}

	// The player browsed to another game while the notice was up, so that tile isn't the one to grow. Fade instead.
	switchGame(game);
}


void App::toggleStickDpad() {
	if (!m_session.isLoaded()) return;

	m_session.toggleStickDpad();
	const bool on = m_session.stickDpadOn();

	Notification notification;
	notification.headingIconPath = "icons/controller.svg";
	notification.heading = "DualShock";
	notification.subheading = on ? "Analogue sticks enabled" : "Analogue sticks disabled";

	m_notifications.post(std::move(notification));
}


void App::toggleAnalogMode() {
	if (!m_session.isLoaded()) return;

	const bool changed = m_session.toggleAnalogMode();
	const bool analog = m_session.analogModeOn();

	Notification notification;
	notification.headingIconPath = "icons/controller.svg";
	notification.heading = "DualShock";

	if (changed) {
		notification.subheading = analog ? "Analogue Mode enabled" : "Analogue Mode disabled";
	}
	else {
		notification.subheading = "The game has Analogue Mode locked";
	}

	m_notifications.post(std::move(notification));
}


void App::swapMemoryCards() {
	if (!m_session.isLoaded()) return;

	const bool swapped = m_session.swapCards();

	Notification notification;
	notification.headingIconPath = "icons/memorycard.svg";
	notification.heading = swapped ? "Memory cards swapped" : "Could not swap memory cards";
	if (swapped) notification.subheading = m_session.cardsSwapped() ? "Imported save is now in Slot 1" : "Echo's card is back in Slot 1";
	m_notifications.post(std::move(notification));
}


void App::muteCardNotice() {
	if (!m_session.isLoaded()) return;

	const bool muted = m_session.muteCardNotice();

	Notification notification;
	notification.headingIconPath = "icons/memorycard.svg";
	notification.heading = muted ? "Notifcation turned off" : "Could not turn the notifcation off";
	if (muted) notification.subheading = m_session.gameName();
	m_notifications.post(std::move(notification));
}


void App::beginTrophySwitch(std::function<void()> action) {
	if (m_trophySwitchPhase != TrophySwitch::None) return;
	m_trophySwitchAction = std::move(action);
	m_trophySwitchPhase = TrophySwitch::Out;
}


void App::updateTrophySwitch(float deltaSeconds) {
	if (m_trophySwitchPhase == TrophySwitch::None) return;

	if (m_trophySwitchPhase == TrophySwitch::Out) {
		m_trophyOpacity = std::max(m_trophyOpacity - deltaSeconds / trophySwitchSeconds, 0.0f);

		// Once it is at 0 that empty frame is drawn first. The switch is heavy (it reads the file and makes the tiles), and the screen
		// should be showing nothing while it stalls, not stopped part of the way through the fade.
		if (m_trophyOpacity <= 0.0f) m_trophySwitchPhase = TrophySwitch::Swap;
	}
	else if (m_trophySwitchPhase == TrophySwitch::Swap) {
		if (m_trophySwitchAction) m_trophySwitchAction();
		m_trophySwitchAction = nullptr;
		m_trophySwitchStalled = true;
		m_trophySwitchPhase = TrophySwitch::In;
	}
	else {
		// The time the switch took isn't fade time: the first step is one display frame, and no step is longer than a few
		float seconds = std::min(deltaSeconds, trophySwitchMaxStepSeconds);
		if (m_trophySwitchStalled) {
			seconds = frameIntervalSeconds();
			m_trophySwitchStalled = false;
		}

		m_trophyOpacity = std::min(m_trophyOpacity + seconds / trophySwitchSeconds, 1.0f);
		if (m_trophyOpacity >= 1.0f) m_trophySwitchPhase = TrophySwitch::None;
	}

	// Whichever screen is up now. The one that was left stays loaded at 0, and fades in from there when it is next shown.
	if (m_screen == Screen::GameTrophies) m_gameTrophyScreen.setOpacity(m_trophyOpacity);
	else m_trophyScreen.setOpacity(m_trophyOpacity);
}

// A controller connecting, disconnecting or running low: the controller icon by the subheading, in the subheading's color
void App::postControllerNotice(const ControllerNotice& notice) {
	if (notice.type == ControllerNotice::Type::Connected && SDL_GetTicks() < startupQuietMilliseconds) return;

	std::string player = "Player " + std::to_string(notice.playerNumber);
	if (notice.batteryPercent >= 0) player += ": " + std::to_string(notice.batteryPercent) + "%";

	Notification notification;
	notification.subheadingIconPath = "icons/controller.svg";
	notification.subheading = player;

	switch (notice.type) {
		case ControllerNotice::Type::Connected:
			notification.heading = "DualShock Controller Connected";
			break;

		case ControllerNotice::Type::Disconnected:
			notification.heading = "DualShock Controller Disconnected";
			break;

		case ControllerNotice::Type::LowBattery:
			notification.heading = "Low Battery";
			notification.durationSeconds = 6.0f;
			break;
	}

	m_notifications.post(std::move(notification));
}


void App::importCardsFromGameFolders() {
	for (const std::string& gameId : m_library.allGames()) {
		m_saveStore.importCard(gameId, SaveStore::libraryFolderOf(m_library.at(gameId).discs.front().discPath));
	}
}
