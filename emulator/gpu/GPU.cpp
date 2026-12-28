#include <algorithm>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <vector>
#include "GPU.h"
#include "core/EmulatorFatal.h"


GPU::GPU(const EnhancementSettings& enhancementSettings) : vram(std::clamp(enhancementSettings.internalResolutionScale, 1u, EnhancementSettings::maximumInternalResolutionScale)), rasterizer(vram) {
    rasterizer.setPrecisionOptions(enhancementSettings.subpixelGeometry, enhancementSettings.perspectiveCorrectTextures);
    writeGP1(0x00000000);
}


uint32_t GPU::readGP0() {
    if (vramReadWordsRemaining <= 0) {
        return gpuReadLatch;
    }

    uint16_t firstPixel = vram.readPixel(readTransferXCursor, readTransferYCursor);
    readTransferXCursor++;

    if (readTransferXCursor >= readTransferX + readTransferWidth) {
        readTransferXCursor = readTransferX;
        readTransferYCursor++;
    }

    uint16_t secondPixel = vram.readPixel(readTransferXCursor, readTransferYCursor);
    readTransferXCursor++;

    if (readTransferXCursor >= readTransferX + readTransferWidth) {
        readTransferXCursor = readTransferX;
        readTransferYCursor++;
    }

    vramReadWordsRemaining--;

    if (vramReadWordsRemaining <= 0) {
        gpuStatusRegister &= ~0x08000000; // Clear Bit 27
    }

    return static_cast<uint32_t>(firstPixel) | (static_cast<uint32_t>(secondPixel) << 16);
}


void GPU::writeGP0(uint32_t value) {
    if (wordsRemaining > 0 || parametersRemaining > 0) {
        continuePendingCommand(value);
        return;
    }

    beginNewCommand(value);
}


void GPU::writeGP0FromRAM(uint32_t value, uint32_t ramAddress) {
    wordRAMAddress = ramAddress;
    wordIsFromRAM = true;
    writeGP0(value);
    wordIsFromRAM = false;
}


void GPU::attachPreciseVertex(Rasterizer::Vertex& vertex, uint32_t positionWord) const {
    vertex.hasPrecise = false;
    if (!precisionVertices) return;

    if (wordIsFromRAM) {
        if (const PreciseVertex* precise = precisionVertices->find(wordRAMAddress, positionWord)) {
            vertex.preciseX = precise->x;
            vertex.preciseY = precise->y;
            vertex.preciseW = precise->w;
            vertex.hasPrecise = true;
            return;
        }
    }

    float weldedX, weldedY;
    if (precisionVertices->findWeld(positionWord, weldedX, weldedY)) {
        vertex.preciseX = weldedX;
        vertex.preciseY = weldedY;
        vertex.preciseW = 0.0f; // a polygon with a welded vertex is textured affinely
        vertex.hasPrecise = true;
    }
}


uint32_t GPU::readGP1() {
    if (busyCycles > 0) gpuStatusRegister &= ~0x14000000u; // bits 26 and 28: not ready while drawing
    else gpuStatusRegister |= 0x14000000u;
    
    updateDMARequestBit();
    return gpuStatusRegister;
}


