#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include "Rasterizer.h"


void Rasterizer::setTextureWindow(uint8_t maskX, uint8_t maskY, uint8_t offsetX, uint8_t offsetY) {
    textureWindowMaskX = maskX;
    textureWindowMaskY = maskY;
    textureWindowOffsetX = offsetX;
    textureWindowOffsetY = offsetY;
}


void Rasterizer::setMaskSettings(bool setMask, bool preserveMask) {
    maskForceSet = setMask;
    maskPreserve = preserveMask;
}


void Rasterizer::setTexturePage(uint16_t baseX, uint16_t baseY, uint8_t colorDepth, uint8_t semiTransparency) {
    texturePageBaseX = baseX;
    texturePageBaseY = baseY;
    texturePageColorDepth = colorDepth;
    texturePageSemiTransparency = semiTransparency;
}


void Rasterizer::setTextureFlip(bool flipX, bool flipY) {
    textureFlipX = flipX;
    textureFlipY = flipY;
}


void Rasterizer::setDrawingArea(uint16_t left, uint16_t top, uint16_t right, uint16_t bottom) {
    drawingAreaLeft = left;
    drawingAreaTop = top;
    drawingAreaRight = right;
    drawingAreaBottom = bottom;
}


void Rasterizer::setDrawingAreaTopLeft(uint16_t left, uint16_t top) {
    drawingAreaLeft = left;
    drawingAreaTop = top;
}


void Rasterizer::setDrawingAreaBottomRight(uint16_t right, uint16_t bottom) {
    drawingAreaRight = right;
    drawingAreaBottom = bottom;
}


void Rasterizer::setDrawingOffset(int16_t offsetX, int16_t offsetY) {
    drawingOffsetX = offsetX;
    drawingOffsetY = offsetY;
}


void Rasterizer::drawPolygon(const Vertex* vertices, int vertexCount, bool isTextured, bool isSemiTransparent, bool isRawTexture, bool isGouraud, uint16_t colorLookupTableX, uint16_t colorLookupTableY) {
    if (isTextured) loadCLUT(colorLookupTableX, colorLookupTableY);

    Vertex offsetVertices[4]; // where the hardware puts the vertices: whole pixels, scaled up
    Vertex drawVertices[4];   // where they are drawn: the same, or the GTE's unrounded position when there is one
    bool everyVertexHasDepth = true;

    for (int index = 0; index < vertexCount; index++) {
        offsetVertices[index] = vertices[index];
        offsetVertices[index].x += drawingOffsetX;
        offsetVertices[index].y += drawingOffsetY;
        offsetVertices[index].x *= internalResolutionScale;
        offsetVertices[index].y *= internalResolutionScale;

        drawVertices[index] = offsetVertices[index];
        if (subpixelGeometry && vertices[index].hasPrecise) {
            // Positions live on a grid of 1/internalResolutionScale of a native pixel
            drawVertices[index].x = static_cast<int16_t>(std::lround((vertices[index].preciseX + drawingOffsetX) * internalResolutionScale));
            drawVertices[index].y = static_cast<int16_t>(std::lround((vertices[index].preciseY + drawingOffsetY) * internalResolutionScale));
        }

        if (!vertices[index].hasPrecise || !(vertices[index].preciseW > 0.0f)) everyVertexHasDepth = false;
    }

    const bool perspectiveCorrect = perspectiveTextures && isTextured && everyVertexHasDepth;

    // Real hardware silently drops any triangle with an edge wider than 1023 or taller than 511. That is judged on the whole-pixel positions, so subpixel drawing can't change which triangles disappear.
    auto tooLarge = [this](const Vertex& a, const Vertex& b) {
        return std::abs(a.x - b.x) > 1023 * internalResolutionScale || std::abs(a.y - b.y) > 511 * internalResolutionScale;
    };

    // Quads are two triangles: (V0, V1, V2) and (V1, V2, V3). The vertex order matters because the attribute interpolation is anchored to the first vertex it is given.
    auto drawOne = [&](int first, int second, int third) {
        if (tooLarge(offsetVertices[first], offsetVertices[second]) || tooLarge(offsetVertices[second], offsetVertices[third]) || tooLarge(offsetVertices[third], offsetVertices[first])) return;
        drawTriangle(drawVertices[first], drawVertices[second], drawVertices[third], isTextured, isSemiTransparent, isRawTexture, isGouraud, colorLookupTableX, colorLookupTableY, perspectiveCorrect);
    };

    drawOne(0, 1, 2);
    if (vertexCount == 4) drawOne(1, 2, 3);
}


