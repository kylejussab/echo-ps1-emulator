#pragma once

#include "ui/tiles/Tile.h"
#include <array>
#include <cstdint>
#include <vector>

// A memory card save icon: 16x16 pixels at 4 bits each, a 16 colour palette, and up to 3 frames that play in a loop.
// Drawn the way a game tile draws its box art: the image pipeline with the texture bound, then the tile's own rectangle.
class SaveIconTile : public Tile {
public:
	using Frame = std::array<uint8_t, 128>;

	SaveIconTile(float x, float y, SDL_GPUGraphicsPipeline* imagePipeline, SDL_GPUSampler* pixelSampler);
	~SaveIconTile() override;

	// Call these before build()
	SaveIconTile* setIcon(const std::array<uint16_t, 16>& palette, const std::vector<Frame>& frames);
	SaveIconTile* setIconSize(float iconWidth, float iconHeight); // in design units

	// What transparent pixels (palette colour 0) are filled with. Should be the colour behind the icon.
	SaveIconTile* setTransparentPixelColor(SDL_FColor fillColor);

	void build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) override;
	void update(float deltaSeconds) override;
	float secondsUntilWake() const override; // when the icon flips to its next frame
	void Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth = 1920.0f, float designHeight = 1080.0f) const override;

private:
	void releaseTextures();

	std::array<uint16_t, 16> m_palette{};
	std::vector<Frame> m_frames;
	uint8_t m_fillRed = 0;
	uint8_t m_fillGreen = 0;
	uint8_t m_fillBlue = 0;

	std::vector<SDL_GPUTexture*> m_textures; // one per frame
	int m_currentFrame = 0;
	Uint64 m_nextFrameNs = 0; // when the icon flips to its next frame, by the wall clock. 0 until it has been updated.

	SDL_GPUGraphicsPipeline* m_pipeline;
	SDL_GPUSampler* m_sampler;
	SDL_GPUDevice* m_device = nullptr;
};
