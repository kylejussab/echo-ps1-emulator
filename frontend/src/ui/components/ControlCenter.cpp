#include "ui/components/ControlCenter.h"
#include <algorithm>
#include <string>

// How the screen is dressed while the control center is up
static constexpr float dimAlpha = 0.35f;     // the whole screen darkens a little
static constexpr float barHeight = 320.0f;   // design units, so it scales with the window like everything else
static constexpr float barMaxAlpha = 0.92f;  // how black the very bottom gets

static constexpr float fadeInSeconds = 0.18f;
static constexpr float fadeOutSeconds = 0.12f;

// The icon row, in design units
static constexpr float iconDiameter = 56.0f;      // the circle
static constexpr float iconSize = 32.0f;          // the picture inside it
static constexpr float iconGap = 64.0f;           // between circles
static constexpr float iconBottomMargin = 50.0f;  // screen edge to the bottom of the circles
static constexpr float labelGap = 14.0f;          // circle to its label
static constexpr float borderWidth = 2.0f;
static constexpr float borderGap = 2.0f;          // clear space between the white circle and its border
static constexpr float ringReach = borderGap + borderWidth; // how far the border sticks out past the circle
static constexpr float selectFadeSeconds = 0.12f;

// The number on the Memory Card icon
static constexpr float badgeDiameter = 26.0f;
static constexpr float badgeBorderWidth = 0.0f;
static constexpr int badgeFontSize = 16;
static constexpr SDL_FColor badgeFillColor{ 0.0f, 0.0f, 0.0f, 1.0f };
static constexpr SDL_FColor badgeBorderColor{ 1.0f, 1.0f, 1.0f, 1.0f };
static constexpr float diagonal = 0.7071f; // cos of 45 degrees: the badge sits on the icon circle's edge, up and to the right

// The dot on the Controller icon
static constexpr float dotDiameter = 8.0f;
static constexpr SDL_FColor dotColor{ 0.30f, 0.80f, 0.40f, 1.0f };  // green

// The icon files are relative to the app's base path, like the menus' icons
struct ItemInfo { ControlCenterItem item; const char* label; const char* icon; };
static const ItemInfo itemInfos[] = {
	{ ControlCenterItem::Home,           "Home",            "icons/home.svg" },
	{ ControlCenterItem::Switcher,       "Switcher",        "icons/switcher.svg" },
	{ ControlCenterItem::DiscChanger,    "Disc Changer",    "icons/disc.svg" },
	{ ControlCenterItem::PostProcessing, "Post Processing", "icons/postprocessing.svg" },
	{ ControlCenterItem::MemoryCard,     "Memory Card",     "icons/memorycard.svg" },
	{ ControlCenterItem::Sound,          "Sound",           "icons/sound.svg" },
	{ ControlCenterItem::Controls,       "Controls",        "icons/controls.svg" },
	{ ControlCenterItem::Controller,     "Controller",      "icons/accessories.svg" },
	{ ControlCenterItem::Media,          "Media",           "icons/media.svg" },
	{ ControlCenterItem::Trophies,       "Trophies",        "icons/trophy.svg" },
	{ ControlCenterItem::Power,          "Power",           "icons/power.svg" },
};

static float smoothstep(float t) { return t * t * (3.0f - 2.0f * t); }

ControlCenter::ControlCenter() : m_dim(0.0f, 0.0f, Renderer::designWidth, Renderer::designHeight, SDL_FColor{ 0.0f, 0.0f, 0.0f, dimAlpha }), m_barExtension(0.0f, 0.0f, 0.0f, 0.0f, SDL_FColor{ 0.0f, 0.0f, 0.0f, barMaxAlpha }) {
	applyVisuals();
}


void ControlCenter::createEntries(SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler) {
	const float padding = (iconDiameter - iconSize) / 2.0f;

	for (const ItemInfo& info : itemInfos) {
		Entry entry;
		entry.item = info.item;
		entry.visible = (info.item != ControlCenterItem::DiscChanger && info.item != ControlCenterItem::MemoryCard && info.item != ControlCenterItem::Controller && info.item != ControlCenterItem::Controls);

		// The tile rounds itself into a circle, and draws its own white fill and ring while it is focused
		entry.icon = std::make_unique<CircleIconTile>(0.0f, 0.0f, textPipeline, sampler);
		entry.icon->setSvg(info.icon)->setIconSize(iconSize, iconSize);
		entry.icon->setPadding(padding, padding, padding, padding)
			->setBackgroundColor(SDL_FColor{ 1.0f, 1.0f, 1.0f, 0.0f });

		// Tiles default to light grey, so the label needs its background switched off
		entry.label = std::make_unique<TextTile>(0.0f, 0.0f, textPipeline, sampler);
		entry.label->setText(info.label)->setFont(m_fontPath, m_fontSize);
		entry.label->setBackgroundColor(SDL_FColor{ 0.0f, 0.0f, 0.0f, 0.0f });
		entry.label->setOpacity(0.0f);

		m_entries.push_back(std::move(entry));
	}

	m_selected = firstVisibleIndex();
}


