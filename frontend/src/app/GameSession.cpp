#include "app/GameSession.h"
#include <algorithm>
#include <iostream>
#include "achievements/Achievements.h"
#include "core/Constants.h"
#include "input/ControllerInput.h"
#include "savedata/MemoryCardFormat.h"

static constexpr double longestCountedFrameSeconds = 0.25; // a longer gap between frames was a stall (like the console starting up), not play
static constexpr double playtimeAutosaveSeconds = 60.0;
static constexpr double cardSaveDelaySeconds = 2.0; // how long after a game first writes to its memory card the card is saved to disk


bool GameSession::start(const std::string& cuePath, const std::string& gameId, const std::string& gameName, const std::vector<std::string>& discCuePaths, const EnhancementSettings& enhancements) {
	if (m_console) return false; // one game at a time

	const char* basePath = SDL_GetBasePath();
	if (!basePath) return false;

	// The BIOS is copied next to the executable by CMake, so this works from any working directory
	const std::string biosPath = std::string(basePath) + "assets/SCPH1001.BIN";

	std::unique_ptr<PlayStation> console = std::make_unique<PlayStation>(enhancements);
	if (!console->powerOn(biosPath, cuePath)) {
		std::cout << "Echo: Could not power on the console. Check the BIOS (" << biosPath << ") and the disc (" << cuePath << ")." << std::endl;
		return false;
	}

	// Slot 1 holds this game's own memory card. A game with none yet gets a blank formatted one.
	const std::vector<uint8_t> cardImage = m_saveStore.loadCard(gameId);
	console->getMemoryCard().loadImage(cardImage.data(), cardImage.size());
	m_cardUnsavedSeconds = 0.0;

	// No sound is not fatal, the game just runs without it
	m_audio.open();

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
	if (m_console->getMemoryCard().hasUnsavedChanges()) {
		m_cardUnsavedSeconds += deltaSeconds;
		if (m_cardUnsavedSeconds >= cardSaveDelaySeconds) commitSaves();
	}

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

	MemoryCard& card = m_console->getMemoryCard();
	if (!card.hasUnsavedChanges()) return;

	if (m_saveStore.saveCard(m_gameId, card.getImage(), MemoryCard::kImageSize)) card.markSaved();
	else std::cout << "Echo: Could not save the memory card for " << m_gameId << std::endl;
}
