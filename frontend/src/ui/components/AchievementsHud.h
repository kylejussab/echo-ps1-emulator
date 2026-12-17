#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "gfx/Renderer.h"
#include "ui/tiles/ImageTile.h"
#include "ui/tiles/TextTile.h"
#include "ui/tiles/Tile.h"

class Achievements;

// What RetroAchievements asks to keep on screen while a game runs. It sits in the bottom right corner of the window, drawn over the game and
// under the overlays, in rows that stack upward from the corner:
//   - the challenge badges: one for each achievement that is primed (every condition but the last is true), in a row at the bottom that grows
//     to the left. At most four are shown, and a "+N" chip stands for the rest.
//   - the progress popup: the badge and progress ("42/100") of the achievement that just changed, one at a time, above the badges.
//   - the leaderboard trackers: a pill with the running time or score of each attempt in progress, above the popup.
// Everything fades in and out. It knows nothing about rc_client: App feeds it from Achievements' indicator callback.
//
// A badge picture that isn't on disk yet is downloaded, and the badge shows an empty backing until it arrives.
// Main thread only.
class AchievementsHud {
public:
	AchievementsHud(Renderer& renderer, Achievements& achievements) : m_renderer(renderer), m_achievements(achievements) {}

	// Text and pictures are rasterized at this scale. Rasterizes again what is on screen.
	void setRasterScale(float scale);

	// Releases the GPU side, and with it everything on screen. Has to run before the renderer shuts down.
	void release();

	// The game is gone: everything leaves at once
	void clear();

	// An achievement became primed (visible) or stopped being (not visible)
	void setChallenge(uint32_t achievementId, const std::string& badgeUrl, bool visible);

	// The progress popup for an achievement. Visible again with new text updates the one on screen. It leaves by itself after a few seconds.
	void setProgress(uint32_t achievementId, const std::string& badgeUrl, const std::string& progress, bool visible);

	// A leaderboard attempt is running (visible, with its current time or score) or over (not visible)
	void setTracker(uint32_t leaderboardId, const std::string& display, bool visible);

	// Fades, the popup's clock, and the layout. The popup's clock keeps running while the game is frozen behind the control center.
	void update(float deltaSeconds);
	void draw(Renderer::Frame& frame);

	// Something is fading, the popup is counting down, or a tracker's text hasn't been redrawn yet
	bool isAnimating() const;

private:
	struct Badge {
		uint32_t id = 0;
		std::string url;
		std::unique_ptr<Tile> backing;
		std::unique_ptr<ImageTile> image; // null until the picture is on disk
		float shown = 0.0f;               // 0 = gone, 1 = fully in
		bool wanted = true;
	};

	struct Popup {
		bool active = false;
		uint32_t id = 0;
		std::string url;
		std::string progress;
		std::unique_ptr<Tile> backing;
		std::unique_ptr<ImageTile> image;
		std::unique_ptr<TextTile> text;
		float shown = 0.0f;
		bool wanted = false;
		float secondsLeft = 0.0f;
	};

	struct Tracker {
		uint32_t id = 0;
		std::string display;      // the newest text rcheevos sent
		std::string drawnDisplay; // the text the tile shows right now. A timer changes every frame, so the tile is redrawn at most a few times a second.
		std::unique_ptr<Tile> backing;
		std::unique_ptr<TextTile> text;
		float shown = 0.0f;
		bool wanted = true;
		float secondsSinceRedraw = 0.0f;
	};

	std::unique_ptr<ImageTile> makeImage(const std::string& path);
	std::unique_ptr<TextTile> makeText(const std::string& text);
	void buildText(TextTile& tile);
	void requestImage(const std::string& url); // attaches the picture now if it is on disk, otherwise downloads it first
	void attachImage(const std::string& url, const std::string& path);
	void updateOverflowChip();
	void arrange();

	Renderer& m_renderer;
	Achievements& m_achievements;
	float m_rasterScale = 1.0f;

	std::vector<Badge> m_badges; // in the order they became primed: the first is closest to the corner
	Popup m_popup;
	std::vector<Tracker> m_trackers;

	// "+N" for the challenge badges that don't fit
	std::unique_ptr<Tile> m_overflowBacking;
	std::unique_ptr<TextTile> m_overflowText;
	int m_overflowCount = 0;      // how many badges are beyond the ones shown
	int m_overflowDrawn = -1;     // the number the chip's text shows right now
	float m_overflowShown = 0.0f;
};
