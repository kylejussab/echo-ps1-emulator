#pragma once

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <vector>
#include <memory>
#include <string>
#include "ui/tiles/Tile.h"
#include "input/ControllerInput.h"
#include "app/Preferences.h"
#include "app/GameAudio.h"
#include "gfx/Renderer.h"
#include "gfx/GameView.h"
#include "library/GameLibrary.h"
#include "ui/layouts/CollectionGrid.h"
#include "ui/layouts/RecentlyPlayedRow.h"
#include "ui/screens/EmptyState.h"
#include "ui/components/TabFader.h"
#include "app/FocusManager.h"
#include "ui/components/NavBar.h"
#include "ui/layouts/WidgetRow.h"
#include <functional>
#include "app/UserData.h"
#include "ui/tiles/MenuTile.h"
#include "ui/components/ControlCenter.h"
#include "ui/components/GameBackground.h"
#include "core/EmulatorFatal.h"
#include "ui/screens/CrashScreen.h"
#include "app/SaveStore.h"
#include "ui/tiles/SavesMenuTile.h"
#include "input/GuideButton.h"
#include "ui/components/ScreenFade.h"
#include "app/FrameScheduler.h"
#include "app/GameSession.h"


class App {
    public:
        App();
        ~App();

        bool initialize();
        void run();

    private:
        // What the app is doing right now. The game itself only exists in GameRunning and GameIdle.
        enum class AppState {
            Dashboard,   // no game loaded, the dashboard is on screen
            Launching,   // the picked tile is growing to the middle of the screen, then fading to black; the game starts when it is black
            GameRunning, // the game owns the screen, the emulator runs every frame
            GameIdle,     // a game is loaded but paused behind the dashboard: runFrame() isn't called and its audio is paused
            Crashed     // the game hit an error it can't continue from: the console is gone and the crash screen is on screen
        };

        ControllerInput m_gamepad;
        Renderer m_renderer;
        GameView m_gameView{ m_renderer };
        GameLibrary m_library;
        EmptyState m_emptyState{ m_renderer };
        RecentlyPlayedRow m_recentlyPlayedRow{ m_renderer };
        CollectionGrid m_collectionGrid{ m_renderer };
        TabFader m_tabs;
        FocusManager m_focus;
        NavBar m_navBar{ m_renderer };
        WidgetRow m_widgetRow{ m_renderer };
        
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

        std::unique_ptr<GameBackground> m_background; // created in buildUI(), because it needs the renderer's pipelines

        // One event loop for everything. Decides where each event goes based on m_state.
        // Returns why the event needs a frame drawn, or nullptr when it can't have changed anything on screen (a stick drifting, the mouse moving).
        const char* handleEvent(const SDL_Event& event);

        // One frame of each kind of screen
        // run() works out the time since the last frame once and hands it down: deltaSeconds is capped, for animation;
        // elapsedSeconds is the real gap, which stepGame() counts play time from.
        void stepDashboard(float deltaSeconds);
        void stepGame(float deltaSeconds, double elapsedSeconds);

        void navigate(NavInput nav);

        void setActiveTab(Tab tab);
        void applyTabVisibility();

        Preferences m_prefs;
        UserData m_userData;

        void rebuildLibrary();
        void handleDroppedPath(const char* dropped);

        // The game, in this process. The session starts the console; this gives it the screen and makes the rest of the app aware of it.
        bool startGame(const std::string& cuePath, const std::string& gameId, const std::string& gameName, const std::vector<std::string>& discCuePaths);

        // The session reports the time played here. It is added to the saved total and shown on the tiles.
        void onPlaytimeCommitted(const std::string& gameId, int64_t seconds);

        // PS button: game <-> dashboard
        void toggleGame();
        void pauseGame();
        void resumeGame();

        // Powers the console off and goes back to the plain dashboard
        void stopGame();

        AppState m_state = AppState::Dashboard;

