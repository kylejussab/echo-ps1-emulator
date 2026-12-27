#include "app/ControlCenterOverlay.h"
#include <algorithm>
#include <utility>

namespace {

constexpr size_t maxSwitcherGames = 3;
constexpr int menuFontSize = 24;
constexpr int iconLabelFontSize = 20;

} // namespace


ControlCenterOverlay::ControlCenterOverlay(Renderer& renderer, const GameSession& session, const GameLibrary& library)
	: m_renderer(renderer), m_session(session), m_library(library) {}

ControlCenterOverlay::~ControlCenterOverlay() = default;


void ControlCenterOverlay::create(const std::string& fontPath, float rasterScale) {
	m_menu = std::make_unique<MenuTile>(m_renderer.rectanglePipeline(), m_renderer.textPipeline(), m_renderer.sampler());
	m_menu->setFont(fontPath, menuFontSize);
	m_menu->setRasterScale(rasterScale);
	m_menu->setImagePipeline(m_renderer.imagePipeline());

	m_view.setFont(fontPath, iconLabelFontSize);
	m_view.setRasterScale(rasterScale);
	m_view.setBoxArtPipelines(m_renderer.rectanglePipeline(), m_renderer.imagePipeline(), m_renderer.sampler());
	build();
}


void ControlCenterOverlay::release() {
	m_menuOpen = false;
	m_menu.reset();
	m_controls.reset();
	m_view.release();
}


void ControlCenterOverlay::build() {
	m_renderer.uploadNow([this](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		m_view.build(device, uploadCmd, m_renderer.textPipeline(), m_renderer.sampler());
	});
}


void ControlCenterOverlay::setRasterScale(float scale) {
	m_view.setRasterScale(scale);
	if (m_menu) m_menu->setRasterScale(scale);

	if (m_menuOpen) buildMenu();
	build();

	// After build(), because the panel is placed against the icon row
	if (m_controls) {
		m_controls->setRasterScale(scale);
		buildControls();
	}
}


void ControlCenterOverlay::send(const Request& request) const {
	if (m_onRequest) m_onRequest(request);
}


void ControlCenterOverlay::send(Request::Type type) const {
	Request request;
	request.type = type;
	send(request);
}


void ControlCenterOverlay::showGameInSwitcher(const std::string& gameId) {
	const GameInfo game = m_library.at(gameId);

	m_renderer.uploadNow([&](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		m_view.setSwitcherArt(game, device, uploadCmd);
	});
}


void ControlCenterOverlay::clearSwitcherArt() {
	m_view.clearSwitcherArt();
}


void ControlCenterOverlay::open() {
	if (m_view.isOpen()) return;

	m_view.setDiscChangerVisible(m_session.isLoaded() && m_session.discCuePaths().size() > 1);

	// The Memory Card icon is only there while the loaded game has an imported card to swap with
	m_view.setMemoryCardVisible(m_session.isLoaded() && m_session.hasImportedCard());
	updateMemoryCardBadge();

	// The Controller icon is only there while a game is loaded, running or suspended
	m_view.setControllerVisible(m_session.isLoaded());
	updateControllerDot();

	// The Controls icon is only there when the loaded game has a control guide
	m_view.setControlsVisible(!loadedGameControls().empty());

	m_view.open();

	send(Request::Type::Opened);
}


void ControlCenterOverlay::close(bool immediate) {
	if (!m_view.isOpen() && !(immediate && m_view.isVisible())) return;

	closeMenu();
	closeControls();

	const bool wasOpen = m_view.isOpen();
	m_view.close(immediate);

	if (wasOpen) send(Request::Type::Closed);
}


bool ControlCenterOverlay::handleNav(NavInput nav) {
	if (!m_view.isOpen()) return false;

	if (m_controls) navigateControls(nav);
	else if (m_menuOpen) navigateMenu(nav);
	else navigateBar(nav);
	return true;
}


void ControlCenterOverlay::navigateBar(NavInput nav) {
	switch (nav) {
		case NavInput::Back:
			close();
			break;

		case NavInput::Left:
			m_view.moveSelection(-1);
			break;

		case NavInput::Right:
			m_view.moveSelection(1);
			break;

		case NavInput::Select:
			selectItem();
			break;

		default:
			break;
	}
}


