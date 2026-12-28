#pragma once

#include <cstdint>
#include <SDL3/SDL.h>
#include <string>

enum class TrophyTier {
	Bronze = 0, // these numbers are saved in the trophy files, so they must never change
	Silver = 1,
	Gold = 2,
	Platinum = 3,
};

// How many points an achievement has to be worth for each tier. Anything below the silver minimum is bronze.
struct TrophyThresholds {
	uint32_t silverMinimumPoints = 10;
	uint32_t goldMinimumPoints = 25;

	TrophyTier tierForPoints(uint32_t points) const {
		if (points >= goldMinimumPoints) return TrophyTier::Gold;
		if (points >= silverMinimumPoints) return TrophyTier::Silver;
		return TrophyTier::Bronze;
	}
};

// How common a trophy is, from the share of players who have earned it
enum class TrophyRarity {
	Common,    // more than 50%
	Uncommon,  // 20% up to 50%
	Rare,      // 10% up to 20%
	VeryRare,  // 5% up to 10%
	UltraRare, // under 5%
};

inline TrophyRarity trophyRarityForPercent(float percent) {
	if (percent > 50.0f) return TrophyRarity::Common;
	if (percent >= 20.0f) return TrophyRarity::Uncommon;
	if (percent >= 10.0f) return TrophyRarity::Rare;
	if (percent >= 5.0f) return TrophyRarity::VeryRare;
	return TrophyRarity::UltraRare;
}

inline const char* trophyRarityLabel(TrophyRarity rarity) {
	switch (rarity) {
		case TrophyRarity::Common:    return "Common";
		case TrophyRarity::Uncommon:  return "Uncommon";
		case TrophyRarity::Rare:      return "Rare";
		case TrophyRarity::VeryRare:  return "Very Rare";
		case TrophyRarity::UltraRare: return "Ultra Rare";
	}
	return "";
}

// What the heading trophy icon is tinted
inline SDL_FColor trophyTierColor(TrophyTier tier) {
	switch (tier) {
		case TrophyTier::Platinum: return SDL_FColor{ 0.7412f, 0.9098f, 0.9686f, 1.0f };
		case TrophyTier::Gold:   return SDL_FColor{ 0.7216f, 0.5686f, 0.3059f, 1.0f };
		case TrophyTier::Silver: return SDL_FColor{ 0.4863f, 0.4980f, 0.5098f, 1.0f };
		case TrophyTier::Bronze: return SDL_FColor{ 0.6431f, 0.4157f, 0.3765f, 1.0f };
	}
	return SDL_FColor{ 1.0f, 1.0f, 1.0f, 1.0f };
}

// What the dashboard's trophy widget shows for one game. All zeros stands for a game with no trophy list.
struct TrophySummary {
	int platinum = 0; // 1 when the platinum is earned
	int gold = 0;     // earned, per tier
	int silver = 0;
	int bronze = 0;
	int earned = 0;   // including the platinum
	int total = 0;    // including the platinum
	int percent = 0;  // rounded down, so 100 means the platinum is earned too
};

// What an unlock turns into
struct Trophy {
	std::string title;
	TrophyTier tier;
	std::string badgeImagePath; // the achievement's own picture, downloaded to disk; empty when it couldn't be had
};