#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "app/GameSession.h"
#include "gfx/Renderer.h"
#include "input/ControllerInput.h"
#include "app/Overlay.h"
#include "library/GameInfo.h"
#include "library/GameLibrary.h"
#include "ui/components/ControlCenter.h"
#include "ui/tiles/MenuTile.h"
#include "library/ControlsDatabase.h"
#include "ui/tiles/ControlsTile.h"

// The control center the PS button's tap brings up, and everything it does: the row of icons (a ControlCenter), the menu that the Disc
// Changer, Switcher and Power icons open above it, which rows those menus have, and what the controller does while it is up.
//
// It sits above both the game and the dashboard, so it belongs to neither. It never touches the console or the screen state itself.
// What it needs to know comes in through the constructor (the session, for the loaded game and its discs; the library, for the games the
// Switcher offers). What it wants done goes out as a Request, and App decides what that means: pausing and resuming the session, and
// switching games behind a fade.
//
// Created in App's constructor; create() makes the tiles in buildUI(), because they need the renderer's pipelines.
class ControlCenterOverlay : public Overlay {
public:
	// What the control center asks the app to do. Whatever state the overlay has to change for it has already changed when this is sent.
	struct Request {
		enum class Type {
			Opened,     // it just opened. Over a running game, the console should be paused.
			Closed,     // it just closed (the fade out may still be running). Over a running game, the console should pick up again.
			GoHome,     // the Home icon was picked. The overlay stays open: the app decides what that means and closes it.
			SwitchDisc, // start disc `discIndex` of the loaded game
			SwitchGame, // close the loaded game and start `game`
			Quit,       // quit Echo
			OpenTrophies, // the Trophies icon was picked. The overlay stays open: the app decides what that means and closes it.
			SwapCards,    // (keep the existing comment)
			ToggleStickDpad,  // (keep the existing comment)
			ToggleAnalogMode  // the Controller icon's row was picked, for a game that sets the mode itself: flip player 1's pad between Digital and Analog. The overlay stays open. The app posts the notification.
		};

		Type type = Type::Closed;
		int discIndex = 0; // SwitchDisc only: an index into GameSession::discCuePaths()
		GameInfo game;     // SwitchGame only: the game as the Switcher showed it
	};

	ControlCenterOverlay(Renderer& renderer, const GameSession& session, const GameLibrary& library);
	~ControlCenterOverlay() override;

	ControlCenterOverlay(const ControlCenterOverlay&) = delete;
	ControlCenterOverlay& operator=(const ControlCenterOverlay&) = delete;

	void setOnRequest(std::function<void(const Request&)> callback) { m_onRequest = std::move(callback); }

	// Makes the tiles. Call once the renderer is up.
	void create(const std::string& fontPath, float rasterScale);

	// Releases the GPU side. Has to happen before the renderer shuts down.
	void release();

	// The icons and text are rasterized again at the new scale, and so is the menu if it is open
	void setRasterScale(float scale);

	// While a game is loaded, the Switcher icon shows its box art
	void showGameInSwitcher(const std::string& gameId);
	void clearSwitcherArt();

	// Always opens on the left most icon. Does nothing if it is already open.
	void open();

	// Closes the menu too. immediate skips the fade out, for when the screen is about to be covered anyway; with it, a control center
	// that is only still fading out gets cleared as well. Does nothing if there is nothing to close.
	void close(bool immediate = false) override;

	// True from open() until close(). While it is, it takes the controller (and the app freezes the game).
	bool isOpen() const { return m_view.isOpen(); }

	// Gives the controller to the control center while it is open. Returns whether it took it: while open it takes everything.
	bool handleNav(NavInput nav) override;

	void update(float deltaSeconds) override;
	void draw(Renderer::Frame& frame) override;

	// Opening, closing, or the highlight moving, or the menu fading in. False once it is closed and gone.
	bool isAnimating() const override;

private:
	void build();
	void navigateBar(NavInput nav);
	void selectItem();
	std::vector<MenuRowInfo> discChangerRows() const;
	std::vector<MenuRowInfo> switcherRows() const;
	std::vector<MenuRowInfo> memoryCardRows() const;
	std::vector<MenuRowInfo> controllerRows() const;
	void updateMemoryCardBadge(); // the number on the Memory Card icon: which card is in slot 1 right now
	void updateControllerDot(); // the green dot on the Controller icon: whether the analogue sticks are enabled

	// The menu above the icon row
	void openMenu(std::vector<MenuRowInfo> rows);
	void closeMenu();
	void buildMenu();
	void navigateMenu(NavInput nav);
	void runMenuAction(const MenuRowInfo& row);

	// The control guide, opened from the Controls icon
	std::vector<ControlMode> loadedGameControls() const; // empty when there is no guide for the loaded game
	void openControls();
	void closeControls();
	void buildControls();
	void navigateControls(NavInput nav);

	void send(const Request& request) const;
	void send(Request::Type type) const;

	Renderer& m_renderer;
	const GameSession& m_session;
	const GameLibrary& m_library;
	std::function<void(const Request&)> m_onRequest;

	ControlCenter m_view; // the icon row and its dressing
	std::unique_ptr<MenuTile> m_menu;
	bool m_menuOpen = false;
	std::unique_ptr<ControlsTile> m_controls; // only exists while the guide is open
};
