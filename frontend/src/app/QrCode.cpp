#include "app/QrCode.h"
#include <algorithm>
#include <array>
#include <cstdlib>

namespace {

constexpr int maxVersion = 6;

// Error correction codewords per block, and the number of blocks, at level H. Index is the version.
constexpr int eccPerBlock[maxVersion + 1] = { 0, 17, 28, 22, 16, 22, 28 };
constexpr int blockCount[maxVersion + 1]  = { 0,  1,  1,  2,  4,  4,  4 };

// Where the alignment pattern of versions 2 to 6 is centered (both x and y)
constexpr int alignmentCenter[maxVersion + 1] = { 0, 0, 18, 22, 26, 30, 34 };

int sizeOf(int version) { return 17 + 4 * version; }

// Bits that can carry data or error correction, before they are cut into codewords
int rawModules(int version) {
	int result = (16 * version + 128) * version + 64;
	if (version >= 2) result -= 25; // the one alignment pattern covers 25 modules
	return result;
}

int dataCodewords(int version) {
	return rawModules(version) / 8 - eccPerBlock[version] * blockCount[version];
}

// ---- Reed-Solomon over GF(256), with the polynomial x^8 + x^4 + x^3 + x^2 + 1 ----

uint8_t multiply(uint8_t a, uint8_t b) {
	int result = 0;
	for (int bit = 7; bit >= 0; --bit) {
		result = (result << 1) ^ ((result >> 7) * 0x11D);
		result ^= ((b >> bit) & 1) * a;
	}
	return static_cast<uint8_t>(result);
}

std::vector<uint8_t> generator(int degree) {
	std::vector<uint8_t> result(degree, 0);
	result[degree - 1] = 1;

	uint8_t root = 1;
	for (int i = 0; i < degree; ++i) {
		for (int j = 0; j < degree; ++j) {
			result[j] = multiply(result[j], root);
			if (j + 1 < degree) result[j] ^= result[j + 1];
		}
		root = multiply(root, 0x02);
	}
	return result;
}

std::vector<uint8_t> remainder(const std::vector<uint8_t>& data, const std::vector<uint8_t>& divisor) {
	std::vector<uint8_t> result(divisor.size(), 0);
	for (uint8_t byte : data) {
		const uint8_t factor = byte ^ result.front();
		result.erase(result.begin());
		result.push_back(0);
		for (size_t i = 0; i < divisor.size(); ++i) result[i] ^= multiply(divisor[i], factor);
	}
	return result;
}

// 15 bits: the error correction level (H) and the mask, protected by a BCH code, then xor-ed with a fixed pattern
int formatBits(int mask) {
	const int data = (2 << 3) | mask; // level H is 10
	int remainderBits = data;
	for (int i = 0; i < 10; ++i) remainderBits = (remainderBits << 1) ^ ((remainderBits >> 9) * 0x537);
	return ((data << 10) | remainderBits) ^ 0x5412;
}

bool maskHits(int mask, int x, int y) {
	switch (mask) {
	case 0: return (x + y) % 2 == 0;
	case 1: return y % 2 == 0;
	case 2: return x % 3 == 0;
	case 3: return (x + y) % 3 == 0;
	case 4: return (x / 3 + y / 2) % 2 == 0;
	case 5: return x * y % 2 + x * y % 3 == 0;
	case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
	default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
	}
}

} // namespace


bool QrCode::dark(int x, int y) const {
	if (x < 0 || y < 0 || x >= m_size || y >= m_size) return false;
	return m_modules[static_cast<size_t>(y) * m_size + x] != 0;
}


bool QrCode::isFinder(int x, int y) const {
	const bool left = x < 8, right = x >= m_size - 8, top = y < 8, bottom = y >= m_size - 8;
	return (left && top) || (right && top) || (left && bottom);
}


void QrCode::setFunction(int x, int y, bool isDark) {
	const size_t index = static_cast<size_t>(y) * m_size + x;
	m_modules[index] = isDark ? 1 : 0;
	m_function[index] = 1;
}


