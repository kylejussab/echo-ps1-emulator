#pragma once

#include <algorithm>
#include <cstdint>
#include "app/Preferences.h"
#include "app/SettingKeys.h"
#include "core/EnhancementSettings.h"

/// @brief "Original" and "Enhanced" are profiles.
/// Original is fixed and is exactly what the console did: 1x, PGXP off, fast boot off. Nothing stored changes it.
/// Enhanced starts from the values in enhancedDefaults and uses whatever the player has changed since (the stored values).
enum class GraphicsMode { Original, Enhanced };

/// @brief Reads and writes the video settings in Preferences, and turns them into the EnhancementSettings the console is started with.
/// Lives in the app layer so that core/EnhancementSettings.h stays free of Preferences (the test runner only needs the plain struct).
///
/// The Enhanced values are kept while the mode is Original, so switching back to Enhanced restores them.
/// Nothing is saved here: the caller does m_prefs.save() after a change, like it does for the other settings.
namespace enhancementPrefs {

/// @brief What Enhanced is before the player changes anything
namespace enhancedDefaults {
	inline constexpr uint32_t internalResolutionScale = 3;
	inline constexpr bool pgxp = true;
	inline constexpr bool fastBoot = true;
}

inline GraphicsMode graphicsMode(const Preferences& prefs) {
	// Anything that isn't exactly "enhanced" (missing, empty, a hand-edited typo) is Original: the safe, accurate choice
	return prefs.getString(setting::videoGraphicsMode) == "enhanced" ? GraphicsMode::Enhanced : GraphicsMode::Original;
}

inline void setGraphicsMode(Preferences& prefs, GraphicsMode mode) {
	prefs.setString(setting::videoGraphicsMode, mode == GraphicsMode::Enhanced ? "enhanced" : "original");
}

/// @brief Enhanced's internal resolution, always within 1 to the renderer's maximum
inline uint32_t enhancedScale(const Preferences& prefs) {
	const int64_t stored = prefs.getInt(setting::videoResolutionScale, enhancedDefaults::internalResolutionScale);
	return static_cast<uint32_t>(std::clamp<int64_t>(stored, 1, EnhancementSettings::maximumInternalResolutionScale));
}

inline void setEnhancedScale(Preferences& prefs, uint32_t scale) {
	prefs.setInt(setting::videoResolutionScale, std::clamp<int64_t>(scale, 1, EnhancementSettings::maximumInternalResolutionScale));
}

/// @brief Enhanced's geometry correction (PGXP): one switch for both subpixel geometry and perspective-correct textures
inline bool enhancedPgxp(const Preferences& prefs) { return prefs.getBool(setting::videoPgxp, enhancedDefaults::pgxp); }
inline void setEnhancedPgxp(Preferences& prefs, bool enabled) { prefs.setBool(setting::videoPgxp, enabled); }

/// @brief Enhanced's fast boot
inline bool enhancedFastBoot(const Preferences& prefs) { return prefs.getBool(setting::fastBoot, enhancedDefaults::fastBoot); }
inline void setEnhancedFastBoot(Preferences& prefs, bool enabled) { prefs.setBool(setting::fastBoot, enabled); }

/// @brief What the console runs with. Original is a default-constructed EnhancementSettings (native behaviour); Enhanced uses the stored values.
inline EnhancementSettings load(const Preferences& prefs) {
	EnhancementSettings settings; // native: 1x, PGXP off, fast boot off
	if (graphicsMode(prefs) == GraphicsMode::Original) return settings;

	settings.internalResolutionScale = enhancedScale(prefs);
	const bool geometry = enhancedPgxp(prefs);
	settings.subpixelGeometry = geometry;
	settings.perspectiveCorrectTextures = geometry;
	settings.fastBoot = enhancedFastBoot(prefs);
	return settings;
}

} // namespace enhancementPrefs