void Rasterizer::drawRectangle(int16_t x, int16_t y, uint16_t width, uint16_t height, uint32_t flatColor, bool isTextured, bool isSemiTransparent, bool isRawTexture, uint8_t textureCoordinateU, uint8_t textureCoordinateV, uint16_t colorLookupTableX, uint16_t colorLookupTableY) {
    int16_t originX = x + drawingOffsetX;
    int16_t originY = y + drawingOffsetY;

    if (isTextured) loadCLUT(colorLookupTableX, colorLookupTableY);

    const int colorRed = flatColor & 0xFF;
    const int colorGreen = (flatColor >> 8) & 0xFF;
    const int colorBlue = (flatColor >> 16) & 0xFF;

    const uint16_t flatPacked = packColor(colorRed, colorGreen, colorBlue, 0, 0, false);

    const int startU = (textureFlipX && kFlipXForcesOddStart) ? (textureCoordinateU | 1) : textureCoordinateU;
    const int startV = (textureFlipY && kFlipYForcesOddStart) ? (textureCoordinateV | 1) : textureCoordinateV;

    // Rectangles strictly obey the hardware clipping plane. Work out which rows/columns survive it up front (instead of testing every pixel); everything below only depends on (row, column), so skipping the clipped ones changes nothing.
    const int columnFirst = std::max(0, static_cast<int>(static_cast<int16_t>(drawingAreaLeft)) - originX);
    const int columnLast = std::min(static_cast<int>(width) - 1, static_cast<int>(static_cast<int16_t>(drawingAreaRight)) - originX);
    const int rowFirst = std::max(0, static_cast<int>(static_cast<int16_t>(drawingAreaTop)) - originY);
    const int rowLast = std::min(static_cast<int>(height) - 1, static_cast<int>(static_cast<int16_t>(drawingAreaBottom)) - originY);

    drawCost += Hardware::GPU_COST_PRIMITIVE_SETUP;
    if (rowLast >= rowFirst && columnLast >= columnFirst) {
        const double perPixel = Hardware::GPU_COST_PIXEL_BASE + (isTextured ? Hardware::GPU_COST_PIXEL_TEXTURED : 0.0);
        drawCost += double(rowLast - rowFirst + 1) * (double(columnLast - columnFirst + 1) * perPixel + Hardware::GPU_COST_ROW_SETUP);
    }

    // Renders one row of the rectangle. Rows don't depend on each other, so different rows can run on different threads.
	auto renderRow = [&](int row, int64_t& blendedAccumulator) {
        for (int column = columnFirst; column <= columnLast; column++) {
            int16_t pixelX = originX + column;
            int16_t pixelY = originY + row;

            uint16_t color = flatPacked;

            // Untextured rectangles blend every pixel. Textured ones decide per texel.
            bool blendThisPixel = isSemiTransparent && !isTextured;

            if (isTextured) {
                int textureCoordinateX = startU + (textureFlipX ? -column : column);
                int textureCoordinateY = startV + (textureFlipY ? -row : row);

                textureCoordinateX = (textureCoordinateX & ~(textureWindowMaskX * 8)) | ((textureWindowOffsetX & textureWindowMaskX) * 8);
                textureCoordinateY = (textureCoordinateY & ~(textureWindowMaskY * 8)) | ((textureWindowOffsetY & textureWindowMaskY) * 8);

                // PS1 textures are strictly bound to 256x256 pages
                textureCoordinateX &= 0xFF;
                textureCoordinateY &= 0xFF;

                uint16_t texel = sampleTexture(textureCoordinateX, textureCoordinateY, colorLookupTableX, colorLookupTableY);

                if (texel == 0) continue;

                blendThisPixel = isSemiTransparent && (texel & 0x8000);

                if (!isRawTexture) {
                    // 5-bit texel x 8-bit color, no dither for rectangles. Texel bit 15 is kept.
                    color = packColor(modulate(texel & 0x1F, colorRed),
                                      modulate((texel >> 5) & 0x1F, colorGreen),
                                      modulate((texel >> 10) & 0x1F, colorBlue),
                                      pixelX, pixelY, false) | (texel & 0x8000);
                }
                else {
                    color = texel;
                }
            }

            // An opaque, unmasked pixel gives its whole block the same color
			if (!maskPreserve && !blendThisPixel) {
				vram.writePixel(pixelX, pixelY, maskForceSet ? (color | 0x8000) : color);
				continue;
			}

			// Otherwise every scaled pixel of the block reads its own background, so a fade or a shadow keeps the detail drawn underneath it
			for (int subRow = 0; subRow < internalResolutionScale; subRow++) {
				for (int subColumn = 0; subColumn < internalResolutionScale; subColumn++) {
					const int scaledX = pixelX * internalResolutionScale + subColumn;
					const int scaledY = pixelY * internalResolutionScale + subRow;
					const uint16_t background = vram.readScaledPixel(scaledX, scaledY);

					if (maskPreserve && (background & 0x8000)) continue;

					uint16_t scaledColor = color;
					if (blendThisPixel) {
						if (subRow == 0 && subColumn == 0) blendedAccumulator++; // once per native pixel, so the emulated GPU time doesn't depend on the scale
						scaledColor = blendSemiTransparent(background, color) | (color & 0x8000);
					}
					if (maskForceSet) scaledColor |= 0x8000;
					vram.writeScaledPixel(scaledX, scaledY, scaledColor);
				}
			}
        }
    };

    int64_t blendedPixels = 0;
	const int rowCount = rowLast - rowFirst + 1;
	const int columnCount = columnLast - columnFirst + 1;

	if (workerPool && rowCount > 0 && columnCount > 0 && int64_t(rowCount) * columnCount * internalResolutionScale * internalResolutionScale >= parallelMinimumPixelCount) {
		struct alignas(128) ThreadBlendedPixels { int64_t count = 0; };
		ThreadBlendedPixels threadBlendedPixels[RasterWorkerPool::maximumThreadCount];

		auto renderRowOnThread = [&](int rowIndex, int threadIndex) {
			renderRow(rowFirst + rowIndex, threadBlendedPixels[threadIndex].count);
		};
		workerPool->run(rowCount, renderRowOnThread);

		for (const ThreadBlendedPixels& threadCount : threadBlendedPixels) blendedPixels += threadCount.count;
	}
	else {
		for (int row = rowFirst; row <= rowLast; row++) {
			renderRow(row, blendedPixels);
		}
	}

	drawCost += double(blendedPixels) * Hardware::GPU_COST_PIXEL_BLEND;
}


