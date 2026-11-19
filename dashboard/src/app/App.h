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
#include "app/FrameStats.h"


class PlayStation;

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
        FrameStats m_frameStats; // prints how many frames are drawn when ECHO_FRAME_STATS is set; see FrameStats.h

        void rebuildRasterTiles();
        void applyPendingRasterRebuild(); // run() calls it every frame; it only does something after a resize has settled

        float m_rasterScale = 1.0f;
        Uint64 m_rasterRebuildAt = 0;

        std::unique_ptr<GameBackground> m_background; // created in buildUI(), because it needs the renderer's pipelines

        // One event loop for everything. Decides where each event goes based on m_state.
        void handleEvent(const SDL_Event& event);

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

        // The game, in this process. Creates the console, powers it on and gives it the screen.
        bool startGame(const std::string& cuePath, const std::string& gameId);

        // Hands the console's controller ports the gamepads holding player 1 and 2. Player N is port N, so the dashboard and the game always agree.
        // Slots 3 to 8 wait until a multitap is emulated.
        void syncGameControllers();

        // PS button: game <-> dashboard
        void toggleGame();
        void pauseGame();
        void resumeGame();

        // Powers the console off and goes back to the plain dashboard
        void stopGame();

        AppState m_state = AppState::Dashboard;
        std::unique_ptr<PlayStation> m_game; // null in the Dashboard state
        std::string m_gameCuePath;           // which disc m_game is running
        GameAudio m_audio;
        std::vector<int16_t> m_audioScratch;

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

        void commitPlaytime();

        SaveStore m_saveStore;
		double m_cardUnsavedSeconds = 0.0; // how long the console's memory card has held changes that aren't on disk yet
		void commitSaves();

		std::string m_playingGameId;     // the game that is loaded, empty when none is
		double m_pendingPlaySeconds = 0.0; // played, but not yet added to the saved total

        std::string m_playingGameName;   // what the window title shows while the game is on screen
	    void updateWindowTitle();


        ControlCenter m_controlCenter;

        std::vector<std::string> m_playingDiscCuePaths; // every disc of the loaded game, in order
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