void QrCode::drawFinder(int centerX, int centerY) {
	for (int dy = -4; dy <= 4; ++dy) {
		for (int dx = -4; dx <= 4; ++dx) {
			const int x = centerX + dx, y = centerY + dy;
			if (x < 0 || y < 0 || x >= m_size || y >= m_size) continue;
			const int distance = std::max(std::abs(dx), std::abs(dy));
			setFunction(x, y, distance != 2 && distance != 4); // the ring of 3 is dark, the one of 2 and the separator (4) are light
		}
	}
}


void QrCode::drawAlignment(int centerX, int centerY) {
	for (int dy = -2; dy <= 2; ++dy) {
		for (int dx = -2; dx <= 2; ++dx) {
			setFunction(centerX + dx, centerY + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
		}
	}
}


void QrCode::drawFunctionPatterns() {
	// Timing patterns
	for (int i = 0; i < m_size; ++i) {
		setFunction(6, i, i % 2 == 0);
		setFunction(i, 6, i % 2 == 0);
	}

	drawFinder(3, 3);
	drawFinder(m_size - 4, 3);
	drawFinder(3, m_size - 4);

	if (m_version >= 2) drawAlignment(alignmentCenter[m_version], alignmentCenter[m_version]);

	drawFormat(0); // the real bits come once the mask is chosen. This reserves the places.
}


void QrCode::drawFormat(int mask) {
	const int bits = formatBits(mask);
	auto bit = [bits](int i) { return ((bits >> i) & 1) != 0; };

	// First copy, around the top left finder
	for (int i = 0; i <= 5; ++i) setFunction(8, i, bit(i));
	setFunction(8, 7, bit(6));
	setFunction(8, 8, bit(7));
	setFunction(7, 8, bit(8));
	for (int i = 9; i < 15; ++i) setFunction(14 - i, 8, bit(i));

	// Second copy, split between the other two finders
	for (int i = 0; i < 8; ++i) setFunction(m_size - 1 - i, 8, bit(i));
	for (int i = 8; i < 15; ++i) setFunction(8, m_size - 15 + i, bit(i));
	setFunction(8, m_size - 8, true); // the module that is always dark
}


void QrCode::drawCodewords(const std::vector<uint8_t>& codewords) {
	size_t bitIndex = 0;
	const size_t totalBits = codewords.size() * 8;

	// Two columns at a time from the right, zigzagging up and down. The timing column (6) is skipped.
	for (int right = m_size - 1; right >= 1; right -= 2) {
		if (right == 6) right = 5;
		for (int vertical = 0; vertical < m_size; ++vertical) {
			for (int j = 0; j < 2; ++j) {
				const int x = right - j;
				const bool upwards = ((right + 1) & 2) == 0;
				const int y = upwards ? m_size - 1 - vertical : vertical;
				const size_t index = static_cast<size_t>(y) * m_size + x;
				if (m_function[index]) continue;

				// Bits left over after the last codeword stay light
				const bool isDark = bitIndex < totalBits && ((codewords[bitIndex >> 3] >> (7 - (bitIndex & 7))) & 1) != 0;
				m_modules[index] = isDark ? 1 : 0;
				++bitIndex;
			}
		}
	}
}


void QrCode::applyMask(int mask) {
	for (int y = 0; y < m_size; ++y) {
		for (int x = 0; x < m_size; ++x) {
			const size_t index = static_cast<size_t>(y) * m_size + x;
			if (!m_function[index] && maskHits(mask, x, y)) m_modules[index] ^= 1;
		}
	}
}


// How badly the code would confuse a scanner: long runs, blocks, finder look-alikes and an uneven balance. The mask with the lowest wins.
int QrCode::penalty() const {
	int result = 0;
	const int n = m_size;

	for (int pass = 0; pass < 2; ++pass) {
		for (int a = 0; a < n; ++a) {
			int run = 1;
			uint32_t history = 0; // the last 11 modules of the line
			for (int b = 0; b < n; ++b) {
				const bool isDark = pass == 0 ? dark(b, a) : dark(a, b);
				if (b > 0) {
					const bool previous = pass == 0 ? dark(b - 1, a) : dark(a, b - 1);
					if (isDark == previous) {
						++run;
						if (run == 5) result += 3;
						else if (run > 5) result += 1;
					}
					else run = 1;
				}
				history = ((history << 1) | (isDark ? 1u : 0u)) & 0x7FF;
				if (b >= 10 && (history == 0x05D || history == 0x5D0)) result += 40; // 00001011101 and 10111010000
			}
		}
	}

	for (int y = 0; y + 1 < n; ++y) {
		for (int x = 0; x + 1 < n; ++x) {
			const bool c = dark(x, y);
			if (c == dark(x + 1, y) && c == dark(x, y + 1) && c == dark(x + 1, y + 1)) result += 3;
		}
	}

	int darkCount = 0;
	for (uint8_t module : m_modules) darkCount += module;
	const int total = n * n;
	const int steps = (std::abs(darkCount * 20 - total * 10) + total - 1) / total - 1; // how many 5% steps away from half
	result += std::max(0, steps) * 10;
	return result;
}


bool QrCode::encode(const std::string& text, QrCode& result) {
	// The smallest version the text fits in
	int version = 0;
	for (int candidate = 1; candidate <= maxVersion; ++candidate) {
		const int capacityBits = dataCodewords(candidate) * 8;
		if (4 + 8 + static_cast<int>(text.size()) * 8 <= capacityBits) { version = candidate; break; }
	}
	if (version == 0) return false;

	const int dataBytes = dataCodewords(version);

	// Mode (0100 = bytes), length, the bytes, then a terminator and padding up to the size of the code
	std::vector<uint8_t> data;
	std::vector<bool> bits;
	auto append = [&bits](uint32_t value, int count) {
		for (int i = count - 1; i >= 0; --i) bits.push_back(((value >> i) & 1) != 0);
	};
	append(0x4, 4);
	append(static_cast<uint32_t>(text.size()), 8);
	for (unsigned char c : text) append(c, 8);
	append(0, std::min(4, dataBytes * 8 - static_cast<int>(bits.size())));
	while (bits.size() % 8 != 0) bits.push_back(false);

	data.assign(bits.size() / 8, 0);
	for (size_t i = 0; i < bits.size(); ++i) data[i >> 3] |= static_cast<uint8_t>(bits[i] ? 1 << (7 - (i & 7)) : 0);
	for (uint8_t pad = 0xEC; static_cast<int>(data.size()) < dataBytes; pad ^= 0xEC ^ 0x11) data.push_back(pad);

	// Cut into blocks, work out each one's error correction, and interleave
	const int blocks = blockCount[version];
	const int rawCodewords = rawModules(version) / 8;
	const int shortBlocks = blocks - rawCodewords % blocks;
	const int shortBlockLength = rawCodewords / blocks;
	const std::vector<uint8_t> divisor = generator(eccPerBlock[version]);

	std::vector<std::vector<uint8_t>> blockData, blockEcc;
	size_t offset = 0;
	for (int i = 0; i < blocks; ++i) {
		const int length = shortBlockLength - eccPerBlock[version] + (i < shortBlocks ? 0 : 1);
		blockData.emplace_back(data.begin() + offset, data.begin() + offset + length);
		offset += length;
		blockEcc.push_back(remainder(blockData.back(), divisor));
	}

	std::vector<uint8_t> codewords;
	for (int i = 0; i <= shortBlockLength - eccPerBlock[version]; ++i) {
		for (int block = 0; block < blocks; ++block) {
			if (i < static_cast<int>(blockData[block].size())) codewords.push_back(blockData[block][i]);
		}
	}
	for (int i = 0; i < eccPerBlock[version]; ++i) {
		for (int block = 0; block < blocks; ++block) codewords.push_back(blockEcc[block][i]);
	}

	// Draw it, once for each mask, and keep the best
	QrCode best;
	int bestPenalty = 0;
	for (int mask = 0; mask < 8; ++mask) {
		QrCode candidate;
		candidate.m_version = version;
		candidate.m_size = sizeOf(version);
		candidate.m_modules.assign(static_cast<size_t>(candidate.m_size) * candidate.m_size, 0);
		candidate.m_function.assign(candidate.m_modules.size(), 0);
		candidate.drawFunctionPatterns();
		candidate.drawCodewords(codewords);
		candidate.applyMask(mask);
		candidate.drawFormat(mask);

		const int score = candidate.penalty();
		if (mask == 0 || score < bestPenalty) {
			best = std::move(candidate);
			bestPenalty = score;
		}
	}

	result = std::move(best);
	return true;
}
