#pragma once

#include <cstdint>
#include <vector>
#include "../core/Constants.h"
#include <algorithm>

class VRAM {
public:
	explicit VRAM(uint32_t scale) : internalResolutionScale(scale), scaledWidth(Hardware::VRAM_WIDTH * scale), data(scaledWidth * Hardware::VRAM_HEIGHT * scale), nativeMirror(scale > 1 ? Hardware::VRAM_WIDTH * Hardware::VRAM_HEIGHT : 0) {}


    /// @brief Reads a 16-bit pixel from VRAM at (x, y) with hardware coordinate wrapping.
    /// Reads the native-resolution copy, which holds exactly the value of the scaled pixel at the top-left of the native pixel's block. It is a third (at x3) of the memory the scaled image would be sampled from.
    /// @param x Horizontal pixel coordinate (0-1023). Automatically wraps on overflow.
    /// @param y Vertical pixel coordinate (0-511). Automatically wraps on overflow.
    /// @return 16-bit BGR555 color value stored at the coordinates.
    inline uint16_t readPixel(uint32_t x, uint32_t y) const {
        const uint32_t wrappedX = x & (Hardware::VRAM_WIDTH - 1);
        const uint32_t wrappedY = y & (Hardware::VRAM_HEIGHT - 1);
        return nativeData()[wrappedY * Hardware::VRAM_WIDTH + wrappedX];
    }


    /// @brief Writes a 16-bit pixel to VRAM at (x, y) with hardware coordinate wrapping.
    /// @param x Horizontal pixel coordinate (0-1023). Automatically wraps on overflow.
    /// @param y Vertical pixel coordinate (0-511). Automatically wraps on overflow.
    /// @param color 16-bit BGR555 color value to write.
    inline void writePixel(uint32_t x, uint32_t y, uint16_t color) {
        uint32_t wrappedX = x & (Hardware::VRAM_WIDTH - 1);
        uint32_t wrappedY = y & (Hardware::VRAM_HEIGHT - 1);
        const uint32_t blockX = wrappedX * internalResolutionScale;
		const uint32_t blockY = wrappedY * internalResolutionScale;
		for (uint32_t blockRow = 0; blockRow < internalResolutionScale; blockRow++) {
			std::fill_n(&data[(blockY + blockRow) * scaledWidth + blockX], internalResolutionScale, color);
		}
		if (internalResolutionScale > 1) nativeMirror[wrappedY * Hardware::VRAM_WIDTH + wrappedX] = color;
    }


    /// @brief Reads a pixel of the scaled image. Coordinates are scaled VRAM coordinates and are NOT wrapped, the caller clips them.
	inline uint16_t readScaledPixel(uint32_t scaledX, uint32_t scaledY) const { return data[scaledY * scaledWidth + scaledX]; }


	/// @brief Writes a single pixel of the scaled image. Coordinates are scaled VRAM coordinates and are NOT wrapped, the caller clips them.
	/// When the pixel is the top-left of a native pixel's block, the native-resolution copy is updated too.
	inline void writeScaledPixel(uint32_t scaledX, uint32_t scaledY, uint16_t color) {
		data[scaledY * scaledWidth + scaledX] = color;
		if (internalResolutionScale > 1) {
			const uint32_t nativeX = scaledX / internalResolutionScale;
			const uint32_t nativeY = scaledY / internalResolutionScale;
			if (nativeX * internalResolutionScale == scaledX && nativeY * internalResolutionScale == scaledY) {
				nativeMirror[nativeY * Hardware::VRAM_WIDTH + nativeX] = color;
			}
		}
	}


	/// @brief The native-resolution image: Hardware::VRAM_WIDTH x Hardware::VRAM_HEIGHT halfwords, row after row. At native scale this is the VRAM image itself.
	inline const uint16_t* nativeData() const { return internalResolutionScale > 1 ? nativeMirror.data() : data.data(); }


	/// @brief A row of the scaled image, for a span loop that writes many pixels of one row.
	/// Anything written through it must be followed by refreshNativeFromScaledRow, or the native-resolution copy goes stale.
	inline uint16_t* scaledRow(uint32_t scaledY) { return &data[scaledY * scaledWidth]; }


