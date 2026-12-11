#include "app/OptionsMenu.h"
#include <algorithm>
#include <iostream>
#include <limits>
#include <utility>
#include "savedata/MemoryCardFormat.h"
#include "ui/tiles/GameTile.h"


OptionsMenu::OptionsMenu(Renderer& renderer, SaveStore& saveStore, const GameSession& session) : m_renderer(renderer), m_saveStore(saveStore), m_session(session) {}


OptionsMenu::~OptionsMenu() = default;


void OptionsMenu::create(const std::string& fontPath, int fontSize, float rasterScale) {
	m_rasterScale = rasterScale;

	m_menu = std::make_unique<MenuTile>(m_renderer.rectanglePipeline(), m_renderer.textPipeline(), m_renderer.sampler());
	m_menu->setFont(fontPath, fontSize);
	m_menu->setRasterScale(m_rasterScale);

	m_savesMenu = std::make_unique<SavesMenuTile>(m_renderer.rectanglePipeline(), m_renderer.textPipeline(), m_renderer.imagePipeline(), m_renderer.sampler(), m_renderer.pixelSampler());
	m_savesMenu->setFont(fontPath, fontSize);
	m_savesMenu->setRasterScale(m_rasterScale);
}


void OptionsMenu::release() {
	m_isOpen = false;
	m_savesMenuOpen = false;
	m_tile = nullptr;
	m_menu.reset();
	m_savesMenu.reset();
}


void OptionsMenu::send(const Request& request) const {
	if (m_onRequest) m_onRequest(request);
}


std::vector<MenuRowInfo> OptionsMenu::rowsFor(const GameInfo& info) const {
	std::vector<MenuRowInfo> rows;

	const bool isMultiDisc = info.discs.size() > 1;
	const bool isLoadedGame = m_session.isLoaded() && m_session.gameId() == info.id;

	// Which disc of this game is in the console, or -1 when this game isn't the loaded one
	int loadedDiscIndex = -1;
	if (isLoadedGame) {
		for (int index = 0; index < static_cast<int>(info.discs.size()); ++index) {
			if (info.discs[index].discPath == m_session.cuePath()) loadedDiscIndex = index;
		}
	}

	// Close is always first, and only on the game that is loaded
	if (isLoadedGame) {
		const std::string closeLabel = (isMultiDisc && loadedDiscIndex >= 0) ? "Close Disc " + std::to_string(loadedDiscIndex + 1) : "Close Game";
		rows.push_back({ MenuAction::CloseGame, closeLabel, "icons/close.svg", SDL_FColor{ 0.75f, 0.30f, 0.30f, 1.0f } });
	}

	// Play is offered for every disc except the one that is in the console. On any other game, loadedDiscIndex is -1, so every disc shows.
	for (int index = 0; index < static_cast<int>(info.discs.size()); ++index) {
		if (index == loadedDiscIndex) continue;

		const std::string playLabel = isMultiDisc ? "Play Disc " + std::to_string(index + 1) : "Play Game";
		rows.push_back({ MenuAction::PlayDisc, playLabel, "icons/disc.svg", SDL_FColor{ 1.0f, 1.0f, 1.0f, 1.0f }, index });
	}

	// The loaded game's cards are in the console, so its saves can't be edited from here until it is closed. And with no saves there is nothing to manage.
	if (!isLoadedGame && m_saveStore.hasSaves(info.id)) rows.push_back({ MenuAction::ManageSaves, "Manage Saves", "icons/memorycard.svg" });

	if (m_hasTrophies && m_hasTrophies(info.id)) rows.push_back({ MenuAction::ViewTrophies, "View Echo Trophies", "icons/trophy.svg" });

	rows.push_back({ MenuAction::GameInformation, "Game Information",   "icons/info.svg" });
	rows.push_back({ MenuAction::ToggleFavorite,  "Add to Favorites",   "icons/bookmark.svg" });

	return rows;
}


void OptionsMenu::open(GameTile* tile) {
	m_gameId = tile->getInfo().id;
	m_tile = tile;

	m_menu->setRows(rowsFor(tile->getInfo()));
	buildMenu();
	m_menu->openBeside(*tile);

	m_isOpen = true;
}


