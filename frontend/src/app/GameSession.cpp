#include "app/GameSession.h"
#include <algorithm>
#include <iostream>
#include "achievements/Achievements.h"
#include "app/SaveStore.h"
#include "core/Constants.h"
#include "input/ControllerInput.h"
#include "savedata/MemoryCardFormat.h"

static constexpr double longestCountedFrameSeconds = 0.25; // a longer gap between frames was a stall (like the console starting up), not play
static constexpr double playtimeAutosaveSeconds = 60.0;
static constexpr double cardSaveDelaySeconds = 2.0; // how long after a game first writes to its memory card the card is saved to disk
static constexpr double slotOneOnlyNoticeSeconds = 3.0; // how long a game may use slot 1 without a single attempt at slot 2 before it counts as slot-1-only


bool GameSession::start(const std::string& cuePath, const std::string& gameId, const std::string& gameName, const std::vector<std::string>& discCuePaths, const EnhancementSettings& enhancements) {
	if (m_console) return false; // one game at a time

	const char* basePath = SDL_GetBasePath();
	if (!basePath) return false;

	// The BIOS is copied next to the executable by CMake, so this works from any working directory
	const std::string biosPath = std::string(basePath) + "bios/BIOS.BIN";

	std::unique_ptr<PlayStation> console = std::make_unique<PlayStation>(enhancements);
	if (!console->powerOn(biosPath, cuePath)) {
		std::cout << "Echo: Could not power on the console. Check the BIOS (" << biosPath << ") and the disc (" << cuePath << ")." << std::endl;
		return false;
	}

	// Echo's own card. A game with none yet gets a blank formatted one.
	const std::vector<uint8_t> cardImage = m_saveStore.loadCard(gameId);

	// The card the player put in the game's folder, if there is one. A card still waiting in the folder is imported first.
	m_saveStore.importCard(gameId, SaveStore::libraryFolderOf(cuePath));
	const std::vector<uint8_t> importedImage = m_saveStore.loadImportedCard(gameId);

	// Echo's card goes in slot 1 and the imported card in slot 2, unless the player swapped them for this game (for games that only read slot 1).
	// The files stay as they are: only the console slot each one sits in changes.
	m_cardsSwapped = m_saveStore.cardsSwapped(gameId);
	m_hasImportedCard = !importedImage.empty();
	console->getMemoryCard(consoleSlotOf(SaveStore::echoSlot)).loadImage(cardImage.data(), cardImage.size());
	if (!importedImage.empty()) console->getMemoryCard(consoleSlotOf(SaveStore::importedSlot)).loadImage(importedImage.data(), importedImage.size());
	m_cardUnsavedSeconds = 0.0;

	// The "imported save won't be read" notice: only for a game with an imported card that holds saves, and not when the cards are swapped (that card is in slot 1 then)
	m_importedCardHasSaves = !importedImage.empty() && !m_cardsSwapped && !m_saveStore.cardNoticeMuted(gameId) && !MemoryCardFormat::listSaves(importedImage).empty();
	m_importedCardCheckDone = false;
	m_slotOneOnlySeconds = 0.0;
	m_slotOneOnlyActive = false;
	m_lastSlotOneCount = 0;
	m_lastSlotTwoCount = 0;

	// No sound is not fatal, the game just runs without it
	m_audio.open();

	m_emulatorFrameRate.reset();

	m_console = std::move(console);

	m_gameId = gameId;
	m_gameName = gameName;
	m_cuePath = cuePath;
	m_discCuePaths = discCuePaths;
	m_pendingPlaySeconds = 0.0;
	m_firstPictureShown = false;
	m_emulatorFrameRate.reset();
	m_waitForHandOff = enhancements.fastBoot;

	if (m_achievements) m_achievements->loadGame(*m_console, cuePath, gameId);

	return true;
}


void GameSession::stop() {
	commitPlaytime();
	commitSaves();

	if (m_achievements) m_achievements->unloadGame();

	m_audio.close();
	m_console.reset();

	m_gameId.clear();
	m_gameName.clear();
	m_cuePath.clear();
	m_discCuePaths.clear();
	m_pendingPlaySeconds = 0.0;
}


void GameSession::pause() {
	commitPlaytime();
	commitSaves();

	m_audio.pause();
}


void GameSession::resume() {
	m_emulatorFrameRate.reset();
	m_audio.resume();
}


void GameSession::runFrame(float deltaSeconds, double elapsedSeconds) {
	m_pendingPlaySeconds += std::min(elapsedSeconds, longestCountedFrameSeconds);
	if (m_pendingPlaySeconds >= playtimeAutosaveSeconds) commitPlaytime();

	SDL_UpdateGamepads();

	m_console->runFrame(); // may throw EmulatorFatalError
	m_emulatorFrameRate.tick();

	if (m_achievements) m_achievements->doFrame();

	if (!m_firstPictureShown && (!m_waitForHandOff || m_console->hasReachedShell()) && m_console->displayShowsPicture()) {
		m_firstPictureShown = true;
	}

	// Save the memory card a moment after the game wrote to it, so a multi-sector save finishes first
	if (m_console->getMemoryCard(SaveStore::echoSlot).hasUnsavedChanges() || m_console->getMemoryCard(SaveStore::importedSlot).hasUnsavedChanges()) {
		m_cardUnsavedSeconds += deltaSeconds;
		if (m_cardUnsavedSeconds >= cardSaveDelaySeconds) commitSaves();
	}

	checkImportedCardIsRead();

	m_console->drainAudio(m_audioScratch);
	m_audio.queue(m_audioScratch);
}


