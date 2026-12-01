#include "ui/widgets/TrophyWidget.h"
#include <algorithm>
#include <string>
#include "ui/layouts/Layout.h"
#include "ui/screens/TrophyScreenCommon.h"
#include "ui/tiles/IconTile.h"
#include "ui/tiles/TextTile.h"

using namespace layout;

namespace {

// Top left of each element, measured from the widget's top left corner (design units), taken from the 1920x1080 mockup.
// Text is placed by its vertical centre, so a different font size doesn't move it off its line.
constexpr float headerIconX = 28.0f;
constexpr float headerIconY = 25.0f;
constexpr float headerIconSize = 26.0f;

constexpr float titleX = 72.0f;
constexpr float titleCenterY = 32.0f;
constexpr int titleFontSize = 18;

constexpr float subtitleX = 72.0f;
constexpr float subtitleCenterY = 53.0f;
constexpr int subtitleFontSize = 12;
constexpr SDL_FColor subtitleColor{ 0.80f, 0.80f, 0.80f, 1.0f };

constexpr float percentRight = 380.0f; // the number ends here, so the digits stay put when it gets longer
constexpr float percentCenterY = 39.0f;
constexpr int percentFontSize = 19;

// The four tiers in a row: platinum, gold, silver, bronze
constexpr float tierIconLeft = 26.0f;
constexpr float tierIconTop = 82.0f;
constexpr float tierIconSize = 30.0f;
constexpr float tierPitch = 97.0f;
constexpr float countOffsetX = 40.0f; // icon's left edge to its number
constexpr float countCenterY = 99.0f;
constexpr int countFontSize = 19;

constexpr float barX = 26.0f;
constexpr float barY = 135.0f;
constexpr float barWidth = 354.0f;
constexpr float barHeight = 3.0f;
constexpr SDL_FColor barTrackColor{ 0.33f, 0.33f, 0.35f, 1.0f };

} // namespace


TrophyWidget::TrophyWidget(float x_, float y_, float width_, float height_, SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler)
	: WidgetTile(x_, y_, width_, height_, rectanglePipeline), m_textPipeline(textPipeline), m_sampler(sampler) {

	// The bar goes in first, behind everything. The plain rectangles are drawn while the widget's own rectangle pipeline is still the one bound.
	m_barTrack = addChild<Tile>(0.0f, 0.0f, barWidth, barHeight, barTrackColor);
	m_barFill = addChild<Tile>(0.0f, 0.0f, 0.0f, barHeight, trophyscreen::white);
	m_barTrack->setInteractable(false);
	m_barFill->setInteractable(false);
	m_barFill->setVisible(false);

	m_headerIcon = makeIcon(trophyscreen::trophyIcon, headerIconSize, headerIconSize);

	m_title = makeText(fontSemiBold, titleFontSize, "Echo Trophies");

	m_subtitle = makeText(fontRegular, subtitleFontSize, "Synced with RetroAchievements");
	m_subtitle->setTextColor(subtitleColor);

	m_percent = makeText(fontSemiBold, percentFontSize, "0%");

	const TrophyTier tiers[4] = { TrophyTier::Platinum, TrophyTier::Gold, TrophyTier::Silver, TrophyTier::Bronze };
	for (int index = 0; index < 4; ++index) {
		m_tierIcons[index] = makeIcon(index == 0 ? trophyscreen::platinumTrophyIcon : trophyscreen::trophyIcon, tierIconSize, tierIconSize);
		m_tierIcons[index]->setIconColor(trophyTierColor(tiers[index]));

		m_tierCounts[index] = makeText(fontSemiBold, countFontSize, "0");
	}
}


// Child tiles default to an opaque grey background, so every one of them is made transparent
IconTile* TrophyWidget::makeIcon(const char* svg, float w, float h) {
	IconTile* icon = addChild<IconTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
	icon->setSvg(svg)->setIconSize(w, h)->setIconColor(trophyscreen::white);
	icon->setBackgroundColor(trophyscreen::transparent)->setInteractable(false);
	return icon;
}


TextTile* TrophyWidget::makeText(const char* font, int fontSize, const char* text) {
	TextTile* tile = addChild<TextTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
	tile->setText(text)->setFont(font, fontSize);
	tile->setBackgroundColor(trophyscreen::transparent)->setInteractable(false);
	return tile;
}


TrophyWidget* TrophyWidget::setSummary(const TrophySummary& summary) {
	m_summary = summary;
	requestUpdate();
	return this;
}


void TrophyWidget::refresh(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) {
	// A number is a texture, so it is only rasterized again when it changes
	auto showNumber = [&](TextTile* tile, int& shown, int value, const char* suffix) {
		if (shown == value) return;
		tile->setText(std::to_string(value) + suffix)->build(gpuDevice, uploadCmd);
		shown = value;
	};

	showNumber(m_percent, m_shown.percent, m_summary.percent, "%");
	showNumber(m_tierCounts[0], m_shown.platinum, m_summary.platinum, "");
	showNumber(m_tierCounts[1], m_shown.gold, m_summary.gold, "");
	showNumber(m_tierCounts[2], m_shown.silver, m_summary.silver, "");
	showNumber(m_tierCounts[3], m_shown.bronze, m_summary.bronze, "");

	// The bar is a plain rectangle, so it follows without a texture. No list (total 0) is an empty bar.
	const float fraction = m_summary.total > 0 ? std::clamp(static_cast<float>(m_summary.earned) / static_cast<float>(m_summary.total), 0.0f, 1.0f) : 0.0f;
	m_barFill->setSize(barWidth * fraction, barHeight);
	m_barFill->setVisible(fraction > 0.0f);
}


void TrophyWidget::layoutChildren() {
	m_barTrack->setPosition(x + barX, y + barY);
	m_barFill->setPosition(x + barX, y + barY);

	m_headerIcon->setPosition(x + headerIconX, y + headerIconY);
	m_title->setPosition(x + titleX, y + titleCenterY - m_title->getHeight() / 2.0f);
	m_subtitle->setPosition(x + subtitleX, y + subtitleCenterY - m_subtitle->getHeight() / 2.0f);
	m_percent->setPosition(x + percentRight - m_percent->getWidth(), y + percentCenterY - m_percent->getHeight() / 2.0f);

	for (int index = 0; index < 4; ++index) {
		const float left = x + tierIconLeft + static_cast<float>(index) * tierPitch;
		m_tierIcons[index]->setPosition(left, y + tierIconTop);
		m_tierCounts[index]->setPosition(left + countOffsetX, y + countCenterY - m_tierCounts[index]->getHeight() / 2.0f);
	}
}
