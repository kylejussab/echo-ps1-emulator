#include "ui/components/AchievementsHud.h"
#include <algorithm>
#include <SDL3/SDL.h>
#include "achievements/Achievements.h"
#include "ui/layouts/Layout.h"

// Where it sits: the bottom right corner of the window, the same distance in from the right as the notification cards
static constexpr float rightMargin = 20.0f;
static constexpr float bottomMargin = 20.0f;

static constexpr float boxSize = 68.0f;          // a challenge badge's backing, and the height of the progress popup
static constexpr float badgeSize = 56.0f;        // the picture inside it
static constexpr float badgeCornerRadius = 8.0f;
static constexpr float boxCornerRadius = 8.0f;
static constexpr float itemGap = 10.0f;          // between badges in a row
static constexpr float rowGap = 12.0f;           // between rows
static constexpr size_t maxBadgesShown = 4;
static constexpr size_t maxTrackers = 3;

static constexpr float fadeSeconds = 0.20f;
static constexpr float progressSeconds = 30.0f;       // how long the progress popup stays
static constexpr float trackerRedrawSeconds = 0.10f; // a timer changes every frame, so its text is redrawn at most this often

static constexpr float pillHeight = 44.0f;       // a leaderboard tracker
static constexpr float padding = 16.0f;          // inside a pill, a "+N" chip, and at the right end of the popup
static constexpr float popupTextGap = 12.0f;     // between the popup's picture and its text
static constexpr int fontSize = 18;
static constexpr float textMaxWidth = 360.0f;
static constexpr SDL_FColor transparentColor{ 0.0f, 0.0f, 0.0f, 0.0f };

static float approach(float value, bool wanted, float step) {
	return wanted ? std::min(value + step, 1.0f) : std::max(value - step, 0.0f);
}


void AchievementsHud::setRasterScale(float scale) {
	m_rasterScale = scale > 0.0f ? scale : 1.0f;

	m_renderer.uploadNow([this](SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCommandBuffer) {
		for (Badge& badge : m_badges) {
			if (!badge.image) continue;
			badge.image->setRasterScale(m_rasterScale);
			badge.image->build(gpuDevice, uploadCommandBuffer);
		}

		if (m_popup.image) {
			m_popup.image->setRasterScale(m_rasterScale);
			m_popup.image->build(gpuDevice, uploadCommandBuffer);
		}
		if (m_popup.text) {
			m_popup.text->setRasterScale(m_rasterScale);
			m_popup.text->build(gpuDevice, uploadCommandBuffer);
		}

		for (Tracker& tracker : m_trackers) {
			tracker.text->setRasterScale(m_rasterScale);
			tracker.text->build(gpuDevice, uploadCommandBuffer);
		}

		if (m_overflowText) {
			m_overflowText->setRasterScale(m_rasterScale);
			m_overflowText->build(gpuDevice, uploadCommandBuffer);
		}
	});
}


void AchievementsHud::release() {
	clear();
}


void AchievementsHud::clear() {
	m_badges.clear();
	m_popup = Popup{};
	m_trackers.clear();
	m_overflowBacking.reset();
	m_overflowText.reset();
	m_overflowCount = 0;
	m_overflowDrawn = -1;
	m_overflowShown = 0.0f;
}


std::unique_ptr<ImageTile> AchievementsHud::makeImage(const std::string& path) {
	std::unique_ptr<ImageTile> image = std::make_unique<ImageTile>(0.0f, 0.0f, badgeSize, badgeSize, m_renderer.imagePipeline(), m_renderer.sampler());
	image->setImage(path);
	image->setCornerRadius(badgeCornerRadius);

	ImageTile* tile = image.get();
	m_renderer.uploadNow([this, tile](SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCommandBuffer) {
		tile->setRasterScale(m_rasterScale);
		tile->build(gpuDevice, uploadCommandBuffer);
	});
	return image;
}


std::unique_ptr<TextTile> AchievementsHud::makeText(const std::string& text) {
	std::unique_ptr<TextTile> tile = std::make_unique<TextTile>(0.0f, 0.0f, m_renderer.textPipeline(), m_renderer.sampler());
	tile->setText(text)->setFont(layout::fontRegular, fontSize)->setMaxWidth(textMaxWidth);
	tile->setBackgroundColor(transparentColor);
	buildText(*tile);
	return tile;
}


void AchievementsHud::buildText(TextTile& tile) {
	m_renderer.uploadNow([this, &tile](SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCommandBuffer) {
		tile.setRasterScale(m_rasterScale);
		tile.build(gpuDevice, uploadCommandBuffer);
	});
}


void AchievementsHud::requestImage(const std::string& url) {
	if (url.empty()) return;

	const std::string path = Achievements::cachedBadgePath(url);
	if (!path.empty()) {
		attachImage(url, path);
		return;
	}

	// It can arrive after the badge has left, so attachImage() looks for who still wants it
	m_achievements.downloadBadges({ url }, [this](const std::string& downloadedUrl, const std::string& path) {
		attachImage(downloadedUrl, path);
	});
}


