#pragma once

#include <string>

// The one place that says which release this is. Everything that needs the version (the user agent RetroAchievements sees, the app's own screens, release file names) takes it from here, so there is nothing else to bump.
// Raise the version below. RetroAchievements compares it with the minimum version it approved, so it has to be three numbers that only go up.
namespace release {

inline constexpr int major = 0;
inline constexpr int minor = 5;
inline constexpr int patch = 0;

inline std::string versionString() { return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch); }

// The name people see: the window title, and the name of the app in Finder, the Dock and the menu bar (the bundle script reads it from here)
inline constexpr const char* displayName = "Echo Emulator";

// Whether RetroAchievements has verified Echo for hardcore mode. While it is false, builds can't run in hardcore: RetroAchievements treats an unverified client's hardcore unlocks as casual and shows players an "Unknown Emulator" warning.
// Set it to true in the release RetroAchievements approved, and raise the version at the same time: give them that version as the minimum compliant one, so builds from before it stay casual.
inline constexpr bool hardcoreVerified = false;

}