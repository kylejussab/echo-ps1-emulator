#include "app/SettingsMenu.h"
#include <algorithm>
#include <ctime>
#include <utility>
#include "app/EnhancementPreferences.h"
#include "app/SettingKeys.h"
#include "app/PicturePreferences.h"

namespace {

// "Last synced 5 min ago", from the time a sync last got through
std::string lastSyncedText(int64_t lastSyncSeconds) {
	if (lastSyncSeconds <= 0) return "Never synced";

	const int64_t elapsed = std::max<int64_t>(0, static_cast<int64_t>(std::time(nullptr)) - lastSyncSeconds);
	if (elapsed < 60) return "Last synced just now";

	const int64_t minutes = elapsed / 60;
	if (minutes < 60) return "Last synced " + std::to_string(minutes) + " min ago";

	const int64_t hours = minutes / 60;
	if (hours < 24) return "Last synced " + std::to_string(hours) + (hours == 1 ? " hour ago" : " hours ago");

	const int64_t days = hours / 24;
	return "Last synced " + std::to_string(days) + (days == 1 ? " day ago" : " days ago");
}

} // namespace


SettingsMenu::SettingsMenu(Renderer& renderer, Preferences& preferences, const Achievements& achievements)
	: m_renderer(renderer), m_prefs(preferences), m_achievements(achievements) {}


SettingsMenu::~SettingsMenu() = default;


void SettingsMenu::send(const Request& request) const {
	if (m_onRequest) m_onRequest(request);
}


void SettingsMenu::create(const std::string& fontPath, int fontSize, float rasterScale) {
	m_rasterScale = rasterScale;

	m_menu = std::make_unique<MenuTile>(m_renderer.rectanglePipeline(), m_renderer.textPipeline(), m_renderer.sampler());
	m_menu->setFont(fontPath, fontSize);
	m_menu->setRasterScale(m_rasterScale);

	m_subMenu = std::make_unique<SettingsTile>(m_renderer.rectanglePipeline(), m_renderer.textPipeline(), m_renderer.sampler());
	m_subMenu->setFont(fontPath, fontSize);
	m_subMenu->setRasterScale(m_rasterScale);
}


void SettingsMenu::release() {
	m_isOpen = false;
	m_subMenuOpen = false;
	m_menu.reset();
	m_subMenu.reset();
}


// The categories, in the order they are shown. Accessibility joins the list when its first feature ships.
std::vector<MenuRowInfo> SettingsMenu::categoryRows() {
	std::vector<MenuRowInfo> rows;
	rows.push_back({ MenuAction::SettingsVideo, "Video", "icons/video.svg" });
	rows.push_back({ MenuAction::SettingsControls, "Controls", "icons/controller.svg" });
	rows.push_back({ MenuAction::SettingsInterface, "Interface", "icons/interface.svg" });
	rows.push_back({ MenuAction::SettingsRetroAchievements, "RetroAchievements", "icons/trophy.svg" });
	rows.push_back({ MenuAction::SettingsSystem, "System", "icons/system.svg" });
	return rows;
}


void SettingsMenu::open(const Tile& anchor) {
	if (m_isOpen) return;

	m_menu->setRows(categoryRows());
	buildMenu();
	m_menu->openBeside(anchor);

	m_isOpen = true;
}


void SettingsMenu::close(bool /*immediate*/) {
	if (!m_isOpen) return;
	closeSubMenu();
	m_isOpen = false;

	// No rows means the text textures are released while the menu is closed
	m_menu->setRows({});
}


void SettingsMenu::buildMenu() {
	m_renderer.uploadNow([this](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		m_menu->build(device, uploadCmd);
	});
}


void SettingsMenu::refresh() {
	if (!m_subMenuOpen) return;

	// Stay on the same row, so a row that changed its text doesn't send the cursor back to the top
	m_subMenu->setRows(rowsFor(m_category), true);
	m_subMenu->openBeside(*m_menu, m_menu->selectedRowTop()); // the number of rows can change (Enhanced adds some), so it is placed again to stay on the screen
	buildSubMenu();
}


