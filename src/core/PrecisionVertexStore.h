#pragma once

#include <cstdint>
#include <vector>

/// @brief One projected vertex as the GTE computed it, before rounding to whole pixels and before the drawing offset.
struct PreciseVertex {
	float x = 0.0f;
	float y = 0.0f;
	float w = 0.0f;         // depth (SZ3, unrounded), used for perspective-correct texturing
	uint32_t packedXY = 0;  // the integer SXY word that was stored together with it
	bool valid = false;
};

/// @brief Render-only shadow of main RAM and the scratchpad: one PreciseVertex per word, filled when a projected vertex is stored.
/// Not emulated state. Allocates nothing unless enabled (about 20 MB when it is).
class PrecisionVertexStore {
public:
	explicit PrecisionVertexStore(bool enabled) {
		if (enabled) {
			entries.resize(ramWordCount);
			scratchpadEntries.resize(scratchpadWordCount);
			welds.resize(weldTableSize);
		}
	}

	bool enabled() const { return !entries.empty(); }

	/// All addresses are physical: main RAM (any mirror) or the scratchpad. Anything else is ignored.
	void set(uint32_t address, const PreciseVertex& vertex) { if (PreciseVertex* slot = slotFor(address)) *slot = vertex; }
	void invalidate(uint32_t address) { if (PreciseVertex* slot = slotFor(address)) slot->valid = false; }

	/// @brief The precise vertex at an address, only if its integer position still matches the word that was read or sent.
	const PreciseVertex* find(uint32_t address, uint32_t word) const {
		const PreciseVertex* entry = slotFor(address);
		if (!entry || !entry->valid || ((entry->packedXY ^ word) & coordinateMask) != 0) return nullptr;
		return entry;
	}

	/// @brief Call once per frame (VBlank). Welds older than weldLifetimeFrames are forgotten.
	void beginFrame() { frame++; }

	/// @brief Files a precise vertex under its integer position, so a copy of it that lost its RAM address can still be matched.
	void addWeld(const PreciseVertex& vertex) {
		const uint32_t key = vertex.packedXY & coordinateMask;
		WeldEntry& entry = welds[weldIndex(key)];
		entry.key = key;
		entry.x = vertex.x;
		entry.y = vertex.y;
		entry.frame = frame;
		entry.valid = true;
	}

	/// @brief The unrounded position of a precise vertex stored recently that has this integer position.
	bool findWeld(uint32_t positionWord, float& x, float& y) const {
		const uint32_t key = positionWord & coordinateMask;
		const WeldEntry& entry = welds[weldIndex(key)];
		if (!entry.valid || entry.key != key || frame - entry.frame > weldLifetimeFrames) return false;
		x = entry.x;
		y = entry.y;
		return true;
	}

private:
	struct WeldEntry {
		uint32_t key = 0;
		float x = 0.0f;
		float y = 0.0f;
		uint32_t frame = 0;
		bool valid = false;
	};

	static constexpr uint32_t ramWordCount = (2 * 1024 * 1024) / 4;
	static constexpr uint32_t ramRegionEnd = 0x00800000;      // RAM is mirrored across 8 MB
	static constexpr uint32_t scratchpadStart = 0x1F800000;
	static constexpr uint32_t scratchpadWordCount = 1024 / 4;
	static constexpr uint32_t coordinateMask = 0x07FF07FF;    // the 11-bit X and Y the GPU actually reads

	/// How many VBlanks a weld stays usable. A 30 fps game builds a list over two or more VBlanks, and may draw it after the next one.
	static constexpr uint32_t weldLifetimeFrames = 8;
	static constexpr uint32_t weldTableBits = 19;
	static constexpr uint32_t weldTableSize = 1u << weldTableBits;
	static uint32_t weldIndex(uint32_t key) { return (key * 2654435761u) >> (32 - weldTableBits); }

	const PreciseVertex* slotFor(uint32_t address) const {
		if (address >= scratchpadStart && address < scratchpadStart + 1024) return &scratchpadEntries[(address & 0x3FC) >> 2];
		if (address < ramRegionEnd) return &entries[(address & 0x001FFFFC) >> 2];
		return nullptr;
	}
	PreciseVertex* slotFor(uint32_t address) { return const_cast<PreciseVertex*>(static_cast<const PrecisionVertexStore*>(this)->slotFor(address)); }

	std::vector<PreciseVertex> entries;
	std::vector<PreciseVertex> scratchpadEntries;
	std::vector<WeldEntry> welds;
	uint32_t frame = 0;
};