#pragma once

#include <cstdint>
#include <string>
#include <vector>

// A QR code, made from a piece of text.
//
// Byte mode and the highest error correction (H), which lets a code lose almost a third of its modules and still scan. That headroom is
// what pays for the logo in the middle and for drawing the modules as dots. Only versions 1 to 6 are made (21 to 41 modules a side, up to 58
// characters): a sign-in address fits easily, and it keeps out the version information blocks that bigger codes need.
class QrCode {
public:
	// Returns false when the text is too long for a version 6 code
	static bool encode(const std::string& text, QrCode& result);

	int size() const { return m_size; }       // modules per side
	int version() const { return m_version; } // 1 to 6

	// Whether the module is dark (ink). x is the column and y the row, both from the top left. Outside the code is light.
	bool dark(int x, int y) const;

	// Whether the module is part of one of the three big squares in the corners
	bool isFinder(int x, int y) const;

private:
	int m_version = 0;
	int m_size = 0;
	std::vector<uint8_t> m_modules;    // size * size, 1 = dark
	std::vector<uint8_t> m_function;   // size * size, 1 = not data (patterns, timing, format)

	void setFunction(int x, int y, bool isDark);
	void drawFunctionPatterns();
	void drawFinder(int centerX, int centerY);
	void drawAlignment(int centerX, int centerY);
	void drawFormat(int mask);
	void drawCodewords(const std::vector<uint8_t>& codewords);
	void applyMask(int mask);
	int penalty() const;
};
