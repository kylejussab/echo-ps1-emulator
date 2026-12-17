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

// A card that can expand shows the PS button's icon on its right, the size and place of the big icon on the left, and the text gets that much less room
static constexpr const char* expandIconPath = "icons/playstationButton.svg";
static constexpr SDL_FColor expandIconColor{ 1.0f, 1.0f, 1.0f, 1.0f };
static constexpr float expandableExtraWidth = 0.0f;  // added to the width of a card that can expand, to make up for the icon. Raise it if the text gets cut off too soon.

// The "you can expand this" pulse: the PS button's icon shrinks and grows a little, and a ring around it does the opposite
static constexpr float pulseSeconds = 1.8f;            // one full cycle
static constexpr float pulseFadeSeconds = 0.20f;       // how long the pulse takes to ease in or out
static constexpr float expandIconPulseAmount = 0.06f;  // the icon's size changes by this much each way
static constexpr float expandRingDiameter = 44.0f;     // the ring at rest
static constexpr float expandRingEndDiameter = 76.0f;      // how big the ring gets before it has faded away
static constexpr float expandRingFadeInFraction = 0.10f;   // the first part of the ripple, where the ring fades in so it doesn't pop into existence
static constexpr float expandRingBorderWidth = 2.0f;
static constexpr float expandRingOpacity = 0.3f;
static constexpr SDL_FColor expandRingColor{ 1.0f, 1.0f, 1.0f, 1.0f };
static constexpr float twoPi = 6.28318530718f;

// The expanded card: the buttons open below the text. The selected one is a white pill with dark text.
static constexpr float expandSeconds = 0.20f;
static constexpr float buttonRowHeight = 60.0f;      // the space each button takes
static constexpr float buttonPillHeight = 48.0f;     // the pill, centered in its row. Its ends are half circles: the corner radius is half this.
static constexpr float buttonPillWidth = 380.0f;     // every pill is this wide, centered in the card.
static constexpr float buttonBottomPadding = 14.0f;  // under the last button's row
static constexpr int buttonFontSize = 22;
static constexpr SDL_FColor buttonPillColor{ 1.0f, 1.0f, 1.0f, 1.0f };
static constexpr SDL_FColor buttonTextColor{ 1.0f, 1.0f, 1.0f, 1.0f };               // a button that isn't selected
static constexpr SDL_FColor buttonSelectedTextColor = layout::panelColor; // on the white pill: the card's own dark color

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

	const bool canExpand = !notification.buttons.empty();
	card.width = cardWidth + (canExpand ? expandableExtraWidth : 0.0f);

	card.background = std::make_unique<Tile>(0.0f, 0.0f, card.width, cardHeight, layout::panelColor);
	card.background->setCornerRadius(layout::tileCornerRadius)->setBorder(cardBorderWidth)->setBorderColor(cardBorderColor);

	const bool hasIcon = !notification.imagePath.empty() || !notification.iconPath.empty();

	// The text column is what is left between the big icon on the left (if there is one) and the PS button's icon on the right (if there is one)
	float columnWidth = card.width - 2.0f * horizontalPadding;
	if (hasIcon) columnWidth -= iconSize + iconTextGap;
	if (canExpand) columnWidth -= iconSize + iconTextGap;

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

	// The PS button: the same size as the big icon, on the other side of the card
	if (canExpand) {
		card.expandIcon = std::make_unique<IconTile>(0.0f, 0.0f, m_renderer.textPipeline(), m_renderer.sampler());
		card.expandIcon->setSvg(expandIconPath)->setIconSize(iconSize, iconSize);
		card.expandIcon->setBackgroundColor(transparentColor);
		card.expandIcon->setIconColor(expandIconColor);
		card.expandRing = std::make_unique<Tile>(0.0f, 0.0f, expandRingDiameter, expandRingDiameter, transparentColor);
		card.expandRing->setCornerRadius(expandRingDiameter / 2.0f)->setBorder(expandRingBorderWidth)->setBorderColor(expandRingColor);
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

	// The buttons are made now and rasterized with the rest, so expanding costs nothing
	for (NotificationButton& button : notification.buttons) {
		ButtonView view;
		view.onPress = std::move(button.onPress);

		view.pill = std::make_unique<Tile>(0.0f, 0.0f, buttonPillWidth, buttonPillHeight, buttonPillColor);
		view.pill->setCornerRadius(buttonPillHeight / 2.0f);

		const float labelMaxWidth = buttonPillWidth - buttonPillHeight; // a pill's ends are curved: keep the text off them
		view.label = std::make_unique<TextTile>(0.0f, 0.0f, m_renderer.textPipeline(), m_renderer.sampler());
		view.label->setText(button.label)->setFont(layout::fontSemiBold, buttonFontSize)->setMaxWidth(labelMaxWidth);
		view.label->setBackgroundColor(transparentColor);

		card.buttons.push_back(std::move(view));
	}

	// The first button is already selected when the card opens
	if (!card.buttons.empty()) applyButtonLook(card);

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

		if (card.expandIcon) {
			card.expandIcon->setRasterScale(m_rasterScale);
			card.expandIcon->build(gpuDevice, uploadCommandBuffer);
		}

		if (card.subheadingIcon) {
			card.subheadingIcon->setRasterScale(m_rasterScale);
			card.subheadingIcon->build(gpuDevice, uploadCommandBuffer);
		}

		card.heading->setRasterScale(m_rasterScale);
		card.heading->build(gpuDevice, uploadCommandBuffer);

		card.subheading->setRasterScale(m_rasterScale);
		card.subheading->build(gpuDevice, uploadCommandBuffer);

		for (ButtonView& button : card.buttons) {
			button.label->setRasterScale(m_rasterScale);
			button.label->build(gpuDevice, uploadCommandBuffer);
		}
	});
}