void Rasterizer::fillRectangle(uint16_t x, uint16_t y, uint16_t width, uint16_t height, uint16_t color) {
	drawCost += 46.0 + double(height) * (width / 8.0 + 9.0);   // block fills are fast on hardware

	// The PS1 Block Fill command explicitly ignores both the Drawing Offset and the Drawing Area clip. It wraps around the 1024x512 VRAM edges.
    for (uint16_t row = 0; row < height; row++) {
        for (uint16_t column = 0; column < width; column++) {
            uint16_t pixelX = (x + column) & (Hardware::VRAM_WIDTH - 1);
            uint16_t pixelY = (y + row) & (Hardware::VRAM_HEIGHT - 1);

            vram.writePixel(pixelX, pixelY, color);
        }
    }
}


void Rasterizer::drawLine(const Vertex& vertex0, const Vertex& vertex1, bool isSemiTransparent, bool isGouraud) {
	int startX = vertex0.x + drawingOffsetX;
	int startY = vertex0.y + drawingOffsetY;
	int endX = vertex1.x + drawingOffsetX;
	int endY = vertex1.y + drawingOffsetY;
	uint32_t startColor = vertex0.color;
	uint32_t endColor = vertex1.color;

	const int absoluteDeltaX = std::abs(endX - startX);
	const int absoluteDeltaY = std::abs(endY - startY);
	if (absoluteDeltaX > 1023 || absoluteDeltaY > 511) return;

	const int stepCount = std::max(absoluteDeltaX, absoluteDeltaY);

	// Hardware always walks the line left to right (colors travel with their endpoints)
	if (startX >= endX && stepCount > 0) {
		std::swap(startX, endX);
		std::swap(startY, endY);
		std::swap(startColor, endColor);
	}

	// From here on the line lives in scaled coordinates. `stepCount` stays native, the emulated GPU time must not depend on the scale.
	startX *= internalResolutionScale;
	startY *= internalResolutionScale;
	endX *= internalResolutionScale;
	endY *= internalResolutionScale;
	const int scaledStepCount = stepCount * internalResolutionScale;

	// Position steps have 32 fractional bits and round away from zero
	auto divideAwayFromZero = [scaledStepCount](int64_t delta) -> int64_t {
		delta *= (int64_t(1) << 32);
		if (delta < 0) delta -= scaledStepCount - 1;
		if (delta > 0) delta += scaledStepCount - 1;
		return delta / scaledStepCount;
	};

	int64_t stepX = 0, stepY = 0, stepRed = 0, stepGreen = 0, stepBlue = 0;
	if (stepCount > 0) {
		stepX = divideAwayFromZero(endX - startX);
		stepY = divideAwayFromZero(endY - startY);
		if (isGouraud) {
			stepRed   = (int64_t(int(endColor & 0xFF) - int(startColor & 0xFF)) * 4096) / scaledStepCount;
			stepGreen = (int64_t(int((endColor >> 8) & 0xFF) - int((startColor >> 8) & 0xFF)) * 4096) / scaledStepCount;
			stepBlue  = (int64_t(int((endColor >> 16) & 0xFF) - int((startColor >> 16) & 0xFF)) * 4096) / scaledStepCount;
		}
	}

	// Start at the pixel center minus a tiny epsilon. X always gets the epsilon, Y only when it is decreasing.
	const int64_t one = int64_t(1) << 32;
	int64_t currentX = int64_t(startX) * one + ((int64_t(internalResolutionScale) * one) >> 1) - 1024;
	int64_t currentY = int64_t(startY) * one + ((int64_t(internalResolutionScale) * one) >> 1) - (stepY < 0 ? 1024 : 0);
	int64_t currentRed   = (int64_t(startColor & 0xFF) << 12) + 0x800;
	int64_t currentGreen = (int64_t((startColor >> 8) & 0xFF) << 12) + 0x800;
	int64_t currentBlue  = (int64_t((startColor >> 16) & 0xFF) << 12) + 0x800;

	const bool ditherThisDraw = ditherEnabled;

	drawCost += Hardware::GPU_COST_PRIMITIVE_SETUP + double(stepCount) * (Hardware::GPU_COST_PIXEL_BASE + (isSemiTransparent ? Hardware::GPU_COST_PIXEL_BLEND : 0.0));

	const bool isHorizontalMajor = absoluteDeltaX >= absoluteDeltaY;
	const int thicknessStart = -(internalResolutionScale - 1) / 2;
	const int clipLeft = static_cast<int16_t>(drawingAreaLeft) * internalResolutionScale;
	const int clipRight = (static_cast<int16_t>(drawingAreaRight) + 1) * internalResolutionScale - 1;
	const int clipTop = static_cast<int16_t>(drawingAreaTop) * internalResolutionScale;
	const int clipBottom = (static_cast<int16_t>(drawingAreaBottom) + 1) * internalResolutionScale - 1;

	for (int step = 0; step <= scaledStepCount; step++, currentX += stepX, currentY += stepY, currentRed += stepRed, currentGreen += stepGreen, currentBlue += stepBlue) {
		const int centerX = static_cast<int>(currentX >> 32);
		const int centerY = static_cast<int>(currentY >> 32);

		const uint16_t color = packColor(static_cast<int>(currentRed >> 12), static_cast<int>(currentGreen >> 12), static_cast<int>(currentBlue >> 12), centerX, centerY, ditherThisDraw);

		// Horizontal-major lines are thickened vertically, vertical-major ones horizontally
		for (int thickness = 0; thickness < internalResolutionScale; thickness++) {
			const int pixelX = centerX + (isHorizontalMajor ? 0 : thicknessStart + thickness);
			const int pixelY = centerY + (isHorizontalMajor ? thicknessStart + thickness : 0);

			if (pixelX < clipLeft || pixelX > clipRight || pixelY < clipTop || pixelY > clipBottom) continue;

			const uint16_t background = vram.readScaledPixel(pixelX, pixelY);
			if (maskPreserve && (background & 0x8000)) continue;

			uint16_t pixelColor = color;
			if (isSemiTransparent) pixelColor = blendSemiTransparent(background, color);
			if (maskForceSet) pixelColor |= 0x8000;
			vram.writeScaledPixel(pixelX, pixelY, pixelColor);
		}
	}
}