void OptionsMenu::close(bool /*immediate*/) {
	if (!m_isOpen) return;
	closeSavesMenu();
	m_tile = nullptr;
	m_isOpen = false;

	// No rows means the icon and text textures are released while the menu is closed
	m_menu->setRows({});
}


void OptionsMenu::buildMenu() {
	m_renderer.uploadNow([this](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		m_menu->build(device, uploadCmd);
	});
}


bool OptionsMenu::handleNav(NavInput nav) {
	if (!m_isOpen) return false;

	// The saves menu sits on top of the options menu, so it gets the controller first
	if (m_savesMenuOpen) navigateSavesMenu(nav);
	else navigateMenu(nav);
	return true;
}


void OptionsMenu::navigateMenu(NavInput nav) {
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

	case NavInput::Select: {
		const MenuRowInfo* row = m_menu->selectedRow();
		if (!row) break;

		// Manage Saves opens a sub menu next to this one instead of closing it
		if (row->action == MenuAction::ManageSaves) {
			openSavesMenu();
			break;
		}

		// Closing clears the rows and the tile, so take what is needed before that
		const MenuAction action = row->action;
		const int argument = row->argument;
		GameTile* tile = m_tile;
		close();

		switch (action) {
		case MenuAction::CloseGame:
			send({ Request::Type::CloseGame, tile, 0 });
			break;

		case MenuAction::PlayDisc:
			send({ Request::Type::PlayDisc, tile, argument });
			break;
		
		case MenuAction::ViewTrophies:
			send({ Request::Type::ViewTrophies, tile, 0 });
			break;

		default:
			break; // the other rows come later
		}
		break;
	}

	case NavInput::Left:
	case NavInput::Right: {
		// The saves menu opens towards whichever side has room, so that is the direction that opens it
		const bool towardsSavesMenu = (nav == NavInput::Left) == m_savesMenu->wouldOpenLeftOf(*m_menu);

		const MenuRowInfo* row = m_menu->selectedRow();
		if (row && row->action == MenuAction::ManageSaves && towardsSavesMenu) openSavesMenu();
		break;
	}

	default:
		break; // everything else is locked out while the menu is open
	}
}


void OptionsMenu::openSavesMenu() {
	m_savesMenu->setSaves(savesMenuEntries(), false, swapRowState());
	m_savesMenu->openBeside(*m_menu, m_menu->selectedRowTop());
	buildSavesMenu();

	m_menu->setSelectionVisible(false);

	m_savesMenuOpen = true;
}


void OptionsMenu::closeSavesMenu() {
	if (!m_savesMenuOpen) return;
	m_menu->setSelectionVisible(true);
	m_savesMenuOpen = false;

	// No rows means the icon and text textures are released while the menu is closed
	m_savesMenu->clear();
}


void OptionsMenu::buildSavesMenu() {
	m_renderer.uploadNow([this](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		m_savesMenu->build(device, uploadCmd);
	});
}


void OptionsMenu::navigateSavesMenu(NavInput nav) {
	switch (nav) {
	case NavInput::Up:
		m_savesMenu->moveRow(-1);
		break;

	case NavInput::Down:
		m_savesMenu->moveRow(1);
		break;

	case NavInput::Left:
	case NavInput::Right: {
		const int step = (nav == NavInput::Right) ? 1 : -1;

		// Pushing towards the options menu from the top row's edge cell closes this menu: Left when it is on the right, Right when it is on the left
		const bool towardsOptionsMenu = (nav == NavInput::Left) != m_savesMenu->opensLeftOfAnchor();

		if (!m_savesMenu->moveColumn(step) && towardsOptionsMenu && m_savesMenu->isAtTopRowEdgeNextToAnchor()) closeSavesMenu();
		break;
	}

	case NavInput::Back:
		closeSavesMenu(); // the options menu is still open underneath, on the Manage Saves row
		break;

	case NavInput::Select: {
		const SavesMenuChoice choice = m_savesMenu->activate();
		if (choice.action == SavesMenuAction::DeleteSave) deleteSaveFromCard(choice.slot, choice.firstBlock);
		else if (choice.action == SavesMenuAction::SwapCards) toggleCardSwap();
		else if (choice.action == SavesMenuAction::ExportSaves) exportSaves();
		break;
	}

	default:
		break;
	}
}