// One card enters at a time, so a burst of notifications comes in one after another instead of all on top of each other.
// Nothing enters while a card is expanded.
bool NotificationCenter::canPromote() const {
	if (m_pending.empty() || m_cards.size() >= maxVisible || isExpanded()) return false;

	for (const Card& card : m_cards) {
		if (card.phase == Phase::Entering) return false;
	}
	return true;
}


float NotificationCenter::extraHeightOf(const Card& card) const {
	if (card.buttons.empty()) return 0.0f;
	return static_cast<float>(card.buttons.size()) * buttonRowHeight + buttonBottomPadding;
}


float NotificationCenter::heightOf(const Card& card) const {
	return cardHeight + smoothstep(card.expansion) * extraHeightOf(card);
}


void NotificationCenter::update(float deltaSeconds) {
	const Uint64 nowNanoseconds = SDL_GetTicksNS();
	const bool expandedNow = isExpanded();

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
				// While a card is expanded the clock is stopped: nothing leaves
				if (!expandedNow && nowNanoseconds >= card.leaveAtNanoseconds) card.phase = Phase::Leaving;
				break;

			case Phase::Leaving:
				card.shown = std::max(card.shown - deltaSeconds / leaveSeconds, 0.0f);
				break;
		}

		// A card opens up towards its target, and closes again towards 0
		const float expandStep = deltaSeconds / expandSeconds;
		if (card.expansion < card.expandTarget) card.expansion = std::min(card.expansion + expandStep, card.expandTarget);
		else if (card.expansion > card.expandTarget) card.expansion = std::max(card.expansion - expandStep, card.expandTarget);

		// The PS button pulses while its card is showing and nothing is expanded. Otherwise the pulse eases out to rest and the clock stands still.
		if (card.expandIcon) {
			const bool wantsPulse = card.phase == Phase::Showing && !expandedNow;
			const float weightStep = deltaSeconds / pulseFadeSeconds;
			card.pulseWeight = wantsPulse ? std::min(card.pulseWeight + weightStep, 1.0f) : std::max(card.pulseWeight - weightStep, 0.0f);
			if (card.pulseWeight > 0.0f) card.pulseTime = std::fmod(card.pulseTime + deltaSeconds, pulseSeconds);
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

	// Each card sits below the one above it, whatever height that one has right now (an expanded card is taller)
	const float blend = 1.0f - std::exp(-moveRate * deltaSeconds);
	float nextTop = topMargin;
	for (Card& card : m_cards) {
		card.targetY = nextTop;
		nextTop += heightOf(card) + cardGap;

		card.currentY += (card.targetY - card.currentY) * blend;
		if (std::abs(card.targetY - card.currentY) < snapDistance) card.currentY = card.targetY;

		applyVisuals(card);
	}
}