void Rasterizer::invalidateCache() {
	cachedClutTag = 0xFFFFFFFF;
	cachedClut4BitValid = false;
	cachedClut8BitValid = false;
}



//Privates
uint16_t Rasterizer::packColor(int red, int green, int blue, int pixelX, int pixelY, bool dither) {
    if (dither) {
        const int offset = kDitherTable[pixelY & 3][pixelX & 3];
        red += offset;
        green += offset;
        blue += offset;
    }

    red = std::clamp(red, 0, 255);
    green = std::clamp(green, 0, 255);
    blue = std::clamp(blue, 0, 255);
    return static_cast<uint16_t>((red >> 3) | ((green >> 3) << 5) | ((blue >> 3) << 10));
}


bool Rasterizer::isTopLeftEdge(int16_t startX, int16_t startY, int16_t endX, int16_t endY) const {
	int deltaX = endX - startX;
	int deltaY = endY - startY;
	return (deltaY == 0 && deltaX > 0) || deltaY < 0;
}


void Rasterizer::loadCLUT(uint16_t clutX, uint16_t clutY) {
    if (texturePageColorDepth == 2) return; // 15-bit textures bypass CLUT completely

    uint32_t currentTag = (static_cast<uint32_t>(clutY) << 16) | clutX;

    if (currentTag != cachedClutTag) {
        cachedClutTag = currentTag;
        cachedClut4BitValid = false;
        cachedClut8BitValid = false;
    }

    if (texturePageColorDepth == 0) { // 4-bit
        if (!cachedClut4BitValid) {
            for (int i = 0; i < 16; i++) {
                activeCLUT[i] = vram.readPixel((clutX + i) & 0x3FF, clutY & 0x1FF);
            }
            cachedClut4BitValid = true;
        }
    }
    else if (texturePageColorDepth == 1) { // 8-bit
        if (!cachedClut8BitValid) {
            // CRITICAL: Fetch ALL 256 colors from 0, overwriting the first 16 if they existed.
            for (int i = 0; i < 256; i++) {
                activeCLUT[i] = vram.readPixel((clutX + i) & 0x3FF, clutY & 0x1FF);
            }
            cachedClut4BitValid = true;
            cachedClut8BitValid = true;
        }
    }
}


