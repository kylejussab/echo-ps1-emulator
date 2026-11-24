#include "ui/tiles/SaveIconTile.h"
#include "gfx/GPUTexture.h"

namespace {
	constexpr int iconPixels = 16;
	constexpr float frameSeconds = 0.33f; // how long each frame of the animation shows. Tune by eye.
}


SaveIconTile::SaveIconTile(float x, float y, SDL_GPUGraphicsPipeline* imagePipeline, SDL_GPUSampler* pixelSampler)
	: Tile(x, y, 48.0f, 48.0f, SDL_FColor{ 1.0f, 1.0f, 1.0f, 1.0f }), m_pipeline(imagePipeline), m_sampler(pixelSampler) {}


SaveIconTile::~SaveIconTile() {
	releaseTextures();
}


void SaveIconTile::releaseTextures() {
	if (m_device) {
		for (SDL_GPUTexture* texture : m_textures) SDL_ReleaseGPUTexture(m_device, texture);
	}
	m_textures.clear();
}


SaveIconTile* SaveIconTile::setIcon(const std::array<uint16_t, 16>& palette, const std::vector<Frame>& frames) {
	releaseTextures();
	m_palette = palette;
	m_frames = frames;
	m_currentFrame = 0;
	m_nextFrameNs = 0;
	return this;
}


SaveIconTile* SaveIconTile::setIconSize(float iconWidth, float iconHeight) {
	width = iconWidth;
	height = iconHeight;
	return this;
}


SaveIconTile* SaveIconTile::setTransparentPixelColor(SDL_FColor fillColor) {
	m_fillRed = static_cast<uint8_t>(fillColor.r * 255.0f + 0.5f);
	m_fillGreen = static_cast<uint8_t>(fillColor.g * 255.0f + 0.5f);
	m_fillBlue = static_cast<uint8_t>(fillColor.b * 255.0f + 0.5f);
	return this;
}


void SaveIconTile::build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) {
	// The icon is uploaded at its own 16x16 size and scaled by the GPU, so it doesn't change with the window size and only has to be built once
	if (m_frames.empty() || !m_textures.empty()) return;

	m_device = gpuDevice;

	for (const Frame& frame : m_frames) {
		SDL_Surface* surface = SDL_CreateSurface(iconPixels, iconPixels, SDL_PIXELFORMAT_RGBA32);
		if (!surface) break;

		for (int pixelY = 0; pixelY < iconPixels; ++pixelY) {
			uint8_t* row = static_cast<uint8_t*>(surface->pixels) + pixelY * surface->pitch;

			for (int pixelX = 0; pixelX < iconPixels; ++pixelX) {
				// Two pixels per byte, the left one in the low nibble
				const uint8_t packed = frame[pixelY * (iconPixels / 2) + pixelX / 2];
				const int paletteIndex = (pixelX & 1) ? (packed >> 4) : (packed & 0x0F);

				// 15 bit colour: red in bits 0-4, green in 5-9, blue in 10-14. A colour of 0 is transparent.
				const uint16_t paletteColor = m_palette[paletteIndex];
				uint8_t* pixel = row + pixelX * 4;

				if (paletteColor == 0) {
					pixel[0] = m_fillRed;
					pixel[1] = m_fillGreen;
					pixel[2] = m_fillBlue;
				}
				else {
					const int red = paletteColor & 0x1F;
					const int green = (paletteColor >> 5) & 0x1F;
					const int blue = (paletteColor >> 10) & 0x1F;
					pixel[0] = static_cast<uint8_t>((red << 3) | (red >> 2));
					pixel[1] = static_cast<uint8_t>((green << 3) | (green >> 2));
					pixel[2] = static_cast<uint8_t>((blue << 3) | (blue >> 2));
				}
				pixel[3] = 255;
			}
		}

		SDL_GPUTexture* texture = createTextureFromSurface(gpuDevice, uploadCmd, surface);
		SDL_DestroySurface(surface);
		if (!texture) break;
		m_textures.push_back(texture);
	}

	if (m_currentFrame >= static_cast<int>(m_textures.size())) m_currentFrame = 0;
}


void SaveIconTile::update(float) {
	if (m_textures.size() < 2) return;

	// On the wall clock, not on frame times: the app only draws a frame when something changes, so between flips there are no frames to count
	const Uint64 now = SDL_GetTicksNS();
	const Uint64 frameNs = static_cast<Uint64>(frameSeconds * 1.0e9f);

	if (m_nextFrameNs == 0) {
		m_nextFrameNs = now + frameNs; // the clock starts now
		return;
	}
	if (now < m_nextFrameNs) return;

	m_currentFrame = (m_currentFrame + 1) % static_cast<int>(m_textures.size());

	m_nextFrameNs += frameNs;
	if (m_nextFrameNs <= now) m_nextFrameNs = now + frameNs; // it fell behind (the menu was closed for a while): don't catch up
}


float SaveIconTile::secondsUntilWake() const {
	if (m_textures.size() < 2) return std::numeric_limits<float>::infinity(); // one picture: nothing to flip

	if (m_nextFrameNs == 0) return 0.0f; // it needs one frame to start its clock

	const Uint64 now = SDL_GetTicksNS();
	return m_nextFrameNs > now ? static_cast<float>(m_nextFrameNs - now) / 1.0e9f : 0.0f;
}


void SaveIconTile::Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth, float designHeight) const {
	if (m_textures.empty() || !m_pipeline || !m_sampler) return;

	// The same way GameTile draws its box art: the image pipeline, the texture bound, then the tile's own rectangle
	SDL_BindGPUGraphicsPipeline(renderPass, m_pipeline);

	SDL_GPUTextureSamplerBinding samplerBinding{};
	samplerBinding.texture = m_textures[m_currentFrame];
	samplerBinding.sampler = m_sampler;
	SDL_BindGPUFragmentSamplers(renderPass, 0, &samplerBinding, 1);

	Tile::Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);
}
