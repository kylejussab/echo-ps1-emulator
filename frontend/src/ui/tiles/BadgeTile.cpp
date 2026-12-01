#include "ui/tiles/BadgeTile.h"
#include <SDL3_image/SDL_image.h>
#include <iostream>

BadgeTile::BadgeTile(float x_, float y_, float size, SDL_GPUGraphicsPipeline* imagePipeline, SDL_GPUSampler* sampler)
	: Tile(x_, y_, size, size, SDL_FColor{ 1.0f, 1.0f, 1.0f, 1.0f }), m_pipeline(imagePipeline), m_sampler(sampler) {}


BadgeTile::~BadgeTile() {
	releaseTexture();
}


void BadgeTile::releaseTexture() {
	if (m_texture && m_device) SDL_ReleaseGPUTexture(m_device, m_texture);
	m_texture = nullptr;
}


BadgeTile* BadgeTile::setImagePath(const std::string& path) {
	m_path = path;
	return this;
}


void BadgeTile::build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) {
	if (m_path.empty() || m_path == m_loadedPath) return;
	m_loadedPath = m_path;
	releaseTexture();

	SDL_Surface* loadedSurface = IMG_Load(m_path.c_str());
	if (!loadedSurface) {
		std::cout << "Failed to load badge " << m_path << ": " << SDL_GetError() << std::endl;
		return;
	}

	SDL_Surface* surface = SDL_ConvertSurface(loadedSurface, SDL_PIXELFORMAT_RGBA32);
	SDL_DestroySurface(loadedSurface);
	if (!surface) return;

	SDL_GPUTextureCreateInfo textureInfo{};
	textureInfo.type = SDL_GPU_TEXTURETYPE_2D;
	textureInfo.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
	textureInfo.width = surface->w;
	textureInfo.height = surface->h;
	textureInfo.layer_count_or_depth = 1;
	textureInfo.num_levels = 1;
	textureInfo.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;

	SDL_GPUTexture* texture = SDL_CreateGPUTexture(gpuDevice, &textureInfo);
	if (!texture) {
		std::cout << "SDL_CreateGPUTexture failed for badge: " << SDL_GetError() << std::endl;
		SDL_DestroySurface(surface);
		return;
	}

	SDL_GPUTransferBufferCreateInfo transferInfo{};
	transferInfo.size = surface->pitch * surface->h;
	transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;

	SDL_GPUTransferBuffer* transferBuffer = SDL_CreateGPUTransferBuffer(gpuDevice, &transferInfo);
	void* mapped = transferBuffer ? SDL_MapGPUTransferBuffer(gpuDevice, transferBuffer, false) : nullptr;
	if (!mapped) {
		std::cout << "Failed to map transfer buffer for badge: " << SDL_GetError() << std::endl;
		if (transferBuffer) SDL_ReleaseGPUTransferBuffer(gpuDevice, transferBuffer);
		SDL_ReleaseGPUTexture(gpuDevice, texture);
		SDL_DestroySurface(surface);
		return;
	}
	SDL_memcpy(mapped, surface->pixels, transferInfo.size);
	SDL_UnmapGPUTransferBuffer(gpuDevice, transferBuffer);

	SDL_GPUTextureTransferInfo copySource{};
	copySource.transfer_buffer = transferBuffer;
	copySource.pixels_per_row = surface->pitch / 4;
	copySource.rows_per_layer = surface->h;

	SDL_GPUTextureRegion copyDestination{};
	copyDestination.texture = texture;
	copyDestination.w = surface->w;
	copyDestination.h = surface->h;
	copyDestination.d = 1;

	SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(uploadCmd);
	SDL_UploadToGPUTexture(copyPass, &copySource, &copyDestination, false);
	SDL_EndGPUCopyPass(copyPass);

	SDL_ReleaseGPUTransferBuffer(gpuDevice, transferBuffer);
	SDL_DestroySurface(surface);

	m_device = gpuDevice;
	m_texture = texture;
}


void BadgeTile::Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth, float designHeight) const {
	if (!m_texture || !m_pipeline || !m_sampler) return;

	SDL_BindGPUGraphicsPipeline(renderPass, m_pipeline);

	SDL_GPUTextureSamplerBinding samplerBinding{};
	samplerBinding.texture = m_texture;
	samplerBinding.sampler = m_sampler;
	SDL_BindGPUFragmentSamplers(renderPass, 0, &samplerBinding, 1);

	// The tile's rectangle, drawn by the image pipeline: the same way GameTile puts its box art on screen
	Tile::Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);
}
