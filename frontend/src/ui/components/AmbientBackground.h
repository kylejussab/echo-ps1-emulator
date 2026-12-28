#pragma once

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include "gfx/Renderer.h"
#include "ui/tiles/Tile.h"

// A soft, slow background of four glowing orbs drifting around a dark base. It is what shows where there is no game picture behind the UI:
// the Collection tab, the trophy screens, and Recently Played when the featured game has no background image.
// Draw it first, with Frame::drawInWindow(), like GameBackground: it fills the whole window and has no idea what aspect ratio that is.
//
// It is cheap: four textured quads, and the four textures (a 256x256 radial gradient each) are baked once, when this is created.
class AmbientBackground : public Tile {
public:
	static constexpr int orbCount = 4;

	// The orbs move slowly, so they don't need every frame. This is how often the frame scheduler should wake up for them (see secondsUntilWake()).
	static constexpr float framesPerSecond = 30.0f;

	AmbientBackground(SDL_GPUDevice* device, SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* imagePipeline, SDL_GPUSampler* sampler);
	~AmbientBackground() override;

	// 0 is hidden, 1 is fully shown. While it is 0 nothing is drawn and the orbs stand still.
	void setVisibility(float visibility) { m_visibility = visibility; }

	// The whole window in design units (Renderer::windowSizeInDesignUnits()). Call it every frame, it only does work when the size changes.
	void setWindowSize(float width, float height);

	void update(float deltaSeconds) override;
	void Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth = 1920.0f, float designHeight = 1080.0f) const override;

	// Counts down to the next frame the orbs need, like the widgets' clock does. 0 when it is due, never when it is hidden.
	float secondsUntilWake() const override {
		if (m_visibility <= 0.0f) return std::numeric_limits<float>::infinity();
		if (m_lastUpdateNs == 0) return 0.0f;
		const float since = static_cast<float>(SDL_GetTicksNS() - m_lastUpdateNs) / static_cast<float>(SDL_NS_PER_SECOND);
		return std::max(0.0f, 1.0f / framesPerSecond - since);
	}

private:
	void layout();

	SDL_GPUDevice* m_device;
	SDL_GPUGraphicsPipeline* m_rectanglePipeline;
	SDL_GPUGraphicsPipeline* m_imagePipeline;
	SDL_GPUSampler* m_sampler;

	std::array<SDL_GPUTexture*, orbCount> m_textures{};
	std::array<std::unique_ptr<Tile>, orbCount> m_orbs;

	double m_time = 0.0;       // seconds of orb time, which only runs while it is showing
	float m_visibility = 1.0f;

	float m_windowWidth = Renderer::designWidth;
	float m_windowHeight = Renderer::designHeight;
	float m_scale = 1.0f;      // how big the window is compared to the 1920x1080 the orbs were designed for
	Uint64 m_lastUpdateNs = 0; // wall clock: the orbs keep real time whatever deltaSeconds the app hands out
};
