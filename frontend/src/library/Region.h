#pragma once

#include <cctype>
#include <string>

enum class Region { Unknown, NtscU, NtscJ, Pal };

// What the UI shows for a region. Empty for Unknown.
inline const char* regionLabel(Region region) {
	switch (region) {
		case Region::NtscU: return "NTSC-U/C";
		case Region::NtscJ: return "NTSC-J";
		case Region::Pal:   return "PAL";
		default:            return "";
	}
}

// "SCUS-94900" -> NtscU. Only the letters at the start of the serial matter.
inline Region regionFromSerial(const std::string& serial) {
	std::string prefix;
	for (char character : serial) {
		if (!std::isalpha(static_cast<unsigned char>(character)) || prefix.size() == 4) break;
		prefix += static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
	}

	for (const char* code : { "SLUS", "SCUS", "PUPX" }) if (prefix == code) return Region::NtscU;
	for (const char* code : { "SLES", "SCES", "SLED", "SCED", "PEPX" }) if (prefix == code) return Region::Pal;
	for (const char* code : { "SLPS", "SLPM", "SCPS", "SCPM", "SIPS", "SLAJ", "SCAJ", "SLKA", "SCKA",
	                          "PAPX", "PBPX", "PCPX", "ESPM" }) if (prefix == code) return Region::NtscJ;

	return Region::Unknown;
}