void ControlCenter::createCardBadge(SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler) {
	m_cardBadge = std::make_unique<Tile>(0.0f, 0.0f, badgeDiameter, badgeDiameter, badgeFillColor);
	m_cardBadge->setCornerRadius(badgeDiameter / 2.0f)->setBorder(badgeBorderWidth)->setBorderColor(badgeBorderColor);

	for (int index = 0; index < 2; ++index) {
		m_cardNumbers[index] = std::make_unique<TextTile>(0.0f, 0.0f, textPipeline, sampler);
		m_cardNumbers[index]->setText(std::to_string(index + 1))->setFont(m_fontPath, badgeFontSize);
		m_cardNumbers[index]->setBackgroundColor(SDL_FColor{ 0.0f, 0.0f, 0.0f, 0.0f });
		m_cardNumbers[index]->setOpacity(0.0f);
	}
}


// On the icon circle's edge at the top right, with the number centered in it
void ControlCenter::placeCardBadge(float iconX, float iconTop) {
	if (!m_cardBadge) return;

	const float radius = iconDiameter / 2.0f;
	const float badgeX = iconX + radius + radius * diagonal - badgeDiameter / 2.0f;
	const float badgeY = iconTop + radius - radius * diagonal - badgeDiameter / 2.0f;
	m_cardBadge->setPosition(badgeX, badgeY);

	for (std::unique_ptr<TextTile>& number : m_cardNumbers) {
		number->setPosition(badgeX + (badgeDiameter - number->getWidth()) / 2.0f, badgeY + (badgeDiameter - number->getHeight()) / 2.0f);
	}
}


void ControlCenter::createControllerDot() {
	m_controllerDot = std::make_unique<Tile>(0.0f, 0.0f, dotDiameter, dotDiameter, dotColor);
	m_controllerDot->setCornerRadius(dotDiameter / 2.0f)->setBorder(0.0f);
}


// On the icon circle's edge at the top right, the same spot as the memory card's badge
void ControlCenter::placeControllerDot(float iconX, float iconTop) {
	if (!m_controllerDot) return;

	const float radius = iconDiameter / 2.0f;
	m_controllerDot->setPosition(iconX + radius + radius * diagonal - dotDiameter / 2.0f, iconTop + radius - radius * diagonal - dotDiameter / 2.0f);
}


void ControlCenter::build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd, SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler) {
	if (!m_bar) {
		m_bar = std::make_unique<GradientTile>(0.0f, Renderer::designHeight - barHeight, Renderer::designWidth, barHeight, textPipeline, sampler);
		m_bar->setGradient(SDL_FColor{ 0.0f, 0.0f, 0.0f, 1.0f }, 0.0f, barMaxAlpha);
	}
	m_bar->build(gpuDevice, uploadCmd); // the gradient doesn't depend on the scale, but this is cheap

	if (m_entries.empty()) createEntries(textPipeline, sampler);
	if (!m_cardBadge) createCardBadge(textPipeline, sampler);
	if (!m_controllerDot) createControllerDot();


	for (Entry& entry : m_entries) {
		entry.icon->setRasterScale(m_rasterScale);
		entry.icon->build(gpuDevice, uploadCmd);

		entry.label->setRasterScale(m_rasterScale);
		entry.label->build(gpuDevice, uploadCmd);
	}

	for (std::unique_ptr<TextTile>& number : m_cardNumbers) {
		number->setRasterScale(m_rasterScale);
		number->build(gpuDevice, uploadCmd);
	}

	// Label widths are only known now, and they can change a little with the scale
	layout();
	applyVisuals();
}


void ControlCenter::release() {
	m_entries.clear();
	m_bar.reset();
	m_switcherArt.reset();
	m_cardBadge.reset();
	m_controllerDot.reset();
	for (std::unique_ptr<TextTile>& number : m_cardNumbers) number.reset();
}