void Rasterizer::drawTriangle(const Vertex& vertex0, const Vertex& vertex1, const Vertex& vertex2, bool isTextured, bool isSemiTransparent, bool isRawTexture, bool isGouraud, uint16_t colorLookupTableX, uint16_t colorLookupTableY, bool perspectiveCorrect) {
	// Signed area in the ORIGINAL vertex order. It is the denominator of the attribute gradients below.
	const int32_t denominator = edgeFunction(vertex0.x, vertex0.y, vertex1.x, vertex1.y, vertex2.x, vertex2.y);
	if (denominator == 0) return; // Degenerate triangle

	// Winding-normalized copies, used only for the edge (coverage) test
	Vertex first = vertex0;
	Vertex second = vertex1;
	Vertex third = vertex2;
	if (denominator < 0) {
		std::swap(second, third);
	}

	int16_t minX = std::min({first.x, second.x, third.x});
	int16_t maxX = std::max({first.x, second.x, third.x});
	int16_t minY = std::min({first.y, second.y, third.y});
	int16_t maxY = std::max({first.y, second.y, third.y});

	minX = std::max((int16_t)0, minX);
	maxX = std::min((int16_t)(Hardware::VRAM_WIDTH * internalResolutionScale - 1), maxX);
	minY = std::max((int16_t)0, minY);
	maxY = std::min((int16_t)(Hardware::VRAM_HEIGHT * internalResolutionScale - 1), maxY);

	clipToDrawingArea(minX, maxX, minY, maxY);

	// The GPU does not do per-pixel barycentric weights. It derives a per-attribute gradient (d/dx, d/dy)
	// in fixed point (12 fractional bits), anchors it at the first vertex with a +0.5 rounding bias,
	// and steps from there. The truncation in these gradients is what real UV/color interpolation looks like.
	struct Plane { int32_t dx = 0; int32_t dy = 0; };

	auto makePlane = [&](int c0, int c1, int c2) -> Plane {
		const int64_t numeratorX = int64_t(c1 - c0) * (vertex2.y - vertex0.y) - int64_t(c2 - c0) * (vertex1.y - vertex0.y);
		const int64_t numeratorY = int64_t(c2 - c0) * (vertex1.x - vertex0.x) - int64_t(c1 - c0) * (vertex2.x - vertex0.x);
		Plane plane;
		plane.dx = static_cast<int32_t>(numeratorX * 4096 / denominator);
		plane.dy = static_cast<int32_t>(numeratorY * 4096 / denominator);
		return plane;
	};

	// Anchor = the first vertex as given (hardware does not sort by Y for attribute interpolation)
	const Vertex* anchor = &vertex0;

	Plane planeRed, planeGreen, planeBlue, planeU, planeV;
	if (isGouraud) {
		planeRed   = makePlane(vertex0.color & 0xFF, vertex1.color & 0xFF, vertex2.color & 0xFF);
		planeGreen = makePlane((vertex0.color >> 8) & 0xFF, (vertex1.color >> 8) & 0xFF, (vertex2.color >> 8) & 0xFF);
		planeBlue  = makePlane((vertex0.color >> 16) & 0xFF, (vertex1.color >> 16) & 0xFF, (vertex2.color >> 16) & 0xFF);
	}
	if (isTextured) {
		planeU = makePlane(vertex0.u, vertex1.u, vertex2.u);
		planeV = makePlane(vertex0.v, vertex1.v, vertex2.v);
	}

	// Perspective-correct texturing: u/w, v/w and 1/w are linear across the screen, so each gets a plane, and U and V come back from a divide per pixel
	struct FloatPlane { double dx = 0.0; double dy = 0.0; };

	auto makeFloatPlane = [&](double c0, double c1, double c2) -> FloatPlane {
		FloatPlane plane;
		plane.dx = ((c1 - c0) * (vertex2.y - vertex0.y) - (c2 - c0) * (vertex1.y - vertex0.y)) / denominator;
		plane.dy = ((c2 - c0) * (vertex1.x - vertex0.x) - (c1 - c0) * (vertex2.x - vertex0.x)) / denominator;
		return plane;
	};

	FloatPlane planeUOverW, planeVOverW, planeOneOverW;
	double anchorUOverW = 0.0, anchorVOverW = 0.0, anchorOneOverW = 0.0;
	if (perspectiveCorrect) {
		const double reciprocal0 = 1.0 / vertex0.preciseW;
		const double reciprocal1 = 1.0 / vertex1.preciseW;
		const double reciprocal2 = 1.0 / vertex2.preciseW;
		anchorUOverW = vertex0.u * reciprocal0;
		anchorVOverW = vertex0.v * reciprocal0;
		anchorOneOverW = reciprocal0;
		planeUOverW = makeFloatPlane(anchorUOverW, vertex1.u * reciprocal1, vertex2.u * reciprocal2);
		planeVOverW = makeFloatPlane(anchorVOverW, vertex1.v * reciprocal1, vertex2.v * reciprocal2);
		planeOneOverW = makeFloatPlane(anchorOneOverW, reciprocal1, reciprocal2);
	}

	const bool isEdge0TopLeft = isTopLeftEdge(second.x, second.y, third.x, third.y);
	const bool isEdge1TopLeft = isTopLeftEdge(third.x, third.y, first.x, first.y);
	const bool isEdge2TopLeft = isTopLeftEdge(first.x, first.y, second.x, second.y);

	// Dither applies to Gouraud polygons and to texture-modulated polygons (not raw textures, not flat untextured)
	const bool ditherThisDraw = ditherEnabled && (isGouraud || (isTextured && !isRawTexture));

	if (minX > maxX || minY > maxY) return;

	// A pixel is inside when all three edge functions are >= bias, where bias is 0 for a top/left edge (a pixel exactly on
	// it belongs to the triangle) and 1 otherwise (it must be strictly inside). Each edge function is linear, so along one
	// scanline the covered pixels form a single span that can be solved for exactly with integer division. This visits
	// the same pixels as testing every pixel of the bounding box, without testing the ones outside the triangle.
	struct Edge {
		int32_t valueAtRowStart;  // edge function at (minX, current row)
		int32_t stepPerPixel;     // change per +1 in x
		int32_t stepPerRow;       // change per +1 in y
		int32_t bias;
	};
	auto makeEdge = [&](const Vertex& a, const Vertex& b, bool topLeft) -> Edge {
		Edge edge;
		edge.valueAtRowStart = edgeFunction(a.x, a.y, b.x, b.y, minX, minY);
		edge.stepPerPixel = -(b.y - a.y);
		edge.stepPerRow = b.x - a.x;
		edge.bias = topLeft ? 0 : 1;
		return edge;
	};
	Edge edges[3] = {
		makeEdge(second, third, isEdge0TopLeft),
		makeEdge(third, first, isEdge1TopLeft),
		makeEdge(first, second, isEdge2TopLeft),
	};


	// The +0.5 rounding bias below belongs to the hardware's corner-sampled lookup. Scaled samples in the right/bottom part of a native pixel would round to the next texel (or color step), so the attributes are evaluated half a native pixel, (N - 1) / 2 scaled pixels, up-left of the sample. That is a fraction of a scaled pixel for even N, which is why it is subtracted from the value and not from the coordinates.
	auto attributeAtRowSpanStart = [&](const Plane& plane, int anchorValue, int startX, int pixelY) -> int64_t {
		return (int64_t(anchorValue) << 12) + 0x800
			+ int64_t(plane.dx) * (startX - anchor->x)
			+ int64_t(plane.dy) * (pixelY - anchor->y)
			- int64_t(plane.dx + plane.dy) * (internalResolutionScale - 1) / 2;
	};

	// The same half-native-pixel sampling shift as above, for the float planes
	const double samplingShift = (internalResolutionScale - 1) / 2.0;
	auto floatAttributeAtRowSpanStart = [&](const FloatPlane& plane, double anchorValue, int startX, int pixelY) -> double {
		return anchorValue + plane.dx * (startX - anchor->x - samplingShift) + plane.dy * (pixelY - anchor->y - samplingShift);
	};

	const int anchorRed   = vertex0.color & 0xFF;
	const int anchorGreen = (vertex0.color >> 8) & 0xFF;
	const int anchorBlue  = (vertex0.color >> 16) & 0xFF;

	// Native sampling never leaves the texel range of the triangle's own vertices, finer samples at scale can, which would pull in texels of the neighbouring tile
	const int minimumU = std::min({vertex0.u, vertex1.u, vertex2.u});
	const int maximumU = std::max({vertex0.u, vertex1.u, vertex2.u});
	const int minimumV = std::min({vertex0.v, vertex1.v, vertex2.v});
	const int maximumV = std::max({vertex0.v, vertex1.v, vertex2.v});

	drawCost += Hardware::GPU_COST_PRIMITIVE_SETUP;
	const double perPixelCost = Hardware::GPU_COST_PIXEL_BASE + (isTextured ? Hardware::GPU_COST_PIXEL_TEXTURED : 0.0);
	
	// Renders the rows firstRow, firstRow + rowStride, ... up to maxY. Rows don't depend on each other, so interleaved slices of one triangle can run on different threads: they write different VRAM rows and read only values that are fixed for the whole triangle.
	auto renderRow = [&](int pixelY, double& costAccumulator, int64_t& blendedAccumulator) {
		Edge rowEdges[3] = { edges[0], edges[1], edges[2] };
		for (Edge& edge : rowEdges) edge.valueAtRowStart += edge.stepPerRow * (pixelY - minY);

		// Solve for the span [spanFirst, spanLast] of x in [minX, maxX] covered on this row
		int spanFirst = minX;
		int spanLast = maxX;
		for (int edgeIndex = 0; edgeIndex < 3 && spanFirst <= spanLast; edgeIndex++) {
			const Edge& edge = rowEdges[edgeIndex];
			const int64_t slack = int64_t(edge.valueAtRowStart) - edge.bias; // need slack + stepPerPixel * k >= 0, k = x - minX
			if (edge.stepPerPixel == 0) {
				if (slack < 0) spanFirst = maxX + 1; // whole row outside
			}
			else if (edge.stepPerPixel > 0) {
				if (slack < 0) { // first k that makes it non-negative
					const int64_t firstK = (-slack + edge.stepPerPixel - 1) / edge.stepPerPixel;
					spanFirst = std::max<int64_t>(spanFirst, minX + firstK);
				}
			}
			else {
				if (slack < 0) spanFirst = maxX + 1; // already negative and getting more negative
				else spanLast = std::min<int64_t>(spanLast, minX + slack / (-int64_t(edge.stepPerPixel)));
			}
		}

		if (spanFirst > spanLast) return;

		// Charged for what native hardware would have drawn, so the emulated GPU takes the same time at any scale: only the pixels at native positions, on native rows
		if (pixelY % internalResolutionScale == 0) {
			const int nativePixelCount = spanLast / internalResolutionScale - (spanFirst + internalResolutionScale - 1) / internalResolutionScale + 1;
			if (nativePixelCount > 0) costAccumulator += double(nativePixelCount) * perPixelCost + Hardware::GPU_COST_ROW_SETUP;
		}


		int64_t valueRed = 0, valueGreen = 0, valueBlue = 0, valueU = 0, valueV = 0;
		if (isGouraud) {
			valueRed   = attributeAtRowSpanStart(planeRed,   anchorRed,   spanFirst, pixelY);
			valueGreen = attributeAtRowSpanStart(planeGreen, anchorGreen, spanFirst, pixelY);
			valueBlue  = attributeAtRowSpanStart(planeBlue,  anchorBlue,  spanFirst, pixelY);
		}
		if (isTextured) {
			valueU = attributeAtRowSpanStart(planeU, anchor->u, spanFirst, pixelY);
			valueV = attributeAtRowSpanStart(planeV, anchor->v, spanFirst, pixelY);
		}

		double rowUOverW = 0.0, rowVOverW = 0.0, rowOneOverW = 0.0; // the values at spanFirst
		if (perspectiveCorrect) {
			rowUOverW = floatAttributeAtRowSpanStart(planeUOverW, anchorUOverW, spanFirst, pixelY);
			rowVOverW = floatAttributeAtRowSpanStart(planeVOverW, anchorVOverW, spanFirst, pixelY);
			rowOneOverW = floatAttributeAtRowSpanStart(planeOneOverW, anchorOneOverW, spanFirst, pixelY);
		}

		// Consecutive scaled pixels mostly land in the same texel, so the last lookup is reused
		int lastTextureCoordinateX = -1;
		int lastTextureCoordinateY = -1;
		uint16_t lastTexel = 0;

		for (int pixelX = spanFirst; pixelX <= spanLast; pixelX++,
			valueRed += planeRed.dx, valueGreen += planeGreen.dx, valueBlue += planeBlue.dx, valueU += planeU.dx, valueV += planeV.dx) {

			int shadeRed = anchorRed;
			int shadeGreen = anchorGreen;
			int shadeBlue = anchorBlue;

			if (isGouraud) {
				shadeRed   = std::clamp(static_cast<int>(valueRed >> 12),   0, 255);
				shadeGreen = std::clamp(static_cast<int>(valueGreen >> 12), 0, 255);
				shadeBlue  = std::clamp(static_cast<int>(valueBlue >> 12),  0, 255);
			}

			uint16_t finalColor;

			bool blendThisPixel = isSemiTransparent && !isTextured;

			if (isTextured) {
				int textureCoordinateX, textureCoordinateY;
				if (perspectiveCorrect) {
					const double pixelOffset = pixelX - spanFirst;
					const double oneOverW = rowOneOverW + planeOneOverW.dx * pixelOffset;
					const double reciprocal = oneOverW > 1e-9 ? 1.0 / oneOverW : 0.0;
					textureCoordinateX = std::clamp(static_cast<int>(std::floor((rowUOverW + planeUOverW.dx * pixelOffset) * reciprocal + 0.5)), minimumU, maximumU);
					textureCoordinateY = std::clamp(static_cast<int>(std::floor((rowVOverW + planeVOverW.dx * pixelOffset) * reciprocal + 0.5)), minimumV, maximumV);
				}
				else {
					textureCoordinateX = std::clamp(static_cast<int>(valueU >> 12), minimumU, maximumU);
					textureCoordinateY = std::clamp(static_cast<int>(valueV >> 12), minimumV, maximumV);
				}

				textureCoordinateX = (textureCoordinateX & ~(textureWindowMaskX * 8)) | ((textureWindowOffsetX & textureWindowMaskX) * 8);
				textureCoordinateY = (textureCoordinateY & ~(textureWindowMaskY * 8)) | ((textureWindowOffsetY & textureWindowMaskY) * 8);

				textureCoordinateX &= 0xFF;
				textureCoordinateY &= 0xFF;

				if (textureCoordinateX != lastTextureCoordinateX || textureCoordinateY != lastTextureCoordinateY) {
					lastTexel = sampleTexture(textureCoordinateX, textureCoordinateY, colorLookupTableX, colorLookupTableY);
					lastTextureCoordinateX = textureCoordinateX;
					lastTextureCoordinateY = textureCoordinateY;
				}
				const uint16_t texel = lastTexel;
				
				if (texel == 0) continue; // 0x0000 is fully transparent in PS1 textures

				blendThisPixel = isSemiTransparent && (texel & 0x8000);

				if (!isRawTexture) {
					finalColor = packColor(modulate(texel & 0x1F, shadeRed),
					                       modulate((texel >> 5) & 0x1F, shadeGreen),
					                       modulate((texel >> 10) & 0x1F, shadeBlue),
					                       pixelX, pixelY, ditherThisDraw) | (texel & 0x8000);
				}
				else {
					finalColor = texel;
				}
			}
			else {
				finalColor = packColor(shadeRed, shadeGreen, shadeBlue, pixelX, pixelY, ditherThisDraw);
			}

			if (maskPreserve && (vram.readScaledPixel(pixelX, pixelY) & 0x8000)) {
				continue;
			}
			if (blendThisPixel) {
				if (pixelX % internalResolutionScale == 0 && pixelY % internalResolutionScale == 0) blendedAccumulator++; // native positions only, see the row cost above
				finalColor = blendSemiTransparent(vram.readScaledPixel(pixelX, pixelY), finalColor) | (finalColor & 0x8000);
			}
			if (maskForceSet) {
				finalColor |= 0x8000;
			}
			vram.writeScaledPixel(pixelX, pixelY, finalColor);
		}
	
	};

	int64_t blendedPixels = 0;
	const int rowCount = maxY - minY + 1;
	const int64_t boundingBoxPixelCount = int64_t(maxX - minX + 1) * rowCount;

	if (workerPool && boundingBoxPixelCount >= parallelMinimumPixelCount) {
		struct alignas(128) ThreadTotals { double cost = 0.0; int64_t blendedPixels = 0; };
		ThreadTotals threadTotals[RasterWorkerPool::maximumThreadCount];

		auto renderRowOnThread = [&](int rowIndex, int threadIndex) {
			renderRow(minY + rowIndex, threadTotals[threadIndex].cost, threadTotals[threadIndex].blendedPixels);
		};
		workerPool->run(rowCount, renderRowOnThread);

		for (const ThreadTotals& totals : threadTotals) {
			drawCost += totals.cost;
			blendedPixels += totals.blendedPixels;
		}
	}
	else {
		for (int pixelY = minY; pixelY <= maxY; pixelY++) {
			renderRow(pixelY, drawCost, blendedPixels);
		}
	}

	drawCost += double(blendedPixels) * Hardware::GPU_COST_PIXEL_BLEND;
}