void GPU::writeGP1(uint32_t value) {
    uint8_t commandType = (value >> 24) & 0x3F; // GP1 only decodes 6 bits: 40h..FFh mirror 00h..3Fh

    switch (commandType) {
        case 0x00: { // Reset GPU
            // Hardware reset clears all drawing bounds and windows
            rasterizer.setTextureWindow(0, 0, 0, 0);
            rasterizer.setTexturePage(0, 0, 0, 0);
            rasterizer.setDrawingArea(0, 0, 0, 0);
            rasterizer.setDrawingOffset(0, 0);
            rasterizer.setMaskSettings(false, false);
            rasterizer.setTextureFlip(false, false);
            rasterizer.setDither(false);
            rasterizer.invalidateCache();

            forceSetMaskBit = false;
            preserveMaskedPixels = false;
            textureWindowLatch = 0;
            drawingAreaTopLeftLatch = 0;
            drawingAreaBottomRightLatch = 0;
            drawingOffsetLatch = 0;

            wordsRemaining = 0;
            parametersRemaining = 0;
            vramReadWordsRemaining = 0;
            busyCycles = 0;

            // GPUSTAT after reset = 14802000h (note GP1(09h) is NOT affected by reset)
            gpuStatusRegister = 0x14802000u;

            // The rest of the reset is just the GP1 commands listed in the docs
            writeGP1(0x02000000); // ack irq
            writeGP1(0x03000001); // display off
            writeGP1(0x04000000); // dma off
            writeGP1(0x05000000); // display address (0,0)
            writeGP1(0x06000000 | 0x200 | ((0x200 + 256 * 10) << 12)); // display x1,x2
            writeGP1(0x07000000 | 0x010 | ((0x010 + 240) << 10));      // display y1,y2
            writeGP1(0x08000000); // display mode 256x240 NTSC
            break;
        }
        case 0x01: { // Reset Command Buffer
            wordsRemaining = 0;
            parametersRemaining = 0;
            break;
        }
        case 0x02: { // Acknowledge Interrupt
            gpuStatusRegister &= ~0x01000000; // Clear Bit 24
            break;
        }
        case 0x03: { // Display Enable
            uint32_t displayEnable = value & 0x01;
            gpuStatusRegister &= ~0x00800000; // Clear Bit 23
            gpuStatusRegister |= (displayEnable << 23);
            break; 
        }
        case 0x04: { // DMA Direction
            DMADirection = value & 0x3;
            gpuStatusRegister &= ~0x60000000; // Clear Bits 29-30
            gpuStatusRegister |= (static_cast<uint32_t>(DMADirection) << 29);
            updateDMARequestBit();
            break;
        }
        case 0x05: { // Start of Display Area
            uint16_t x = value & 0x3FF;
            uint16_t y = (value >> 10) & 0x1FF;
            vram.setDisplayArea(x, y);
            break;
        }
        case 0x06: { // Horizontal Display Range
            horizontalDisplayRangeX1 = value & 0xFFF;
            horizontalDisplayRangeX2 = (value >> 12) & 0xFFF;
            break;
        }
        case 0x07: { // Vertical Display Range
            verticalDisplayRangeY1 = value & 0x3FF;
            verticalDisplayRangeY2 = (value >> 10) & 0x3FF;
            break;
        }
        case 0x08: { // Display Mode
            uint32_t displayBits = value & 0x3F;
            uint32_t horizontalResolution2 = (value >> 6) & 0x01;
            gpuStatusRegister &= ~0x007F0000u; // Clear Bits 16-22
            gpuStatusRegister |= (displayBits << 17) | (horizontalResolution2 << 16);

            // GPUSTAT bit 13 reads as 1 while interlace is off (v2 GPU)
            if (!(value & 0x20)) gpuStatusRegister |= 0x00002000u;

            bool is480Lines = (value >> 2) & 0x1;
            uint16_t height = is480Lines ? 480 : 240;
            uint16_t width = 320;

            bool horizontalResolutionOverride = (value >> 6) & 0x01;
            if (horizontalResolutionOverride) {
                width = 368;
            } 
            else {
                switch (value & 0x03) {
                    case 0: width = 256; break;
                    case 1: width = 320; break;
                    case 2: width = 512; break;
                    case 3: width = 640; break;
                }
            }
            vram.setDisplayDimensions(width, height);
            break;
        }
        case 0x09: { // Allow Texture Disable (GP0(E1) bit 11 only takes effect when this is set)
            textureDisableAllowed = value & 1;
            break;
        }
        case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
        case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F: { // Get GPU Info (10h..1Fh mirror)
            switch (value & 0x0F) { // index 10h..FFFFFFh mirror 00h..0Fh on a v2 GPU
                case 2: gpuReadLatch = textureWindowLatch; break;
                case 3: gpuReadLatch = drawingAreaTopLeftLatch; break;
                case 4: gpuReadLatch = drawingAreaBottomRightLatch; break;
                case 5: gpuReadLatch = drawingOffsetLatch; break;
                case 7: gpuReadLatch = 2; break; // GPU version
                case 8: gpuReadLatch = 0; break;
                default: break;                  // "Returns nothing": latch unchanged
            }
            break;
        }
        default: {
            emulatorFatal(FatalCategory::Gpu, FatalMessage() << "Unhandled GP1 command header: 0x" << std::hex << static_cast<int>(commandType));
        }
    }
}


void GPU::advanceClock(int cycles) {
    if (busyCycles > 0) {
        busyCycles -= cycles;
        if (busyCycles < 0) busyCycles = 0;
    }
}


bool GPU::consumeInterruptRequest() {
    if (interruptRequestFired) {
        interruptRequestFired = false;
        return true;
    }

    return false;
}


void GPU::toggleFrameBit() { 
    gpuStatusRegister ^= 0x80000000; 

    // Check Bit 22 to see if the display is currently in Interlaced mode
    if (gpuStatusRegister & 0x00400000) { 
        gpuStatusRegister ^= 0x00002000;  // Toggle Bit 13 (Interlace Field)
    }
}



//Privates
void GPU::continuePendingCommand(uint32_t value) {
    uint8_t commandType = currentCommand >> 24;

    if ((commandType & 0xE0) == 0x40) { // Line rendering (0x40-0x5F)
        handleLineWord(value);
        return;
    }

    if ((commandType & 0xE0) == 0x60) { // Rectangles (0x60-0x7F): textured/semi-transparent/raw-texture/size-mode
        handleRectangleWord(value);
        return;
    }

    if ((commandType & 0xF0) == 0x30) { // Gouraud-shaded triangles/quads (0x30-0x3F): same story — textured, semi-transparent, raw-texture, and quad-vs-triangle
        handleGouraudPolygonWord(value);
        return;
    }

    if ((commandType & 0xF4) == 0x24) { // Textured, flat-shaded triangles/quads (0x24-0x27 and 0x2C-0x2F)
        handleTexturedPolygonWord(value);
        return;
    }

    switch (commandType) {
        case 0x02: { // Fill Rectangle in VRAM
            handleFillRectangleWord(value);
            break;
        }
        case 0x20: case 0x21: case 0x22: case 0x23: // Monotone Triangle
        case 0x28: case 0x29: case 0x2A: case 0x2B: { // Monotone Quad
            handleMonotonePolygonWord(value);
            break;
        }
        case 0x80: { // Copy VRAM to VRAM
            handleCopyVRAMToVRAMWord(value);
            break;
        }
        case 0xA0: { // Copy CPU to VRAM
            handleCopyCPUToVRAMWord(value);
            break;
        }
        case 0xC0: { // Copy VRAM to CPU
            handleCopyVRAMToCPUParameters(value);
            break;
        }
        default: {
            emulatorFatal(FatalCategory::Gpu, FatalMessage() << "Unhandled multi-word GPU command: 0x" << std::hex << static_cast<int>(commandType) << " (Params remaining: " << std::dec << parametersRemaining << ")");
        }
    }
}