// The visible icons form one row, centred on the screen. Each label is centred above its icon.
void ControlCenter::layout() {
	int count = 0;
	for (const Entry& entry : m_entries) if (entry.visible) ++count;
	if (count == 0) return;

	const float rowWidth = count * iconDiameter + (count - 1) * iconGap;
	const float iconTop = Renderer::designHeight - iconBottomMargin - iconDiameter;

	float x = (Renderer::designWidth - rowWidth) / 2.0f;
	for (Entry& entry : m_entries) {
		if (!entry.visible) continue;

		entry.icon->setPosition(x, iconTop);
		if (m_switcherArt && entry.item == ControlCenterItem::Switcher) m_switcherArt->setPosition(x, iconTop);
		if (entry.item == ControlCenterItem::MemoryCard) placeCardBadge(x, iconTop);
		if (entry.item == ControlCenterItem::Controller) placeControllerDot(x, iconTop);

		const float centerX = x + iconDiameter / 2.0f;
		entry.label->setPosition(centerX - entry.label->getWidth() / 2.0f, iconTop - labelGap - entry.label->getHeight());

		x += iconDiameter + iconGap;
	}
}


int ControlCenter::firstVisibleIndex() const {
	for (int index = 0; index < static_cast<int>(m_entries.size()); ++index) {
		if (m_entries[index].visible) return index;
	}
	return 0;
}


void ControlCenter::setSwitcherArt(const GameInfo& game, SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) {
	m_switcherArt.reset();

	// A circle the size of the icon, so it covers the icon's own fill and picture. The ring the icon draws around itself stays visible.
	auto art = std::make_unique<GameTile>(0.0f, 0.0f, iconDiameter, iconDiameter, game);
	art->setBoxArt(m_rectanglePipeline, m_imagePipeline, m_boxArtSampler);
	art->setCornerRadius(iconDiameter / 2.0f);
	art->build(gpuDevice, uploadCmd);

	// No art in the game's folder (or it wouldn't load): keep the plain switcher icon
	if (!art->hasBoxArt()) return;

	m_switcherArt = std::move(art);

	layout();
	applyVisuals();
}


void ControlCenter::clearSwitcherArt() {
	m_switcherArt.reset();
}


float ControlCenter::selectedIconCenterX() const {
	return m_entries[m_selected].icon->getX() + iconDiameter / 2.0f;
}


float ControlCenter::selectedLabelTop() const {
	return m_entries[m_selected].label->getY();
}


void ControlCenter::setItemVisible(ControlCenterItem item, bool visible) {
	for (Entry& entry : m_entries) {
		if (entry.item == item) entry.visible = visible;
	}

	if (!m_entries.empty() && !m_entries[m_selected].visible) m_selected = firstVisibleIndex();
	layout();
}


void ControlCenter::setDiscChangerVisible(bool visible) {
	setItemVisible(ControlCenterItem::DiscChanger, visible);
}


void ControlCenter::setMemoryCardVisible(bool visible) {
	setItemVisible(ControlCenterItem::MemoryCard, visible);
}


void ControlCenter::setControllerVisible(bool visible) {
	setItemVisible(ControlCenterItem::Controller, visible);
}


void ControlCenter::setControlsVisible(bool visible) {
	setItemVisible(ControlCenterItem::Controls, visible);
}


void ControlCenter::setMemoryCardNumber(int number) {
	m_cardNumber = (number == 2) ? 2 : 1;
	applyVisuals();
}


void ControlCenter::open() {
	// Every time it opens it starts on the left most icon, with no leftover highlight from last time
	m_selected = firstVisibleIndex();
	for (int index = 0; index < static_cast<int>(m_entries.size()); ++index) {
		m_entries[index].icon->setFocused(index == m_selected);
		m_entries[index].icon->snapToFocus();
	}

	m_open = true;
}


void ControlCenter::close(bool immediate) {
	m_open = false;
	if (immediate) {
		m_progress = 0.0f;
		applyVisuals();
	}
}


void ControlCenter::moveSelection(int step) {
	if (m_entries.empty() || step == 0) return;

	// Hidden icons are skipped. Running off either end leaves the selection where it was.
	const int direction = step > 0 ? 1 : -1;
	int next = m_selected + direction;
	while (next >= 0 && next < static_cast<int>(m_entries.size()) && !m_entries[next].visible) next += direction;

	if (next < 0 || next >= static_cast<int>(m_entries.size())) return;
	m_selected = next;
}


