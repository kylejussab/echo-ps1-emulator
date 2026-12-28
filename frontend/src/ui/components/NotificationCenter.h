#pragma once

#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <SDL3/SDL.h>
#include "gfx/Renderer.h"
#include "input/ControllerInput.h"
#include "ui/tiles/Tile.h"
#include "ui/tiles/IconTile.h"
#include "ui/tiles/TextTile.h"


// A button on an expanded notification
struct NotificationButton {
	std::string label;
	std::function<void()> onPress; // runs when the button is picked, while the game is still paused
};

struct Notification {
	std::string iconPath;         // the big icon on the left (an achievement's badge, later). An SVG relative to the app's base path.
	std::string headingIconPath;  // optional: a small icon in line with the heading, first on its row
	std::string heading;
	std::string subheading;       // optional: the smaller, dimmer line under the heading
	std::string subheadingIconPath; // optional: a small icon in line with the subheading, first on its row, in the subheading's color
	float durationSeconds = 4.0f; // how long it stays once it is fully in, before it leaves
    SDL_FColor headingIconColor = { 1.0f, 1.0f, 1.0f, 1.0f }; // tints the small icon in line with the heading
	std::string imagePath; // optional: a picture file (an absolute path) for the big icon. When set it replaces iconPath.

	// Optional: a notification with buttons can be expanded with the PS button. The card shows the PS button's icon on its right, where the big
	// icon is on the left, and expanding it opens the buttons below the text, the first one already selected.
	std::vector<NotificationButton> buttons;
};

// The cards that slide in at the top right of the screen. At most three are on screen at once, newest on top; the rest wait their turn.
// A new card pushes the older ones down, and when a card leaves the ones below it glide up.
//
// Not an Overlay: it has to survive closeAllOverlays() and the PS button. It only takes the controller while a card is expanded, and
// then App gives it the controller before anything else (handleNav). While a card is expanded the clock stops for every card, and
// notifications that arrive wait their turn. Backing out of an expanded card, or picking one of its buttons, dismisses it.
//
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

	// A card is sliding, fading, gliding to its slot, or growing
	bool isAnimating() const;

	// Seconds until a card has to leave, or 0 when a waiting notification can enter right now. Infinity when there is nothing like that,
	// and while a card is expanded (the clock is stopped).
	float secondsUntilWake() const;


	// Expands the newest card that has buttons and is fully in. Returns false when there is none (or one is already expanded).
	bool expand();

	// Closes the expanded card, which leaves the screen with it. Does nothing if none is expanded.
	void collapse();

	// A card is expanded: it has the controller, and the game should be stopped
	bool isExpanded() const;

	// Gives the controller to the expanded card. Returns whether it took it: while a card is expanded it takes everything.
	// Up and Down move between the buttons, Select picks one (and then the card goes), Back closes the card.
	bool handleNav(NavInput nav);

	// Called when a card expands (true) and when it collapses (false). App stops and starts the game with it.
	void setOnExpandedChanged(std::function<void(bool expanded)> callback) { m_onExpandedChanged = std::move(callback); }

private:
	enum class Phase { Entering, Showing, Leaving };

	struct ButtonView {
		std::unique_ptr<Tile> pill;       // the white pill behind the selected button's label. Only drawn while the button is selected.
		std::unique_ptr<TextTile> label;
		std::function<void()> onPress;
	};

	struct Card {
		std::unique_ptr<Tile> background;
		std::unique_ptr<Tile> icon; // an IconTile (a shape that takes a tint), or an ImageTile (a picture). Null when the notification has neither.
		std::unique_ptr<IconTile> headingIcon; // null when the notification has none
		std::unique_ptr<TextTile> heading;
		std::unique_ptr<IconTile> subheadingIcon; // null when the notification has none
		std::unique_ptr<TextTile> subheading;
		std::unique_ptr<IconTile> expandIcon; // the PS button, on the right of the card the way the big icon is on the left. Only a card with buttons has one.
		std::unique_ptr<Tile> expandRing; // a ring around the PS button that pulses the opposite way to the icon
		std::vector<ButtonView> buttons;
		int selectedButton = 0;
		float width = 0.0f;
		float expansion = 0.0f;    // 0 = the plain card, 1 = fully expanded
		float expandTarget = 0.0f; // where expansion is heading: 1 while the card is expanded
		Phase phase = Phase::Entering;
		float shown = 0.0f; // 0 = gone, 1 = fully in
		float durationSeconds = 0.0f;
		Uint64 leaveAtNanoseconds = 0; // real time, because the app sleeps between frames and the animation time doesn't count that
		float currentY = 0.0f;
		float targetY = 0.0f;
		float pulseTime = 0.0f;   // where the pulse is in its cycle, in seconds
		float pulseWeight = 0.0f; // 0 = at rest, 1 = full pulse
	};

	Card makeCard(Notification notification) const;
	bool buildCard(Card& card);
	bool canPromote() const;
	void applyVisuals(Card& card) const;
	void applyButtonLook(Card& card) const; // the selected button's label is dark (it sits on the white pill), the others white
	Card* expandedCard();
	float extraHeightOf(const Card& card) const; // what the buttons add to the card when it is fully expanded
	float heightOf(const Card& card) const;      // the card's height right now

	Renderer& m_renderer;

	std::string m_fontPath;
	int m_fontSize = 24;
	float m_rasterScale = 1.0f;

	std::vector<Card> m_cards;           // on screen, top card first
	std::deque<Notification> m_pending;  // waiting for a free slot, oldest first

	std::function<void(bool)> m_onExpandedChanged;
	Uint64 m_expandedAtNanoseconds = 0;  // when the current card was expanded, to give the other cards back the time they were held
};
