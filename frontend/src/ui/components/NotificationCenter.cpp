#include "ui/components/NotificationCenter.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include "ui/layouts/Layout.h"
#include "ui/tiles/ImageTile.h"

static constexpr size_t maxVisible = 3;
static constexpr size_t maxPending = 3; // waiting for a free slot, on top of the ones on screen

static constexpr float cardWidth = 460.0f;
static constexpr float cardHeight = 96.0f;
static constexpr float cardGap = 12.0f;
static constexpr float rightMargin = 48.0f;
static constexpr float topMargin = 40.0f;
static constexpr float horizontalPadding = 24.0f;

static constexpr float iconSize = 44.0f;             // the big icon on the left
static constexpr float imageSize = 48.0f;             // the big image on the left
static constexpr float badgeCornerRadius = 10.0f;     // the picture's corners, a little under the card's own
static constexpr float iconTextGap = 20.0f;
static constexpr float headingIconSize = 22.0f;      // in line with the heading, first on its row
static constexpr float headingIconGap = 10.0f;
static constexpr float subheadingIconSize = 18.0f;   // in line with the subheading, first on its row
static constexpr float subheadingIconGap = 8.0f;
static constexpr float headingSubheadingGap = 4.0f;

static constexpr int headingFontSize = 24;
static constexpr int subheadingFontSize = 20;
static constexpr float subheadingOpacity = 0.65f;    // the subheading is the heading's color, dimmed
static constexpr SDL_FColor subheadingColor{ 1.0f, 1.0f, 1.0f, 1.0f }; // the subheading's text color. The icon is tinted with it and dimmed by subheadingOpacity like the text.

static constexpr float textColumnWidth = cardWidth - 2.0f * horizontalPadding - iconSize - iconTextGap;
static constexpr float textColumnWidthNoIcon = cardWidth - 2.0f * horizontalPadding; // when the card has no big icon

static constexpr SDL_FColor cardColor{ 0.09f, 0.10f, 0.13f, 0.98f };
static constexpr SDL_FColor cardBorderColor{ 1.0f, 1.0f, 1.0f, 1.0f };
static constexpr SDL_FColor transparentColor{ 0.0f, 0.0f, 0.0f, 0.0f };
static constexpr float cardBorderWidth = 0.0f;

static constexpr float slideDistance = 80.0f;  // how far to the right a card starts and ends
static constexpr float enterSeconds = 0.25f;
static constexpr float leaveSeconds = 0.30f;
static constexpr float moveRate = 14.0f;       // how fast a card glides to its slot (higher = faster)
static constexpr float snapDistance = 0.5f;    // closer than this to its slot, a card is put there

static float smoothstep(float value) { return value * value * (3.0f - 2.0f * value); }


void NotificationCenter::post(Notification notification) {
	// When the line is full the one that has waited longest is dropped, so the newest always get through
	if (m_pending.size() >= maxPending) m_pending.pop_front();
	m_pending.push_back(std::move(notification));
}


void NotificationCenter::release() {
	m_cards.clear();
	m_pending.clear();
}


void NotificationCenter::setRasterScale(float scale) {
	m_rasterScale = scale > 0.0f ? scale : 1.0f;
	for (Card& card : m_cards) buildCard(card);
}


