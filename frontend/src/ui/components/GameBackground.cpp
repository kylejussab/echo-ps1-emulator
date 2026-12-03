#include "ui/components/GameBackground.h"
#include "gfx/Renderer.h"
#include "gfx/GPUTexture.h"
#include <SDL3_image/SDL_image.h>
#include <algorithm>
#include <chrono>
#include <iostream>
#include <filesystem>

namespace {

const char* const imageExtensions[] = { ".png", ".jpg" };

constexpr float overlayOpacity = 0.7f;
constexpr float fadeOutSeconds = 0.2f;
constexpr float fadeInSeconds = 0.2f;

constexpr float landDelaySeconds = 0.3f; // how long the selection must stay on a game before its background replaces the current one
constexpr float prefetchAfterSeconds = 0.1f; // how long it must stay before the image starts being read: scrolling past a game costs nothing

constexpr float creditLeft = 60.0f;
constexpr float creditBottom = 60.0f;
constexpr float creditMaxWidth = 960.0f;

// The first line of a text file, with spaces and an editor's byte order mark removed. Empty if the file doesn't exist.
std::string readFirstLine(const std::string& path) {
	size_t size = 0;
	void* data = SDL_LoadFile(path.c_str(), &size);
	if (!data) return std::string();

	std::string text(static_cast<const char*>(data), size);
	SDL_free(data);

	if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);

	text = text.substr(0, text.find_first_of("\r\n"));

	const size_t first = text.find_first_not_of(" \t");
	if (first == std::string::npos) return std::string();
	const size_t last = text.find_last_not_of(" \t");
	return text.substr(first, last - first + 1);
}
} // namespace


GameBackground::GameBackground(SDL_GPUDevice* device, SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* imagePipeline, SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler)
	: Tile(0.0f, 0.0f, Renderer::designWidth, Renderer::designHeight, SDL_FColor{ 1.0f, 1.0f, 1.0f, 1.0f }),
	  m_device(device), m_rectanglePipeline(rectanglePipeline), m_imagePipeline(imagePipeline), m_sampler(sampler),
	  m_overlay(0.0f, 0.0f, Renderer::designWidth, Renderer::designHeight, SDL_FColor{ 0.0f, 0.0f, 0.0f, overlayOpacity })
{
	m_creditLabel = std::make_unique<TextTile>(0.0f, 0.0f, textPipeline, sampler);
	m_creditLabel->setMaxWidth(creditMaxWidth)->setBackgroundColor(SDL_FColor{ 0.0f, 0.0f, 0.0f, 0.0f });
}


GameBackground::~GameBackground() {
	// A decode that is still running owns a surface. Wait for the thread to finish, so it is gone before this object is.
	if (m_jobRunning) {
		LoadedBackground leftover = m_job.get();
		if (leftover.surface) SDL_DestroySurface(leftover.surface);
	}
	discardReady();
	releaseTexture();
}


void GameBackground::releaseTexture() {
	if (m_texture && m_device) SDL_ReleaseGPUTexture(m_device, m_texture);
	m_texture = nullptr;
	m_imageWidth = 0;
	m_imageHeight = 0;
}


void GameBackground::setGame(const std::string& gameId, const std::string& gameFolder) {
	if (gameId == m_wantedGameId) return;

	m_wantedGameId = gameId;
	m_wantedFolder = gameFolder;
	m_dwellSeconds = 0.0f; // landing on a new tile restarts the wait
}


void GameBackground::update(float deltaSeconds) {
	// The frame after a swap includes the time the swap took (the upload to the GPU). That isn't fade time.
	if (m_skipNextDelta) {
		deltaSeconds = 0.0f;
		m_skipNextDelta = false;
	}

	pollLoad();

	const bool swapPending = (m_wantedGameId != m_shownGameId);
	if (swapPending) m_dwellSeconds += deltaSeconds;

	// Once the selection has rested on a game for a moment, start reading its image on the worker thread. The wait before the swap,
	// and the fade-out, are long enough to hide it.
	if (swapPending && !m_wantedGameId.empty() && m_dwellSeconds >= prefetchAfterSeconds && !m_jobRunning && !isReadyFor(m_wantedGameId)) {
		startLoad(m_wantedGameId);
	}

	if (swapPending && m_dwellSeconds >= landDelaySeconds) {
		// Stayed on the tile long enough. Fade the current image out, and swap once it is gone.
		m_fade = std::max(m_fade - deltaSeconds / fadeOutSeconds, 0.0f);
		// If the image isn't decoded yet, wait here, faded out, until it is. That costs a moment of nothing but no stall.
		if (m_fade <= 0.0f && isReadyFor(m_wantedGameId)) swapTo(m_wantedGameId);
	}
	else if (m_texture) {
		// Nothing to change yet, or the selection moved on again before the wait was over. What is showing stays, or comes back.
		m_fade = std::min(m_fade + deltaSeconds / fadeInSeconds, 1.0f);
	}

	drawOpacity = m_fade * m_visibility;
    m_creditLabel->setOpacity(drawOpacity);
	m_creditLabel->setDrawOpacity(drawOpacity);
	m_overlay.setDrawOpacity(m_visibility * m_fade); // the dark layer comes and goes with the image, so it doesn't dim the orbs
}


