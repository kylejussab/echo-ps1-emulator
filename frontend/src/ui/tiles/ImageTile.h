#pragma once

#include <string>
#include "ui/tiles/Tile.h"

// A picture from a file, drawn through the image pipeline (the one box art uses), so its colors are kept and its corners can be rounded.
// IconTile is for shapes that take a tint. This is for pictures.
class ImageTile : public Tile {
public:
	ImageTile(float x, float y, float width, float height, SDL_GPUGraphicsPipeline* imagePipeline, SDL_GPUSampler* sampler);
	~ImageTile() override;

	ImageTile* setImage(const std::string& imagePath); // an absolute path, PNG or the like

	void build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) override;

	void Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth = 1920.0f, float designHeight = 1080.0f) const override;

private:
	void releaseTexture();

	std::string m_imagePath;

	SDL_GPUTexture* m_texture = nullptr;
	SDL_GPUGraphicsPipeline* m_pipeline;
	SDL_GPUSampler* m_sampler;
	SDL_GPUDevice* m_device = nullptr;
};