NotificationCenter::Card NotificationCenter::makeCard(Notification notification) const {
	Card card;
	card.durationSeconds = notification.durationSeconds;

	card.background = std::make_unique<Tile>(0.0f, 0.0f, cardWidth, cardHeight, cardColor);
	card.background->setCornerRadius(layout::tileCornerRadius)->setBorder(cardBorderWidth)->setBorderColor(cardBorderColor);

	const bool hasIcon = !notification.imagePath.empty() || !notification.iconPath.empty();
	const float columnWidth = hasIcon ? textColumnWidth : textColumnWidthNoIcon;

	// No picture and no shape: the card has no big icon, and the text takes its place
	if (!notification.imagePath.empty()) {
		auto picture = std::make_unique<ImageTile>(0.0f, 0.0f, imageSize, iconSize, m_renderer.imagePipeline(), m_renderer.sampler());
		picture->setImage(notification.imagePath);
		picture->setCornerRadius(badgeCornerRadius);
		card.icon = std::move(picture);
	}
	else if (!notification.iconPath.empty()) {
		auto shapeIcon = std::make_unique<IconTile>(0.0f, 0.0f, m_renderer.textPipeline(), m_renderer.sampler());
		shapeIcon->setSvg(notification.iconPath)->setIconSize(iconSize, iconSize);
		shapeIcon->setBackgroundColor(transparentColor);
		card.icon = std::move(shapeIcon);
	}

	float headingMaxWidth = columnWidth;
	if (!notification.headingIconPath.empty()) {
		card.headingIcon = std::make_unique<IconTile>(0.0f, 0.0f, m_renderer.textPipeline(), m_renderer.sampler());
		card.headingIcon->setSvg(notification.headingIconPath)->setIconSize(headingIconSize, headingIconSize);
		card.headingIcon->setBackgroundColor(transparentColor);
        card.headingIcon->setIconColor(notification.headingIconColor);

		headingMaxWidth -= headingIconSize + headingIconGap;
	}

	card.heading = std::make_unique<TextTile>(0.0f, 0.0f, m_renderer.textPipeline(), m_renderer.sampler());
	card.heading->setText(notification.heading)->setFont(layout::fontRegular, headingFontSize)->setMaxWidth(headingMaxWidth);
	card.heading->setBackgroundColor(transparentColor);

	float subheadingMaxWidth = columnWidth;
	if (!notification.subheadingIconPath.empty()) {
		card.subheadingIcon = std::make_unique<IconTile>(0.0f, 0.0f, m_renderer.textPipeline(), m_renderer.sampler());
		card.subheadingIcon->setSvg(notification.subheadingIconPath)->setIconSize(subheadingIconSize, subheadingIconSize);
		card.subheadingIcon->setBackgroundColor(transparentColor);
		card.subheadingIcon->setIconColor(subheadingColor);

		subheadingMaxWidth -= subheadingIconSize + subheadingIconGap;
	}

	// An empty subheading builds nothing and has no size, so the layout treats it as absent
	card.subheading = std::make_unique<TextTile>(0.0f, 0.0f, m_renderer.textPipeline(), m_renderer.sampler());
	card.subheading->setText(notification.subheading)->setFont(layout::fontRegular, subheadingFontSize)->setMaxWidth(subheadingMaxWidth);
	card.subheading->setBackgroundColor(transparentColor);

	return card;
}


// Returns false when the GPU copy couldn't be recorded
bool NotificationCenter::buildCard(Card& card) {
	return m_renderer.uploadNow([&](SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCommandBuffer) {
		if (card.icon) {
			card.icon->setRasterScale(m_rasterScale);
			card.icon->build(gpuDevice, uploadCommandBuffer);
		}

		if (card.headingIcon) {
			card.headingIcon->setRasterScale(m_rasterScale);
			card.headingIcon->build(gpuDevice, uploadCommandBuffer);
		}

		if (card.subheadingIcon) {
			card.subheadingIcon->setRasterScale(m_rasterScale);
			card.subheadingIcon->build(gpuDevice, uploadCommandBuffer);
		}

		card.heading->setRasterScale(m_rasterScale);
		card.heading->build(gpuDevice, uploadCommandBuffer);

		card.subheading->setRasterScale(m_rasterScale);
		card.subheading->build(gpuDevice, uploadCommandBuffer);
	});
}


// One card enters at a time, so a burst of notifications comes in one after another instead of all on top of each other
bool NotificationCenter::canPromote() const {
	if (m_pending.empty() || m_cards.size() >= maxVisible) return false;

	for (const Card& card : m_cards) {
		if (card.phase == Phase::Entering) return false;
	}
	return true;
}


void NotificationCenter::update(float deltaSeconds) {
	const Uint64 nowNanoseconds = SDL_GetTicksNS();

	for (Card& card : m_cards) {
		switch (card.phase) {
			case Phase::Entering:
				card.shown = std::min(card.shown + deltaSeconds / enterSeconds, 1.0f);
				if (card.shown >= 1.0f) {
					card.phase = Phase::Showing;
					card.leaveAtNanoseconds = nowNanoseconds + static_cast<Uint64>(card.durationSeconds * 1.0e9f);
				}
				break;

			case Phase::Showing:
				if (nowNanoseconds >= card.leaveAtNanoseconds) card.phase = Phase::Leaving;
				break;

			case Phase::Leaving:
				card.shown = std::max(card.shown - deltaSeconds / leaveSeconds, 0.0f);
				break;
		}
	}

	// A card that has faded out is gone, and that frees its slot
	m_cards.erase(std::remove_if(m_cards.begin(), m_cards.end(), [](const Card& card) {
		return card.phase == Phase::Leaving && card.shown <= 0.0f;
	}), m_cards.end());

	// The new card goes on top, in the first slot. The others get new slots further down and glide there.
	if (canPromote()) {
		Card card = makeCard(std::move(m_pending.front()));
		m_pending.pop_front();

		if (buildCard(card)) {
			card.currentY = topMargin;
			m_cards.insert(m_cards.begin(), std::move(card));
		}
	}

	const float blend = 1.0f - std::exp(-moveRate * deltaSeconds);
	for (size_t index = 0; index < m_cards.size(); ++index) {
		Card& card = m_cards[index];

		card.targetY = topMargin + static_cast<float>(index) * (cardHeight + cardGap);
		card.currentY += (card.targetY - card.currentY) * blend;
		if (std::abs(card.targetY - card.currentY) < snapDistance) card.currentY = card.targetY;

		applyVisuals(card);
	}
}


