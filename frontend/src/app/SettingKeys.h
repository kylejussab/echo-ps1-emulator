#pragma once

#include "app/Preferences.h"

// The names of the settings. One place, so the settings menu (which shows and changes them) and the app (which obeys them) can't disagree.
// A toggle's name is the id of its row in the settings menu and the key it is saved under in Preferences.
namespace setting {

// RetroAchievements
inline constexpr const char* raAccount = "ra.account";                           // row only: Sign In / Sign Out
inline constexpr const char* raSignInHint = "ra.signInHint";                     // row only: the line shown while signed out
inline constexpr const char* raSync = "ra.sync";                                 // row only: Sync
inline constexpr const char* raPopups = "ra.popups";                             // toggle: the card when a trophy is earned
inline constexpr const char* raChallengeIndicators = "ra.challengeIndicators";   // toggle
inline constexpr const char* raProgressIndicators = "ra.progressIndicators";     // toggle
inline constexpr const char* raLeaderboardIndicators = "ra.leaderboardIndicators"; // toggle
inline constexpr const char* raUsername = "ra.username";                         // not a setting: the signed in account, kept for next launch
inline constexpr const char* raToken = "ra.token";                               // not a setting: the login token for that account (never the password)
inline constexpr const char* raLastSync = "ra.lastSync";                         // not a setting: when a sync last got through, in seconds since 1970

inline constexpr const char* videoGraphicsMode    = "video.graphicsMode";    // "original" or "enhanced"
inline constexpr const char* videoResolutionScale = "video.resolutionScale"; // used by Enhanced
inline constexpr const char* videoPgxp            = "video.pgxp";            // used by Enhanced
inline constexpr const char* fastBoot             = "fastBoot";

inline constexpr const char* videoShowFrameRate = "video.showFrameRate"; // toggle: off until the player turns it on

inline constexpr const char* videoBrightness   = "video.brightness";
inline constexpr const char* videoContrast     = "video.contrast";
inline constexpr const char* videoSaturation   = "video.saturation";
inline constexpr const char* videoGamma        = "video.gamma";
inline constexpr const char* videoAdjustPicture = "video.adjustPicture"; // row only: opens the picture screen

// Every toggle is on until the player turns it off, except Show frame rate (see showFrameRate())
inline bool enabled(const Preferences& prefs, const char* key) { return prefs.getBool(key, true); }

inline bool showFrameRate(const Preferences& prefs) { return prefs.getBool(videoShowFrameRate, false); }

} // namespace setting
