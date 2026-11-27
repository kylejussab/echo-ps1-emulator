#pragma once

#include <cstdint>

/// @brief Optional rendering improvements over real hardware. Every field defaults to accurate, native behaviour, so a default-constructed instance (the test runner) emulates the console exactly.
struct EnhancementSettings {
	static constexpr uint32_t maximumInternalResolutionScale = 3;

	/// @brief How many times larger than native the GPU renders. 1 is native. Values outside 1 to maximumInternalResolutionScale are clamped by the GPU.
	uint32_t internalResolutionScale = 1;

	/// @brief Skips the BIOS logo and shell, booting the disc's executable directly. Real hardware always runs the intro.
	bool fastBoot = false;

	/// @brief Renders vertices at the GTE's unrounded X/Y instead of snapping them to whole pixels, which removes the geometry "wobble" (PGXP).
	bool subpixelGeometry = false;

	/// @brief Interpolates textures with per-vertex depth instead of affine mapping, which removes texture warping on large polygons (PGXP).
	bool perspectiveCorrectTextures = false;

	/// @brief The precision tracking (GTE, CPU, memory, DMA) only has to run if either feature wants its output.
	bool needsPrecisionTracking() const { return subpixelGeometry || perspectiveCorrectTextures; }

};