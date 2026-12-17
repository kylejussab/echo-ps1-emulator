#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

// Signs the files Echo keeps about what the player has earned (the trophy lists and the queue of unlocks the server hasn't taken yet), so a file that was edited by hand is noticed and ignored.
// The key is inside the program, so anyone who takes it out can sign what they like: this stops editing a file, not a determined person. That is why what the server says always wins over a file (see syncTrophies).
namespace signature {

inline constexpr uint64_t keyLow = 0x0316c9afa46e8a7dull;
inline constexpr uint64_t keyHigh = 0x8a4df86a55e52065ull;

inline uint64_t rotateLeft(uint64_t value, int count) {
	return (value << count) | (value >> (64 - count));
}

/// @brief SipHash-2-4 of the text, with the key above
inline uint64_t of(const std::string& text) {
	uint64_t state0 = keyLow ^ 0x736f6d6570736575ull;
	uint64_t state1 = keyHigh ^ 0x646f72616e646f6dull;
	uint64_t state2 = keyLow ^ 0x6c7967656e657261ull;
	uint64_t state3 = keyHigh ^ 0x7465646279746573ull;

	const auto mixRound = [&]() {
		state0 += state1; state1 = rotateLeft(state1, 13); state1 ^= state0; state0 = rotateLeft(state0, 32);
		state2 += state3; state3 = rotateLeft(state3, 16); state3 ^= state2;
		state0 += state3; state3 = rotateLeft(state3, 21); state3 ^= state0;
		state2 += state1; state1 = rotateLeft(state1, 17); state1 ^= state2; state2 = rotateLeft(state2, 32);
	};

	const auto absorb = [&](uint64_t word) {
		state3 ^= word;
		mixRound();
		mixRound();
		state0 ^= word;
	};

	const size_t wholeWords = text.size() / 8;
	for (size_t wordIndex = 0; wordIndex < wholeWords; ++wordIndex) {
		uint64_t word = 0;
		for (size_t byteIndex = 0; byteIndex < 8; ++byteIndex) {
			word |= static_cast<uint64_t>(static_cast<uint8_t>(text[wordIndex * 8 + byteIndex])) << (8 * byteIndex);
		}
		absorb(word);
	}

	uint64_t lastWord = static_cast<uint64_t>(text.size()) << 56;
	for (size_t byteIndex = 0; byteIndex < text.size() % 8; ++byteIndex) {
		lastWord |= static_cast<uint64_t>(static_cast<uint8_t>(text[wholeWords * 8 + byteIndex])) << (8 * byteIndex);
	}
	absorb(lastWord);

	state2 ^= 0xff;
	for (int finalRound = 0; finalRound < 4; ++finalRound) mixRound();
	return state0 ^ state1 ^ state2 ^ state3;
}

inline std::string hexOf(uint64_t value) {
	char buffer[17];
	std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(value));
	return buffer;
}

} // namespace signature