	/// @brief Brings the native-resolution copy up to date after scaled pixels [firstScaledX, lastScaledX] of one row were written through scaledRow.
	inline void refreshNativeFromScaledRow(uint32_t scaledY, uint32_t firstScaledX, uint32_t lastScaledX) {
		if (internalResolutionScale == 1 || scaledY % internalResolutionScale != 0) return;

		const uint32_t firstNativeX = (firstScaledX + internalResolutionScale - 1) / internalResolutionScale;
		const uint32_t lastNativeX = lastScaledX / internalResolutionScale;
		if (firstNativeX > lastNativeX) return;

		uint16_t* nativeRow = &nativeMirror[(scaledY / internalResolutionScale) * Hardware::VRAM_WIDTH];
		const uint16_t* scaledSource = &data[scaledY * scaledWidth];
		for (uint32_t nativeX = firstNativeX; nativeX <= lastNativeX; nativeX++) {
			nativeRow[nativeX] = scaledSource[nativeX * internalResolutionScale];
		}
	}


    /// @brief Gets a direct read-only pointer to the raw VRAM buffer.
    /// @return Pointer to contiguous 16-bit pixel array (1024 * scale) x (512 * scale).
    const uint16_t* getRawData() const { return data.data(); }


    /// @brief Gets how many times larger than native the stored image is.
	uint32_t getResolutionScale() const { return internalResolutionScale; }


	/// @brief Copies VRAM at native resolution, one sample per native pixel. Used where the data is not a picture (24-bit display mode packs RGB bytes across halfwords).
	/// @param destination Receives Hardware::VRAM_WIDTH x Hardware::VRAM_HEIGHT halfwords.
	void copyToNativeResolution(std::vector<uint16_t>& destination) const {
		destination.resize(Hardware::VRAM_WIDTH * Hardware::VRAM_HEIGHT);
		for (uint32_t row = 0; row < Hardware::VRAM_HEIGHT; row++) {
			for (uint32_t column = 0; column < Hardware::VRAM_WIDTH; column++) {
				destination[row * Hardware::VRAM_WIDTH + column] = readPixel(column, row);
			}
		}
	}


    /// @brief Sets the top-left offset in VRAM where the display controller samples video output.
    /// @param x Top-left X coordinate in VRAM (even-aligned per PS1 hardware specs).
    /// @param y Top-left Y coordinate in VRAM.
    void setDisplayArea(uint16_t x, uint16_t y) {
        displayAreaX = x & (Hardware::VRAM_WIDTH - 2); // PS1 requires even-aligned X
        displayAreaY = y & (Hardware::VRAM_HEIGHT - 1);
    }


    /// @brief Sets the active display output resolution.
    /// @param width Display width in pixels (e.g. 256, 320, 368, 512, 640).
    /// @param height Display height in pixels (e.g. 240, 480).
    void setDisplayDimensions(uint16_t width, uint16_t height) {
        displayWidth = width;
        displayHeight = height;
    }


    /// @brief Gets the current display start X coordinate in VRAM.
    uint16_t getDisplayAreaX() const { return displayAreaX; }


    /// @brief Gets the current display start Y coordinate in VRAM.
    uint16_t getDisplayAreaY() const { return displayAreaY; }


    /// @brief Gets the current display frame width in pixels.
    uint16_t getDisplayWidth() const { return displayWidth; }


    /// @brief Gets the current display frame height in pixels.
    uint16_t getDisplayHeight() const { return displayHeight; }

private:
    uint32_t internalResolutionScale;
	uint32_t scaledWidth;
    std::vector<uint16_t> data;

	// A native-resolution copy of the image above (empty at native scale, where the image is already native). Entry (x, y) always equals the scaled pixel at (x * scale, y * scale).
	// All writes to `data` are in this class, and each one keeps this copy in step.
	std::vector<uint16_t> nativeMirror;

    uint16_t displayAreaX = 0;
    uint16_t displayAreaY = 0;
    uint16_t displayWidth = Hardware::GPU_DEFAULT_DISPLAY_WIDTH;
    uint16_t displayHeight = Hardware::GPU_DEFAULT_DISPLAY_HEIGHT;
};