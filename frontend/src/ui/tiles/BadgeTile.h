#pragma once

#include "ui/tiles/Tile.h"
#include <string>

// A picture from a file on disk (an achievement's badge) filling the tile. Draws nothing until a picture has loaded, so whatever is
// behind it stays visible. Loads through the image pipeline, the way GameTile draws box art.
class BadgeTile : public Tile {
public:
	BadgeTile(float x, float y, float size, SDL_GPUGraphicsPipeline* imagePipeline, SDL_GPUSampler* sampler);
	~BadgeTile() override;

	BadgeTile(const BadgeTile&) = delete;
	BadgeTile& operator=(const BadgeTile&) = delete;

	// The picture to show (a .png). Takes effect at the next build(). Empty means none yet.
	BadgeTile* setImagePath(const std::string& path);

	// True once a picture has loaded. Only meaningful after build().
	bool hasImage() const { return m_texture != nullptr; }

	// Loads the picture when the path is new. The picture doesn't depend on the window's scale, so a build for a resize does nothing.
	void build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) override;

	void Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth = 1920.0f, float designHeight = 1080.0f) const override;

private:
	void releaseTexture();

	std::string m_path;
	std::string m_loadedPath; // the path that was last tried, so a picture that won't load isn't tried on every build

	SDL_GPUTexture* m_texture = nullptr;
	SDL_GPUDevice* m_device = nullptr;
	SDL_GPUGraphicsPipeline* m_pipeline;
	SDL_GPUSampler* m_sampler;
};
