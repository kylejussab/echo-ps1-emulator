#pragma once

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <vector>
#include <memory>
#include <optional>
#include <string>
#include "ui/tiles/Tile.h"
#include "input/ControllerInput.h"
#include "app/Preferences.h"
#include "app/GameAudio.h"
#include "gfx/Renderer.h"
#include "gfx/GameView.h"
#include "library/GameLibrary.h"
#include "app/Dashboard.h"
#include "app/SdlRuntime.h"
#include <functional>
#include "app/PlayHistory.h"
#include "app/Overlay.h"
#include "ui/tiles/MenuTile.h"
#include "app/ControlCenterOverlay.h"
#include "core/EmulatorFatal.h"
#include "ui/screens/CrashScreen.h"
#include "app/SaveStore.h"
#include "app/OptionsMenu.h"
#include "input/GuideButton.h"
#include "ui/components/ScreenFade.h"
#include "achievements/Achievements.h"
#include "app/BootIntro.h"
#include "app/FrameScheduler.h"
#include "app/GameSession.h"
#include "core/EnhancementSettings.h"
#include "ui/components/NotificationCenter.h"
#include "ui/screens/TrophyScreen.h"
#include "ui/screens/GameTrophyScreen.h"
#include "app/FrameRateCounter.h"
#include "ui/components/AchievementsHud.h"
#include "app/SettingsMenu.h"
#include "app/SignInServer.h"
#include "ui/screens/SignInScreen.h"
#include "ui/components/FrameRateHud.h"
#include "ui/screens/PictureScreen.h"


class App {
public:
    App();
    ~App();

    bool initialize();
    void run();

    // Echo FPS: how many frames Echo drew over the last second. 0 before the first second has passed.
    double displayedFramesPerSecond() const { return m_displayFrameRate.ticksPerSecond(); }

private:
    FrameRateCounter m_displayFrameRate; // how often Echo really draws a frame

    // Which screen owns the display. Whether a game is loaded is a separate question (m_session.isLoaded()), and so is whether a launch is
    // running (m_dashboard.isLaunching()): a game can be loaded behind the dashboard, paused, and the launch animation plays on the dashboard.
    enum class Screen {
        Dashboard, // the dashboard. A paused game may be loaded behind it: runFrame() isn't called and its audio is paused.
        Game,      // the game owns the screen and the emulator runs every frame (the control center can be open over it, with the console frozen)
        Crash,      // the game hit an error it can't continue from: the console is gone and the crash screen is on screen
        Boot, // A custom screen to show on startup
        Trophies, // The list of every game's trophies. A game may be loaded behind it, paused, like behind the dashboard.
        GameTrophies, // One game's trophies, opened from that list. The list stays loaded behind it.
        SignIn,
        Picture
    };

    // SDL and SDL_ttf. Keep this the first member: members are destroyed in reverse order, so it goes last, after everything that uses SDL.
    SdlRuntime m_runtime;

    ControllerInput m_gamepad;
    Renderer m_renderer;
    GameView m_gameView{ m_renderer };
    BootIntro m_bootIntro{ m_renderer };
    GameLibrary m_library;
    EnhancementSettings m_enhancements;

    // The settings menu the dashboard's settings icon opens. Its tiles are made in buildUI().
    SettingsMenu m_settingsMenu{ m_renderer, m_prefs, m_achievements };
	void onSettingsMenuRequest(const SettingsMenu::Request& request);

    void buildUI();

    bool m_isRunning = false;
    Uint64 m_lastFrameNs = 0;

    // Drawing only when something changes, instead of on every pass of the loop. FrameScheduler has the rules; run() uses them.
    FrameScheduler m_scheduler;
    bool m_drewFrame = false;                  // set by the step functions through frameDrawn(): the step really drew
    void frameDrawn();
    const char* animatingComponent() const;    // what is still moving on the screen that is up (a name), or nullptr
    float nextWakeSeconds() const;             // seconds until something that runs on a clock needs a frame; infinity if nothing does
    float frameIntervalSeconds() const;        // how long one frame lasts on the display the window is on
    int waitTimeoutMs() const;                 // how long run() may sleep for an event, in ms; -1 is for as long as it takes

    void rebuildRasterTiles();
    bool applyPendingRasterRebuild(); // run() calls it every pass; it only does something after a resize has settled, and says whether it did

    float m_rasterScale = 1.0f;
    Uint64 m_rasterRebuildAt = 0;

    // One event loop for everything. Decides where each event goes based on the screen.
    // Returns why the event needs a frame drawn, or nullptr when it can't have changed anything on screen (a stick drifting, the mouse moving).
    const char* handleEvent(const SDL_Event& event);

