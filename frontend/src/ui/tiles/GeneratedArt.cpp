#include "ui/tiles/GeneratedArt.h"
#include "ui/layouts/Layout.h"
#include <SDL3_image/SDL_image.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr int canvasSize = 500;
constexpr int scale = 2;

constexpr float titleSize = 16.0f * scale;
constexpr float developerSize = 12.0f * scale;
constexpr int titleLineHeight = 22 * scale;
constexpr int developerLineHeight = 16 * scale;
constexpr int titleTop = 89 * scale;            // for 1 or 2 lines; 3 lines start one line higher
constexpr int textRight = canvasSize - 16 * scale;
constexpr int textMaxWidth = 190 * scale;
constexpr int logoSize = 26 * scale;
constexpr int logoMargin = 8 * scale;

struct GenreStyle {
	const char* name;
	SDL_Color background;
	bool dark;
};

constexpr GenreStyle defaultStyle{ "", { 0xF0, 0xDF, 0xC1, 255 }, false };

constexpr GenreStyle genreStyles[] = {
	{ "Action",       { 0xE8, 0xCB, 0xBF, 255 }, false },
	{ "Adventure",    { 0xDC, 0xE5, 0xD1, 255 }, false },
	{ "Role-Playing", { 0xDF, 0xD8, 0xE8, 255 }, false },
	{ "Racing",       { 0xD4, 0xDF, 0xE6, 255 }, false },
	{ "Shooter",      { 0xD9, 0xDC, 0xE0, 255 }, false },
	{ "Platformer",   { 0xF2, 0xE4, 0xB6, 255 }, false },
	{ "Fighting",     { 0xE5, 0xC5, 0xC1, 255 }, false },
	{ "Sports",       { 0xD4, 0xE3, 0xD7, 255 }, false },
	{ "Survival",     { 0x3A, 0x3D, 0x34, 255 }, true },
	{ "Stealth",      { 0x23, 0x2E, 0x36, 255 }, true },
	{ "Puzzle",       { 0xE6, 0xDE, 0xC8, 255 }, false },
	{ "Simulation",   { 0xD1, 0xE0, 0xDE, 255 }, false },
	{ "Strategy",     { 0xD6, 0xDD, 0xD5, 255 }, false },
	{ "Music",        { 0xEA, 0xE0, 0xDC, 255 }, false },
};

constexpr const char* randomIcons[] = {
	"crttv", "playstationdiamond", "playstationfront", "playstationtop", "playstationdualshock", "playstationcord", "playstationcd", "playstationmemorycard"
};

struct SurfaceDeleter { void operator()(SDL_Surface* surface) const { SDL_DestroySurface(surface); } };
using Surface = std::unique_ptr<SDL_Surface, SurfaceDeleter>;

struct FontDeleter { void operator()(TTF_Font* font) const { TTF_CloseFont(font); } };
using Font = std::unique_ptr<TTF_Font, FontDeleter>;

std::string assetPath(const std::string& relative) {
	const char* base = SDL_GetBasePath();
	return std::string(base ? base : "") + relative;
}

// Many games share the same layers, so each SVG is only rasterized once. nullptr if it couldn't be loaded.
SDL_Surface* loadSvg(const std::string& name, int size) {
	static std::map<std::string, Surface> cache;

	const auto found = cache.find(name);
	if (found != cache.end()) return found->second.get();

	const std::string path = assetPath("icons/" + name + ".svg");
	Surface result;
	if (SDL_IOStream* stream = SDL_IOFromFile(path.c_str(), "rb")) {
		Surface loaded(IMG_LoadSizedSVG_IO(stream, size, size));
		SDL_CloseIO(stream);
		if (loaded) result.reset(SDL_ConvertSurface(loaded.get(), SDL_PIXELFORMAT_RGBA32));
	}
	if (!result) std::cout << "Failed to load " << path << ": " << SDL_GetError() << std::endl;

	return (cache[name] = std::move(result)).get();
}

void draw(SDL_Surface* layer, SDL_Surface* canvas, int x, int y) {
	if (!layer) return;
	SDL_SetSurfaceBlendMode(layer, SDL_BLENDMODE_BLEND);
	SDL_Rect destination{ x, y, layer->w, layer->h };
	SDL_BlitSurface(layer, nullptr, canvas, &destination);
}

// Recolors every pixel and keeps its alpha. (A color mod can't turn black art white.)
void drawTinted(SDL_Surface* layer, SDL_Surface* canvas, Uint8 value) {
	if (!layer) return;
	Surface copy(SDL_DuplicateSurface(layer));
	if (!copy) return;

	for (int y = 0; y < copy->h; ++y) {
		Uint8* pixel = static_cast<Uint8*>(copy->pixels) + y * copy->pitch;
		for (int x = 0; x < copy->w; ++x, pixel += 4) pixel[0] = pixel[1] = pixel[2] = value;
	}
	draw(copy.get(), canvas, 0, 0);
}

// How many bytes of the text fit in the width
size_t fittingLength(TTF_Font* font, const std::string& text, int width) {
	int measuredWidth = 0;
	size_t length = 0;
	TTF_MeasureString(font, text.c_str(), text.length(), width, &measuredWidth, &length);
	return length;
}

