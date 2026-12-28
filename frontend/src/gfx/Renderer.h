#pragma once

#include <SDL3/SDL.h>
#include <functional>

class Tile;
class GameView;
class BootIntro;
class PicturePreview;

// Owns the window, the GPU device and everything created from it (pipelines, sampler),
// and wraps the start and end of each frame.
class Renderer {
public:
	// Everything is laid out in these units. The window scales them to fit.
	static constexpr float designWidth = 1920.0f;
	static constexpr float designHeight = 1080.0f;

	// The dashboard's background. Game mode uses black instead (see setClearColor).
	static constexpr SDL_FColor defaultClearColor{ 0.0f, 0.0f, 0.0f, 1.0f };

	// Handed out by beginFrame(). Everything that gets drawn goes through it.
	class Frame {
		public:
			// Draws the tile if it's visible, switching the clip and pipeline as needed
			void draw(Tile& tile);

			// Draws the emulator's picture, scaled to fill the whole window instead of the 16:9 area. Never clipped to the content area.
			void draw(GameView& view);

			
			void draw(BootIntro& intro);

			// Draws the picture screen's test card in a rectangle in design units
			void draw(PicturePreview& preview, float x, float y, float width, float height);

			// Draws the tile across the whole window instead of the 16:9 area, so it can cover the bars. Its position and size are in design units
			// from the window's top left corner (not the 16:9 area's); the window's size in those units is Renderer::windowSizeInDesignUnits().
			// Never clipped to the content area.
			void drawInWindow(Tile& tile);// Draws the tile across the whole window instead of the 16:9 area, so it can cover the bars. Its position and size are in design units

			// The whole window in design units, the size drawInWindow() draws in
			float windowWidth() const { return m_windowWidth; }
			float windowHeight() const { return m_windowHeight; }

		private:
			friend class Renderer;

			SDL_GPUCommandBuffer* m_cmd = nullptr;
			SDL_GPURenderPass* m_pass = nullptr;
			SDL_GPUGraphicsPipeline* m_rectanglePipeline = nullptr;
			float m_pixelsPerUnit = 1.0f;
			SDL_Rect m_fullScissor{};
			SDL_Rect m_contentScissor{};
			bool m_contentScissorActive = false;

			SDL_GPUViewport m_designViewport{}; // the 16:9 area
			SDL_GPUViewport m_windowViewport{}; // the whole window
			float m_windowWidth = designWidth;  // the window in design units
			float m_windowHeight = designHeight;
	};

	Renderer() = default;
	~Renderer();
	Renderer(const Renderer&) = delete;
	Renderer& operator=(const Renderer&) = delete;

	// SDL_Init(SDL_INIT_VIDEO) must already have run
	bool initialize(const char* title, int width, int height);

	// Releases the GPU side. Anything holding GPU resources (the tiles, the GameView) must be destroyed first.
	// Safe to call twice, and the destructor calls it too.
	void shutdown();

	// Returns false when there is nothing to draw to this frame (for example a minimized window)
	bool beginFrame(Frame& frame, float contentClipTop);
	void endFrame(Frame& frame);

	// Records GPU copy work (uploading text, icons, box art) into a fresh command buffer and submits it straight away,
	// so the textures are ready before the next frame's render pass. Returns false when no command buffer could be had.
	bool uploadNow(const std::function<void(SDL_GPUDevice*, SDL_GPUCommandBuffer*)>& record);

	// The color the frame is cleared to, which is also the color of the bars around the 16:9 area
	void setClearColor(SDL_FColor color) { m_clearColor = color; }

	// Window pixels per design unit. Text and images are rasterized at this scale.
	float computeRasterScale() const;

	// The whole window in design units. The 16:9 area (designWidth x designHeight) sits in the middle of it, so when the window isn't 16:9 one
	// of these is larger: that is the space the bars take. Same measure as computeRasterScale().
	SDL_FPoint windowSizeInDesignUnits() const;

	SDL_Window* window() const { return m_window; }
	SDL_GPUDevice* device() const { return m_device; }
	SDL_GPUGraphicsPipeline* rectanglePipeline() const { return m_rectanglePipeline; }
	SDL_GPUGraphicsPipeline* imagePipeline() const { return m_imagePipeline; }
	SDL_GPUGraphicsPipeline* textPipeline() const { return m_textPipeline; }
	SDL_GPUGraphicsPipeline* gamePipeline() const { return m_gamePipeline; }
	SDL_GPUSampler* sampler() const { return m_sampler; }
	SDL_GPUSampler* pixelSampler() const { return m_pixelSampler; }

private:
	bool createPipelines();
	SDL_GPUShader* loadShaderFromFile(SDL_GPUShaderStage stage, const char* filename, const char* entryPointName, Uint32 numUniformBuffers, Uint32 numSamplers);

	SDL_Window* m_window = nullptr;
	SDL_GPUDevice* m_device = nullptr;
	SDL_GPUGraphicsPipeline* m_rectanglePipeline = nullptr;
	SDL_GPUGraphicsPipeline* m_imagePipeline = nullptr;
	SDL_GPUGraphicsPipeline* m_textPipeline = nullptr;
	SDL_GPUGraphicsPipeline* m_gamePipeline = nullptr;
	SDL_GPUSampler* m_sampler = nullptr;
	SDL_GPUSampler* m_pixelSampler = nullptr; // nearest filtering, for the game picture
	SDL_FColor m_clearColor = defaultClearColor;
};
