#include <algorithm>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include "MDEC.h"
#include "core/EmulatorFatal.h"


uint32_t MDEC::readData() {
	return readOutputWord(outputBytes);
}


uint32_t MDEC::readDataCpu() {
	return readOutputWord(outputBlockBytes);
}


void MDEC::writeCommand(uint32_t value) {
	// If a command is waiting on parameters, this word is data, not a command
	if (parameterWordsRemaining > 0) {
		receiveParameterWord(value);
		return;
	}

	commandReceived = true;
	uint32_t command = value >> 29;

	switch (command) {
		case 0x00:
		case 0x04:
		case 0x05:
		case 0x06:
		case 0x07: {
			// No function (and 4..7 are invalid and act the same): bits 25-28 are reflected to status bits 23-26, bits 0-15 to status bits 0-15.
			// ps1-tests cpu/code-in-io pushes arbitrary words at this port.
			status = (status & ~0x07800000u) | (((value >> 25) & 0x0F) << 23);
			statusLowIsReflected = true;
			statusLowReflected = static_cast<uint16_t>(value & 0xFFFF);
			break;
		}
		case 0x01: {
			// Decode Macroblock(s)
			// Bits 28-27 = output depth, bit 26 = output signed, bit 25 = output bit15 (15-bit only), bits 0-15 = parameter word count
			outputDepth = (value >> 27) & 0x03;
			outputSigned = (value & (1u << 26)) != 0;
			outputBit15 = (value & (1u << 25)) != 0;

			// Status bits 26-23 mirror command bits 28-25
			status = (status & ~0x07800000u) | (((value >> 25) & 0x0F) << 23);

			// A new command can arrive while the previous one's output is still unread. Hardware doesn't throw that away,
			// so keep the unread part and let the new output append after it.
			outputBytes.erase(outputBytes.begin(), outputBytes.begin() + std::min(outputReadPosition, outputBytes.size()));
			outputBlockBytes.erase(outputBlockBytes.begin(), outputBlockBytes.begin() + std::min(outputReadPosition, outputBlockBytes.size()));
			outputReadPosition = 0;
			statusLowIsReflected = false;
			inputHalfwords.clear();
			inputReadPosition = 0;
			decodeStep = 0;

			parameterWordsRemaining = value & 0xFFFF;
			parameterIndex = 0;

			if (parameterWordsRemaining > 0) {
				state = State::ReceivingMacroblockData;
				inputHalfwords.reserve(parameterWordsRemaining * 2);
			}

			pipelineStart(parameterWordsRemaining);

			break;
	}
		case 0x02: {
			// Set Quantization Table: bit 0 = 0 -> luminance only (16 words), bit 0 = 1 -> luminance + chrominance (32 words)
			bool includesChrominance = (value & 1) != 0;
			status = (status & ~0x07800000u) | (((value >> 25) & 0x0F) << 23); // Bits 25-28 are copied to STAT.23-26
			statusLowIsReflected = false;
			state = State::ReceivingQuantizationTables;
			parameterWordsRemaining = includesChrominance ? 32 : 16;
			parameterIndex = 0;
			break;
		}
		case 0x03: {
			// Set Scale Table: 64 signed halfwords = 32 words
			status = (status & ~0x07800000u) | (((value >> 25) & 0x0F) << 23); // Bits 25-28 are copied to STAT.23-26
			statusLowIsReflected = false;
			state = State::ReceivingScaleTable;
			parameterWordsRemaining = 32;
			parameterIndex = 0;
			break;
		}
		default: {
			// Command is value >> 29, so 0..7 are all handled above
			emulatorFatal(FatalCategory::Mdec, FatalMessage() << "Unimplemented MDEC command 0x" << std::hex << std::uppercase << std::setfill('0') << std::setw(2) << command << " (word 0x" << std::setw(8) << value << ")");
		}
	}

	refreshStatus();
}


