#pragma once

#include "library/ControlsDatabase.h"
#include "ui/tiles/IconTile.h"
#include "ui/tiles/TextTile.h"
#include "ui/tiles/Tile.h"
#include <memory>
#include <string>
#include <vector>

// The control guide: the current mode's buttons on the left, the controller drawing on the right.
// setModes(), then build(), then openAbove().
class ControlsTile : public Tile {
public:
	ControlsTile(SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler);

	void setModes(std::vector<ControlMode> modes);

	// Centered on centerX, with its bottom edge a gap above bottomY. Call after build(), since the width depends on the text.
	void openAbove(float centerX, float bottomY);

	// Next (1) or previous (-1) mode, wrapping around
	void changePage(int step);

	void build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) override;
	void setRasterScale(float scale) override { m_rasterScale = scale > 0.0f ? scale : 1.0f; }
	void Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth = 1920.0f, float designHeight = 1080.0f) const override;

private:
	// An icon or a piece of text, placed relative to the panel's top left corner
	struct Part {
		std::unique_ptr<Tile> tile;
		float dx = 0.0f;
		float dy = 0.0f;
	};
	using Parts = std::vector<Part>;

	std::unique_ptr<TextTile> makeText(const std::string& text, int size, SDL_GPUDevice* device, SDL_GPUCommandBuffer* cmd) const;
	std::unique_ptr<IconTile> makeIcon(const std::string& file, float iconWidth, float iconHeight, SDL_GPUDevice* device, SDL_GPUCommandBuffer* cmd) const;
	void layout();

	SDL_GPUGraphicsPipeline* m_rectanglePipeline;
	SDL_GPUGraphicsPipeline* m_textPipeline;
	SDL_GPUSampler* m_sampler;
	float m_rasterScale = 1.0f;

	std::vector<ControlMode> m_modes;
	int m_page = 0;

	Parts m_shared;             // the "Controls" heading and the drawing
	std::vector<Parts> m_pages; // one per mode, all made up front
};