        SaveStore m_saveStore; // where each game's memory card lives on disk. The session loads and saves the card; the saves menu edits it.
        GameSession m_session{ m_saveStore }; // the loaded game: the console, its audio, its memory card and its play time. Not loaded in the Dashboard state.

        CrashScreen m_crashScreen{ m_renderer };
		void stepCrash(float deltaSeconds);
		void showCrashScreen(const std::string& message);
		void leaveCrashScreen();


        // Options menu. Created in buildUI() because it needs the renderer's pipelines.
		std::unique_ptr<MenuTile> m_optionsMenu;
		bool m_optionsMenuOpen = false;
		std::string m_optionsGameId; // the game the menu was opened on
        GameTile* m_optionsTile = nullptr; // the tile the menu was opened on
		void runOptionsAction(MenuAction action, int argument, GameTile* tile);

		std::vector<MenuRowInfo> optionsMenuRows(const GameInfo& info) const;
		void openOptionsMenu(GameTile* tile);
		void closeOptionsMenu();
		void navigateOptionsMenu(NavInput nav);
		void buildOptionsMenu();


        // Manage Saves sub menu, opened from the options menu. Created in buildUI() like the options menu.
		std::unique_ptr<SavesMenuTile> m_savesMenu;
		bool m_savesMenuOpen = false;
		void openSavesMenu();
		void closeSavesMenu();
		void buildSavesMenu();
		void navigateSavesMenu(NavInput nav);
		void deleteSaveFromCard(int firstBlock);
        std::vector<SavesMenuEntry> savesMenuEntries(const std::vector<uint8_t>& image) const;


        // Launch animation
		void beginLaunch(const std::string& cuePath, GameTile* tile);
		void updateLaunch(float deltaSeconds);
		void drawLaunch(Renderer::Frame& frame);
		void finishLaunch();

		GameTile* m_launchTile = nullptr;
		std::string m_launchCuePath;
		SDL_FRect m_launchStartRect{};
		bool m_launchWasClipped = false;
		float m_launchSeconds = 0.0f;
		Tile m_launchDim{ 0.0f, 0.0f, Renderer::designWidth, Renderer::designHeight, Renderer::defaultClearColor };

		// A fade to black and back. When the screen is fully black its callback runs; that is where the real switch happens.
		ScreenFade m_fade;

        float m_launchStartCornerRadius = 0.0f;
		bool m_launchWasFocused = false;

        void applyPlayHistory();
		void recordPlayed(const std::string& gameId);

        // The window title shows the game's name only while the game is on screen
        void updateWindowTitle();


        ControlCenter m_controlCenter;

        void buildControlCenter();

        // The PS button. A tap toggles the control center, a hold toggles between the game and the dashboard (wired up in the constructor).
        GuideButton m_guide;

        void toggleControlCenter();
        void openControlCenter();
        void closeControlCenter(bool immediate = false);
        void navigateControlCenter(NavInput nav);
        void stepGameFrozen(float deltaSeconds);


        // The menu the Disc Changer and Power icons open above the control center's row. Created in buildUI() like the other menus.
        std::unique_ptr<MenuTile> m_controlCenterMenu;
        bool m_controlCenterMenuOpen = false;
        void selectControlCenterItem();
        void openControlCenterMenu(std::vector<MenuRowInfo> rows);
        void closeControlCenterMenu();
        void buildControlCenterMenu();
        void navigateControlCenterMenu(NavInput nav);
        void runControlCenterMenuAction(const MenuRowInfo& row);
        std::vector<MenuRowInfo> switcherRows() const;
        void switchGame(const GameInfo& game);
        void switchToDisc(std::string cuePath, std::string gameId, std::string gameName, std::vector<std::string> discCuePaths);
        void showGameInSwitcher(const std::string& gameId);
        std::vector<MenuRowInfo> discChangerRows() const;
        void switchDisc(int discIndex);
};