void MDEC::writeControl(uint32_t value) {
	if ((value & 0x80000000) != 0) {
		control = 0;
		status = STATUS_AFTER_RESET;
		state = State::Idle;
		parameterWordsRemaining = 0;
		parameterIndex = 0;
		commandReceived = false;
		statusLowIsReflected = false;
		resetDecoderState();
		return;
	}

	// Bits 30 and 29 enable the data-in and data-out DMA requests.
	control = value;
	refreshStatus();
}



//Privates
int32_t MDEC::signExtend10(uint16_t value) const {
	int32_t result = value & 0x3FF;
	if (result & 0x200) {
		result -= 0x400;
	}
	return result;
}


void MDEC::receiveParameterWord(uint32_t value) {
	switch (state) {
		case State::ReceivingQuantizationTables: {
			// First 16 words are the luminance table, the next 16 the chrominance table
			uint8_t* destinationTable = (parameterIndex < 16) ? luminanceQuantizationTable : chrominanceQuantizationTable;
			uint32_t baseIndex = (parameterIndex % 16) * 4;

			for (uint32_t byteIndex = 0; byteIndex < 4; byteIndex++) {
				destinationTable[baseIndex + byteIndex] = (value >> (8 * byteIndex)) & 0xFF;
			}
			break;
		}
		case State::ReceivingScaleTable: {
			scaleTable[parameterIndex * 2 + 0] = static_cast<int16_t>(value & 0xFFFF);
			scaleTable[parameterIndex * 2 + 1] = static_cast<int16_t>(value >> 16);
			break;
		}
		case State::ReceivingMacroblockData: {
			// Low halfword comes first in the stream
			inputHalfwords.push_back(static_cast<uint16_t>(value & 0xFFFF));
			inputHalfwords.push_back(static_cast<uint16_t>(value >> 16));
			decodeAvailableBlocks();
			pipelineOnWord(value);
			break;
		}
		case State::Idle: {
			break; // unreachable, parameterWordsRemaining is 0 when idle
		}
	}

	parameterIndex++;
	parameterWordsRemaining--;

	if (parameterWordsRemaining == 0) {
		if (state == State::ReceivingMacroblockData) {
			// Anything left over is an incomplete block and gets dropped
			inputHalfwords.clear();
			inputReadPosition = 0;
			decodeStep = 0;
		}
		state = State::Idle;
	}

	refreshStatus();
}