bool SettingsMenu::handleNav(NavInput nav) {
	if (!m_isOpen) return false;

	// The settings sit on top of the category list, so they get the controller first
	if (m_subMenuOpen) navigateSubMenu(nav);
	else navigateMenu(nav);

	return true;
}


void SettingsMenu::navigateMenu(NavInput nav) {
	switch (nav) {
	case NavInput::Up:
		m_menu->moveSelection(-1);
		break;

	case NavInput::Down:
		m_menu->moveSelection(1);
		break;

	case NavInput::Back:
		close();
		break;

	case NavInput::Select:
		openSubMenu();
		break;

	case NavInput::Left:
	case NavInput::Right:
		// The settings open towards whichever side has room, so that is the direction that opens them
		if ((nav == NavInput::Left) == m_subMenu->wouldOpenLeftOf(*m_menu)) openSubMenu();
		break;

	default:
		break; // everything else is locked out while the menu is open
	}
}


// ---- The settings of a category ----

std::vector<SettingsRowInfo> SettingsMenu::rowsFor(MenuAction category) const {
	switch (category) {
	case MenuAction::SettingsVideo:
		return videoRows();

	case MenuAction::SettingsRetroAchievements:
		return retroAchievementsRows();

	default:
		return {}; // the other categories get their rows as they are built
	}
}


SettingsRowInfo SettingsMenu::toggleRow(const char* key, const char* label) const {
	return toggleRow(key, label, setting::enabled(m_prefs, key));
}


SettingsRowInfo SettingsMenu::toggleRow(const char* key, const char* label, bool on) const {
	SettingsRowInfo row;
	row.id = key;
	row.type = SettingsRowType::Toggle;
	row.label = label;
	row.on = on;
	return row;
}


// Graphics mode picks the profile. The rows under it only exist in Enhanced: Original is fixed, so there is nothing to change.
std::vector<SettingsRowInfo> SettingsMenu::videoRows() const {
	std::vector<SettingsRowInfo> rows;
	const bool enhanced = enhancementPrefs::graphicsMode(m_prefs) == GraphicsMode::Enhanced;

	SettingsRowInfo mode;
	mode.id = setting::videoGraphicsMode;
	mode.type = SettingsRowType::Toggle; // two choices, so Select flips it
	mode.label = "Graphics mode";
	mode.offText = "Original";
	mode.onText = "Enhanced";
	mode.on = enhanced;
	rows.push_back(std::move(mode));


	if (enhanced) {
		// 1x up to what the renderer can do
		SettingsRowInfo resolution;
		resolution.id = setting::videoResolutionScale;
		resolution.type = SettingsRowType::Cycle;
		resolution.label = "Internal resolution";
		for (uint32_t scale = 1; scale <= EnhancementSettings::maximumInternalResolutionScale; ++scale) {
			resolution.options.push_back(std::to_string(scale) + "x");
		}
		resolution.option = static_cast<int>(enhancementPrefs::enhancedScale(m_prefs)) - 1;
		rows.push_back(std::move(resolution));

		SettingsRowInfo geometry = toggleRow(setting::videoPgxp, "Geometry correction", enhancementPrefs::enhancedPgxp(m_prefs));
		geometry.detail = "PGXP";
		rows.push_back(std::move(geometry));

		rows.push_back(toggleRow(setting::fastBoot, "Fast boot", enhancementPrefs::enhancedFastBoot(m_prefs)));
	}

	SettingsRowInfo picture;
	picture.id = setting::videoAdjustPicture;
	picture.label = "Adjust picture";
	picture.value = picturePrefs::load(m_prefs).isDefault() ? "Default" : "Customized";
	rows.push_back(std::move(picture));

	rows.push_back(toggleRow(setting::videoShowFrameRate, "Show frame rate", setting::showFrameRate(m_prefs)));
	return rows;
}