void ControlCenter::update(float deltaSeconds) {
	if (!m_open && m_progress <= 0.0f) return;

	const float target = m_open ? 1.0f : 0.0f;
	if (m_progress != target) {
		const float step = deltaSeconds / (m_open ? fadeInSeconds : fadeOutSeconds);
		m_progress = (m_progress < target) ? std::min(m_progress + step, target) : std::max(m_progress - step, target);
	}

	// The highlight eases onto the selected icon and off the one that was left. The tiles do the easing themselves.
	for (int index = 0; index < static_cast<int>(m_entries.size()); ++index) {
		m_entries[index].icon->setFocused(index == m_selected);
		m_entries[index].icon->update(deltaSeconds);
	}

	applyVisuals();
}


bool ControlCenter::isAnimating() const {
	// Closed and gone: update() does nothing, so nothing can be moving. (Asking the icons anyway could report a half-finished
	// highlight that nothing will ever finish.)
	if (!m_open && m_progress <= 0.0f) return false;

	// Fading in or out
	if (m_open ? m_progress != 1.0f : m_progress > 0.0f) return true;

	// The highlight easing onto the selected icon and off the one that was left.
	// m_switcherArt is deliberately not asked: it is never updated, so it never settles.
	for (const Entry& entry : m_entries) {
		if (entry.icon->isAnimating()) return true;
	}
	return false;
}


// Idle: clear circle, white icon, faint border. Selected: white circle, black icon, solid border. Everything in between while it fades.
void ControlCenter::applyVisuals() {
	const float shown = smoothstep(m_progress);

	m_dim.setDrawOpacity(shown);
	m_barExtension.setDrawOpacity(shown);
	if (m_bar) m_bar->setDrawOpacity(shown);
	if (m_switcherArt) m_switcherArt->setDrawOpacity(shown);

	// Only the number that is current is shown
	if (m_cardBadge) {
		m_cardBadge->setDrawOpacity(shown);
		for (int index = 0; index < 2; ++index) m_cardNumbers[index]->setOpacity(index == m_cardNumber - 1 ? shown : 0.0f);
	}

	if (m_controllerDot) m_controllerDot->setDrawOpacity(shown);

	for (Entry& entry : m_entries) {
		entry.icon->setRingOnly(m_switcherArt && entry.item == ControlCenterItem::Switcher);
		entry.icon->setDrawOpacity(shown); // the tile draws its fill and ring too, so this fades all of it

		// A label's opacity is its own (it ignores the tile draw opacity), so the overall fade is folded in here
		entry.label->setOpacity(entry.icon->selectedAmount() * shown);
	}
}


void ControlCenter::draw(Renderer::Frame& frame) {
	if (m_progress <= 0.0f) return;

	// The dim and the bar cover the whole window, bars included. The icons and labels stay in the 16:9 area, which sits in the middle of it.
	const float windowWidth = frame.windowWidth();
	const float windowHeight = frame.windowHeight();
	const float offsetY = (windowHeight - Renderer::designHeight) / 2.0f; // the size of one bar at the top or bottom, 0 when there are none

	m_dim.setPosition(0.0f, 0.0f)->setSize(windowWidth, windowHeight);
	frame.drawInWindow(m_dim);

	// The gradient keeps its place and height relative to the icons: it ends where the 16:9 area ends, and a solid strip of the colour it
	// ends on carries on down to the bottom of the window.
	if (m_bar) {
		m_bar->setPosition(0.0f, offsetY + Renderer::designHeight - barHeight)->setSize(windowWidth, barHeight);
		frame.drawInWindow(*m_bar);
	}
	if (offsetY > 0.0f) {
		m_barExtension.setPosition(0.0f, offsetY + Renderer::designHeight - 1.0f)->setSize(windowWidth, offsetY + 1.0f);
		frame.drawInWindow(m_barExtension);
	}

	for (Entry& entry : m_entries) {
		if (!entry.visible) continue;
		frame.draw(*entry.icon);
		if (m_switcherArt && entry.item == ControlCenterItem::Switcher) frame.draw(*m_switcherArt);
		if (m_cardBadge && entry.item == ControlCenterItem::MemoryCard) {
			frame.draw(*m_cardBadge);
			frame.draw(*m_cardNumbers[m_cardNumber - 1]);
		}
		if (m_controllerDot && m_controllerDotOn && entry.item == ControlCenterItem::Controller) frame.draw(*m_controllerDot);
		frame.draw(*entry.label);
	}
}