bool GameBackground::isAnimating() const {
	// A different game was asked for: the dwell is running, or the image is fading out before the swap
	if (m_wantedGameId != m_shownGameId) return true;

	// Fading the current image in. (A game with no image never fades: there is no texture, and it stays at nothing.)
	return m_texture && m_fade < 1.0f;
}


// Switches to the game's image. Runs while the screen shows nothing of the old image, and only once the worker thread has decoded the
// new one (see isReadyFor), so the only work left here is the upload to the GPU.
void GameBackground::swapTo(const std::string& gameId) {
	releaseTexture();
	m_hasCredit = false;
	m_shownGameId = gameId;
	m_skipNextDelta = true; // see update()

	if (gameId.empty() || !m_hasReady || m_readyGameId != gameId) return;

	// The worker thread has already decoded it. All that is left is the upload.
	LoadedBackground loaded = m_ready;
	m_ready = LoadedBackground();
	m_hasReady = false;

	if (loaded.surface) {
		if (uploadTexture(loaded.surface)) {
			m_creditText = loaded.credit;
			buildCredit();
		}
		SDL_DestroySurface(loaded.surface);
	}
}


bool GameBackground::wantsAmbient() const {
	if (m_wantedGameId != m_shownGameId) {
		if (m_wantedGameId.empty()) return true;
		// Once the worker has decoded the wanted game we know whether it has an image. Until then, keep what the current game needs.
		if (m_hasReady && m_readyGameId == m_wantedGameId) return m_ready.surface == nullptr;
	}
	return m_texture == nullptr;
}


GameBackground::LoadedBackground GameBackground::readFromDisk(std::string gameFolder, std::string gameId) {
	LoadedBackground result;
	if (gameFolder.empty() || gameId.empty()) return result;

	const std::string stem = (std::filesystem::path(gameFolder) / "background").string();

	for (const char* extension : imageExtensions) {
		const std::string path = stem + extension;

		SDL_PathInfo pathInfo;
		if (!SDL_GetPathInfo(path.c_str(), &pathInfo)) continue; // no such file, so the game has no background

		SDL_Surface* loadedSurface = IMG_Load(path.c_str());
		if (!loadedSurface) {
			result.error = "Failed to load background " + path + ": " + SDL_GetError();
			continue;
		}

		SDL_Surface* surface = SDL_ConvertSurface(loadedSurface, SDL_PIXELFORMAT_RGBA32);
		SDL_DestroySurface(loadedSurface);
		if (!surface) continue;

		result.surface = surface;
		result.credit = readFirstLine(stem + ".txt");
		result.error.clear();
		return result;
	}

	return result;
}


void GameBackground::pollLoad() {
	if (!m_jobRunning) return;
	if (m_job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;

	LoadedBackground loaded = m_job.get();
	m_jobRunning = false;

	if (!loaded.error.empty()) std::cout << loaded.error << std::endl;

	// Only the game that is wanted now is worth keeping: the selection may have moved on while the worker was busy
	if (m_jobGameId == m_wantedGameId) {
		discardReady();
		m_ready = loaded;
		m_readyGameId = m_jobGameId;
		m_hasReady = true;
	}
	else if (loaded.surface) {
		SDL_DestroySurface(loaded.surface);
	}
}


void GameBackground::startLoad(const std::string& gameId) {
	m_jobGameId = gameId;
	m_jobRunning = true;
	m_job = std::async(std::launch::async, &GameBackground::readFromDisk, m_wantedFolder, gameId);
}


bool GameBackground::isReadyFor(const std::string& gameId) const {
	return gameId.empty() || (m_hasReady && m_readyGameId == gameId);
}


void GameBackground::discardReady() {
	if (m_hasReady && m_ready.surface) SDL_DestroySurface(m_ready.surface);
	m_ready = LoadedBackground();
	m_hasReady = false;
}


bool GameBackground::uploadTexture(SDL_Surface* surface) {
	SDL_GPUCommandBuffer* uploadCmd = SDL_AcquireGPUCommandBuffer(m_device);
	if (!uploadCmd) return false;

	SDL_GPUTexture* texture = createTextureFromSurface(m_device, uploadCmd, surface);
	SDL_SubmitGPUCommandBuffer(uploadCmd);
	if (!texture) return false;

	m_texture = texture;
	m_imageWidth = surface->w;
	m_imageHeight = surface->h;
	layout();
	return true;
}


void GameBackground::Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth, float designHeight) const {
	if (m_visibility <= 0.0f) return;

	if (m_texture && drawOpacity > 0.0f) {
		// The image, through the same pipeline the box art uses
		SDL_BindGPUGraphicsPipeline(renderPass, m_imagePipeline);

		SDL_GPUTextureSamplerBinding samplerBinding{};
		samplerBinding.texture = m_texture;
		samplerBinding.sampler = m_sampler;
		SDL_BindGPUFragmentSamplers(renderPass, 0, &samplerBinding, 1);

		Tile::Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);

		SDL_BindGPUGraphicsPipeline(renderPass, m_rectanglePipeline);
	}

	// The dark layer is always there, with or without an image, so it never pops in and out
	m_overlay.Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);

    if (m_hasCredit && drawOpacity > 0.0f) {
		m_creditLabel->Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);
	}
}


