#pragma once

#include "ui/tiles/IconTile.h"

// An IconTile that is a circle. While it is focused the circle fills white, the icon turns black, and a ring
// appears a little outside it. All of that eases in and out, so the owner only has to call setFocused() and update().
class CircleIconTile : public IconTile {
public:
	using IconTile::IconTile;

	// The ring's gap (clear space between it and the circle) and its thickness, in design units. Defaults to 2 and 2.
	// The circle's own size comes from setIconSize() and setPadding(), like any IconTile.
	CircleIconTile* setRing(float gap, float width) { m_ringGap = gap; m_ringWidth = width; return this; }

	// Rounds the corners all the way once the icon's size (and so the tile's) is known
	void build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) override;

	void update(float deltaSeconds) override;

	// Jumps straight to the focused or idle look, with no easing. For when an owner reopens and shouldn't show last time's highlight.
	void snapToFocus();

	// The highlight is still easing on or off
	bool isAnimating() const override;

	// 0 when idle, 1 when focused, and in between while it eases. For things that should fade along with it, like a label.
	float selectedAmount() const { return m_selectedAmount; }

	// Draws only the ring, not the circle or the icon. For when something else is drawn over the circle (the Switcher's box art), so the icon can't show through while that fades.
	void setRingOnly(bool ringOnly) { m_ringOnly = ringOnly; }

	
	void Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth = 1920.0f, float designHeight = 1080.0f) const override;

private:
	float m_selectedAmount = 0.0f; // 0 = idle, 1 = focused
	bool m_ringOnly = false;
	float m_ringGap = 4.0f;
	float m_ringWidth = 2.0f;

	void applyColors();
};