void MDEC::refreshStatus() {
	// Keep bits 26-23 (output depth/signed/bit15), those are set by the decode command
	uint32_t updatedStatus = status & 0x07800000;

	bool waitingForParameters = parameterWordsRemaining > 0;
	bool inputFull = false;
	bool busy = waitingForParameters;
	uint32_t currentBlock = 4;
	int32_t availableOutputWords = pipelineOutputWords;

	if (pipelineActive) {
		// The FIFO is "full" while complete 32-word chunks are queued that stage A hasn't taken yet
		size_t usableHalfwords = (pipelineWordsWritten == pipelineTotalWords) ? static_cast<size_t>(pipelineWordsWritten) * 2 : static_cast<size_t>(pipelineWordsWritten / 32) * 64;
		inputFull = (usableHalfwords / 2) > (pipelineConsumedHalfwords / 2);

		bool stageBHoldsLuma = pipelineBlockB >= 0 && pipelineIsLuma(pipelineBlockB);
		busy = busy || pipelineOutputWords > 0 || pipelineBlockB >= 0 || pipelineAHolds;

		// Current block: the block stage B is busy with, otherwise the one stage A is receiving
		int32_t shownBlock = (pipelineBlockB >= 0) ? pipelineBlockB : static_cast<int32_t>(pipelineBlockA);
		currentBlock = pipelineColor ? BLOCK_INDEX_FOR_STEP[shownBlock % 6] : 4;

		if (stageBHoldsLuma) {
			availableOutputWords += pipelineBlockWords;
		}

		// DREQ1 drops once a block has been read down far enough, but stays up until the very end of a finished command
		bool commandFinished = pipelineWordsWritten == pipelineTotalWords && pipelineBlockB < 0 && !pipelineAHolds && pipelineConsumedHalfwords >= static_cast<size_t>(pipelineTotalWords) * 2;
		availableOutputWords = commandFinished ? ((availableOutputWords >= 2) ? 1 << 20 : 0) : ((availableOutputWords >= 26) ? 1 << 20 : 0);
	}
	else {
		availableOutputWords = 0;
	}

	if (pipelineOutputWords == 0) {
		updatedStatus |= 0x80000000; // Data-out FIFO empty
	}

	if (inputFull) {
		updatedStatus |= 1u << 30; // Data-in FIFO full
	}

	if (busy) {
		updatedStatus |= 1u << 29; // Command busy
	}

	if (waitingForParameters && !inputFull && (control & (1u << 30))) {
		updatedStatus |= 1u << 28; // Data-in request (DMA0 enabled)
	}

	if (availableOutputWords != 0 && (control & (1u << 29))) {
		updatedStatus |= 1u << 27; // Data-out request (DMA1 enabled)
	}

	updatedStatus |= currentBlock << 16;

	// Bits 0-15: remaining parameter words minus 1 (0xFFFF when none, once a command has run), or the reflected bits of MDEC(0).
	// After reset or power-on, before the first command, the field reads 0.
	if (statusLowIsReflected && !waitingForParameters) {
		updatedStatus |= statusLowReflected;
	}
	else if (commandReceived) {
		updatedStatus |= (parameterWordsRemaining - 1) & 0xFFFF;
	}

	status = updatedStatus;
}


uint32_t MDEC::readOutputWord(const std::vector<uint8_t>& source) {
	uint32_t word = 0;
	for (uint32_t byteIndex = 0; byteIndex < 4; byteIndex++) {
		if (outputReadPosition < source.size()) {
			word |= static_cast<uint32_t>(source[outputReadPosition++]) << (8 * byteIndex);
		}
	}

	pipelineOnRead();
	refreshStatus();
	return word;
}


void MDEC::decodeAvailableBlocks() {
	bool isColor = (outputDepth == Depth24Bit) || (outputDepth == Depth15Bit);

	while (true) {
		// Only commit the read position once the whole block is present, otherwise retry when more words arrive
		size_t trialPosition = inputReadPosition;

		if (isColor) {
			// Order within a macroblock: Cr, Cb, Y1 (top-left), Y2 (top-right), Y3 (bottom-left), Y4 (bottom-right)
			const uint8_t* quantizationTable = (decodeStep < 2) ? chrominanceQuantizationTable : luminanceQuantizationTable;

			if (!decodeBlock(trialPosition, macroblockBlocks[decodeStep], quantizationTable)) return;

			inputReadPosition = trialPosition;

			if (decodeStep >= 2) {
				outputColorBlock(static_cast<int>(decodeStep) - 2); // Hardware outputs each luma block as soon as it is decoded
			}

			decodeStep++;

			if (decodeStep == 6) {
				decodeStep = 0;
				outputColorMacroblock(macroblockBlocks[0], macroblockBlocks[1], macroblockBlocks + 2);
			}
		} 
		else {
			if (!decodeBlock(trialPosition, macroblockBlocks[0], luminanceQuantizationTable)) return;

			inputReadPosition = trialPosition;
			outputMonochromeBlock(macroblockBlocks[0]);
		}
	}
}


