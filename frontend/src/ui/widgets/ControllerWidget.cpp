#include "ui/widgets/ControllerWidget.h"
#include "ui/tiles/IconTile.h"
#include "ui/tiles/TextTile.h"
#include <algorithm>
#include <string>
#include "ui/tiles/RingTile.h"

namespace {

constexpr float ringDiameter  = 116.0f;
constexpr float ringThickness = 8.0f;
constexpr float ringOffsetX   = 22.0f;   // (160 - 116) / 2
constexpr float ringOffsetY   = 22.0f;

constexpr SDL_FColor ringTrackColor    = { 0.63f, 0.63f, 0.63f, 1.0f };
constexpr SDL_FColor ringColorGood = { 0.30f, 0.80f, 0.40f, 1.0f };  // green
constexpr SDL_FColor ringColorMid  = { 0.97f, 0.77f, 0.27f, 1.0f };  // the orange from the mockup
constexpr SDL_FColor ringColorLow  = { 0.93f, 0.28f, 0.25f, 1.0f };  // red

constexpr int ringGoodFromPercent = 67;   // this and above is green
constexpr int ringMidFromPercent  = 34;   // this and above is orange, below it is red


constexpr float normalPollSeconds = 2.0f;
constexpr float fastPollSeconds   = 0.25f;

// The ring sweeps up from empty when it first appears. While it sweeps, refresh() runs every frame.
constexpr float ringSweepSeconds = 1.4f;
constexpr float animFrameSeconds = 1.0f / 60.0f;

constexpr const char* controllerSvg  = "icons/controller.svg";
constexpr const char* playerFont     = "fonts/GoogleSans-SemiBold.ttf";
constexpr const char* noneSvg = "icons/none.svg";
constexpr float noneIconSize  = 54.0f;
constexpr float noneIconOffsetX = 53.0f;
constexpr float noneIconOffsetY = 53.3f;


constexpr int playerFontSize = 12;

constexpr float controllerIconWidth  = 30.0f;
constexpr float controllerIconHeight = 30.0f;

// Each battery state is its own icon, drawn at the same spot. The icons are square, so one size covers both width and height.
constexpr float batterySize = 16.0f;

// The order here is the index into Slot::batteryIcons
enum BatteryIcon { BatteryFull, BatteryHalf, BatteryLow, BatteryCharging, BatteryIconCount };

constexpr const char* batterySvgs[BatteryIconCount] = {
	"icons/batteryfull.svg",
	"icons/batteryhalf.svg",
	"icons/batterylow.svg",
	"icons/batterycharging.svg",
};

// Top left of each element, measured from the widget's top left corner (design units)
constexpr float playerNumberOffsetX   = 78.0f;
constexpr float playerNumberOffsetY   = 48.0f;
constexpr float batteryOffsetX        = 72.0f;
constexpr float batteryOffsetY        = 97.0f;
constexpr float controllerIconOffsetX = 65.0f;
constexpr float controllerIconOffsetY = 63.0f;


constexpr SDL_FColor transparent = { 0.0f, 0.0f, 0.0f, 0.0f };
constexpr SDL_FColor white       = { 1.0f, 1.0f, 1.0f, 1.0f };

BatteryIcon batteryIconForPercent(int percent) {
	if (percent >= 67) return BatteryFull;
	if (percent >= 34) return BatteryHalf;
	return BatteryLow;
}

SDL_FColor ringColorForPercent(int percent) {
	if (percent >= ringGoodFromPercent) return ringColorGood;
	if (percent >= ringMidFromPercent)  return ringColorMid;
	return ringColorLow;
}

float easeOutCubic(float t) {
	const float inv = 1.0f - t;
	return 1.0f - inv * inv * inv;
}

} // namespace


ControllerWidget::ControllerWidget(float x_, float y_, float width_, float height_, SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler) : WidgetTile(x_, y_, width_, height_, rectanglePipeline), m_textPipeline(textPipeline), m_sampler(sampler), m_slotWidth(width_){
	setInteractable(false);

	// Only shows with zero controllers, when Dashboard has the widget hidden anyway
	m_noneIcon = makeIcon(noneSvg, noneIconSize, noneIconSize);
}


// Child tiles default to an opaque grey background, so every one of them is made transparent
IconTile* ControllerWidget::makeIcon(const char* svg, float w, float h) {
	IconTile* icon = addChild<IconTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
	icon->setSvg(svg)->setIconSize(w, h)->setIconColor(white);
	icon->setBackgroundColor(transparent)->setInteractable(false);
	return icon;
}


// Creates the children for one more controller. Called from refresh(), so it can build what it makes.
void ControllerWidget::addSlot(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) {
	Slot slot;

	// Added back to front, so the ring sits behind the rest
	slot.ring = addChild<RingTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
	slot.ring->setRingSize(ringDiameter, ringThickness)->setTrackColor(ringTrackColor)->setProgressColor(ringColorGood);
	slot.ring->setInteractable(false);

	slot.controllerIcon = makeIcon(controllerSvg, controllerIconWidth, controllerIconHeight);

	// One icon per battery state, only one is visible at a time. Only the charging one is green.
	for (int i = 0; i < BatteryIconCount; ++i) slot.batteryIcons[i] = makeIcon(batterySvgs[i], batterySize, batterySize);
	slot.batteryIcons[BatteryCharging]->setIconColor(ringColorGood);

	slot.playerNumber = addChild<TextTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
	slot.playerNumber->setFont(playerFont, playerFontSize);
	slot.playerNumber->setBackgroundColor(transparent)->setInteractable(false);

	// The icons never change, so they are built once here. The ring and number build when they get their values.
	slot.controllerIcon->build(gpuDevice, uploadCmd);
	for (IconTile* icon : slot.batteryIcons) icon->build(gpuDevice, uploadCmd);

	m_slots.push_back(slot);
}


