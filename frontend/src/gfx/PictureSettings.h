#pragma once

#include <algorithm>
#include <cmath>

// How the player wants the picture adjusted. Every slider runs from -100 to 100 and 0 leaves the picture exactly as the console made it.
// The game's fragment shader gets the four numbers from uniforms() (see game.msl, applyPicture).
struct PictureSettings {
	static constexpr int minimum = -100;
	static constexpr int maximum = 100;

	int brightness = 0;
	int contrast = 0;
	int saturation = 0;
	int gamma = 0;

	bool isDefault() const { return brightness == 0 && contrast == 0 && saturation == 0 && gamma == 0; }

	// Pulls every slider back into range (a hand-edited preferences file can hold anything)
	void clamp() {
		brightness = std::clamp(brightness, minimum, maximum);
		contrast = std::clamp(contrast, minimum, maximum);
		saturation = std::clamp(saturation, minimum, maximum);
		gamma = std::clamp(gamma, minimum, maximum);
	}

	// What the shader reads. Four floats, so the layout is the same in C++ and Metal.
	struct ShaderUniforms {
		float brightness;   // added to every channel last: -0.25 to 0.25
		float contrast;     // multiplies the distance from mid grey: 0.5 to 2
		float saturation;   // 0 is black and white, 1 is as it was, 2 is twice as vivid
		float inverseGamma; // the exponent the colors are raised to: above 1 darkens the mid tones, below 1 brightens them
	};

	ShaderUniforms uniforms() const {
		ShaderUniforms result;
		result.brightness = static_cast<float>(brightness) / 100.0f * 0.25f;
		result.contrast = std::exp2(static_cast<float>(contrast) / 100.0f);
		result.saturation = 1.0f + static_cast<float>(saturation) / 100.0f;
		result.inverseGamma = 1.0f / std::exp2(static_cast<float>(gamma) / 100.0f); // the slider up means brighter mid tones
		return result;
	}
};
