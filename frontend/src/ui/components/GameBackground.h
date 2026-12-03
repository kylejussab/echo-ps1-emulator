#pragma once

#include "ui/tiles/Tile.h"
#include "gfx/Renderer.h"
#include <string>
#include "ui/tiles/TextTile.h"
#include <future>
#include <memory>

// The picture behind the Recently Played tab: the featured game's background image with a dark layer over it.
// Draw it first, before everything else, with Frame::drawInWindow(): it fills the whole window, not just the 16:9 area.
class GameBackground : public Tile {
public:
    GameBackground(SDL_GPUDevice* device, SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* imagePipeline, SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler);
	~GameBackground() override;

	// Which game's background should be showing, or an empty string for none. Call it every frame, it only does work when the game changes.
	void setGame(const std::string& gameId, const std::string& gameFolder);

	// Fades the whole background, for the tabs. 0 is hidden, 1 is fully shown.
	void setOpacity(float opacity) { m_visibility = opacity; }

	void update(float deltaSeconds) override;

	// Waiting out the dwell before a swap, or fading an image out or in
	bool isAnimating() const override;
	void Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth = 1920.0f, float designHeight = 1080.0f) const override;

    void setCreditFont(const std::string& fontPath, int fontSize);
	void setRasterScale(float scale) override; // re-rasterizes the credit so it stays sharp when the window changes size

	// The whole window in design units (Renderer::windowSizeInDesignUnits()). Call it every frame, it only does work when the size changes.
	// The image grows to fill it with its own proportions kept, and what hangs over the edge is cropped.
	void setWindowSize(float width, float height);

	// Shows this game's background right now: no dwell, no fade. For when nobody is looking (the screen is black), so the dashboard is already
	// right when it comes back. It decodes on the calling thread if the worker hasn't, so don't call it while something is animating.
	void snapTo(const std::string& gameId, const std::string& gameFolder);

	// True when the game that is showing, or about to, has no background image, so the ambient orbs should be what is behind the UI
	bool wantsAmbient() const;

private:
	void swapTo(const std::string& gameId);

	// What a worker thread makes for one game: its image decoded, and its credit read from disk
	struct LoadedBackground {
		SDL_Surface* surface = nullptr; // RGBA32. Null when the game has no image, or it wouldn't load.
		std::string credit;
		std::string error;              // set when an image file was there but couldn't be read
	};

	// Decoding an image takes tens of milliseconds, and doing that between two frames shows as a hitch in the fade, so it happens on a worker
	// thread instead: it starts once the selection has rested on a game for a moment, and is long done by the time the fade needs it.
	// Only the upload to the GPU is left for the main thread. This runs on the worker thread, so it touches nothing of this object.
	static LoadedBackground readFromDisk(std::string gameFolder, std::string gameId);

	void pollLoad();                              // takes in the decode if the worker thread has finished
	void startLoad(const std::string& gameId);
	bool isReadyFor(const std::string& gameId) const; // can swapTo() show this game without waiting for anything?
	void discardReady();
	bool uploadTexture(SDL_Surface* surface);
	void releaseTexture();

	void layout(); // places the image, the dark layer and the credit for the current window size and image

	SDL_GPUDevice* m_device;
	SDL_GPUGraphicsPipeline* m_rectanglePipeline;
	SDL_GPUGraphicsPipeline* m_imagePipeline;
	SDL_GPUSampler* m_sampler;
	SDL_GPUTexture* m_texture = nullptr;

	std::future<LoadedBackground> m_job;       // the decode running on the worker thread. At most one at a time.
	std::string m_jobGameId;
	bool m_jobRunning = false;
	LoadedBackground m_ready;                  // a finished decode, waiting for its swap
	std::string m_readyGameId;
	bool m_hasReady = false;
	bool m_skipNextDelta = false;              // the frame after a swap includes the time the swap took

	std::string m_wantedGameId; // what the dashboard asked for
	std::string m_wantedFolder; // the folder of the wanted game, where its background lives
	std::string m_shownGameId;  // the game whose image is loaded (m_texture is null if it has none)

	float m_fade = 0.0f;       // fades out and in as the game changes
    float m_dwellSeconds = 0.0f; // how long the dashboard has been on a game that isn't showing yet
	float m_visibility = 1.0f; // fades with the tabs

	Tile m_overlay; // the dark layer over the image

    void buildCredit();

	std::unique_ptr<TextTile> m_creditLabel; // the artist's name, bottom left
	std::string m_creditText;
	bool m_hasCredit = false;
	float m_rasterScale = 1.0f;

	// Everything is placed in window space: design units from the window's top left corner (see Frame::drawInWindow())
	float m_windowWidth = Renderer::designWidth;
	float m_windowHeight = Renderer::designHeight;
	int m_imageWidth = 0;  // of the image that is showing, 0 while there is none
	int m_imageHeight = 0;
};