void GameSession::paceFrame(Uint64 frameStartMs) {
	if (m_audio.isOpen() || !m_console) return;

	// 1000 / 59.82 for NTSC games, 1000 / 49.76 for PAL games
	const Uint64 frameBudgetMs = static_cast<Uint64>(1000.0 / m_console->getFramesPerSecond());
	const Uint64 elapsedMs = SDL_GetTicks() - frameStartMs;
	if (elapsedMs < frameBudgetMs) {
		SDL_Delay(static_cast<Uint32>(frameBudgetMs - elapsedMs));
	}
}


void GameSession::syncControllers(const ControllerInput& gamepads) {
	if (!m_console) return;

	// Player 1 is port 1 and player 2 is port 2. A port with nobody on it gets 0, which leaves it without a host gamepad.
	for (int port = 0; port < PlayStation::controllerPortCount; ++port) {
		m_console->setController(port, gamepads.idForSlot(port + 1));
	}
}


void GameSession::commitPlaytime() {
	const int64_t wholeSeconds = static_cast<int64_t>(m_pendingPlaySeconds);
	if (m_gameId.empty() || wholeSeconds <= 0) return;

	m_pendingPlaySeconds -= static_cast<double>(wholeSeconds); // the fraction carries over to the next commit

	if (m_onPlaytime) m_onPlaytime(m_gameId, wholeSeconds);
}


void GameSession::commitSaves() {
	m_cardUnsavedSeconds = 0.0;
	if (!m_console || m_gameId.empty()) return;

	for (const int slot : { SaveStore::echoSlot, SaveStore::importedSlot }) {
		MemoryCard& card = m_console->getMemoryCard(consoleSlotOf(slot));
		if (!card.hasUnsavedChanges()) continue;

		if (m_saveStore.saveCard(m_gameId, slot, card.getImage(), MemoryCard::kImageSize)) card.markSaved();
		else std::cout << "Echo: Could not save memory card " << slot + 1 << " for " << m_gameId << std::endl;
	}
}


bool GameSession::swapCards() {
	if (!m_console || m_gameId.empty()) return false;

	MemoryCard& slotOne = m_console->getMemoryCard(0);
	MemoryCard& slotTwo = m_console->getMemoryCard(1);
	if (!slotOne.isInserted() || !slotTwo.isInserted()) return false; // nothing to swap with

	// Anything the game wrote goes to the right file first, because the cards are about to change slots
	commitSaves();

	const bool nowSwapped = !m_cardsSwapped;
	if (!m_saveStore.setCardsSwapped(m_gameId, nowSwapped)) return false;

	const std::vector<uint8_t> first(slotOne.getImage(), slotOne.getImage() + MemoryCard::kImageSize);
	const std::vector<uint8_t> second(slotTwo.getImage(), slotTwo.getImage() + MemoryCard::kImageSize);
	slotOne.loadImage(second.data(), second.size());
	slotTwo.loadImage(first.data(), first.size());
	m_cardsSwapped = nowSwapped;

	m_importedCardCheckDone = true; // the player has dealt with it: no more "imported save won't be read" this session
	return true;
}


bool GameSession::muteCardNotice() {
	if (!m_console || m_gameId.empty()) return false;

	m_importedCardCheckDone = true; // and not again for the rest of this session
	return m_saveStore.setCardNoticeMuted(m_gameId, true);
}


bool GameSession::gameSetsAnalogMode() const {
	return m_console && m_console->getController(0).hasGameSetMode();
}


bool GameSession::analogModeOn() const {
	return m_console && m_console->getController(0).isAnalogMode();
}


bool GameSession::toggleAnalogMode() {
	return m_console && m_console->getController(0).toggleAnalogMode();
}


bool GameSession::stickDpadOn() const {
	return m_console && m_console->getController(0).getSticksActAsDpad();
}


void GameSession::toggleStickDpad() {
	if (!m_console) return;

	DualShock& pad = m_console->getController(0);
	pad.setSticksActAsDpad(!pad.getSticksActAsDpad());
}


void GameSession::checkImportedCardIsRead() {
	if (m_importedCardCheckDone || !m_importedCardHasSaves) return;

	const uint32_t slotOneCount = m_console->memoryCardTransactionCount(SaveStore::echoSlot);
	const uint32_t slotTwoCount = m_console->memoryCardTransactionCount(SaveStore::importedSlot);

	if (slotTwoCount != m_lastSlotTwoCount) {
		// The game is using slot 2 as well (a game scans both cards at boot, for one). Start counting again.
		m_slotOneOnlyActive = false;
		m_slotOneOnlySeconds = 0.0;
	}
	else if (slotOneCount != m_lastSlotOneCount) {
		m_slotOneOnlyActive = true;
	}
	m_lastSlotOneCount = slotOneCount;
	m_lastSlotTwoCount = slotTwoCount;

	if (!m_slotOneOnlyActive) return;

	// Counted in emulated time, so it doesn't depend on how fast the host happens to run the console
	m_slotOneOnlySeconds += 1.0 / m_console->getFramesPerSecond();
	if (m_slotOneOnlySeconds < slotOneOnlyNoticeSeconds) return;

	m_importedCardCheckDone = true;
	if (m_onImportedCardIgnored) m_onImportedCardIgnored();
}