// Position and fade, from how far in the card is and where it is gliding to
void NotificationCenter::applyVisuals(Card& card) const {
	const float visibility = smoothstep(card.shown);
	const float expandVisibility = smoothstep(card.expansion);
	const float cardX = Renderer::designWidth - rightMargin - card.width + (1.0f - visibility) * slideDistance;

	card.background->setPosition(cardX, card.currentY)->setSize(card.width, heightOf(card));

	const float iconX = cardX + horizontalPadding;
	float columnX = iconX;
	if (card.icon) {
		card.icon->setPosition(iconX, card.currentY + (cardHeight - iconSize) / 2.0f);
		columnX += iconSize + iconTextGap;
	}

	// The text keeps its place in the top of the card, which is the height of a plain card, however far the card has opened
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

	// The PS button sits at the right edge, centered on the top of the card like the big icon is on the left, and stays there as the card opens
	if (card.expandIcon) {
		const float centerX = cardX + card.width - horizontalPadding - iconSize / 2.0f;
		const float centerY = card.currentY + cardHeight / 2.0f;
		const float pulse = std::sin(card.pulseTime / pulseSeconds * twoPi) * card.pulseWeight; // -1 to 1, 0 at rest

		const float drawnIconSize = iconSize * (1.0f + expandIconPulseAmount * pulse);
		card.expandIcon->setIconSize(drawnIconSize, drawnIconSize);
		card.expandIcon->setPosition(centerX - drawnIconSize / 2.0f, centerY - drawnIconSize / 2.0f);

		const float rippleProgress = card.pulseTime / pulseSeconds; // 0 to 1, then it starts over
		const float ringReach = 1.0f - (1.0f - rippleProgress) * (1.0f - rippleProgress); // moves out quickly, then slows down
		const float ringDiameter = expandRingDiameter + (expandRingEndDiameter - expandRingDiameter) * ringReach;
		const float ringFade = (1.0f - rippleProgress) * std::min(rippleProgress / expandRingFadeInFraction, 1.0f);

		card.expandRing->setSize(ringDiameter, ringDiameter);
		card.expandRing->setCornerRadius(ringDiameter / 2.0f);
		card.expandRing->setPosition(centerX - ringDiameter / 2.0f, centerY - ringDiameter / 2.0f);
		card.expandRing->setDrawOpacity(visibility * card.pulseWeight * expandRingOpacity * ringFade);
	}

	const float subheadingTop = blockTop + headingRowHeight + headingSubheadingGap;
	float subheadingTextX = columnX;
	if (card.subheadingIcon) {
		card.subheadingIcon->setPosition(columnX, subheadingTop + (subheadingRowHeight - subheadingIconSize) / 2.0f);
		subheadingTextX += subheadingIconSize + subheadingIconGap;
	}
	card.subheading->setPosition(subheadingTextX, subheadingTop + (subheadingRowHeight - card.subheading->getHeight()) / 2.0f);

	// The buttons, one under the other, below the top of the card
	const float buttonsTop = card.currentY + cardHeight;
	const float buttonOpacity = visibility * expandVisibility;
	for (size_t index = 0; index < card.buttons.size(); ++index) {
		ButtonView& button = card.buttons[index];

		const float rowTop = buttonsTop + static_cast<float>(index) * buttonRowHeight;
		const float pillX = cardX + (card.width - buttonPillWidth) / 2.0f;
		const float pillTop = rowTop + (buttonRowHeight - buttonPillHeight) / 2.0f;
		const float pillWidth = buttonPillWidth;

		button.pill->setPosition(pillX, pillTop);
		button.pill->setDrawOpacity(buttonOpacity);

		// The label is centered on the pill
		button.label->setPosition(pillX + (pillWidth - button.label->getWidth()) / 2.0f, pillTop + (buttonPillHeight - button.label->getHeight()) / 2.0f);
		button.label->setOpacity(buttonOpacity);
	}

	card.background->setDrawOpacity(visibility);
	if (card.icon) card.icon->setDrawOpacity(visibility);
	if (card.headingIcon) card.headingIcon->setDrawOpacity(visibility);
	if (card.expandIcon) card.expandIcon->setDrawOpacity(visibility);
	if (card.subheadingIcon) card.subheadingIcon->setDrawOpacity(visibility * subheadingOpacity);
	card.heading->setOpacity(visibility); // the texts keep their own opacity: they ignore the tile draw opacity
	card.subheading->setOpacity(visibility * subheadingOpacity);
}