// What the Sync row says under its label
std::string SettingsMenu::syncDetail() const {
	if (m_achievements.isSyncing()) return "Syncing...";
	return lastSyncedText(m_prefs.getInt(setting::raLastSync, 0));
}


std::vector<SettingsRowInfo> SettingsMenu::retroAchievementsRows() const {
	std::vector<SettingsRowInfo> rows;

	const std::string username = m_achievements.username();

	// Signed out: the account row and nothing else. The rest means nothing without an account.
	if (username.empty()) {
		SettingsRowInfo signIn;
		signIn.id = setting::raAccount;
		signIn.label = "Sign In";
		rows.push_back(std::move(signIn));

		SettingsRowInfo hint;
		hint.id = setting::raSignInHint;
		hint.type = SettingsRowType::Info;
		hint.label = "Enables Echo Trophies.";
		rows.push_back(std::move(hint));
		return rows;
	}

	SettingsRowInfo account;
	account.id = setting::raAccount;
	if (m_confirmingSignOut) {
		account.label = "Sign out?";
		account.detail = "Select again to confirm.";
	}
	else {
		account.label = "Sign Out";
		account.detail = username;
	}
	rows.push_back(std::move(account));

	SettingsRowInfo sync;
	sync.id = setting::raSync;
	sync.label = "Sync";
	sync.detail = syncDetail();
	rows.push_back(std::move(sync));

	rows.push_back(toggleRow(setting::raPopups, "Achievement popups"));
	rows.push_back(toggleRow(setting::raChallengeIndicators, "Challenge indicators"));
	rows.push_back(toggleRow(setting::raProgressIndicators, "Progress indicators"));
	rows.push_back(toggleRow(setting::raLeaderboardIndicators, "Leaderboard indicators"));
	return rows;
}


void SettingsMenu::openSubMenu() {
	const MenuRowInfo* row = m_menu->selectedRow();
	if (!row) return;

	std::vector<SettingsRowInfo> rows = rowsFor(row->action);
	if (rows.empty()) return; // this category has nothing to show yet

	m_category = row->action;
	m_subMenu->setRows(std::move(rows));
	m_subMenu->openBeside(*m_menu, m_menu->selectedRowTop());
	buildSubMenu();

	m_menu->setSelectionVisible(false);
	m_subMenuOpen = true;
}


void SettingsMenu::closeSubMenu() {
	if (!m_subMenuOpen) return;
	m_confirmingSignOut = false;
	m_menu->setSelectionVisible(true);
	m_subMenuOpen = false;

	// No rows means the text textures are released while the settings are closed
	m_subMenu->setRows({});
}


void SettingsMenu::buildSubMenu() {
	m_renderer.uploadNow([this](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		m_subMenu->build(device, uploadCmd);
	});
}


void SettingsMenu::navigateSubMenu(NavInput nav) {
	switch (nav) {
	case NavInput::Up:
		m_subMenu->moveSelection(-1);
		cancelSignOutConfirm();
		break;

	case NavInput::Down:
		m_subMenu->moveSelection(1);
		cancelSignOutConfirm();
		break;

	case NavInput::Left:
	case NavInput::Right: {
		// On a cycle (and later a slider) Left and Right change its value instead, and only Back closes
		const SettingsRowInfo* selected = m_subMenu->selectedRow();
		if (selected && selected->type == SettingsRowType::Cycle) {
			cycleSelectedRow(nav == NavInput::Right ? 1 : -1);
			break;
		}

		// Pushing towards the category list closes the settings: Left when they are on the right, Right when they are on the left.
		const bool towardsCategoryList = (nav == NavInput::Left) != m_subMenu->opensLeftOfAnchor();
		if (towardsCategoryList) closeSubMenu();
		break;
	}

	case NavInput::Back:
		closeSubMenu(); // the category list is still open underneath, on the category
		break;

	case NavInput::Select:
		activateSubMenuRow();
		break;

	default:
		break;
	}
}