ControllerWidget* ControllerWidget::setStatusSource(std::function<std::vector<ControllerStatus>()> source) {
	m_source = std::move(source);
	m_nextPollTicks = 0; // poll the new source on the next refresh
	requestUpdate();
	return this;
}


void ControllerWidget::refresh(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) {
	const Uint64 now = SDL_GetTicks();

	// While a ring is sweeping, refresh runs every frame, so the source is only asked when a poll is due.
	// m_shown holds the last result in between.
	const bool polling = now >= m_nextPollTicks;
	if (polling) m_shown = m_source ? m_source() : std::vector<ControllerStatus>{};

	const std::vector<ControllerStatus>& statuses = m_shown;
	const int count = static_cast<int>(statuses.size());

	// One slot's width per controller. With none, a single slot's width is kept.
	if (polling) setSize(m_slotWidth * static_cast<float>(std::max(count, 1)), height);

	while (m_slots.size() < statuses.size()) addSlot(gpuDevice, uploadCmd);

	bool waitingForBattery = false;
	bool sweeping = false;

	for (size_t i = 0; i < m_slots.size(); ++i) {
		Slot& slot = m_slots[i];

		// Slots past the connected count are hidden, not destroyed, so they are ready if a controller returns
		if (i >= statuses.size()) {
			slot.ring->setVisible(false);
			slot.ringShown = false;
			slot.ringSweeping = false;
			slot.controllerIcon->setVisible(false);
			for (IconTile* icon : slot.batteryIcons) icon->setVisible(false);
			slot.playerNumber->setVisible(false);
			continue;
		}

		const ControllerStatus& status = statuses[i];
		slot.controllerIcon->setVisible(true);

		// The number is a texture, so it is only re-rasterized when it changes
		if (slot.shownNumber != status.playerNumber) {
			slot.playerNumber->setText(std::to_string(status.playerNumber))->build(gpuDevice, uploadCmd);
			slot.shownNumber = status.playerNumber;
		}
		slot.playerNumber->setVisible(true);

		const bool hasPercent = status.batteryPercent >= 0;

		// Charging wins over the level. -1 means no battery icon at all.
		int shownBattery = -1;
		if (status.charging)    shownBattery = BatteryCharging;
		else if (hasPercent)    shownBattery = batteryIconForPercent(status.batteryPercent);

		for (int b = 0; b < BatteryIconCount; ++b) slot.batteryIcons[b]->setVisible(b == shownBattery);

		slot.ring->setVisible(hasPercent);
		if (hasPercent) {
			// The sweep only plays when the ring first appears (controller connected, or its battery level first known).
			// After that the ring just jumps to new values.
			if (!slot.ringShown) {
				slot.ringShown = true;
				slot.ringSweeping = true;
				slot.ringSweepStart = now;
			}

			float progress = status.batteryPercent / 100.0f;
			if (slot.ringSweeping) {
				const float elapsed = static_cast<float>(now - slot.ringSweepStart) / 1000.0f;
				const float t = std::min(elapsed / ringSweepSeconds, 1.0f);
				progress *= easeOutCubic(t);

				if (t >= 1.0f) slot.ringSweeping = false;
				else sweeping = true;
			}

			// The colour is the final one from the first frame, so it doesn't change on the way up
			slot.ring->setProgress(progress)
			         ->setProgressColor(ringColorForPercent(status.batteryPercent))
			         ->build(gpuDevice, uploadCmd);
		}
		else {
			waitingForBattery = true;
			slot.ringShown = false; // so the sweep plays when the level arrives
			slot.ringSweeping = false;
		}
	}

	m_noneIcon->setVisible(count == 0);

	const float pollSeconds = waitingForBattery ? fastPollSeconds : normalPollSeconds;
	if (polling) m_nextPollTicks = now + static_cast<Uint64>(pollSeconds * 1000.0f);

	setUpdateInterval(sweeping ? animFrameSeconds : pollSeconds);
}


void ControllerWidget::layoutChildren() {
	m_noneIcon->setPosition(x + noneIconOffsetX, y + noneIconOffsetY);

	// Each slot is the same layout shifted right by one slot width
	for (size_t i = 0; i < m_slots.size(); ++i) {
		Slot& slot = m_slots[i];
		const float left = x + static_cast<float>(i) * m_slotWidth;

		slot.ring->setPosition(left + ringOffsetX, y + ringOffsetY);
		slot.playerNumber->setPosition(left + playerNumberOffsetX, y + playerNumberOffsetY);

		// All four battery icons share one spot
		for (IconTile* icon : slot.batteryIcons) icon->setPosition(left + batteryOffsetX, y + batteryOffsetY);

		slot.controllerIcon->setPosition(left + controllerIconOffsetX, y + controllerIconOffsetY);
	}
}