void GPU::beginNewCommand(uint32_t value) {
    currentCommand = value;
    uint8_t commandType = value >> 24;

    if ((commandType & 0xE0) == 0x40) { // Line rendering (0x40-0x5F)
        lineIsGouraud = (commandType >> 4) & 0x01;
        lineIsPolyline = (commandType >> 3) & 0x01;
        lineIsSemiTransparent = (commandType >> 1) & 0x01;

        uint8_t red = value & 0xFF;
        uint8_t green = (value >> 8) & 0xFF;
        uint8_t blue = (value >> 16) & 0xFF;
        lineVertices[0].color = static_cast<uint32_t>(red | (green << 8) | (blue << 16));

        lineWordStep = 1;
        
        if (lineIsPolyline) {
            wordsRemaining = 1; // Kept alive dynamically
        } 
        else {
            wordsRemaining = lineIsGouraud ? 3 : 2;
        }

        parametersRemaining = 0;
        return;
    }

    if ((commandType & 0xE0) == 0x60) { // Rectangles (0x60-0x7F)
		bool textured = (commandType >> 2) & 0x01;
		uint8_t sizeMode = (commandType >> 3) & 0x03;

		rectangleTextured = textured;
		rectangleSemiTransparent = (commandType >> 1) & 0x01;
		rectangleRawTexture = commandType & 0x01;
		rectangleSizeMode = sizeMode;

		switch (sizeMode) {
			case 1: rectangleWidth = 1;  rectangleHeight = 1;  break;
			case 2: rectangleWidth = 8;  rectangleHeight = 8;  break;
			case 3: rectangleWidth = 16; rectangleHeight = 16; break;
			default: break; // 0 = variable size, width/height come from a parameter word
		}

		rectangleParametersExpected = 1 + (textured ? 1 : 0) + (sizeMode == 0 ? 1 : 0);
		parametersRemaining = rectangleParametersExpected;
		wordsRemaining = 0;
		return;
	}

    if ((commandType & 0xF0) == 0x30) { // Gouraud-shaded triangle/quad (0x30-0x3F)
        bool isQuad = (commandType >> 3) & 0x01;
        primitiveIsGouraud = true;
        primitiveIsTextured = (commandType >> 2) & 0x01;
        primitiveIsSemiTransparent = (commandType >> 1) & 0x01;
        primitiveIsRawTexture = commandType & 0x01;
        
        primitiveVertexCount = isQuad ? 4 : 3;
        primitiveCurrentVertexIndex = 0;

        uint8_t red = value & 0xFF;
        uint8_t green = (value >> 8) & 0xFF;
        uint8_t blue = (value >> 16) & 0xFF;
        primitiveVertices[0].color = static_cast<uint32_t>(red | (green << 8) | (blue << 16));

        gouraudPolygonWordSequence.clear();
        for (int vertexIndex = 0; vertexIndex < primitiveVertexCount; vertexIndex++) {
            if (vertexIndex > 0) gouraudPolygonWordSequence.push_back(GouraudPolygonWordRole::Color);
            gouraudPolygonWordSequence.push_back(GouraudPolygonWordRole::Position);
            if (primitiveIsTextured) gouraudPolygonWordSequence.push_back(GouraudPolygonWordRole::Texture);
        }
        gouraudPolygonWordCursor = 0;

        wordsRemaining = static_cast<int>(gouraudPolygonWordSequence.size());
        parametersRemaining = 0;
        return;
    }

    if ((commandType & 0xF4) == 0x24) { // Textured triangle (0x24-0x27) / quad (0x2C-0x2F)
        bool isQuad = (commandType >> 3) & 0x01;
        primitiveIsGouraud = false;
        primitiveIsTextured = true;
        primitiveIsRawTexture = commandType & 0x01;
        primitiveIsSemiTransparent = (commandType >> 1) & 0x01;
        primitiveVertexCount = isQuad ? 4 : 3;

        wordsRemaining = primitiveVertexCount * 2;
        parametersRemaining = 0;
        return;
    }

    switch (commandType) {
        case 0x00: { // NOP
            parametersRemaining = 0;
            wordsRemaining = 0;
            break;
        }
        case 0x01: { // Clear Cache
            rasterizer.invalidateCache();
            parametersRemaining = 0;
            wordsRemaining = 0;
            break;
        }
        case 0x02: { // Fill Rectangle in Video Ram
            parametersRemaining = 2;
            wordsRemaining = 0;
            break;
        }
        case 0x1F: { // Interrupt Request (IRQ1)
            gpuStatusRegister |= 0x01000000; // Set Bit 24 high
            interruptRequestFired = true; 
            parametersRemaining = 0;
            wordsRemaining = 0;
            break;
        }
        case 0x20: case 0x21: case 0x22: case 0x23: { // Monotone Triangle
            primitiveVertexCount = 3;
            primitiveIsGouraud = false;
            primitiveIsTextured = false;
            primitiveIsSemiTransparent = (commandType >> 1) & 0x01;
            parametersRemaining = 0;
            wordsRemaining = 3;
            break;
        }
        case 0x28: case 0x29: case 0x2A: case 0x2B: { // Monotone Quad
            primitiveVertexCount = 4;
            primitiveIsGouraud = false;
            primitiveIsTextured = false;
            primitiveIsSemiTransparent = (commandType >> 1) & 0x01;
            parametersRemaining = 0;
            wordsRemaining = 4;
            break;
        }
        case 0x60: case 0x68: case 0x70: case 0x78: {  // Rectangles
            parametersRemaining = 1;
            wordsRemaining = 0;
            break;
        }
        case 0x80: { // Copy VRAM to VRAM
            parametersRemaining = 3;
            wordsRemaining = 0;
            break;
        }
        case 0xA0: { // Copy CPU to VRAM
            parametersRemaining = 2;
            wordsRemaining = 0;
            break;
        }
        case 0xC0: { // Copy VRAM to CPU
            parametersRemaining = 2;
            wordsRemaining = 0;
            break;
        }
        case 0xE1: { // Draw Mode setting (texture page)
			uint16_t baseX = (value & 0x0F) * 64;
			uint16_t baseY = ((value >> 4) & 0x01) * 256;
			uint8_t semiTransparency = (value >> 5) & 0x03;
			uint8_t colorDepth = (value >> 7) & 0x03;
			bool flipX = (value >> 12) & 0x01;
			bool flipY = (value >> 13) & 0x01;

			rasterizer.setTexturePage(baseX, baseY, colorDepth, semiTransparency);
			rasterizer.setTextureFlip(flipX, flipY);
			rasterizer.setDither((value >> 9) & 0x01);

            // GPUSTAT bits 0-10 mirror GP0(E1h) bits 0-10
            gpuStatusRegister = (gpuStatusRegister & ~0x000007FFu) | (value & 0x000007FFu);

            // GPUSTAT bit 15 (texture disable) mirrors E1 bit 11, but only once GP1(09h) has allowed it
            gpuStatusRegister &= ~0x00008000u;
            if (textureDisableAllowed && (value & 0x00000800u)) gpuStatusRegister |= 0x00008000u;

			parametersRemaining = 0;
			wordsRemaining = 0;
			break;
		}
		case 0xE2: { // Texture window
            textureWindowLatch = value & 0xFFFFF;
            uint8_t maskX = value & 0x1F;
            uint8_t maskY = (value >> 5) & 0x1F;
            uint8_t offsetX = (value >> 10) & 0x1F;
            uint8_t offsetY = (value >> 15) & 0x1F;

            rasterizer.setTextureWindow(maskX, maskY, offsetX, offsetY);

            parametersRemaining = 0;
            wordsRemaining = 0;
            break;
        }
        case 0xE3: { // Drawing area top-left
            drawingAreaTopLeftLatch = value & 0xFFFFF;
			uint16_t left = value & 0x3FF;
            uint16_t top = (value >> 10) & 0x1FF;
            rasterizer.setDrawingAreaTopLeft(left, top);
            parametersRemaining = 0;
            wordsRemaining = 0;
            break;
		}
		case 0xE4: { // Drawing area bottom-right
            drawingAreaBottomRightLatch = value & 0xFFFFF;
			uint16_t right = value & 0x3FF;
            uint16_t bottom = (value >> 10) & 0x1FF;
            rasterizer.setDrawingAreaBottomRight(right, bottom);
            parametersRemaining = 0;
            wordsRemaining = 0;
            break;
		}
		case 0xE5: { // Drawing offset
            drawingOffsetLatch = value & 0x3FFFFF;
			int16_t offsetX = value & 0x7FF;
			if (offsetX & 0x400) offsetX |= 0xF800; // sign-extend 11-bit
			int16_t offsetY = (value >> 11) & 0x7FF;
			if (offsetY & 0x400) offsetY |= 0xF800;

			rasterizer.setDrawingOffset(offsetX, offsetY);
			parametersRemaining = 0;
			wordsRemaining = 0;
			break;
		}
		case 0xE6: { // Mask bit setting
			forceSetMaskBit = value & 0x01;
            preserveMaskedPixels = (value >> 1) & 0x01;

            // GPUSTAT bits 11-12 mirror GP0(E6h) bits 0-1
            gpuStatusRegister = (gpuStatusRegister & ~0x00001800u) | ((value & 0x3u) << 11);
            rasterizer.setMaskSettings(forceSetMaskBit, preserveMaskedPixels);

            parametersRemaining = 0;
            wordsRemaining = 0;
            break;
		}
        default: {
            parametersRemaining = 0;
            wordsRemaining = 0;
            break;
        }
    }
}