void GameBackground::setCreditFont(const std::string& fontPath, int fontSize) {
	m_creditLabel->setFont(fontPath, fontSize);
}


void GameBackground::setRasterScale(float scale) {
	m_rasterScale = scale > 0.0f ? scale : 1.0f;
	buildCredit();
}


void GameBackground::snapTo(const std::string& gameId, const std::string& gameFolder) {
	// Take in what the worker is doing. If it is decoding this very game, that saves doing it twice.
	if (m_jobRunning) {
		LoadedBackground finished = m_job.get(); // waits for it
		m_jobRunning = false;

		if (!finished.error.empty()) std::cout << finished.error << std::endl;

		if (m_jobGameId == gameId) {
			discardReady();
			m_ready = finished;
			m_readyGameId = gameId;
			m_hasReady = true;
		}
		else if (finished.surface) {
			SDL_DestroySurface(finished.surface);
		}
	}

	// Not decoded yet: do it here. (A game with no image comes back as a null surface, which is fine: swapTo() shows nothing for it.)
	if (!gameId.empty() && !(m_hasReady && m_readyGameId == gameId)) {
		LoadedBackground loaded = readFromDisk(gameFolder, gameId);
		if (!loaded.error.empty()) std::cout << loaded.error << std::endl;

		discardReady();
		m_ready = loaded;
		m_readyGameId = gameId;
		m_hasReady = true;
	}

	// From here on the dashboard sees this game as already shown, so setGame() with the same id does nothing
	m_wantedGameId = gameId;
	m_wantedFolder = gameFolder;
	m_dwellSeconds = 0.0f;
	swapTo(gameId);
	m_fade = m_texture ? 1.0f : 0.0f;
}

// Rasterizes the credit text and pins it to the bottom left. With no text, nothing is drawn.
void GameBackground::buildCredit() {
	m_hasCredit = false;
	if (m_creditText.empty()) return;

	SDL_GPUCommandBuffer* uploadCmd = SDL_AcquireGPUCommandBuffer(m_device);
	if (!uploadCmd) return;

	m_creditLabel->setText(m_creditText);
	m_creditLabel->setRasterScale(m_rasterScale);
	m_creditLabel->build(m_device, uploadCmd);
	SDL_SubmitGPUCommandBuffer(uploadCmd);

	layout(); // the credit's height is known now
	m_hasCredit = true;
}

void GameBackground::setWindowSize(float width, float height) {
	if (width == m_windowWidth && height == m_windowHeight) return;

	m_windowWidth = width;
	m_windowHeight = height;
	layout();
}


void GameBackground::layout() {
	// The dark layer covers the whole window
	m_overlay.setPosition(0.0f, 0.0f)->setSize(m_windowWidth, m_windowHeight);

	// The image is scaled until it fills the window, keeping its proportions. What overhangs is cut off by the edge of the screen, so it is
	// cropped, never stretched. (The quad itself is bigger than the window, and the clip does the cropping.)
	if (m_imageWidth > 0 && m_imageHeight > 0) {
		const float scale = std::max(m_windowWidth / static_cast<float>(m_imageWidth), m_windowHeight / static_cast<float>(m_imageHeight));
		const float imageWidth = static_cast<float>(m_imageWidth) * scale;
		const float imageHeight = static_cast<float>(m_imageHeight) * scale;
		setPosition((m_windowWidth - imageWidth) / 2.0f, (m_windowHeight - imageHeight) / 2.0f)->setSize(imageWidth, imageHeight);
	}
	else {
		setPosition(0.0f, 0.0f)->setSize(m_windowWidth, m_windowHeight);
	}

	// The credit keeps its place in the 16:9 area, which sits in the middle of the window
	const float offsetX = (m_windowWidth - Renderer::designWidth) / 2.0f;
	const float offsetY = (m_windowHeight - Renderer::designHeight) / 2.0f;
	m_creditLabel->setPosition(offsetX + creditLeft, offsetY + Renderer::designHeight - creditBottom - m_creditLabel->getHeight());
}