    // One frame of each kind of screen
    // run() works out the time since the last frame once and hands it down: deltaSeconds is capped, for animation;
    // elapsedSeconds is the real gap, which stepGame() counts play time from.
    void stepDashboard(float deltaSeconds);
    void stepGame(float deltaSeconds, double elapsedSeconds);

    void navigate(NavInput nav);

    Preferences m_prefs;

    // What has been played and for how long. It tells the app when a number changes (see the constructor), and the tiles that show it are updated there.
    PlayHistory m_history{ m_library };

    void handleDroppedPath(const char* dropped);

    // The game, in this process. The session starts the console; this gives it the screen and makes the rest of the app aware of it.
    bool startGame(const std::string& cuePath, const std::string& gameId, const std::string& gameName, const std::vector<std::string>& discCuePaths, bool holdLaunchTile = false);

    // PS button: game <-> dashboard
    void toggleGame();
    void pauseGame();
    void resumeGame();

    // Powers the console off and goes back to the plain dashboard
    void stopGame();

    // The screen changes, in one place each. Both set what goes with the screen: the clear color and the window title.
    // landOnGame: come back as from a game, on the Recently Played tab with the game first in the row. (A game that was just closed leaves the focus where it was.)
    void showDashboard(bool landOnGame);
    void showGame();

    Screen m_screen = Screen::Dashboard;

    SaveStore m_saveStore; // where each game's memory card lives on disk. The session loads and saves the card; the saves menu edits it.
    GameSession m_session{ m_saveStore }; // the loaded game: the console, its audio, its memory card and its play time. Not loaded until a game is started.
    Achievements m_achievements;
    AchievementsHud m_achievementsHud{ m_renderer, m_achievements };
    FrameRateHud m_frameRateHud{ m_renderer };

    // The dashboard: the tabs, the games, the widgets and the background, with what the controller does there and the launch animation.
    // It never starts or stops a game; what it needs the app to do (open the options menu, go back to the paused game, start a game)
    // comes back through onDashboardRequest(). Its tiles are made in buildUI().
    Dashboard m_dashboard{ m_renderer, m_library, m_session };
    void onDashboardRequest(const Dashboard::Request& request);

    CrashScreen m_crashScreen{ m_renderer };
    void stepCrash(float deltaSeconds);
    void showCrashScreen(const std::string& message);
    void leaveCrashScreen();

    // The trophy screen. It is reached from the control center's Trophies icon and from the dashboard's trophy icons, and Circle goes back to the dashboard.
    // (Later it has to remember where it was opened from.)
    TrophyScreen m_trophyScreen{ m_renderer, m_library };
    GameTrophyScreen m_gameTrophyScreen{ m_renderer, m_library };
    bool onTrophyScreen() const { return m_screen == Screen::Trophies || m_screen == Screen::GameTrophies; }
    void openGameTrophies(uint32_t retroAchievementsId); // from the list, behind a fade. Circle comes back to the list.
    void downloadMissingBadges();
    void stepTrophies(float deltaSeconds);
    void openTrophyScreen();   // behind a fade. A running game is paused first, like with the PS button's hold.
    void showTrophies();
    void leaveTrophyScreen();
    std::string trophyAccount() const; // whose trophies the screens show

    bool hasTrophyFile(uint32_t retroAchievementsId);
    std::optional<TrophySummary> trophySummaryOf(const std::string& gameId); // for the dashboard's trophy widget: nothing when the game has no trophy file
    void openControlCenterTrophies();           // the control center's Trophies icon: the loaded game's trophies, or the list when there are none
    void openTrophiesOfGame(uint32_t retroAchievementsId); // behind a fade. From the dashboard, a running game or the list.
    void showGameTrophies(uint32_t retroAchievementsId);

    // Where one game's trophies were opened from, which is where Circle goes back to
    enum class GameTrophiesOrigin {
        List,      // the trophy list, which is still loaded behind it
        Dashboard, // the options menu. The list was never opened.
        Game       // the control center over the running game: Circle resumes it
    };
    GameTrophiesOrigin m_gameTrophiesOrigin = GameTrophiesOrigin::List;


    // The options menu a game tile opens, with its Manage Saves sub menu. It owns the menus and what they do; what it needs the app
    // to do (play a disc, close the game) comes back through onOptionsMenuRequest(). Its tiles are made in buildUI().
    OptionsMenu m_optionsMenu{ m_renderer, m_saveStore, m_session };
    void onOptionsMenuRequest(const OptionsMenu::Request& request);