void GPU::handleLineWord(uint32_t value) {
    // Check for polyline hardware termination
    if (lineIsPolyline && (value & 0xF000F000) == 0x50005000) { 
        wordsRemaining = 0;
        return;
    }

    if (lineWordStep == 1) { // V0 Position
        lineVertices[0].x = signExtend11(value);
        lineVertices[0].y = signExtend11(value >> 16);
        
        if (lineIsGouraud) {
            lineWordStep = 2;
        } else {
            lineVertices[1].color = lineVertices[0].color;
            lineWordStep = 3;
        }
    } 
    else if (lineWordStep == 2) { // Color 1 (Gouraud)
        uint8_t red = value & 0xFF;
        uint8_t green = (value >> 8) & 0xFF;
        uint8_t blue = (value >> 16) & 0xFF;
        lineVertices[1].color = static_cast<uint32_t>(red | (green << 8) | (blue << 16));
        lineWordStep = 3;
    } 
    else if (lineWordStep == 3) { // V1 Position
        lineVertices[1].x = signExtend11(value);
        lineVertices[1].y = signExtend11(value >> 16);

        rasterizer.drawLine(lineVertices[0], lineVertices[1], lineIsSemiTransparent, lineIsGouraud);
        chargeDrawCost();

        if (lineIsPolyline) {
            lineVertices[0] = lineVertices[1];
            if (lineIsGouraud) {
                lineWordStep = 2;
            } else {
                lineVertices[1].color = lineVertices[0].color;
                lineWordStep = 3;
            }
            wordsRemaining = 1; // Sustain polyline
        }
    }

    if (!lineIsPolyline) {
        wordsRemaining--;
    }
}