uint16_t Rasterizer::blendSemiTransparent(uint16_t backgroundColor, uint16_t foregroundColor) const {
	int blendedChannels[3];

	for (int channel = 0; channel < 3; channel++) {
		int shift = channel * 5;
		int background = (backgroundColor >> shift) & 0x1F;
		int foreground = (foregroundColor >> shift) & 0x1F;
		int result = 0;

		switch (texturePageSemiTransparency) {
			case 0: result = (background + foreground) >> 1; break; // B/2 + F/2
			case 1: result = background + foreground; break;        // B + F
			case 2: result = background - foreground; break;        // B - F
			case 3: result = background + (foreground >> 2); break; // B + F/4
		}

		blendedChannels[channel] = std::clamp(result, 0, 31);
	}

	return blendedChannels[0] | (blendedChannels[1] << 5) | (blendedChannels[2] << 10);
}


void Rasterizer::clipToDrawingArea(int16_t& minX, int16_t& maxX, int16_t& minY, int16_t& maxY) {
    minX = std::max(minX, (int16_t)std::max(0, (int)drawingAreaLeft * internalResolutionScale));
    maxX = std::min(maxX, (int16_t)std::min((int)Hardware::VRAM_WIDTH * internalResolutionScale - 1, ((int)drawingAreaRight + 1) * internalResolutionScale - 1));
    minY = std::max(minY, (int16_t)std::max(0, (int)drawingAreaTop * internalResolutionScale));
    maxY = std::min(maxY, (int16_t)std::min((int)Hardware::VRAM_HEIGHT * internalResolutionScale - 1, ((int)drawingAreaBottom + 1) * internalResolutionScale - 1));
}


