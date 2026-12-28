#include "ui/tiles/ImageTile.h"
#include "gfx/GPUTexture.h"
#include <SDL3_image/SDL_image.h>
#include <iostream>

ImageTile::ImageTile(float x, float y, float width, float height, SDL_GPUGraphicsPipeline* imagePipeline, SDL_GPUSampler* sampler)
	: Tile(x, y, width, height), m_pipeline(imagePipeline), m_sampler(sampler) {}

ImageTile::~ImageTile() {
	releaseTexture();
}

void ImageTile::releaseTexture() {
	if (m_texture && m_device) {
		SDL_ReleaseGPUTexture(m_device, m_texture);
	}
	m_texture = nullptr;
}

ImageTile* ImageTile::setImage(const std::string& imagePath) { m_imagePath = imagePath; return this; }

void ImageTile::build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) {
	if (m_imagePath.empty()) return;

	// Safe to call build() more than once without leaking the old texture
	releaseTexture();

	SDL_Surface* loadedSurface = IMG_Load(m_imagePath.c_str());
	if (!loadedSurface) {
		std::cout << "Failed to load image " << m_imagePath << ": " << SDL_GetError() << std::endl;
		return;
	}

	SDL_Surface* surface = SDL_ConvertSurface(loadedSurface, SDL_PIXELFORMAT_RGBA32);
	SDL_DestroySurface(loadedSurface);
	if (!surface) {
		std::cout << "SDL_ConvertSurface failed: " << SDL_GetError() << std::endl;
		return;
	}

	SDL_GPUTexture* texture = createTextureFromSurface(gpuDevice, uploadCmd, surface);
	SDL_DestroySurface(surface);
	if (!texture) return;

	m_device = gpuDevice;
	m_texture = texture;
}

void ImageTile::Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth, float designHeight) const {
	if (!m_texture || !m_pipeline || !m_sampler) return;

	SDL_BindGPUGraphicsPipeline(renderPass, m_pipeline);

	SDL_GPUTextureSamplerBinding samplerBinding{};
	samplerBinding.texture = m_texture;
	samplerBinding.sampler = m_sampler;
	SDL_BindGPUFragmentSamplers(renderPass, 0, &samplerBinding, 1);

	// The picture fills the tile's rounded rectangle
	Tile::Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);
}