void GPU::handleFillRectangleWord(uint32_t value) {
    if (parametersRemaining == 2) {
        transferX = value & 0x3F0;
        transferY = (value >> 16) & 0x1FF;
        parametersRemaining--;
        return;
    }

    if (parametersRemaining == 1) {
        transferWidth = ((value & 0x3FF) + 0x0F) & ~0x0Fu;
        transferHeight = (value >> 16) & 0x1FF;

        uint8_t red = currentCommand & 0xFF;
        uint8_t green = (currentCommand >> 8) & 0xFF;
        uint8_t blue = (currentCommand >> 16) & 0xFF;
        uint16_t fillColor = ((red >> 3) & 0x1F) | (((green >> 3) & 0x1F) << 5) | (((blue >> 3) & 0x1F) << 10);


        rasterizer.fillRectangle(transferX, transferY, transferWidth, transferHeight, fillColor);
        chargeDrawCost();

        parametersRemaining--;
        return;
    }
}


void GPU::handleMonotonePolygonWord(uint32_t value) {
    int vertexIndex = primitiveVertexCount - wordsRemaining; 

    int16_t rawX = signExtend11(value);
    int16_t rawY = signExtend11(value >> 16);

    primitiveVertices[vertexIndex].x = rawX;
    primitiveVertices[vertexIndex].y = rawY;
    attachPreciseVertex(primitiveVertices[vertexIndex], value);

    uint8_t red   = currentCommand & 0xFF;
    uint8_t green = (currentCommand >> 8) & 0xFF;
    uint8_t blue  = (currentCommand >> 16) & 0xFF;
    primitiveVertices[vertexIndex].color = static_cast<uint32_t>(red | (green << 8) | (blue << 16));

    wordsRemaining--;

    if (wordsRemaining == 0) {
        rasterizer.drawPolygon(primitiveVertices, primitiveVertexCount, primitiveIsTextured, primitiveIsSemiTransparent, primitiveIsRawTexture, primitiveIsGouraud, primitiveColorLookupTableX, primitiveColorLookupTableY);
        chargeDrawCost();
    }
}


void GPU::handleCopyCPUToVRAMWord(uint32_t value) {
	if (parametersRemaining == 2) {
		transferX = value & 0x3FF;
		transferY = (value >> 16) & 0x1FF;
		transferXCursor = transferX;
		transferYCursor = transferY;
		parametersRemaining--;
		return;
	}

	if (parametersRemaining == 1) {
		// Copy size masking: 0 means max, and sizes wrap (1025 -> 1, 513 -> 1)
		transferWidth = (((static_cast<int>(value & 0xFFFF) - 1) & 0x3FF) + 1);
		transferHeight = (((static_cast<int>((value >> 16) & 0xFFFF) - 1) & 0x1FF) + 1);
		uint32_t totalPixels = static_cast<uint32_t>(transferWidth) * static_cast<uint32_t>(transferHeight);
		wordsRemaining = (totalPixels + 1) / 2;
		parametersRemaining--;
		return;
	}

	uint16_t firstPixel = value & 0xFFFF;
	uint16_t secondPixel = (value >> 16) & 0xFFFF;

	bool skipFirst = preserveMaskedPixels && (vram.readPixel(transferXCursor, transferYCursor) & 0x8000);
	if (!skipFirst) {
		if (forceSetMaskBit) firstPixel |= 0x8000;
		vram.writePixel(transferXCursor, transferYCursor, firstPixel);
	}

	transferXCursor++;
	if (transferXCursor >= transferX + transferWidth) {
		transferXCursor = transferX;
		transferYCursor++;
	}

	if (transferYCursor < transferY + transferHeight) { // Prevent out-of-bounds writes on odd-pixel transfers
		bool skipSecond = preserveMaskedPixels && (vram.readPixel(transferXCursor, transferYCursor) & 0x8000);
		if (!skipSecond) {
			if (forceSetMaskBit) secondPixel |= 0x8000;
			vram.writePixel(transferXCursor, transferYCursor, secondPixel);
		}

		transferXCursor++;
		if (transferXCursor >= transferX + transferWidth) {
			transferXCursor = transferX;
			transferYCursor++;
		}
	}

	wordsRemaining--;
}


