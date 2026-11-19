#pragma once

#include <cstdint>

/// @brief Optional rendering improvements over real hardware. Every field defaults to accurate, native behaviour, so a default-constructed instance (the test runner) emulates the console exactly.
struct EnhancementSettings {
	static constexpr uint32_t maximumInternalResolutionScale = 3;

	/// @brief How many times larger than native the GPU renders. 1 is native. Values outside 1 to maximumInternalResolutionScale are clamped by the GPU.
	uint32_t internalResolutionScale = 1;
};