#pragma once

#include "ui/tiles/Tile.h"

// A rectangle that fades from one alpha to another, top to bottom, in a single colour.
// The ramp is baked into a tiny texture (1 pixel wide) that the GPU stretches over the tile, so it costs one draw
// and stays smooth at any window size. It goes through the same pipeline and shader as text and icons.
class GradientTile : public Tile {
public:
	GradientTile(float x, float y, float width, float height, SDL_GPUGraphicsPipeline* pipeline, SDL_GPUSampler* sampler);
	~GradientTile() override;

	// Call before build(). The ramp eases in and out, so it has no hard start or end.
	GradientTile* setGradient(SDL_FColor gradientColor, float topAlpha, float bottomAlpha);

	void build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) override;

	void Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth = 1920.0f, float designHeight = 1080.0f) const override;

private:
	void releaseTexture();

	SDL_FColor m_gradientColor = { 0.0f, 0.0f, 0.0f, 1.0f };
	float m_topAlpha = 0.0f;
	float m_bottomAlpha = 1.0f;

	SDL_GPUTexture* m_texture = nullptr;
	SDL_GPUGraphicsPipeline* m_pipeline;
	SDL_GPUSampler* m_sampler;
	SDL_GPUDevice* m_device = nullptr;
};
