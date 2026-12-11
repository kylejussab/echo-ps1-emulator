#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "app/GameSession.h"
#include "app/SaveStore.h"
#include "gfx/Renderer.h"
#include "input/ControllerInput.h"
#include "app/Overlay.h"
#include "ui/tiles/MenuTile.h"
#include "ui/tiles/SavesMenuTile.h"
#include "ui/tiles/GameInfoMenuTile.h" 

class GameTile;

// The options menu a game tile opens (Play, Close, Manage Saves...), and the Manage Saves sub menu that opens beside it.
//
// It owns both menus and everything they do: opening, navigating, picking rows, and editing the memory card in Manage Saves.
// What it needs from the app comes in through the constructor (the renderer to rasterize with, the save store, and the session to
// read which game and disc are loaded). What it wants the app to do goes out as a Request: App never reaches into the menus.
//
// Created in App's constructor; create() makes the tiles in buildUI(), because they need the renderer's pipelines.
class OptionsMenu : public Overlay {
public:
	// What the player picked that the app has to carry out. The menu is already closed when this is sent.
	struct Request {
		enum class Type {
			CloseGame, // power off the loaded game
			PlayDisc,   // start disc `discIndex` of the game on `tile`
			ViewTrophies, // open the trophies of the game on `tile`
			SavesExported, // Echo's memory cards were copied into the game's folder
			SavesExportFailed, // they could not be copied
			CardsSwapped,   // the game's cards are now swapped: the imported card is in slot 1
			CardsUnswapped, // back to Echo's card in slot 1
			SetFavorite, // add the game on `tile` to the favorites, or take it out
		};

		Type type = Type::CloseGame;
		GameTile* tile = nullptr; // the tile the menu was opened on
		int discIndex = 0;        // PlayDisc only
		bool favorite = false;    // SetFavorite only
	};

	OptionsMenu(Renderer& renderer, SaveStore& saveStore, const GameSession& session);
	~OptionsMenu() override;

	OptionsMenu(const OptionsMenu&) = delete;
	OptionsMenu& operator=(const OptionsMenu&) = delete;

	void setOnRequest(std::function<void(const Request&)> callback) { m_onRequest = std::move(callback); }

	// Says whether a game has a trophy file on disk. "View Echo Trophies" is only offered for games where this returns true.
	void setHasTrophies(std::function<bool(const std::string& gameId)> callback) { m_hasTrophies = std::move(callback); }

	// Says whether a game is one of the player's favorites. Decides which way the Favorites row reads when the menu opens.
	void setIsFavorite(std::function<bool(const std::string& gameId)> callback) { m_isFavorite = std::move(callback); }

	// Makes the menu tiles. Call once the renderer is up.
	void create(const std::string& fontPath, int fontSize, float rasterScale);

	// Releases the tiles (and so their GPU textures). Has to happen before the renderer shuts down.
	void release();

	// Opens the menu beside this tile, with the rows that fit its game (and the session as it is right now)
	void open(GameTile* tile);

	// Closes the menu and the saves menu with it. Does nothing if it isn't open. (There is no fade out to skip, so immediate changes nothing.)
	void close(bool immediate = false) override;

	bool isOpen() const { return m_isOpen; }

	// Gives the controller to the menu while it is open. Returns whether it took it: while open, everything is locked out, so it takes all.
	bool handleNav(NavInput nav) override;

	void update(float deltaSeconds) override;
	void draw(Renderer::Frame& frame) override;

	// The text and icons are rasterized again at the new scale, including the menus that are open right now
	void setRasterScale(float scale);

	bool isAnimating() const override; // a menu is still fading in or moving
	float secondsUntilWake() const override; // the save icons in the saves menu flip through their frames on a clock; infinity if none is showing

private:
	std::vector<MenuRowInfo> rowsFor(const GameInfo& info) const;
	void buildMenu();
	void navigateMenu(NavInput nav);
	void send(const Request& request) const;

	// Manage Saves sub menu
	void openSavesMenu();
	void closeSavesMenu();
	void buildSavesMenu();
	void navigateSavesMenu(NavInput nav);
	void deleteSaveFromCard(int slot, int firstBlock);
	std::vector<SavesMenuEntry> savesMenuEntries() const;
	void exportSaves();

	// Choose Disc sub menu
	int loadedDiscIndexOf(const GameInfo& info) const;
	std::vector<MenuRowInfo> discRowsFor(const GameInfo& info) const;
	void openDiscsMenu();
	void closeDiscsMenu();
	void buildDiscsMenu();
	void navigateDiscsMenu(NavInput nav);

	Renderer& m_renderer;
	SaveStore& m_saveStore;
	const GameSession& m_session;
	std::function<void(const Request&)> m_onRequest;
	std::function<bool(const std::string&)> m_hasTrophies;

	std::unique_ptr<MenuTile> m_menu;
	std::unique_ptr<SavesMenuTile> m_savesMenu;
	float m_rasterScale = 1.0f;

	bool m_isOpen = false;
	bool m_savesMenuOpen = false;
	std::string m_gameId;        // the game the menu was opened on
	GameTile* m_tile = nullptr;  // the tile the menu was opened on

	std::unique_ptr<MenuTile> m_discsMenu;
	bool m_discsMenuOpen = false;

	void toggleCardSwap();
	SavesMenuSwapRow swapRowState() const;

	// Game Information sub menu
	void openInfoMenu();
	void closeInfoMenu();
	void buildInfoMenu();
	void navigateInfoMenu(NavInput nav);

	std::unique_ptr<GameInfoMenuTile> m_infoMenu;
	bool m_infoMenuOpen = false;

	MenuRowInfo favoriteRow() const;
	void toggleFavorite();

	std::function<bool(const std::string&)> m_isFavorite;
	bool m_gameIsFavorite = false; // whether the game the menu is open on is a favorite right now
};
