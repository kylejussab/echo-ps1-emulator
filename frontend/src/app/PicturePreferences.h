#pragma once

#include "app/Preferences.h"
#include "app/SettingKeys.h"
#include "gfx/PictureSettings.h"

// Reads and writes the four picture sliders in Preferences. Nothing is saved here: the caller does prefs.save().
namespace picturePrefs {

inline PictureSettings load(const Preferences& prefs) {
	PictureSettings settings;
	settings.brightness = static_cast<int>(prefs.getInt(setting::videoBrightness, 0));
	settings.contrast = static_cast<int>(prefs.getInt(setting::videoContrast, 0));
	settings.saturation = static_cast<int>(prefs.getInt(setting::videoSaturation, 0));
	settings.gamma = static_cast<int>(prefs.getInt(setting::videoGamma, 0));
	settings.clamp();
	return settings;
}

inline void save(Preferences& prefs, const PictureSettings& settings) {
	prefs.setInt(setting::videoBrightness, settings.brightness);
	prefs.setInt(setting::videoContrast, settings.contrast);
	prefs.setInt(setting::videoSaturation, settings.saturation);
	prefs.setInt(setting::videoGamma, settings.gamma);
}

} // namespace picturePrefs