void SettingsMenu::activateSubMenuRow() {
	const SettingsRowInfo* row = m_subMenu->selectedRow();
	if (!row) return;

	// The rows are made again below, so take what is needed first
	const std::string id = row->id;
	const SettingsRowType type = row->type;
	const bool on = row->on;

	if (type == SettingsRowType::Cycle) {
		cycleSelectedRow(1);
		return;
	}

	if (id == setting::videoGraphicsMode) {
		enhancementPrefs::setGraphicsMode(m_prefs, on ? GraphicsMode::Original : GraphicsMode::Enhanced);
		m_prefs.save();
		refresh();
		send({ Request::Type::EnhancementsChanged });
		return;
	}

	if (type == SettingsRowType::Toggle) {
		m_prefs.setBool(id, !on);
		m_prefs.save();
		refresh();
		if (m_category == MenuAction::SettingsVideo) {
			send({ id == setting::videoShowFrameRate ? Request::Type::FrameRateChanged : Request::Type::EnhancementsChanged });
		}
		return;
	}

	if (id == setting::videoAdjustPicture) {
		send({ Request::Type::OpenPictureScreen });
		return;
	}

	if (id == setting::raSync) {
		send({ Request::Type::SyncRetroAchievements });
		return;
	}

	if (id == setting::raAccount) {
		// Signed out: the sign-in screen. Signed in: the first Select asks, the second signs out.
		if (m_achievements.username().empty()) {
			send({ Request::Type::SignIn });
		}
		else if (!m_confirmingSignOut) {
			m_confirmingSignOut = true;
			refresh();
		}
		else {
			m_confirmingSignOut = false;
			send({ Request::Type::SignOut });
		}
	}
}


// The next (step 1) or previous (step -1) option of the selected cycle. It wraps, so Right on the last option goes to the first.
void SettingsMenu::cycleSelectedRow(int step) {
	const SettingsRowInfo* row = m_subMenu->selectedRow();
	if (!row || row->type != SettingsRowType::Cycle || row->options.empty()) return;

	const int count = static_cast<int>(row->options.size());
	const int next = ((row->option + step) % count + count) % count;

	// The rows are made again when the change is saved, so the id is copied first
	applyCycle(std::string(row->id), next);
}


void SettingsMenu::applyCycle(const std::string& id, int option) {
	if (id != setting::videoResolutionScale) return;
	enhancementPrefs::setEnhancedScale(m_prefs, static_cast<uint32_t>(option) + 1); // the options are 1x, 2x, ...

	m_prefs.save();
	refresh();
	send({ Request::Type::EnhancementsChanged });
}


// Moving off the Sign Out row takes the question back
void SettingsMenu::cancelSignOutConfirm() {
	if (!m_confirmingSignOut) return;
	m_confirmingSignOut = false;
	refresh();
}


// ---- Frame ----

void SettingsMenu::update(float deltaSeconds) {
	if (m_isOpen) m_menu->update(deltaSeconds);
	if (m_subMenuOpen) m_subMenu->update(deltaSeconds);
}


void SettingsMenu::draw(Renderer::Frame& frame) {
	if (m_isOpen) frame.draw(*m_menu);
	if (m_subMenuOpen) frame.draw(*m_subMenu);
}


void SettingsMenu::setRasterScale(float scale) {
	m_rasterScale = scale;
	if (m_menu) m_menu->setRasterScale(m_rasterScale);
	if (m_subMenu) m_subMenu->setRasterScale(m_rasterScale);

	if (m_isOpen) buildMenu();
	if (m_subMenuOpen) buildSubMenu();
}


bool SettingsMenu::isAnimating() const {
	// Mirrors update(): only a menu that is open is updated
	if (m_isOpen && m_menu->isAnimating()) return true;
	if (m_subMenuOpen && m_subMenu->isAnimating()) return true;
	return false;
}