void ControlCenterOverlay::selectItem() {
	switch (m_view.selectedItem()) {
		case ControlCenterItem::Home:
			send(Request::Type::GoHome);
			break;

		case ControlCenterItem::DiscChanger:
			openMenu(discChangerRows());
			break;

		case ControlCenterItem::Power:
			openMenu({ { MenuAction::QuitEcho, "Quit Echo", "" } });
			break;

		case ControlCenterItem::Switcher:
			openMenu(switcherRows());
			break;

		case ControlCenterItem::MemoryCard:
			openMenu(memoryCardRows());
			break;
		
		case ControlCenterItem::Controller:
			openMenu(controllerRows());
			break;

		case ControlCenterItem::Controls:
			openControls();
			break;

		case ControlCenterItem::Trophies:
			send(Request::Type::OpenTrophies);
			break;

		default:
			break; // the other icons come later
	}
}


std::vector<MenuRowInfo> ControlCenterOverlay::discChangerRows() const {
	std::vector<MenuRowInfo> rows;
	for (int index = 0; index < static_cast<int>(m_session.discCuePaths().size()); ++index) {
		if (m_session.discCuePaths()[index] == m_session.cuePath()) continue; // that disc is already in the console

		rows.push_back({ MenuAction::SwitchDisc, "Disc " + std::to_string(index + 1), "", SDL_FColor{ 1.0f, 1.0f, 1.0f, 1.0f }, index });
	}
	return rows;
}


std::vector<MenuRowInfo> ControlCenterOverlay::switcherRows() const {
	std::vector<MenuRowInfo> rows;

	// The loaded game was played last, so it comes first in this order. One extra is asked for to make up for skipping it.
	for (const std::string& id : m_library.recentlyPlayed(maxSwitcherGames + 1)) {
		if (id == m_session.gameId()) continue;
		if (rows.size() == maxSwitcherGames) break;

		const GameInfo& info = m_library.at(id);
		rows.push_back({ MenuAction::SwitchGame, info.name, "", SDL_FColor{ 1.0f, 1.0f, 1.0f, 1.0f }, 0, info });
	}
	return rows;
}


std::vector<MenuRowInfo> ControlCenterOverlay::memoryCardRows() const {
	const char* label = m_session.cardsSwapped() ? "Undo Memory Card Swap" : "Swap Memory Cards";
	return { { MenuAction::SwapMemoryCards, label, "" } };
}


std::vector<MenuRowInfo> ControlCenterOverlay::controllerRows() const {
	// A game that set the controller's mode itself knows about analogue sticks. This row changes the real mode, and starts out matching what the game set.
	if (m_session.gameSetsAnalogMode()) {
		const char* label = m_session.analogModeOn() ? "Disable Analogue Mode" : "Enable Analogue Mode";
		return { { MenuAction::ToggleAnalogMode, label, "" } };
	}

	// Any other game can't use the sticks, so this row only makes the left stick press the d-pad
	const char* label = m_session.stickDpadOn() ? "Disable Analogue Sticks" : "Enable Analogue Sticks";
	return { { MenuAction::ToggleStickDpad, label, "" } };
}

// 1 is Echo's own card, 2 is the imported one
void ControlCenterOverlay::updateMemoryCardBadge() {
	m_view.setMemoryCardNumber(m_session.cardsSwapped() ? 2 : 1);
}


// A game that sets the mode itself is on when Analogue Mode is. Any other game is on when its left stick is pressing the d-pad.
void ControlCenterOverlay::updateControllerDot() {
	const bool enabled = m_session.gameSetsAnalogMode() ? m_session.analogModeOn() : m_session.stickDpadOn();
	m_view.setControllerDot(enabled);
}


void ControlCenterOverlay::openMenu(std::vector<MenuRowInfo> rows) {
	if (rows.empty()) return;
	m_menu->setRows(std::move(rows));
	buildMenu();
	m_menu->openAbove(m_view.selectedIconCenterX(), m_view.selectedLabelTop());

	m_menuOpen = true;
}


void ControlCenterOverlay::closeMenu() {
	if (!m_menuOpen) return;
	m_menuOpen = false;

	// No rows means the text textures are released while the menu is closed
	m_menu->setRows({});
}


