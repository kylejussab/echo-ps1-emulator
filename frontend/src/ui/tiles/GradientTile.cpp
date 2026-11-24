#include "ui/tiles/GradientTile.h"
#include "gfx/GPUTexture.h"
#include <algorithm>
#include <cmath>
#include <iostream>

static constexpr int rampRows = 256; // one row per alpha step the 8-bit texture can hold anyway


GradientTile::GradientTile(float x, float y, float width, float height, SDL_GPUGraphicsPipeline* pipeline, SDL_GPUSampler* sampler)
	: Tile(x, y, width, height, SDL_FColor{ 0.0f, 0.0f, 0.0f, 0.0f }), m_pipeline(pipeline), m_sampler(sampler) {}


GradientTile::~GradientTile() {
	releaseTexture();
}


void GradientTile::releaseTexture() {
	if (m_texture && m_device) {
		SDL_ReleaseGPUTexture(m_device, m_texture);
	}
	m_texture = nullptr;
}


GradientTile* GradientTile::setGradient(SDL_FColor gradientColor, float topAlpha, float bottomAlpha) {
	m_gradientColor = gradientColor;
	m_topAlpha = topAlpha;
	m_bottomAlpha = bottomAlpha;
	return this;
}


void GradientTile::build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) {
	// Safe to call build() more than once without leaking the old texture
	releaseTexture();

	SDL_Surface* surface = SDL_CreateSurface(1, rampRows, SDL_PIXELFORMAT_RGBA32);
	if (!surface) {
		std::cout << "Could not create the gradient surface: " << SDL_GetError() << std::endl;
		return;
	}

	// White with a varying alpha. The colour comes from the tint at draw time, the same way it does for text.
	Uint8* pixels = static_cast<Uint8*>(surface->pixels);
	for (int row = 0; row < rampRows; ++row) {
		const float t = (static_cast<float>(row) + 0.5f) / rampRows;
		const float eased = t * t * (3.0f - 2.0f * t);
		const float alpha = std::clamp(m_topAlpha + (m_bottomAlpha - m_topAlpha) * eased, 0.0f, 1.0f);

		Uint8* pixel = pixels + static_cast<size_t>(row) * surface->pitch;
		pixel[0] = pixel[1] = pixel[2] = 255;
		pixel[3] = static_cast<Uint8>(std::lround(alpha * 255.0f));
	}

	SDL_GPUTexture* texture = createTextureFromSurface(gpuDevice, uploadCmd, surface);
	SDL_DestroySurface(surface);
	if (!texture) return;

	m_device = gpuDevice;
	m_texture = texture;
}


void GradientTile::Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth, float designHeight) const {
	(void)pixelsPerUnit;
	if (!m_texture || !m_pipeline || !m_sampler || drawOpacity <= 0.0f) return;

	SDL_BindGPUGraphicsPipeline(renderPass, m_pipeline);

	SDL_GPUTextureSamplerBinding samplerBinding{};
	samplerBinding.texture = m_texture;
	samplerBinding.sampler = m_sampler;
	SDL_BindGPUFragmentSamplers(renderPass, 0, &samplerBinding, 1);

	struct TintUniforms { float tint[4]; float opacity; float pad[3]; };
	TintUniforms fragUniforms{ { m_gradientColor.r, m_gradientColor.g, m_gradientColor.b, m_gradientColor.a }, drawOpacity, {} };
	SDL_PushGPUFragmentUniformData(cmdBuffer, 0, &fragUniforms, sizeof(fragUniforms));

	struct TextureUniforms { float x, y, w, h, viewportW, viewportH; };
	TextureUniforms uniforms{ x, y, width, height, designWidth, designHeight };
	SDL_PushGPUVertexUniformData(cmdBuffer, 0, &uniforms, sizeof(uniforms));

	SDL_DrawGPUPrimitives(renderPass, 6, 1, 0, 0);
}