bool MDEC::decodeBlock(size_t& position, int16_t* block, const uint8_t* quantizationTable) const {
	for (int i = 0; i < 64; i++) block[i] = 0;

	uint16_t halfword = END_OF_BLOCK;

	while (halfword == END_OF_BLOCK) {
		if (position >= inputHalfwords.size()) {
			return false;
		}
		halfword = inputHalfwords[position++];
	}

	uint32_t index = 0;
	int32_t quantizationScale = (halfword >> 10) & 0x3F;
	int32_t value = signExtend10(halfword) * quantizationTable[0];

	if (quantizationScale == 0) {
		value = signExtend10(halfword) * 2;
	}

	value = std::clamp(value, -0x400, 0x3FF);

	while (true) {
		if (quantizationScale == 0) {
			block[index] = static_cast<int16_t>(value);
		} 
		else {
			block[ZIGZAG[index]] = static_cast<int16_t>(value);
		}

		if (index == 63) {
			break;
		}

		if (position >= inputHalfwords.size()) {
			return false;
		}

		halfword = inputHalfwords[position++];

		index += ((halfword >> 10) & 0x3F) + 1;

		if (index >= 64) {
			break;
		}

		value = (signExtend10(halfword) * quantizationTable[index] * quantizationScale + 4) >> 3; // Arithmetic shift (rounds down), measured against hardware output

		if (quantizationScale == 0) {
			value = signExtend10(halfword) * 2;
		}

		value = std::clamp(value, -0x400, 0x3FF);
	}

	inverseDCT(block);
	return true;
}


void MDEC::inverseDCT(int16_t* block) const {
	// Measured against real hardware output: the scale table is used with 13 bits (the low 3 bits are dropped), and the first pass keeps
	// 2 fractional bits that are floored away, the second pass rounds. Not bit exact yet, but a lot closer than rounding both passes to integers.
	int32_t buffers[2][64];

	for (int i = 0; i < 64; i++) buffers[0][i] = block[i];

	for (int pass = 0; pass < 2; pass++) {
		const int32_t* source = buffers[pass];
		int32_t* destination = buffers[pass ^ 1];

		for (int x = 0; x < 8; x++) {
			for (int y = 0; y < 8; y++) {
				int32_t sum = 0;

				for (int z = 0; z < 8; z++) {
					sum += source[y + z * 8] * (static_cast<int32_t>(scaleTable[x + z * 8]) >> 3);
				}

				destination[x + y * 8] = (pass == 0) ? (sum >> 11) : ((sum + 0x4000) >> 15);
			}
		}
	}

	for (int i = 0; i < 64; i++) block[i] = static_cast<int16_t>(std::clamp(buffers[0][i], -128, 127));
}


void MDEC::appendColorPixel(std::vector<uint8_t>& destination, int32_t luma, int32_t chromaRed, int32_t chromaBlue) const {
	int32_t red = luma + ((1436 * chromaRed) >> 10);
	int32_t blue = luma + ((1815 * chromaBlue) >> 10);
	int32_t green = luma + ((-352 * chromaBlue - 731 * chromaRed) >> 10);

	red = std::clamp(red, -128, 127);
	green = std::clamp(green, -128, 127);
	blue = std::clamp(blue, -128, 127);

	if (outputDepth == Depth15Bit) {
		red = std::clamp(red + 4, -128, 127);
		green = std::clamp(green + 4, -128, 127);
		blue = std::clamp(blue + 4, -128, 127);
	}

	if (!outputSigned) {
		red += 128;
		green += 128;
		blue += 128;
	}

	uint32_t r = static_cast<uint32_t>(red) & 0xFF;
	uint32_t g = static_cast<uint32_t>(green) & 0xFF;
	uint32_t b = static_cast<uint32_t>(blue) & 0xFF;

	if (outputDepth == Depth24Bit) {
		destination.push_back(static_cast<uint8_t>(r));
		destination.push_back(static_cast<uint8_t>(g));
		destination.push_back(static_cast<uint8_t>(b));
	}
	else {
		uint32_t pixel = (r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10) | (outputBit15 ? 0x8000u : 0u);
		destination.push_back(static_cast<uint8_t>(pixel & 0xFF));
		destination.push_back(static_cast<uint8_t>(pixel >> 8));
	}
}


