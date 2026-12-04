#pragma once

#include <deque>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <SDL3/SDL.h>
#include "gfx/Renderer.h"
#include "ui/tiles/Tile.h"
#include "ui/tiles/IconTile.h"
#include "ui/tiles/TextTile.h"


struct Notification {
	std::string iconPath;         // the big icon on the left (an achievement's badge, later). An SVG relative to the app's base path.
	std::string headingIconPath;  // optional: a small icon in line with the heading, first on its row
	std::string heading;
	std::string subheading;       // optional: the smaller, dimmer line under the heading
	std::string subheadingIconPath; // optional: a small icon in line with the subheading, first on its row, in the subheading's color
	float durationSeconds = 4.0f; // how long it stays once it is fully in, before it leaves
    SDL_FColor headingIconColor = { 1.0f, 1.0f, 1.0f, 1.0f }; // tints the small icon in line with the heading
	std::string imagePath; // optional: a picture file (an absolute path) for the big icon. When set it replaces iconPath.
};

// The cards that slide in at the top right of the screen. At most three are on screen at once, newest on top; the rest wait their turn.
// A new card pushes the older ones down, and when a card leaves the ones below it glide up.
//
// Not an Overlay: it never takes the controller, and it has to survive closeAllOverlays() and the PS button.
// post() is for the main thread only.
class NotificationCenter {
public:
	explicit NotificationCenter(Renderer& renderer) : m_renderer(renderer) {}

	// Text and icons are rasterized at this scale. Rasterizes again the cards that are on screen.
	void setRasterScale(float scale);

	// Releases the GPU side. Has to run before the renderer shuts down.
	void release();

	// Queues a notification. It shows as soon as a slot is free.
	void post(Notification notification);

	void update(float deltaSeconds);
	void draw(Renderer::Frame& frame);

	// A card is sliding, fading or gliding to its slot
	bool isAnimating() const;

	// Seconds until a card has to leave, or 0 when a waiting notification can enter right now. Infinity when there is nothing like that.
	float secondsUntilWake() const;

private:
	enum class Phase { Entering, Showing, Leaving };

	struct Card {
		std::unique_ptr<Tile> background;
		std::unique_ptr<Tile> icon; // an IconTile (a shape that takes a tint), or an ImageTile (a picture). Null when the notification has neither.
		std::unique_ptr<IconTile> headingIcon; // null when the notification has none
		std::unique_ptr<TextTile> heading;
		std::unique_ptr<IconTile> subheadingIcon; // null when the notification has none
		std::unique_ptr<TextTile> subheading;
		Phase phase = Phase::Entering;
		float shown = 0.0f; // 0 = gone, 1 = fully in
		float durationSeconds = 0.0f;
		Uint64 leaveAtNanoseconds = 0; // real time, because the app sleeps between frames and the animation time doesn't count that
		float currentY = 0.0f;
		float targetY = 0.0f;
	};

	Card makeCard(Notification notification) const;
	bool buildCard(Card& card);
	bool canPromote() const;
	void applyVisuals(Card& card) const;

	Renderer& m_renderer;

	std::string m_fontPath;
	int m_fontSize = 24;
	float m_rasterScale = 1.0f;

	std::vector<Card> m_cards;           // on screen, top card first
	std::deque<Notification> m_pending;  // waiting for a free slot, oldest first
};