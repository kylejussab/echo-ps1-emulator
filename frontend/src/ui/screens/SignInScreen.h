#pragma once

#include <memory>
#include <string>
#include <vector>
#include <SDL3/SDL.h>
#include "gfx/Renderer.h"
#include "ui/tiles/Tile.h"

class TextTile;

// The screen the settings menu's Sign In opens: a QR code that takes a phone to the sign-in page, and then what is going on with the sign in.
//
// It only shows. App runs the web server and the login, and tells this screen what is happening with setState(). It also reads back the
// two things this screen works out for itself, on its own clock: that the code has expired (takeExpired()) and that a successful sign in
// has been on screen long enough (isDone()).
//
// The QR code is drawn from tiles: a card, a dot for every dark module, the three corner squares as rounded rings, and the Echo logo in
// the middle. The modules under the logo are left out, which the code's error correction makes up for (see QrCode).
class SignInScreen {
public:
	enum class State {
		ShowingCode,    // the code is up, waiting for a phone
		PhoneConnected, // a phone opened the page: the code goes away and the screen waits for the form
		SigningIn,      // the username and password were sent and the server is answering
		Failed,         // the server said no. detail is the reason; the phone's page lets it try again.
		SignedIn,       // detail is the account's name. After a moment isDone() says so.
		Unavailable     // no code to show (no network, or it expired). detail is why.
	};

	explicit SignInScreen(Renderer& renderer) : m_renderer(renderer) {}

	// Makes the screen with a code for this address. Starts in ShowingCode.
	void open(const std::string& url, float rasterScale);

	// Makes the screen with only a message, for when there is no address to show a code for
	void openUnavailable(const std::string& reason, float rasterScale);

	// True when Back should go to a fresh code instead of closing: the screen is past the code (a phone connected, signing in,
	// failed, or the code expired). False on the code itself, after signing in, and when there never was a code (Unavailable
	// with no address), because going back to a code there would only fail again and the screen could never be closed.
	bool backShowsCode() const { return m_state != State::ShowingCode && m_state != State::SignedIn && !m_url.empty(); }

	// Releases every tile (and so every GPU texture). Has to happen before the renderer shuts down.
	void clear();

	// detail: the reason for Failed and Unavailable, the account name for SignedIn. Ignored by the other states.
	void setState(State state, const std::string& detail = std::string());
	State state() const { return m_state; }

	// A successful sign in has been shown long enough: time to leave
	bool isDone() const { return m_done; }

	// The code was up for too long, so the screen switched itself to Unavailable. True once: the app stops the server then.
	bool takeExpired();

	void update(float deltaSeconds);
	bool isAnimating() const; // the text is still fading in

	// Seconds until the screen needs a frame on its own: the code expiring, or the signed in message having been up long enough
	float secondsUntilWake() const;

	void draw(Renderer::Frame& frame);
	void setRasterScale(float rasterScale);

private:
	bool buildCode(const std::string& url, float centerX, const char* logoPath); // false when the address can't be made into a code
	void buildText();
	void addText(const std::string& text, const char* font, int fontSize, float y, SDL_FColor color, SDL_GPUCommandBuffer* uploadCmd, float centerX = Renderer::designWidth * 0.5f);
	void addBackHint(SDL_GPUCommandBuffer* uploadCmd);
	void addWaitingDots();
	void release(std::vector<std::unique_ptr<Tile>>& tiles);

	Renderer& m_renderer;
	float m_rasterScale = 1.0f;

	State m_state = State::Unavailable;
	std::string m_detail;
	std::string m_url;

	Uint64 m_openedAtNs = 0;   // wall clock, so the timers don't depend on how many frames were drawn
	Uint64 m_stateAtNs = 0;
	bool m_done = false;
	bool m_expired = false;

	std::vector<std::unique_ptr<Tile>> m_code; // the card, the dots, the corner rings and the logo. Only drawn in ShowingCode.
	std::vector<std::unique_ptr<Tile>> m_text; // draw order. Made again on every state change.
	std::vector<std::unique_ptr<Tile>> m_dots; // only while waiting on the user or the server
};