void MDEC::outputColorMacroblock(const int16_t* chromaRedBlock, const int16_t* chromaBlueBlock, const int16_t (*lumaBlocks)[64]) {
	for (int pixelY = 0; pixelY < 16; pixelY++) {
		for (int pixelX = 0; pixelX < 16; pixelX++) {
			int blockIndex = (pixelX / 8) + (pixelY / 8) * 2;
			int32_t luma = lumaBlocks[blockIndex][(pixelX % 8) + (pixelY % 8) * 8];

			int32_t chromaRed = chromaRedBlock[(pixelX / 2) + (pixelY / 2) * 8];
			int32_t chromaBlue = chromaBlueBlock[(pixelX / 2) + (pixelY / 2) * 8];

			appendColorPixel(outputBytes, luma, chromaRed, chromaBlue);
		}
	}
}


void MDEC::outputColorBlock(int lumaIndex) {
	const int16_t* chromaRedBlock = macroblockBlocks[0];
	const int16_t* chromaBlueBlock = macroblockBlocks[1];
	const int16_t* lumaBlock = macroblockBlocks[2 + lumaIndex];

	for (int pixelY = 0; pixelY < 8; pixelY++) {
		for (int pixelX = 0; pixelX < 8; pixelX++) {
			// Position inside the 16x16 macroblock, to pick the matching Cr/Cb sample
			int macroblockX = (lumaIndex % 2) * 8 + pixelX;
			int macroblockY = (lumaIndex / 2) * 8 + pixelY;

			int32_t luma = lumaBlock[pixelX + pixelY * 8];
			int32_t chromaRed = chromaRedBlock[(macroblockX / 2) + (macroblockY / 2) * 8];
			int32_t chromaBlue = chromaBlueBlock[(macroblockX / 2) + (macroblockY / 2) * 8];

			appendColorPixel(outputBlockBytes, luma, chromaRed, chromaBlue);
		}
	}
}


void MDEC::outputMonochromeBlock(const int16_t* block) {
	std::vector<uint8_t> produced;

	if (outputDepth == Depth8Bit) {
		for (int i = 0; i < 64; i++) {
			int32_t luma = block[i];

			if (!outputSigned) {
				luma += 128;
			}

			produced.push_back(static_cast<uint8_t>(luma & 0xFF));
		}
	}
	else {
		uint8_t nibbles[64];
		for (int i = 0; i < 64; i++) {
			int32_t luma = std::clamp(static_cast<int32_t>(block[i]) + 8, -128, 127);

			if (!outputSigned) {
				luma += 128;
			}

			nibbles[i] = static_cast<uint8_t>((luma >> 4) & 0xF);
		}
		for (int i = 0; i < 64; i += 2) {
			produced.push_back(static_cast<uint8_t>(nibbles[i] | (nibbles[i + 1] << 4)));
		}
	}

	// No re-ordering for monochrome, both read paths see the same bytes
	outputBytes.insert(outputBytes.end(), produced.begin(), produced.end());
	outputBlockBytes.insert(outputBlockBytes.end(), produced.begin(), produced.end());
}


// ---- Pipeline model ----

void MDEC::pipelineStart(uint32_t parameterWords) {
	pipelineActive = parameterWords > 0;
	pipelineColor = (outputDepth == Depth24Bit) || (outputDepth == Depth15Bit);
	pipelineTotalWords = parameterWords;
	pipelineWordsWritten = 0;
	pipelineConsumedHalfwords = 0;
	pipelineBlockStart = 0;
	pipelineBlockA = 0;
	pipelineAHolds = false;
	pipelineBlockB = -1;
	pipelineHalfwords.clear();

	switch (outputDepth) {
		case Depth4Bit: pipelineBlockWords = 8; break;
		case Depth8Bit: pipelineBlockWords = 16; break;
		case Depth24Bit: pipelineBlockWords = 48; break;
		default: pipelineBlockWords = 32; break;
	}

	// pipelineOutputWords is kept: output of the previous command that hasn't been read yet is still in the FIFO
}


