#pragma once

#include <SDL3/SDL.h>
#include "gfx/PictureSettings.h"

class Renderer;

// A test card for the picture screen, drawn through the same game pipeline (and so the same shader) as the game, so what the sliders do to it
// is what they do to the game. The card is painted in code: color bars, a grey ramp, skin tones, and near-black and near-white steps, which
// are the parts where brightness, contrast and gamma are easiest to judge.
class PicturePreview {
public:
	explicit PicturePreview(Renderer& renderer) : m_renderer(renderer) {}
	~PicturePreview() { release(); }
	PicturePreview(const PicturePreview&) = delete;
	PicturePreview& operator=(const PicturePreview&) = delete;

	// Paints the card and uploads it. The Renderer must be initialized, and this can't run inside a render pass. Safe to call again.
	bool build();

	// Frees the texture. Has to run before the Renderer shuts down. Safe to call twice.
	void release();

	// The sliders the card is drawn with
	void setPicture(const PictureSettings& picture) { m_picture = picture; }

	// Draws the card in a rectangle given in design units (see Renderer::designWidth). Called through Renderer::Frame::draw(PicturePreview&, ...).
	void draw(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, float x, float y, float width, float height);

private:
	Renderer& m_renderer;
	SDL_GPUTexture* m_texture = nullptr;
	PictureSettings m_picture;
};
