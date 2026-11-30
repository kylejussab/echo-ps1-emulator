#include "library/DiscReader.h"
#include <algorithm>
#include <cctype>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include "cdrom/CDROM.h"

namespace {

std::string uppercase(std::string text) {
	std::transform(text.begin(), text.end(), text.begin(),
	               [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
	return text;
}

std::string trim(const std::string& text) {
	const size_t first = text.find_first_not_of(" \t\r\n");
	if (first == std::string::npos) return "";
	const size_t last = text.find_last_not_of(" \t\r\n");
	return text.substr(first, last - first + 1);
}


// "cdrom:\SCUS_949.00;1" -> "SCUS-94900"
std::string serialFromBootLine(const std::string& cnf) {
	std::istringstream lines(cnf);
	std::string line;
	while (std::getline(lines, line)) {
		line = trim(line);
		const std::string upperLine = uppercase(line);

		// "BOOT = ..." but not "BOOT2 = ..." (that's PS2)
		if (upperLine.rfind("BOOT", 0) != 0 || upperLine.rfind("BOOT2", 0) == 0) continue;

		const size_t equals = line.find('=');
		if (equals == std::string::npos) continue;

		std::string value = trim(line.substr(equals + 1));

		const size_t lastSeparator = value.find_last_of("\\/:");
		if (lastSeparator != std::string::npos) value = value.substr(lastSeparator + 1);

		const size_t semicolon = value.find(';');
		if (semicolon != std::string::npos) value = value.substr(0, semicolon);

		value = uppercase(trim(value));

		// Normal executables are named like SCUS_949.00, but a few discs (Rayman) use SLUS-000.05
		if (value.find('_') == std::string::npos && value.find('-') == std::string::npos) return "";

		std::string serial;
		for (char c : value) {
			if (c == '.') continue;
			serial += (c == '_') ? '-' : c;
		}
		return serial;
	}
	return "";
}

} // namespace


std::string readDiscSerial(const std::string& discPath) {
	CDROM drive;
	// The scan mounts every disc in the library, so it mounts quietly
	if (!drive.mount(discPath, false)) {
		std::cout << "Could not read disc image: " << discPath << std::endl;
		return "";
	}

	std::vector<uint8_t> systemConfig;
	if (!drive.readFile("SYSTEM.CNF", systemConfig)) {
		std::cout << "No SYSTEM.CNF found on: " << discPath << std::endl;
		return "";
	}

	return serialFromBootLine(std::string(systemConfig.begin(), systemConfig.end()));
}