#include "ui/components/AmbientBackground.h"
#include "gfx/GPUTexture.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace {

// One orb, as in the p5 mockup. Positions are fractions of the window; amplitudes and radii are in design units (1920x1080).
struct OrbConfig {
	Uint8 r, g, b;
	float maxAlpha;
	float baseX, baseY;
	float radius;
	float ampX, ampY;
	float freqX, freqY;
	float phaseX, phaseY;
	float breathSpeed;
};

constexpr OrbConfig orbConfigs[AmbientBackground::orbCount] = {
	// Large warm ivory-white anchor (top-left)
	{ 255, 244, 222, 0.16f, 0.28f, 0.30f, 654.0f, 115.0f, 80.0f, 0.19f, 0.14f, 0.2f, 1.1f, 0.22f },
	// Primary warm gold glow (right)
	{ 230, 185, 105, 0.22f, 0.72f, 0.38f, 482.0f, 105.0f, 90.0f, 0.16f, 0.21f, 2.0f, 0.7f, 0.26f },
	// Deep amber/champagne undertow (bottom-left)
	{ 210, 158, 82, 0.18f, 0.35f, 0.78f, 534.0f, 120.0f, 75.0f, 0.14f, 0.18f, 3.9f, 2.6f, 0.20f },
	// Soft cool-silver counterbalance so it doesn't turn muddy yellow
	{ 205, 215, 232, 0.12f, 0.65f, 0.75f, 474.0f, 95.0f, 85.0f, 0.22f, 0.15f, 1.1f, 4.2f, 0.24f },
};

constexpr SDL_FColor baseColor{ 15.0f / 255.0f, 15.0f / 255.0f, 18.0f / 255.0f, 1.0f }; // slightly lifted obsidian
constexpr SDL_FColor white{ 1.0f, 1.0f, 1.0f, 1.0f };

constexpr float timeScale = 2.0f;        // the mockup's speed: 1 is slow, 2 is what it was tuned at
constexpr float breathAmount = 0.07f;
constexpr float maxStepSeconds = 0.1f;   // a long pause between frames must not make the orbs jump

constexpr float designArea = 1920.0f * 1080.0f;

constexpr int orbTextureSize = 512;

constexpr float falloffSharpness = 5.0f;
const float falloffEdge = std::exp(-falloffSharpness);

// xorshift32, so the texture is identical on every run
struct Noise {
	uint32_t state;
	explicit Noise(uint32_t seed) : state(seed) {}
	float next() { // 0 to 1
		state ^= state << 13;
		state ^= state >> 17;
		state ^= state << 5;
		return static_cast<float>(state >> 8) * (1.0f / 16777216.0f);
	}
};

// A Gaussian, lifted so it reaches exactly 0 at the edge. Smooth all the way, so there are no rings where the old gradient's stops were.
float falloff(float distance) {
	return (std::exp(-falloffSharpness * distance * distance) - falloffEdge) / (1.0f - falloffEdge);
}


// A round glow: the orb's colour all over, fading out towards the edge by its alpha. Straight (not premultiplied) alpha, like the box art.
SDL_GPUTexture* bakeOrbTexture(SDL_GPUDevice* device, const OrbConfig& orb, uint32_t seed) {
	SDL_Surface* surface = SDL_CreateSurface(orbTextureSize, orbTextureSize, SDL_PIXELFORMAT_RGBA32);
	if (!surface) return nullptr;

	Noise noise(0x9E3779B9u + seed * 7919u);

	const float half = static_cast<float>(orbTextureSize) * 0.5f;
	for (int y = 0; y < orbTextureSize; ++y) {
		Uint8* row = static_cast<Uint8*>(surface->pixels) + static_cast<size_t>(y) * static_cast<size_t>(surface->pitch);
		for (int x = 0; x < orbTextureSize; ++x) {
			const float dx = static_cast<float>(x) + 0.5f - half;
			const float dy = static_cast<float>(y) + 0.5f - half;
			const float distance = std::sqrt(dx * dx + dy * dy) / half;

			Uint8 alphaByte = 0;
			if (distance < 1.0f) {
				// Rounding to 8 bits is what makes the bands. Adding a little noise first (two random numbers, so it is triangular, ±1 step)
				// makes each pixel round up or down at random where a band edge would be, so the edge turns into grain.
				const float alpha = orb.maxAlpha * falloff(distance) * 255.0f;
				const float dither = noise.next() + noise.next() - 1.0f;
				alphaByte = static_cast<Uint8>(std::clamp(std::lround(alpha + dither), 0L, 255L));
			}

			Uint8* pixel = row + x * 4;
			pixel[0] = orb.r;
			pixel[1] = orb.g;
			pixel[2] = orb.b;
			pixel[3] = alphaByte;
		}
	}

	SDL_GPUTexture* texture = nullptr;
	if (SDL_GPUCommandBuffer* uploadCmd = SDL_AcquireGPUCommandBuffer(device)) {
		texture = createTextureFromSurface(device, uploadCmd, surface);
		SDL_SubmitGPUCommandBuffer(uploadCmd);
	}
	SDL_DestroySurface(surface);
	return texture;
}

} // namespace


