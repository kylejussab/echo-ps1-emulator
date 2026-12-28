#include "ui/tiles/CircleIconTile.h"
#include <algorithm>

static constexpr float ringAlpha = 0.4f;
static constexpr float selectFadeSeconds = 0.12f;


void CircleIconTile::build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) {
	IconTile::build(gpuDevice, uploadCmd);

	// A square with a corner radius of half its size is a circle
	cornerRadius = std::min(width, height) / 2.0f;
}


void CircleIconTile::update(float deltaSeconds) {
	// Focus is the base class's flag, which the focus manager sets
	const float target = focused ? 1.0f : 0.0f;
	const float step = deltaSeconds / selectFadeSeconds;
	m_selectedAmount = (m_selectedAmount < target) ? std::min(m_selectedAmount + step, target) : std::max(m_selectedAmount - step, target);

	applyColors();
}


bool CircleIconTile::isAnimating() const {
	return m_selectedAmount != (focused ? 1.0f : 0.0f);
}


void CircleIconTile::Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth, float designHeight) const {
	// The ring is a second, empty circle behind the tile. Tile can't leave a gap between its fill and its border, so it is its own shape.
	if (m_selectedAmount > 0.0f) {
		const float reach = m_ringGap + m_ringWidth;
		const float diameter = width + 2.0f * reach;

		Tile ring(x - reach, y - reach, diameter, diameter, SDL_FColor{ 0.0f, 0.0f, 0.0f, 0.0f });
		ring.setCornerRadius(diameter / 2.0f)->setBorder(m_ringWidth)->setBorderColor(SDL_FColor{ 1.0f, 1.0f, 1.0f, ringAlpha * m_selectedAmount });
		ring.setDrawOpacity(drawOpacity);
		ring.Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);
	}

	if (m_ringOnly) return;

	// Tile::Draw gives every focused tile a white border on its edge. This tile has its own focus look (the fill and the ring), and that border would pop in at full strength while the fill is still fading in. So the flag is lowered for the draw only.
	// Draw is const, hence the non-const view of this tile. The flag is put back straight after, so isFocused() stays truthful.
	CircleIconTile* self = const_cast<CircleIconTile*>(this);
	const bool wasFocused = focused;
	self->focused = false;

	IconTile::Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);

	self->focused = wasFocused;
}

void CircleIconTile::snapToFocus() {
	m_selectedAmount = focused ? 1.0f : 0.0f;
	applyColors();
}


// Idle: clear circle, white icon. Focused: white circle, black icon.
void CircleIconTile::applyColors() {
	const float iconShade = 1.0f - m_selectedAmount;
	setBackgroundColor(SDL_FColor{ 1.0f, 1.0f, 1.0f, m_selectedAmount });
	setIconColor(SDL_FColor{ iconShade, iconShade, iconShade, 1.0f });
}