// Position and fade, from how far in the card is and where it is gliding to
void NotificationCenter::applyVisuals(Card& card) const {
	const float visibility = smoothstep(card.shown);
	const float cardX = Renderer::designWidth - rightMargin - cardWidth + (1.0f - visibility) * slideDistance;

	card.background->setPosition(cardX, card.currentY);

	const float iconX = cardX + horizontalPadding;
	float columnX = iconX;
	if (card.icon) {
		card.icon->setPosition(iconX, card.currentY + (cardHeight - iconSize) / 2.0f);
		columnX += iconSize + iconTextGap;
	}

	const float headingRowHeight = std::max(card.heading->getHeight(), card.headingIcon ? headingIconSize : 0.0f);
	const float subheadingRowHeight = std::max(card.subheading->getHeight(), card.subheadingIcon ? subheadingIconSize : 0.0f);
	const float blockHeight = headingRowHeight + (subheadingRowHeight > 0.0f ? headingSubheadingGap + subheadingRowHeight : 0.0f);
	const float blockTop = card.currentY + (cardHeight - blockHeight) / 2.0f;

	float headingTextX = columnX;
	if (card.headingIcon) {
		card.headingIcon->setPosition(columnX, blockTop + (headingRowHeight - headingIconSize) / 2.0f);
		headingTextX += headingIconSize + headingIconGap;
	}
	card.heading->setPosition(headingTextX, blockTop + (headingRowHeight - card.heading->getHeight()) / 2.0f);

	const float subheadingTop = blockTop + headingRowHeight + headingSubheadingGap;
	float subheadingTextX = columnX;
	if (card.subheadingIcon) {
		card.subheadingIcon->setPosition(columnX, subheadingTop + (subheadingRowHeight - subheadingIconSize) / 2.0f);
		subheadingTextX += subheadingIconSize + subheadingIconGap;
	}
	card.subheading->setPosition(subheadingTextX, subheadingTop + (subheadingRowHeight - card.subheading->getHeight()) / 2.0f);

	card.background->setDrawOpacity(visibility);
	if (card.icon) card.icon->setDrawOpacity(visibility);
	if (card.headingIcon) card.headingIcon->setDrawOpacity(visibility);
	if (card.subheadingIcon) card.subheadingIcon->setDrawOpacity(visibility * subheadingOpacity);
	card.heading->setOpacity(visibility); // the texts keep their own opacity: they ignore the tile draw opacity
	card.subheading->setOpacity(visibility * subheadingOpacity);
}


void NotificationCenter::draw(Renderer::Frame& frame) {
	for (Card& card : m_cards) {
		frame.draw(*card.background);
		if (card.icon) frame.draw(*card.icon);
		if (card.headingIcon) frame.draw(*card.headingIcon);
		if (card.subheadingIcon) frame.draw(*card.subheadingIcon);
		frame.draw(*card.heading);
		frame.draw(*card.subheading);
	}
}


bool NotificationCenter::isAnimating() const {
	for (const Card& card : m_cards) {
		if (card.phase != Phase::Showing || card.currentY != card.targetY) return true;
	}
	return false;
}


float NotificationCenter::secondsUntilWake() const {
	if (canPromote()) return 0.0f;

	float wake = std::numeric_limits<float>::infinity();
	const Uint64 nowNanoseconds = SDL_GetTicksNS();

	for (const Card& card : m_cards) {
		if (card.phase != Phase::Showing) continue;

		const float secondsLeft = card.leaveAtNanoseconds > nowNanoseconds ? static_cast<float>(card.leaveAtNanoseconds - nowNanoseconds) / 1.0e9f : 0.0f;
		wake = std::min(wake, secondsLeft);
	}
	return wake;
}