uint16_t Rasterizer::sampleTexture(int textureX, int textureY, uint16_t colorLookupTableX, uint16_t colorLookupTableY) {
    // The texture page sits at an arbitrary VRAM X, so a 8-bit / 15-bit texture can run off the right
    // edge of VRAM. Hardware wraps around to the left side rather than clamping or reading out of bounds.
    switch (texturePageColorDepth) {
        case 0: { // 4-bit CLUT
            int videoRamX = (texturePageBaseX + (textureX / 4)) & 0x3FF;
            int videoRamY = (texturePageBaseY + textureY) & 0x1FF;

            uint16_t pixelDataWord = vram.readPixel(videoRamX, videoRamY);
            int bitShift = (textureX % 4) * 4;
            uint8_t colorLookupTableIndex = (pixelDataWord >> bitShift) & 0xF;

            return activeCLUT[colorLookupTableIndex];
        }
        case 1: { // 8-bit CLUT
            int videoRamX = (texturePageBaseX + (textureX / 2)) & 0x3FF;
            int videoRamY = (texturePageBaseY + textureY) & 0x1FF;

            uint16_t pixelDataWord = vram.readPixel(videoRamX, videoRamY);
            int bitShift = (textureX % 2) * 8;
            uint8_t colorLookupTableIndex = (pixelDataWord >> bitShift) & 0xFF;

            return activeCLUT[colorLookupTableIndex];
        }
        default: { // 15-bit Direct (1 pixel per 16-bit word, no CLUT)
            int videoRamX = (texturePageBaseX + textureX) & 0x3FF;
            int videoRamY = (texturePageBaseY + textureY) & 0x1FF;

            return vram.readPixel(videoRamX, videoRamY);
        }
    }
}

