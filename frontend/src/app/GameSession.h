#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <SDL3/SDL.h>
#include "app/GameAudio.h"
#include "app/SaveStore.h"
#include "core/PlayStation.h"
#include "app/FrameRateCounter.h"

class ControllerInput;
class Achievements;

// The game that is loaded, if there is one: the console, its sound, its memory card, and the time played.
//
// It knows nothing about the screen, the tiles, or which part of the app is showing. The app tells it what to do (start, pause, resume, stop,
// run a frame) and asks it for the picture. The one thing it reports back on its own is play time, through setOnPlaytime(), so that
// whoever remembers play time (the user data, the tiles that show it) can do it without the session having to know about any of them.
//
// A session holds at most one game. "Not loaded" is a normal state, not an error: isLoaded() says which.
class GameSession {
public:
	// The store is where the game's memory card is loaded from and saved to. It belongs to the app, which shares it with the saves menu.
	explicit GameSession(SaveStore& saveStore) : m_saveStore(saveStore) {}

	// Called with the whole seconds played since the last call, whenever play time is written down: about once a minute while the game
	// runs, when it is paused, and when it stops. The fraction of a second left over carries into the next call.
	void setOnPlaytime(std::function<void(const std::string& gameId, int64_t seconds)> callback) { m_onPlaytime = std::move(callback); }

	// Creates the console, powers it on with this disc, gives it the game's memory card and opens the audio.
	// Returns false (and leaves nothing loaded) if a game is already loaded, or the BIOS or the disc can't be loaded.
	// discCuePaths is every disc of the game, in order, and cuePath is the one that goes in the console.
	// enhancements is how the console is set up for this game (the internal resolution, for example). The app decides it, because the app
	// holds the settings; the session only hands it to the console.
	bool start(const std::string& cuePath, const std::string& gameId, const std::string& gameName, const std::vector<std::string>& discCuePaths,
			   const EnhancementSettings& enhancements);

	// Writes the play time and the memory card, then powers the console off and closes the audio. Safe to call with nothing loaded.
	// This has to run before SDL_Quit, because the console's audio device and controllers use SDL (App's destructor does it).
	void stop();

	// For when the game stops being run but stays loaded (the control center, or the dashboard in front of it): writes the play time and the
	// memory card, because nobody knows if the player will come back, and pauses the audio. runFrame() isn't called meanwhile.
	void pause();
	void resume();

	// Runs one frame of the console, and queues its audio (which also paces it: see GameAudio::queue).
	// deltaSeconds is the capped frame time; elapsedSeconds is the real gap since the last frame, which play time is counted from.
	// Throws EmulatorFatalError when the console hits an error it can't continue from. The caller shows the crash screen and calls stop().
	void runFrame(float deltaSeconds, double elapsedSeconds);

	// The picture for the frame runFrame() just ran. Stays valid until the next runFrame() or displayFrame().
	// (auto, so this header doesn't have to name the emulator's type for it.)
	auto displayFrame() { return m_console->getDisplayFrame(); }

	// Call once per frame, after the frame is drawn, with SDL_GetTicks() from before it started.
	// With the audio running there is nothing to do, because the sound card paces the console. Without sound this waits out the rest of the frame.
	void paceFrame(Uint64 frameStartMs);

	// Hands the console's controller ports the gamepads holding player 1 and 2. Player N is port N, so the dashboard and the game always agree.
	// Call it when a game starts and whenever gamepads come or go. Slots 3 to 8 wait until a multitap is emulated.
	void syncControllers(const ControllerInput& gamepads);

	bool isLoaded() const { return m_console != nullptr; }

	// About the loaded game. All empty when nothing is loaded.
	const std::string& gameId() const { return m_gameId; }
	const std::string& gameName() const { return m_gameName; }
	const std::string& cuePath() const { return m_cuePath; }                              // the disc that is in the console
	const std::vector<std::string>& discCuePaths() const { return m_discCuePaths; }       // every disc of the game, in order

	// Whether the cards are swapped in the console that is running: the imported card in slot 1 and Echo's own in slot 2. Decided when the game starts.
	bool cardsSwapped() const { return m_cardsSwapped; }