void NotificationCenter::applyButtonLook(Card& card) const {
	for (size_t index = 0; index < card.buttons.size(); ++index) {
		const bool selected = static_cast<int>(index) == card.selectedButton;
		card.buttons[index].label->setTextColor(selected ? buttonSelectedTextColor : buttonTextColor);
	}
}


void NotificationCenter::draw(Renderer::Frame& frame) {
	for (Card& card : m_cards) {
		frame.draw(*card.background);
		if (card.icon) frame.draw(*card.icon);
		if (card.headingIcon) frame.draw(*card.headingIcon);
		if (card.expandRing && card.pulseWeight > 0.0f) frame.draw(*card.expandRing);
		if (card.expandIcon) frame.draw(*card.expandIcon);
		if (card.subheadingIcon) frame.draw(*card.subheadingIcon);
		frame.draw(*card.heading);
		frame.draw(*card.subheading);

		if (card.expansion > 0.0f) {
			for (size_t index = 0; index < card.buttons.size(); ++index) {
				ButtonView& button = card.buttons[index];
				if (static_cast<int>(index) == card.selectedButton) frame.draw(*button.pill);
				frame.draw(*button.label);
			}
		}
	}
}


bool NotificationCenter::isAnimating() const {
	const bool expandedNow = isExpanded();

	for (const Card& card : m_cards) {
		if (card.phase != Phase::Showing || card.currentY != card.targetY || card.expansion != card.expandTarget) return true;

		// A card that can expand keeps pulsing while it is showing, and needs frames until the pulse has eased out
		if (card.expandIcon && (!expandedNow || card.pulseWeight > 0.0f)) return true;
	}
	return false;
}


float NotificationCenter::secondsUntilWake() const {
	if (isExpanded()) return std::numeric_limits<float>::infinity(); // the clock is stopped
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


bool NotificationCenter::isExpanded() const {
	for (const Card& card : m_cards) {
		if (card.expandTarget > 0.5f) return true;
	}
	return false;
}


NotificationCenter::Card* NotificationCenter::expandedCard() {
	for (Card& card : m_cards) {
		if (card.expandTarget > 0.5f) return &card;
	}
	return nullptr;
}


bool NotificationCenter::expand() {
	if (isExpanded()) return false;

	// The cards are listed newest first, so this is the newest one with buttons. A card still sliding in or leaving can't be expanded.
	for (Card& card : m_cards) {
		if (card.buttons.empty() || card.phase != Phase::Showing) continue;

		card.expandTarget = 1.0f;

		m_expandedAtNanoseconds = SDL_GetTicksNS();
		if (m_onExpandedChanged) m_onExpandedChanged(true);
		return true;
	}
	return false;
}


void NotificationCenter::collapse() {
	Card* card = expandedCard();
	if (!card) return;

	card->expandTarget = 0.0f;
	card->phase = Phase::Leaving; // backing out, or picking a button, dismisses the card

	// The time spent expanded doesn't count against the cards that stayed on screen
	const Uint64 heldNanoseconds = SDL_GetTicksNS() - m_expandedAtNanoseconds;
	for (Card& other : m_cards) {
		if (other.phase == Phase::Showing) other.leaveAtNanoseconds += heldNanoseconds;
	}

	if (m_onExpandedChanged) m_onExpandedChanged(false);
}


bool NotificationCenter::handleNav(NavInput nav) {
	Card* card = expandedCard();
	if (!card) return false;

	const int lastButton = static_cast<int>(card->buttons.size()) - 1;

	switch (nav) {
		case NavInput::Up:
		case NavInput::Down: {
			const int previous = card->selectedButton;
			card->selectedButton = std::clamp(previous + (nav == NavInput::Down ? 1 : -1), 0, lastButton);

			// The label colors follow the selection, and the colors are part of the rasterized text
			if (card->selectedButton != previous) {
				applyButtonLook(*card);
				buildCard(*card);
			}
			break;
		}

		case NavInput::Select: {
			// The button runs first, while the game is still stopped, and then the card goes (which lets the game carry on)
			const std::function<void()> action = card->buttons[card->selectedButton].onPress;
			if (action) action();
			collapse();
			break;
		}

		case NavInput::Back:
			collapse();
			break;

		default:
			break; // everything else is locked out while a card is expanded
	}
	return true;
}