void AchievementsHud::attachImage(const std::string& url, const std::string& path) {
	for (Badge& badge : m_badges) {
		if (badge.url == url && !badge.image) badge.image = makeImage(path);
	}

	if (m_popup.active && m_popup.url == url && !m_popup.image) m_popup.image = makeImage(path);
}


void AchievementsHud::setChallenge(uint32_t achievementId, const std::string& badgeUrl, bool visible) {
	for (Badge& badge : m_badges) {
		if (badge.id != achievementId) continue;

		badge.wanted = visible; // visible again while it is still fading out brings it back
		return;
	}

	if (!visible) return;

	Badge badge;
	badge.id = achievementId;
	badge.url = badgeUrl;
	badge.backing = std::make_unique<Tile>(0.0f, 0.0f, boxSize, boxSize, layout::panelColor);
	badge.backing->setCornerRadius(boxCornerRadius);
	m_badges.push_back(std::move(badge));

	requestImage(badgeUrl);
}


void AchievementsHud::setProgress(uint32_t achievementId, const std::string& badgeUrl, const std::string& progress, bool visible) {
	if (!visible) {
		// A hide event doesn't say which achievement. There is only ever one popup, so it is the one on screen.
		m_popup.wanted = false;
		return;
	}

	if (!m_popup.active || m_popup.id != achievementId) {
		// A different achievement replaces the one on screen
		m_popup = Popup{};
		m_popup.active = true;
		m_popup.id = achievementId;
		m_popup.url = badgeUrl;
		m_popup.progress = progress;
		m_popup.backing = std::make_unique<Tile>(0.0f, 0.0f, boxSize, boxSize, layout::panelColor);
		m_popup.backing->setCornerRadius(boxCornerRadius);
		m_popup.text = makeText(progress);

		requestImage(badgeUrl);
	}
	else if (m_popup.progress != progress) {
		m_popup.progress = progress;
		m_popup.text->setText(progress);
		buildText(*m_popup.text);
	}

	m_popup.wanted = true;
	m_popup.secondsLeft = progressSeconds;
}


void AchievementsHud::setTracker(uint32_t leaderboardId, const std::string& display, bool visible) {
	for (Tracker& tracker : m_trackers) {
		if (tracker.id != leaderboardId) continue;

		tracker.wanted = visible;
		if (visible) tracker.display = display; // update() redraws the text
		return;
	}

	if (!visible || m_trackers.size() >= maxTrackers) return;

	Tracker tracker;
	tracker.id = leaderboardId;
	tracker.display = display;
	tracker.drawnDisplay = display;
	tracker.backing = std::make_unique<Tile>(0.0f, 0.0f, pillHeight, pillHeight, layout::panelColor);
	tracker.backing->setCornerRadius(pillHeight / 2.0f);
	tracker.text = makeText(display);
	m_trackers.push_back(std::move(tracker));
}


void AchievementsHud::update(float deltaSeconds) {
	const float step = deltaSeconds / fadeSeconds;

	for (Badge& badge : m_badges) badge.shown = approach(badge.shown, badge.wanted, step);
	m_badges.erase(std::remove_if(m_badges.begin(), m_badges.end(), [](const Badge& badge) { return !badge.wanted && badge.shown <= 0.0f; }), m_badges.end());

	if (m_popup.active) {
		if (m_popup.wanted) {
			m_popup.secondsLeft -= deltaSeconds;
			if (m_popup.secondsLeft <= 0.0f) m_popup.wanted = false;
		}

		m_popup.shown = approach(m_popup.shown, m_popup.wanted, step);
		if (!m_popup.wanted && m_popup.shown <= 0.0f) m_popup = Popup{};
	}

	for (Tracker& tracker : m_trackers) {
		tracker.shown = approach(tracker.shown, tracker.wanted, step);
		tracker.secondsSinceRedraw += deltaSeconds;

		if (tracker.wanted && tracker.display != tracker.drawnDisplay && tracker.secondsSinceRedraw >= trackerRedrawSeconds) {
			tracker.text->setText(tracker.display);
			buildText(*tracker.text);
			tracker.drawnDisplay = tracker.display;
			tracker.secondsSinceRedraw = 0.0f;
		}
	}
	m_trackers.erase(std::remove_if(m_trackers.begin(), m_trackers.end(), [](const Tracker& tracker) { return !tracker.wanted && tracker.shown <= 0.0f; }), m_trackers.end());

	// The "+N" chip: the badges beyond the ones shown, not counting those on their way out
	int beyond = 0;
	for (size_t index = maxBadgesShown; index < m_badges.size(); ++index) {
		if (m_badges[index].wanted) ++beyond;
	}
	m_overflowCount = beyond;
	m_overflowShown = approach(m_overflowShown, m_overflowCount > 0, step);
	updateOverflowChip();

	arrange();
}