    // A fade to black and back. When the screen is fully black its callback runs; that is where the real switch happens.
    ScreenFade m_fade;

    // The cards at the top right of the screen. Anything can post to it: m_notifications.post({ iconPath, text }).
    NotificationCenter m_notifications{ m_renderer };
    
    void postTrophyNotification(const Trophy& trophy);
    void postAchievementsNotice(AchievementsNotice notice);
    void postLeaderboardEvent(const AchievementsLeaderboardEvent& event);

    void postControllerNotice(const ControllerNotice& notice);

    void postImportedCardIgnoredNotice();

	void postReplaceGameNotice(const std::string& gameId);
	void replaceLoadedGame(const std::string& gameId); // the replace notification's button

    // The window title shows the game's name only while the game is on screen
    void updateWindowTitle();


    // The control center: the icon row the PS button's tap brings up, and the menu some of its icons open. It owns what they show and what
    // the controller does there; what it needs the app to do (pause or resume the game, go home, switch discs or games, quit) comes back
    // through onControlCenterRequest(). Its tiles are made in buildUI().
    ControlCenterOverlay m_controlCenter{ m_renderer, m_session, m_library };
    void onControlCenterRequest(const ControlCenterOverlay::Request& request);

    // Everything that opens on top of a screen, topmost first: the controller goes to the first one that is open. They are updated and
    // drawn through this list too (a closed one does nothing), so only this list names them.
    std::vector<Overlay*> m_overlays{ &m_controlCenter, &m_optionsMenu, &m_settingsMenu };
    void updateOverlays(float deltaSeconds);
    void drawOverlays(Renderer::Frame& frame);
    void closeAllOverlays(bool immediate); // immediate skips the control center's fade out

    // The PS button. A tap toggles the control center, a hold toggles between the game and the dashboard (wired up in the constructor).
    GuideButton m_guide;

    void toggleControlCenter();
    void stepGameFrozen(float deltaSeconds);

    // The game doesn't run while the control center is open or a notification is expanded: both take the controller
    bool gameIsFrozen() const { return m_controlCenter.isOpen() || m_notifications.isExpanded(); }

    void swapMemoryCards(); // the expanded notification's button
    void toggleStickDpad(); // the control center's Controller icon: the left stick as d-pad, on or off
    void toggleAnalogMode(); // the control center's Controller icon, for games that set the mode themselves: the pad's real mode
    void muteCardNotice(); // the expanded notification's second button

    // Closes whatever is loaded and starts a disc, behind a fade
    void switchGame(const GameInfo& game);
    void switchToDisc(std::string cuePath, std::string gameId, std::string gameName, std::vector<std::string> discCuePaths);
    void switchDisc(int discIndex);


    void stepBoot(float deltaSeconds, double elapsedSeconds);
    void startBootIntro();


    void beginHeldLaunch();
    void updateSplash(double elapsedSeconds);
    void endSplash();

    std::optional<Dashboard::Request> m_pendingLaunch; // set when StartGame arrives; acted on after the frame is drawn
    bool m_splashActive = false;
    float m_splashSeconds = 0.0f;
    bool m_splashFadeStarted = false;
    std::string m_splashPlayedGameId; // recordPlayed() waits until the tile is released: it rebuilds the row the tile lives in

    // The trophy list and one game's trophies are two screens on one background: the contents fade out, the switch happens while nothing shows, and the new contents fade in. The orbs behind don't change.
    enum class TrophySwitch { None, Out, Swap, In };
    TrophySwitch m_trophySwitchPhase = TrophySwitch::None;
    std::function<void()> m_trophySwitchAction;
    float m_trophyOpacity = 1.0f;

    void beginTrophySwitch(std::function<void()> action);
    void updateTrophySwitch(float deltaSeconds);
    bool m_trophySwitchStalled = false; // the switch has just run: the next frame's time includes how long it took

    // Moves a memoryCard2 that the player placed in a game's folder into Echo's files, for every game in the library
    void importCardsFromGameFolders();


    SignInScreen m_signInScreen{ m_renderer };
	SignInServer m_signInServer;
	Uint32 m_signInWakeEvent = 0;
	void openSignIn();
	void showSignIn();
	void leaveSignIn();
	void stepSignIn(float deltaSeconds);
	bool pollSignIn();   // true when what the phone sent changed the screen
	void signOut();

    
    PictureScreen m_pictureScreen{ m_renderer };
    void openPictureScreen();
    void showPictureScreen();
    void leavePictureScreen();
    void stepPicture(float deltaSeconds);

	// Work that finishes by itself (a server answer, a sync) sets this, so run() draws a frame for it
	const char* m_backgroundChange = nullptr;
};