void MDEC::pipelineOnWord(uint32_t word) {
	if (!pipelineActive) return;

	pipelineHalfwords.push_back(static_cast<uint16_t>(word & 0xFFFF));
	pipelineHalfwords.push_back(static_cast<uint16_t>(word >> 16));
	pipelineWordsWritten++;
	pipelineSettle();
}


void MDEC::pipelineOnRead() {
	if (pipelineOutputWords > 0) {
		pipelineOutputWords--;
	}

	pipelineSettle();
}


bool MDEC::pipelineScanBlock(size_t start, size_t limit, size_t& end) const {
	size_t position = start;

	while (position < limit && pipelineHalfwords[position] == END_OF_BLOCK) {
		position++;
	}

	if (position >= limit) {
		end = limit;
		return false;
	}

	position++; // DC
	uint32_t index = 0;

	while (index != 63) {
		if (position >= limit) {
			end = limit;
			return false;
		}

		index += ((pipelineHalfwords[position++] >> 10) & 0x3F) + 1;

		if (index >= 64) {
			break;
		}
	}

	end = position;
	return true;
}


bool MDEC::pipelineCanFinish(int32_t block) const {
	if (!pipelineIsLuma(block)) {
		return pipelineOutputWords <= 41; // Chroma blocks only move on once the previous luma block has been mostly drained
	}

	// A luma block needs room for all of its words (49 words of room in total), an empty FIFO always accepts
	return pipelineOutputWords == 0 || pipelineOutputWords + static_cast<int32_t>(pipelineBlockWords) <= 49;
}


void MDEC::pipelineSettle() {
	while (true) {
		bool progressed = false;

		// Stage B: finish its block if the output FIFO allows it
		if (pipelineBlockB >= 0 && pipelineCanFinish(pipelineBlockB)) {
			if (pipelineIsLuma(pipelineBlockB)) {
				pipelineOutputWords += static_cast<int32_t>(pipelineBlockWords);
			}
			pipelineBlockB = -1;
			progressed = true;
		}

		// Stage A hands a finished block over to stage B
		if (pipelineBlockB < 0 && pipelineAHolds) {
			pipelineBlockB = static_cast<int32_t>(pipelineBlockA) - 1;
			pipelineAHolds = false;
			continue;
		}

		// Stage A takes data. Only complete 32-word chunks are visible to it until the last word has been written
		if (!pipelineAHolds) {
			size_t usableHalfwords = (pipelineWordsWritten == pipelineTotalWords) ? static_cast<size_t>(pipelineWordsWritten) * 2 : static_cast<size_t>(pipelineWordsWritten / 32) * 64;
			size_t end = pipelineBlockStart;
			bool complete = pipelineScanBlock(pipelineBlockStart, usableHalfwords, end);

			if (end > pipelineConsumedHalfwords) {
				pipelineConsumedHalfwords = end;
				progressed = true;
			}

			if (complete) {
				pipelineBlockStart = end;
				pipelineBlockA++;
				pipelineAHolds = true;
				progressed = true;
			}
		}

		if (!progressed) break;
	}
}


void MDEC::resetDecoderState() {
	inputHalfwords.clear();
	inputReadPosition = 0;
	decodeStep = 0;
	outputBytes.clear();
	outputBlockBytes.clear();
	outputReadPosition = 0;

	pipelineActive = false;
	pipelineTotalWords = 0;
	pipelineWordsWritten = 0;
	pipelineConsumedHalfwords = 0;
	pipelineBlockStart = 0;
	pipelineBlockA = 0;
	pipelineAHolds = false;
	pipelineBlockB = -1;
	pipelineOutputWords = 0;
	pipelineHalfwords.clear();
}