void OptionsMenu::deleteSaveFromCard(int slot, int firstBlock) {
	std::vector<uint8_t> image = m_saveStore.peekCard(m_gameId, slot);

	if (!image.empty() && MemoryCardFormat::deleteSave(image, firstBlock) && !m_saveStore.saveCard(m_gameId, slot, image.data(), image.size())) {
		std::cout << "Echo: Could not save memory card " << slot + 1 << " for " << m_gameId << std::endl;
	}

	// The list is read from disk again, so it shows what is really there. Stay on the same row, so deleting several saves in a row doesn't send the cursor back to the top.
	m_savesMenu->setSaves(savesMenuEntries(), true, swapRowState());
	buildSavesMenu();
}


std::vector<SavesMenuEntry> OptionsMenu::savesMenuEntries() const {
	std::vector<SavesMenuEntry> entries;

	const bool swapped = m_saveStore.cardsSwapped(m_gameId);
	for (const int slot : { SaveStore::echoSlot, SaveStore::importedSlot }) {
		const std::vector<uint8_t> image = m_saveStore.peekCard(m_gameId, slot);
		if (image.empty()) continue;

		const int consoleSlot = swapped ? 1 - slot : slot;
		const std::string cardLabel = (consoleSlot == 1) ? "Card 2" : (swapped ? "Card 1" : "");
		for (const MemoryCardFormat::SaveEntry& save : MemoryCardFormat::listSaves(image)) {
			entries.push_back({ save, m_saveStore.lastSavedSeconds(m_gameId, slot, save.filename), slot, cardLabel });
		}
	}
	return entries;
}


void OptionsMenu::update(float deltaSeconds) {
	if (m_isOpen) m_menu->update(deltaSeconds);
	if (m_savesMenuOpen) m_savesMenu->update(deltaSeconds);
}


void OptionsMenu::draw(Renderer::Frame& frame) {
	if (m_isOpen) frame.draw(*m_menu);
	if (m_savesMenuOpen) frame.draw(*m_savesMenu);
}


void OptionsMenu::setRasterScale(float scale) {
	m_rasterScale = scale;
	if (m_menu) m_menu->setRasterScale(m_rasterScale);
	if (m_savesMenu) m_savesMenu->setRasterScale(m_rasterScale);

	if (m_isOpen) buildMenu();
	if (m_savesMenuOpen) buildSavesMenu();
}


bool OptionsMenu::isAnimating() const {
	// Mirrors update(): only a menu that is open is updated
	if (m_isOpen && m_menu->isAnimating()) return true;
	if (m_savesMenuOpen && m_savesMenu->isAnimating()) return true;
	return false;
}


float OptionsMenu::secondsUntilWake() const {
	if (!m_savesMenuOpen) return std::numeric_limits<float>::infinity();
	return m_savesMenu->secondsUntilWake();
}


void OptionsMenu::exportSaves() {
	GameTile* tile = m_tile; // closing clears it
	const bool exported = m_saveStore.exportCards(m_gameId, SaveStore::libraryFolderOf(tile->getInfo().discs.front().discPath));

	close();
	send({ exported ? Request::Type::SavesExported : Request::Type::SavesExportFailed, tile, 0 });
}


SavesMenuSwapRow OptionsMenu::swapRowState() const {
	if (!m_saveStore.hasImportedCard(m_gameId)) return SavesMenuSwapRow::None;
	return m_saveStore.cardsSwapped(m_gameId) ? SavesMenuSwapRow::Undo : SavesMenuSwapRow::Swap;
}


void OptionsMenu::toggleCardSwap() {
	const bool nowSwapped = !m_saveStore.cardsSwapped(m_gameId);
	if (!m_saveStore.setCardsSwapped(m_gameId, nowSwapped)) {
		std::cout << "Echo: Could not remember the memory card swap for " << m_gameId << std::endl;
		return;
	}

	// The menu stays open, on the same row, and the row now says the opposite. The list is rebuilt because the card labels follow the swap.
	m_savesMenu->setSaves(savesMenuEntries(), true, swapRowState());
	buildSavesMenu();

	send({ nowSwapped ? Request::Type::CardsSwapped : Request::Type::CardsUnswapped, m_tile, 0 });
}