void GPU::handleCopyVRAMToCPUParameters(uint32_t value) {
	if (parametersRemaining == 2) {
		readTransferX = value & 0x3FF;
		readTransferY = (value >> 16) & 0x1FF;
		readTransferXCursor = readTransferX;
		readTransferYCursor = readTransferY;
		parametersRemaining--;
		return;
	}

	if (parametersRemaining == 1) {
		readTransferWidth = (((static_cast<int>(value & 0xFFFF) - 1) & 0x3FF) + 1);
		readTransferHeight = (((static_cast<int>((value >> 16) & 0xFFFF) - 1) & 0x1FF) + 1);

		uint32_t totalPixels = static_cast<uint32_t>(readTransferWidth) * static_cast<uint32_t>(readTransferHeight);
		vramReadWordsRemaining = (totalPixels + 1) / 2;

		gpuStatusRegister |= 0x08000000; // Set Bit 27 (Ready to send VRAM to CPU)
		parametersRemaining--;
		return;
	}
}


void GPU::handleCopyVRAMToVRAMWord(uint32_t value) {
    if (parametersRemaining == 3) {
        // Word 1: Source Coordinates
        readTransferX = value & 0xFFFF;
        readTransferY = (value >> 16) & 0xFFFF;
        parametersRemaining--;
        return;
    }

    if (parametersRemaining == 2) {
        // Word 2: Destination Coordinates
        transferX = value & 0xFFFF;
        transferY = (value >> 16) & 0xFFFF;
        parametersRemaining--;
        return;
    }

    if (parametersRemaining == 1) {
        // Word 3: Dimensions
        transferWidth = value & 0xFFFF;
        transferHeight = (value >> 16) & 0xFFFF;

        // Hardware quirk: 0 translates to maximum dimension bounds, and sizes wrap (1025 -> 1, 513 -> 1)
        transferWidth = ((transferWidth - 1) & 0x3FF) + 1;
        transferHeight = ((transferHeight - 1) & 0x1FF) + 1;

        // Execute the copy one row at a time. Each source row is read completely before its destination
        // row is written, so horizontal overlap within a row doesn't smear. Rows still go top to bottom,
        // so vertical overlap does (matching in-order hardware behavior).
        // A native row is a block of `scale` scaled rows, all read before any is written
        const uint32_t scale = vram.getResolutionScale();
        std::vector<uint16_t> rowBuffer(static_cast<size_t>(transferWidth) * scale * scale);
        for (uint32_t y = 0; y < transferHeight; y++) {
            const uint32_t srcY = (readTransferY + y) & 0x1FF;
            const uint32_t dstY = (transferY + y) & 0x1FF;

            for (uint32_t subRow = 0; subRow < scale; subRow++) {
                for (uint32_t x = 0; x < transferWidth; x++) {
                    const uint32_t sourceX = (readTransferX + x) & 0x3FF;
                    for (uint32_t subColumn = 0; subColumn < scale; subColumn++) {
                        rowBuffer[(subRow * transferWidth + x) * scale + subColumn] = vram.readScaledPixel(sourceX * scale + subColumn, srcY * scale + subRow);
                    }
                }
            }

            for (uint32_t subRow = 0; subRow < scale; subRow++) {
                for (uint32_t x = 0; x < transferWidth; x++) {
                    const uint32_t dstX = (transferX + x) & 0x3FF;
                    for (uint32_t subColumn = 0; subColumn < scale; subColumn++) {
                        const uint32_t scaledX = dstX * scale + subColumn;
                        const uint32_t scaledY = dstY * scale + subRow;
                        uint16_t pixel = rowBuffer[(subRow * transferWidth + x) * scale + subColumn];

                        bool skipPixel = preserveMaskedPixels && (vram.readScaledPixel(scaledX, scaledY) & 0x8000);
                        if (!skipPixel) {
                            if (forceSetMaskBit) pixel |= 0x8000;
                            vram.writeScaledPixel(scaledX, scaledY, pixel);
                        }
                    }
                }
            }
        }

        busyCycles += static_cast<int64_t>((transferWidth * transferHeight / 2.0 + 40.0) * Hardware::GPU_COST_SCALE * Hardware::GPU_CLOCKS_TO_CPU_CYCLES);

        parametersRemaining--;
        return;
    }
}


