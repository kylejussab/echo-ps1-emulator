#pragma once

#include <SDL3/SDL.h>
#include "library/GameInfo.h"

// Builds the stand-in art for a game with no box art: a square RGBA32 surface.
// The caller destroys it. Returns nullptr only if the surface couldn't be created.
SDL_Surface* createGeneratedArt(const GameInfo& info);