	// Swaps the two cards in the running console (and flips the saved setting, so the next start matches). Whatever the game wrote is saved first.
	// The console sees a new card in each slot, which is what a game looks for when a card is changed on a real console. Call it while the console is
	// stopped, between frames. Returns false if the cards can't be swapped (no imported card, or the setting couldn't be saved): nothing has changed then.
	bool swapCards();


	// Turns the "imported save not in use" notice off for the loaded game, now and on every later start. Returns false if the setting couldn't be saved.
	bool muteCardNotice();


	// True once the game has put a picture on the display: the display is on and something other than black is in it.
	// With fast boot it only starts counting once the BIOS has handed over to the game. Without it, the BIOS logo counts.
	// Once true it stays true until the next start().
	bool firstFrameReady() const { return m_firstPictureShown; }


	// Emulator FPS: how fast the console is really running, over the last second. 0 before the first second has passed.
	double emulatorFramesPerSecond() const { return m_emulatorFrameRate.ticksPerSecond(); }

	
	// The rate the emulated console should run at: ~59.82 for NTSC, ~49.76 for PAL. 0 when nothing is loaded.
	double consoleFramesPerSecond() const { return m_console ? m_console->getFramesPerSecond() : 0.0; }


	void setAchievements(Achievements* achievements) { m_achievements = achievements; }


	// Called once per game, when the game has been using slot 1 for a few seconds without ever looking at slot 2 while the imported card in slot 2 holds saves.
	// The imported card is in the console but that game will never read it.
	void setOnImportedCardIgnored(std::function<void()> callback) { m_onImportedCardIgnored = std::move(callback); }


	// Whether the game has an imported card (memoryCard2) next to Echo's own, so there is something to swap. Decided when the game starts.
	bool hasImportedCard() const { return m_hasImportedCard; }


	// Player 1's controller, for the control center's Controller icon.
	// A game that set the controller's mode itself knows about analogue sticks: it gets the real mode switch. Every other game gets the left stick as d-pad switch.
	bool gameSetsAnalogMode() const;

	bool analogModeOn() const;
	bool toggleAnalogMode(); // false when the game has the mode locked

	bool stickDpadOn() const;
	void toggleStickDpad();

private:
	FrameRateCounter m_emulatorFrameRate;

	// Adds the time played since the last commit to the saved total, by reporting it through the callback
	void commitPlaytime();

	// Writes the console's memory card to disk if the game changed it. Safe to call at any time.
	void commitSaves();

	SaveStore& m_saveStore;

	std::unique_ptr<PlayStation> m_console; // null when nothing is loaded
	GameAudio m_audio;
	std::vector<int16_t> m_audioScratch;

	std::string m_gameId;
	std::string m_gameName;
	std::string m_cuePath;
	std::vector<std::string> m_discCuePaths;

	double m_pendingPlaySeconds = 0.0;    // played, but not yet reported through the callback
	double m_cardUnsavedSeconds = 0.0;    // how long the console's memory card has held changes that aren't on disk yet

	std::function<void(const std::string&, int64_t)> m_onPlaytime;

	bool m_firstPictureShown = false;
	bool m_waitForHandOff = false; // fast boot: the BIOS runs first, and what it shows doesn't count

	Achievements* m_achievements = nullptr; // not owned: the app has it

	// Watches for a slot-1-only game. Called once per frame.
	void checkImportedCardIsRead();

	std::function<void()> m_onImportedCardIgnored;
	bool m_importedCardHasSaves = false;     // the imported card is in slot 2 and holds at least one save
	bool m_importedCardCheckDone = false;    // decided for this game: either the game reads slot 2, or the notice has been sent
	double m_slotOneOnlySeconds = 0.0;       // emulated time the game has used slot 1 without addressing slot 2
	uint32_t m_lastSlotOneCount = 0;
	uint32_t m_lastSlotTwoCount = 0;
	bool m_slotOneOnlyActive = false; // slot 1 has been used since the last time slot 2 was
	bool m_cardsSwapped = false;
	bool m_hasImportedCard = false;

	// The console slot a card file sits in: the same number, unless the cards are swapped
	int consoleSlotOf(int cardSlot) const { return m_cardsSwapped ? 1 - cardSlot : cardSlot; }
};