void GPU::handleRectangleWord(uint32_t value) {
    int parameterWordIndex = rectangleParametersExpected - parametersRemaining;

    if (parameterWordIndex == 0) {
        rectangleX = signExtend11(value);
        rectangleY = signExtend11(value >> 16);

        parametersRemaining--;
        if (parametersRemaining == 0) finishRectangleSetup();
        return;
    }

    if (rectangleTextured && parameterWordIndex == 1) {
        rectangleTextureCoordinateU = value & 0xFF;
        rectangleTextureCoordinateV = (value >> 8) & 0xFF;
        rectangleColorLookupTableX = ((value >> 16) & 0x3F) * 16;
        rectangleColorLookupTableY = (value >> 22) & 0x1FF;

        parametersRemaining--;
        if (parametersRemaining == 0) finishRectangleSetup();
        return;
    }

    rectangleWidth = value & 0x3FF;
    rectangleHeight = (value >> 16) & 0x1FF;

    parametersRemaining--;
    finishRectangleSetup();
}


void GPU::handleTexturedPolygonWord(uint32_t value) {
    int totalWords = primitiveVertexCount * 2;
    int wordIndex = totalWords - wordsRemaining;
    int vertexIndex = wordIndex / 2;
    bool isTextureCoordinateWord = (wordIndex % 2) == 1;

    if (!isTextureCoordinateWord) {
        int16_t rawX = signExtend11(value);
        int16_t rawY = signExtend11(value >> 16);

        primitiveVertices[vertexIndex].x = rawX;
        primitiveVertices[vertexIndex].y = rawY;
        attachPreciseVertex(primitiveVertices[vertexIndex], value);
        
        uint8_t red   = currentCommand & 0xFF;
        uint8_t green = (currentCommand >> 8) & 0xFF;
        uint8_t blue  = (currentCommand >> 16) & 0xFF;
        primitiveVertices[vertexIndex].color = static_cast<uint32_t>(red | (green << 8) | (blue << 16));
    } 
    else {
        primitiveVertices[vertexIndex].u = value & 0xFF;
        primitiveVertices[vertexIndex].v = (value >> 8) & 0xFF;

        if (vertexIndex == 0) {
            primitiveColorLookupTableX = ((value >> 16) & 0x3F) * 16;
            primitiveColorLookupTableY = (value >> 22) & 0x1FF;
        } 
        else if (vertexIndex == 1) {
            uint16_t texturePageValue = (value >> 16) & 0xFFFF;
            uint16_t baseX = (texturePageValue & 0x0F) * 64;
            uint16_t baseY = ((texturePageValue >> 4) & 0x01) * 256;
            uint8_t semiTransparency = (texturePageValue >> 5) & 0x03;
            uint8_t colorDepth = (texturePageValue >> 7) & 0x03;

            rasterizer.setTexturePage(baseX, baseY, colorDepth, semiTransparency);

            // Mirror Tpage to GPUSTAT bits 0-8 (leaves bits 9 and 10 untouched)
            gpuStatusRegister = (gpuStatusRegister & ~0x01FFu) | (texturePageValue & 0x01FFu);
            
            // Mirror texture disable to bit 15 (if allowed)
            if (textureDisableAllowed) {
                gpuStatusRegister &= ~0x8000u;
                if (texturePageValue & 0x0800u) gpuStatusRegister |= 0x8000u;
            }
        }
    }

    wordsRemaining--;

    if (wordsRemaining == 0) {
        rasterizer.drawPolygon(primitiveVertices, primitiveVertexCount, primitiveIsTextured, primitiveIsSemiTransparent, primitiveIsRawTexture, primitiveIsGouraud, primitiveColorLookupTableX, primitiveColorLookupTableY);
        chargeDrawCost();
    }
}


void GPU::handleGouraudPolygonWord(uint32_t value) {
    GouraudPolygonWordRole role = gouraudPolygonWordSequence[gouraudPolygonWordCursor];
    gouraudPolygonWordCursor++;

    switch (role) {
        case GouraudPolygonWordRole::Color: {
            primitiveCurrentVertexIndex++;
            uint8_t red   = value & 0xFF;
            uint8_t green = (value >> 8) & 0xFF;
            uint8_t blue  = (value >> 16) & 0xFF;
            primitiveVertices[primitiveCurrentVertexIndex].color = 
                static_cast<uint32_t>(red | (green << 8) | (blue << 16));
            break;
        }
        case GouraudPolygonWordRole::Position: {
            int16_t rawX = signExtend11(value);
            int16_t rawY = signExtend11(value >> 16);

            primitiveVertices[primitiveCurrentVertexIndex].x = rawX;
            primitiveVertices[primitiveCurrentVertexIndex].y = rawY;
            attachPreciseVertex(primitiveVertices[primitiveCurrentVertexIndex], value);
            break;
        }
        case GouraudPolygonWordRole::Texture: {
            primitiveVertices[primitiveCurrentVertexIndex].u = value & 0xFF;
            primitiveVertices[primitiveCurrentVertexIndex].v = (value >> 8) & 0xFF;

            if (primitiveCurrentVertexIndex == 0) {
                primitiveColorLookupTableX = ((value >> 16) & 0x3F) * 16;
                primitiveColorLookupTableY = (value >> 22) & 0x1FF;
            } 
            else if (primitiveCurrentVertexIndex == 1) {
                uint16_t texturePageValue = (value >> 16) & 0xFFFF;
                uint16_t baseX = (texturePageValue & 0x0F) * 64;
                uint16_t baseY = ((texturePageValue >> 4) & 0x01) * 256;
                uint8_t semiTransparency = (texturePageValue >> 5) & 0x03;
                uint8_t colorDepth = (texturePageValue >> 7) & 0x03;

                rasterizer.setTexturePage(baseX, baseY, colorDepth, semiTransparency);

                // Mirror Tpage to GPUSTAT bits 0-8 (leaves bits 9 and 10 untouched)
                gpuStatusRegister = (gpuStatusRegister & ~0x01FFu) | (texturePageValue & 0x01FFu);
                
                // Mirror texture disable to bit 15 (if allowed)
                if (textureDisableAllowed) {
                    gpuStatusRegister &= ~0x8000u;
                    if (texturePageValue & 0x0800u) gpuStatusRegister |= 0x8000u;
                }
            }
            break;
        }
    }

    wordsRemaining--;

    if (wordsRemaining == 0) {
        rasterizer.drawPolygon(primitiveVertices, primitiveVertexCount, primitiveIsTextured, primitiveIsSemiTransparent, primitiveIsRawTexture, primitiveIsGouraud, primitiveColorLookupTableX, primitiveColorLookupTableY);
        chargeDrawCost();
    }
}