void AchievementsHud::updateOverflowChip() {
	if (m_overflowCount <= 0 || m_overflowCount == m_overflowDrawn) return;

	const std::string label = "+" + std::to_string(m_overflowCount);
	if (!m_overflowText) {
		m_overflowBacking = std::make_unique<Tile>(0.0f, 0.0f, boxSize, boxSize, layout::panelColor);
		m_overflowBacking->setCornerRadius(boxCornerRadius);
		m_overflowText = makeText(label);
	}
	else {
		m_overflowText->setText(label);
		buildText(*m_overflowText);
	}
	m_overflowDrawn = m_overflowCount;
}


// Places everything, from the bottom right corner of the window up: the badges, then the progress popup, then the trackers
void AchievementsHud::arrange() {
	const float right = Renderer::designWidth - rightMargin;
	float bottom = Renderer::designHeight - bottomMargin;

	// The challenge badges, the first one closest to the corner
	float x = right;
	for (size_t index = 0; index < m_badges.size() && index < maxBadgesShown; ++index) {
		Badge& badge = m_badges[index];
		const float top = bottom - boxSize;
		x -= boxSize;

		badge.backing->setPosition(x, top);
		badge.backing->setDrawOpacity(badge.shown);
		if (badge.image) {
			badge.image->setPosition(x + (boxSize - badgeSize) / 2.0f, top + (boxSize - badgeSize) / 2.0f);
			badge.image->setDrawOpacity(badge.shown);
		}

		x -= itemGap;
	}

	if (m_overflowText && m_overflowShown > 0.0f) {
		const float top = bottom - boxSize;
		const float width = std::max(boxSize, m_overflowText->getWidth() + 2.0f * padding);
		x -= width;

		m_overflowBacking->setPosition(x, top)->setSize(width, boxSize);
		m_overflowBacking->setDrawOpacity(m_overflowShown);
		m_overflowText->setPosition(x + (width - m_overflowText->getWidth()) / 2.0f, top + (boxSize - m_overflowText->getHeight()) / 2.0f);
		m_overflowText->setOpacity(m_overflowShown);
	}

	if (!m_badges.empty()) bottom -= boxSize + rowGap;

	// The progress popup: the badge on the left, the progress next to it
	if (m_popup.active) {
		const float edge = (boxSize - badgeSize) / 2.0f;
		const float width = edge + badgeSize + popupTextGap + m_popup.text->getWidth() + padding;
		const float left = right - width;
		const float top = bottom - boxSize;

		m_popup.backing->setPosition(left, top)->setSize(width, boxSize);
		m_popup.backing->setDrawOpacity(m_popup.shown);
		if (m_popup.image) {
			m_popup.image->setPosition(left + edge, top + edge);
			m_popup.image->setDrawOpacity(m_popup.shown);
		}
		m_popup.text->setPosition(left + edge + badgeSize + popupTextGap, top + (boxSize - m_popup.text->getHeight()) / 2.0f);
		m_popup.text->setOpacity(m_popup.shown);

		bottom -= boxSize + rowGap;
	}

	// The leaderboard trackers, each its own row
	for (Tracker& tracker : m_trackers) {
		const float width = tracker.text->getWidth() + 2.0f * padding;
		const float left = right - width;
		const float top = bottom - pillHeight;

		tracker.backing->setPosition(left, top)->setSize(width, pillHeight);
		tracker.backing->setDrawOpacity(tracker.shown);
		tracker.text->setPosition(left + padding, top + (pillHeight - tracker.text->getHeight()) / 2.0f);
		tracker.text->setOpacity(tracker.shown);

		bottom -= pillHeight + rowGap;
	}
}


void AchievementsHud::draw(Renderer::Frame& frame) {
	for (size_t index = 0; index < m_badges.size() && index < maxBadgesShown; ++index) {
		Badge& badge = m_badges[index];
		if (badge.shown <= 0.0f) continue;

		frame.draw(*badge.backing);
		if (badge.image) frame.draw(*badge.image);
	}

	if (m_overflowText && m_overflowShown > 0.0f) {
		frame.draw(*m_overflowBacking);
		frame.draw(*m_overflowText);
	}

	if (m_popup.active && m_popup.shown > 0.0f) {
		frame.draw(*m_popup.backing);
		if (m_popup.image) frame.draw(*m_popup.image);
		frame.draw(*m_popup.text);
	}

	for (Tracker& tracker : m_trackers) {
		if (tracker.shown <= 0.0f) continue;

		frame.draw(*tracker.backing);
		frame.draw(*tracker.text);
	}
}


bool AchievementsHud::isAnimating() const {
	for (const Badge& badge : m_badges) {
		if (badge.wanted ? badge.shown < 1.0f : badge.shown > 0.0f) return true;
	}

	if (m_popup.active) return true; // counting down to leave, or fading

	for (const Tracker& tracker : m_trackers) {
		if (tracker.wanted ? tracker.shown < 1.0f : tracker.shown > 0.0f) return true;
		if (tracker.wanted && tracker.display != tracker.drawnDisplay) return true;
	}

	return m_overflowCount > 0 ? m_overflowShown < 1.0f : m_overflowShown > 0.0f;
}