AmbientBackground::AmbientBackground(SDL_GPUDevice* device, SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* imagePipeline, SDL_GPUSampler* sampler)
	: Tile(0.0f, 0.0f, Renderer::designWidth, Renderer::designHeight, baseColor),
	  m_device(device), m_rectanglePipeline(rectanglePipeline), m_imagePipeline(imagePipeline), m_sampler(sampler)
{
	for (int index = 0; index < orbCount; ++index) {
		m_orbs[index] = std::make_unique<Tile>(0.0f, 0.0f, 1.0f, 1.0f, white);
		m_textures[index] = bakeOrbTexture(m_device, orbConfigs[index], static_cast<uint32_t>(index));
	}
	layout();
}


AmbientBackground::~AmbientBackground() {
	for (SDL_GPUTexture* texture : m_textures) {
		if (texture && m_device) SDL_ReleaseGPUTexture(m_device, texture);
	}
}


void AmbientBackground::setWindowSize(float width, float height) {
	if (width == m_windowWidth && height == m_windowHeight) return;

	m_windowWidth = width;
	m_windowHeight = height;
	layout();
}


// The orbs scale with the window's area, so they keep their look when it is tall, wide or small, whatever its proportions
void AmbientBackground::layout() {
	m_scale = std::sqrt((m_windowWidth * m_windowHeight) / designArea);
	setPosition(0.0f, 0.0f)->setSize(m_windowWidth, m_windowHeight);
}


void AmbientBackground::update(float /*deltaSeconds*/) {
	if (m_visibility <= 0.0f) {
		m_lastUpdateNs = 0; // hidden: the orbs wait, and carry on from here when it comes back
		return;
	}

	const Uint64 now = SDL_GetTicksNS();
	const float elapsed = m_lastUpdateNs == 0 ? 0.0f : static_cast<float>(now - m_lastUpdateNs) / static_cast<float>(SDL_NS_PER_SECOND);
	m_lastUpdateNs = now;

	m_time += static_cast<double>(std::min(elapsed, maxStepSeconds)) * timeScale;
	const float time = static_cast<float>(m_time);

	drawOpacity = m_visibility;

	for (int index = 0; index < orbCount; ++index) {
		const OrbConfig& orb = orbConfigs[index];

		const float x = orb.baseX * m_windowWidth + std::cos(time * orb.freqX + orb.phaseX) * orb.ampX * m_scale;
		const float y = orb.baseY * m_windowHeight + std::sin(time * orb.freqY + orb.phaseY) * orb.ampY * m_scale;

		const float breath = 1.0f + breathAmount * std::sin(time * orb.breathSpeed + orb.phaseX);
		const float diameter = orb.radius * 2.0f * breath * m_scale;

		m_orbs[index]->setPosition(x - diameter / 2.0f, y - diameter / 2.0f)->setSize(diameter, diameter);
		m_orbs[index]->setDrawOpacity(m_visibility);
	}
}


void AmbientBackground::Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth, float designHeight) const {
	if (m_visibility <= 0.0f) return;

	// The dark base
	SDL_BindGPUGraphicsPipeline(renderPass, m_rectanglePipeline);
	Tile::Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);

	// The orbs, through the same pipeline the box art uses. Each has its own texture; the quads that hang over the edge are cut off by the window.
	SDL_BindGPUGraphicsPipeline(renderPass, m_imagePipeline);
	for (int index = 0; index < orbCount; ++index) {
		if (!m_textures[index]) continue;

		SDL_GPUTextureSamplerBinding samplerBinding{};
		samplerBinding.texture = m_textures[index];
		samplerBinding.sampler = m_sampler;
		SDL_BindGPUFragmentSamplers(renderPass, 0, &samplerBinding, 1);

		m_orbs[index]->Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);
	}

	SDL_BindGPUGraphicsPipeline(renderPass, m_rectanglePipeline);
}