void trimRight(std::string& text) {
	while (!text.empty() && text.back() == ' ') text.pop_back();
}

// Breaks at spaces (mid word only if one word is too wide). The last allowed line gets an ellipsis if text is left over.
std::vector<std::string> wrap(TTF_Font* font, std::string text, size_t maxLines) {
	std::vector<std::string> lines;
	while (!text.empty() && lines.size() < maxLines) {
		size_t length = fittingLength(font, text, textMaxWidth);
		if (length >= text.length()) {
			lines.push_back(text);
			break;
		}

		if (lines.size() + 1 == maxLines) {
			const char* ellipsis = "\xE2\x80\xA6";
			int ellipsisWidth = 0;
			TTF_GetStringSize(font, ellipsis, std::strlen(ellipsis), &ellipsisWidth, nullptr);

			std::string last = text.substr(0, fittingLength(font, text, std::max(textMaxWidth - ellipsisWidth, 1)));
			trimRight(last);
			lines.push_back(last + ellipsis);
			break;
		}

		const size_t space = text.rfind(' ', length);
		if (space != std::string::npos && space > 0) length = space;
		if (length == 0) break;

		std::string line = text.substr(0, length);
		trimRight(line);
		lines.push_back(line);

		text.erase(0, length);
		text.erase(0, text.find_first_not_of(' '));
	}
	return lines;
}

// Right aligned, and centred in its line box
void drawLine(SDL_Surface* canvas, TTF_Font* font, const std::string& line, SDL_Color color, int top, int lineHeight) {
	Surface text(TTF_RenderText_Blended(font, line.c_str(), line.length(), color));
	if (!text) return;
	draw(text.get(), canvas, textRight - text->w, top + (lineHeight - text->h) / 2);
}

void drawText(SDL_Surface* canvas, const GameInfo& info, SDL_Color color) {
	Font titleFont(TTF_OpenFont(assetPath(layout::notoFontSemiBold).c_str(), titleSize));
	Font developerFont(TTF_OpenFont(assetPath(layout::notoFontItalic).c_str(), developerSize));
	if (!titleFont || !developerFont) {
		std::cout << "Failed to load the fonts for generated art: " << SDL_GetError() << std::endl;
		return;
	}

	const std::vector<std::string> title = wrap(titleFont.get(), info.name, 3);
	int top = title.size() == 3 ? titleTop - titleLineHeight : titleTop;
	for (const std::string& line : title) {
		drawLine(canvas, titleFont.get(), line, color, top, titleLineHeight);
		top += titleLineHeight;
	}

	if (info.developer.empty() || info.developer == "Unknown") return;
	for (const std::string& line : wrap(developerFont.get(), info.developer, 2)) {
		drawLine(canvas, developerFont.get(), line, color, top, developerLineHeight);
		top += developerLineHeight;
	}
}

// FNV-1a: unlike std::hash, it gives the same answer with every compiler and on every run
Uint32 stableHash(const std::string& text) {
	Uint32 hash = 2166136261u;
	for (unsigned char character : text) hash = (hash ^ character) * 16777619u;
	return hash;
}

const GenreStyle& styleFor(const GameInfo& info) {
	if (!info.genres.empty()) {
		for (const GenreStyle& style : genreStyles) {
			if (info.genres.front() == style.name) return style;
		}
	}
	return defaultStyle;
}

// "Role-Playing" -> "roleplaying"
std::string genreFileName(const char* genre) {
	std::string name;
	for (const char* c = genre; *c; ++c) {
		if (std::isalnum(static_cast<unsigned char>(*c))) name += static_cast<char>(std::tolower(static_cast<unsigned char>(*c)));
	}
	return name;
}

const char* regionFileName(Region region) {
	switch (region) {
		case Region::NtscU: return "regionnorthamerica";
		case Region::NtscJ: return "regionjapan";
		case Region::Pal:   return "regioneurope";
		default:            return nullptr;
	}
}

} // namespace

SDL_Surface* createGeneratedArt(const GameInfo& info) {
	SDL_Surface* canvas = SDL_CreateSurface(canvasSize, canvasSize, SDL_PIXELFORMAT_RGBA32);
	if (!canvas) return nullptr;

	const GenreStyle& style = styleFor(info);
	const Uint8 ink = style.dark ? 255 : 0;

	// Bottom to top
	SDL_FillSurfaceRect(canvas, nullptr, SDL_MapSurfaceRGBA(canvas, style.background.r, style.background.g, style.background.b, 255));

	const size_t icon = stableHash(info.id) % SDL_arraysize(randomIcons);
	draw(loadSvg(randomIcons[icon], canvasSize), canvas, 0, 0);

	const std::string genre = genreFileName(style.name);
	if (!genre.empty()) draw(loadSvg(genre, canvasSize), canvas, 0, 0);

	drawText(canvas, info, SDL_Color{ ink, ink, ink, 255 });

	if (const char* region = regionFileName(info.region)) drawTinted(loadSvg(region, canvasSize), canvas, ink);

	draw(loadSvg("echocolorlogo", logoSize), canvas, logoMargin, logoMargin);

	return canvas;
}