void GPU::finishRectangleSetup() {
    uint8_t red   = currentCommand & 0xFF;
    uint8_t green = (currentCommand >> 8) & 0xFF;
    uint8_t blue  = (currentCommand >> 16) & 0xFF;
    uint32_t flatColor = static_cast<uint32_t>(red | (green << 8) | (blue << 16));

    rasterizer.drawRectangle(rectangleX, rectangleY, rectangleWidth, rectangleHeight, flatColor, rectangleTextured, rectangleSemiTransparent, rectangleRawTexture, rectangleTextureCoordinateU, rectangleTextureCoordinateV, rectangleColorLookupTableX, rectangleColorLookupTableY);
    chargeDrawCost();
}


void GPU::updateDMARequestBit() {
    bool bit;
    switch (DMADirection) {
        case 0: bit = false; break;
        case 1: bit = true; break;
        case 2: bit = (gpuStatusRegister >> 28) & 0x01; break;
        case 3: bit = (gpuStatusRegister >> 27) & 0x01; break;
        default: bit = false;
    }
    gpuStatusRegister = bit ? (gpuStatusRegister | 0x02000000) : (gpuStatusRegister & ~0x02000000);
}


void GPU::chargeDrawCost() {
    const double gpuClocks = rasterizer.takeDrawCost();

    // The cost of a draw is scaled by what kind of draw it was, identified from the command's opcode.
    const uint8_t opcode = currentCommand >> 24;
    DrawCostClass costClass = DrawCostClass::Other;
    if (opcode >= 0x20 && opcode < 0x40) { // polygons
        const bool textured = opcode & 0x04;
        const bool blended = opcode & 0x02;
        if (textured) costClass = blended ? DrawCostClass::PolygonTexturedBlended : DrawCostClass::PolygonTextured;
    }

    // Plain textured polygons are the bulk of a normal 3D frame and were overcharged (Tekken 3 dropped to a few FPS in smoke-heavy scenes). Blended textured polygons stay at full cost, the Resident Evil 2 opening is calibrated on them.
    constexpr double TEXTURED_POLYGON_COST_FACTOR = 0.5;
    const double classFactor = (costClass == DrawCostClass::PolygonTextured) ? TEXTURED_POLYGON_COST_FACTOR : 1.0;

    const int64_t cycles = static_cast<int64_t>(gpuClocks * Hardware::GPU_COST_SCALE * classFactor * Hardware::GPU_CLOCKS_TO_CPU_CYCLES);

    busyCycles += cycles;
    if (busyCycles > Hardware::GPU_MAX_BACKLOG_CYCLES) busyCycles = Hardware::GPU_MAX_BACKLOG_CYCLES;
}


bool GPU::displayShowsPicture() const {
    if (!isDisplayEnabled()) return false;

    const uint32_t startX = vram.getDisplayAreaX();
    const uint32_t startY = vram.getDisplayAreaY();
    const bool is24Bit = isDisplay24Bit();

    // 24-bit mode packs three bytes per pixel, so a row is 1.5 halfwords per pixel. In 15-bit mode bit 15 is the mask bit: a game that
    // draws with the force-mask-bit set paints black as 0x8000, which still looks black, so it is ignored.
    const uint32_t halfwordsPerRow = is24Bit ? (vram.getDisplayWidth() * 3u) / 2u : vram.getDisplayWidth();
    const uint16_t colorMask = is24Bit ? 0xFFFF : 0x7FFF;
    const uint32_t rows = vram.getDisplayHeight();

    // readPixel() wraps its coordinates and reads native pixels whatever the internal resolution is. It stops at the first hit,
    // so the full scan only costs anything while the display is on but still black (a fade-in, say).
    for (uint32_t row = 0; row < rows; row++) {
        for (uint32_t column = 0; column < halfwordsPerRow; column++) {
            if (vram.readPixel(startX + column, startY + row) & colorMask) return true;
        }
    }

    return false;
}