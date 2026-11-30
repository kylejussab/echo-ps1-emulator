#pragma once

#include <string>

// Reads the disc's serial from SYSTEM.CNF, in "SCUS-94900" form. Works for any disc image the emulator can mount.
// Returns an empty string if the disc can't be read or has no serial.
std::string readDiscSerial(const std::string& discPath);