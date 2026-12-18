#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "achievements/Achievements.h"
#include "app/Overlay.h"
#include "app/Preferences.h"
#include "gfx/Renderer.h"
#include "input/ControllerInput.h"
#include "ui/tiles/MenuTile.h"
#include "ui/tiles/SettingsTile.h"

class Tile;

// The settings menu the dashboard's settings icon opens: a list of categories (Video, Controls, Interface, RetroAchievements, System),
// and beside it the settings of the category that is picked.
//
// It owns both and everything they do: opening, navigating, and changing the toggles (they are saved to Preferences right here).
// What it needs from the app comes in through the constructor (the preferences, and the RetroAchievements client to read the account from).
// What it wants the app to do goes out as a Request: App never reaches into the menus.
//
// Video and RetroAchievements have settings so far. Picking another category does nothing yet. Accessibility is left out of the list until its
// first feature exists.
//
// Created in App's constructor; create() makes the tiles in buildUI(), because they need the renderer's pipelines.
class SettingsMenu : public Overlay {
public:
	// What the player picked that the app has to carry out. The menu stays open when this is sent.
	struct Request {
		enum class Type {
			SyncRetroAchievements, // bring the trophy lists up to date from the server
			SignIn,                // open the sign-in screen. The menu closes behind the fade.
			SignOut,               // log the account out and forget it. The player already confirmed.
			EnhancementsChanged,    // a video setting was saved: read the enhancements again. A game starts with them, a running one keeps its own.
			FrameRateChanged,       // Show frame rate was flipped: the counter reads it again
			OpenPictureScreen // open the picture screen. The menu closes behind the fade.
		};

		Type type = Type::SyncRetroAchievements;
	};

	SettingsMenu(Renderer& renderer, Preferences& preferences, const Achievements& achievements);
	~SettingsMenu() override;

	SettingsMenu(const SettingsMenu&) = delete;
	SettingsMenu& operator=(const SettingsMenu&) = delete;

	void setOnRequest(std::function<void(const Request&)> callback) { m_onRequest = std::move(callback); }

	// Makes the tiles. Call once the renderer is up.
	void create(const std::string& fontPath, int fontSize, float rasterScale);

	// Releases the tiles (and so their GPU textures). Has to happen before the renderer shuts down.
	void release();

	// Opens the menu beside the anchor (the settings icon)
	void open(const Tile& anchor);

	// Closes the menu and the settings beside it. Does nothing if it isn't open. (There is no fade out to skip, so immediate changes nothing.)
	void close(bool immediate = false) override;

	bool isOpen() const { return m_isOpen; }

	// Something the rows show has changed (a sync started or ended, an account logged in): the settings that are open are read again.
	// Does nothing while only the category list is open.
	void refresh();

	// Gives the controller to the menu while it is open. Returns whether it took it: while open, everything is locked out, so it takes all.
	bool handleNav(NavInput nav) override;

	void update(float deltaSeconds) override;
	void draw(Renderer::Frame& frame) override;

	// The text is rasterized again at the new scale, including the menus that are open right now
	void setRasterScale(float scale);

	bool isAnimating() const override;

private:
	static std::vector<MenuRowInfo> categoryRows();
	void buildMenu();
	void navigateMenu(NavInput nav);
	void send(const Request& request) const;

	// The settings beside the category list
	std::vector<SettingsRowInfo> rowsFor(MenuAction category) const;
	std::vector<SettingsRowInfo> videoRows() const;
	std::vector<SettingsRowInfo> retroAchievementsRows() const;
	SettingsRowInfo toggleRow(const char* key, const char* label) const;          // its value is the preference with that key
	SettingsRowInfo toggleRow(const char* key, const char* label, bool on) const;  // its value is given (for a setting that has its own getter)
	std::string syncDetail() const;
	void openSubMenu();
	void closeSubMenu();
	void buildSubMenu();
	void navigateSubMenu(NavInput nav);
	void activateSubMenuRow();
	void cycleSelectedRow(int step);                   // Left (-1), Right or Select (+1) on a cycle: saves the new option
	void applyCycle(const std::string& id, int option);
	void cancelSignOutConfirm();

	Renderer& m_renderer;
	Preferences& m_prefs;
	const Achievements& m_achievements;
	std::function<void(const Request&)> m_onRequest;

	std::unique_ptr<MenuTile> m_menu;        // the categories
	std::unique_ptr<SettingsTile> m_subMenu; // the settings of the category that is open
	float m_rasterScale = 1.0f;

	bool m_isOpen = false;
	bool m_subMenuOpen = false;
	bool m_confirmingSignOut = false; // Sign Out was selected once: the row asks to be selected again
	MenuAction m_category = MenuAction::SettingsVideo; // which category the sub menu shows. Only means something while it is open.
};