void ControlCenterOverlay::buildMenu() {
	m_renderer.uploadNow([this](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		m_menu->build(device, uploadCmd);
	});
}


void ControlCenterOverlay::navigateMenu(NavInput nav) {
	switch (nav) {
	case NavInput::Up:
		m_menu->moveSelection(-1);
		break;

	case NavInput::Down:
		m_menu->moveSelection(1);
		break;

	case NavInput::Back:
		closeMenu();
		break;

	case NavInput::Select: {
		const MenuRowInfo* selected = m_menu->selectedRow();
		if (!selected) break;

		// Closing clears the rows, so the row is copied first
		const MenuRowInfo row = *selected;
		closeMenu();

		runMenuAction(row);
		break;
	}

	default:
		break; // everything else is locked out while the menu is open
	}
}


std::vector<ControlMode> ControlCenterOverlay::loadedGameControls() const {
	if (!m_session.isLoaded()) return {};

	// at() throws for a game that is no longer in the library (the games folder can change while a game is loaded)
	const auto& ids = m_library.allGames();
	if (std::find(ids.begin(), ids.end(), m_session.gameId()) == ids.end()) return {};

	const char* basePath = SDL_GetBasePath();
	if (!basePath) return {};

	return loadControls(std::string(basePath) + "data/controls.db", m_library.at(m_session.gameId()).controlsId);
}


void ControlCenterOverlay::openControls() {
	std::vector<ControlMode> modes = loadedGameControls();
	if (modes.empty()) return;

	m_controls = std::make_unique<ControlsTile>(m_renderer.rectanglePipeline(), m_renderer.textPipeline(), m_renderer.sampler());
	m_controls->setRasterScale(m_renderer.computeRasterScale());
	m_controls->setModes(std::move(modes));
	buildControls();
}


void ControlCenterOverlay::buildControls() {
	m_renderer.uploadNow([this](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		m_controls->build(device, uploadCmd);
	});

	// The Controls icon is still the selected one, so the panel centers on it
	m_controls->openAbove(m_view.selectedIconCenterX(), m_view.selectedLabelTop());
}


void ControlCenterOverlay::closeControls() {
	m_controls.reset();
}


void ControlCenterOverlay::navigateControls(NavInput nav) {
	switch (nav) {
		case NavInput::JumpFirst: m_controls->changePage(-1); break; // L1
		case NavInput::JumpLast:  m_controls->changePage(1);  break; // R1
		case NavInput::Back:      closeControls();            break;
		default: break;
	}
}


void ControlCenterOverlay::runMenuAction(const MenuRowInfo& row) {
	switch (row.action) {
	case MenuAction::SwitchDisc: {
		Request request;
		request.type = Request::Type::SwitchDisc;
		request.discIndex = row.argument;
		send(request);
		break;
	}

	case MenuAction::SwitchGame: {
		if (!row.game) break;

		Request request;
		request.type = Request::Type::SwitchGame;
		request.game = *row.game;
		send(request);
		break;
	}

	case MenuAction::QuitEcho:
		send(Request::Type::Quit);
		break;

	case MenuAction::SwapMemoryCards:
		send(Request::Type::SwapCards); // the app swaps the cards before this returns, so the number is read after it
		updateMemoryCardBadge();
		break;

	case MenuAction::ToggleStickDpad:
		send(Request::Type::ToggleStickDpad); // the app flips the setting before this returns, so the dot is read after it
		updateControllerDot();
		break;

	case MenuAction::ToggleAnalogMode:
		send(Request::Type::ToggleAnalogMode); // same here
		updateControllerDot();
		break;

	default:
		break;
	}
}


void ControlCenterOverlay::update(float deltaSeconds) {
	if (m_menuOpen) m_menu->update(deltaSeconds);
	m_view.update(deltaSeconds);
}


void ControlCenterOverlay::draw(Renderer::Frame& frame) {
	m_view.draw(frame);
	if (m_menuOpen) frame.draw(*m_menu);
	if (m_controls) frame.draw(*m_controls);
}


bool ControlCenterOverlay::isAnimating() const {
	if (m_view.isAnimating()) return true;

	// Mirrors update(): only an open menu is updated
	return m_menuOpen && m_menu->isAnimating();
}
