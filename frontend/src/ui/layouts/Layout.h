#pragma once

// Positions, sizes and fonts shared by more than one part of the dashboard.
// Everything is in design units (see Renderer::designWidth / designHeight).
namespace layout {

// Everything sits inside this padding, in design units
inline constexpr float edgeX = 60.0f;  // left; the right edge is (designWidth - edgeX)
inline constexpr float edgeY = 60.0f;  // top

// Heading text: the size of a navbar item (Regular weight)
inline constexpr int headingFontSize = 28; // the navbar's font size, Regular weight

// Top-left corner of the featured tile. The rest of the row follows from here.
inline constexpr float rowStartX = 60.0f;
inline constexpr float rowStartY = 180.0f;

// Content is cut off above this line, so a scrolled grid row slides under the navigation
inline constexpr float contentClipTop = rowStartY - 24.0f;

inline constexpr float tileCornerRadius = 16.0f;
inline constexpr float selectedBorderWidth = 3.0f;
inline constexpr float selectedBorderGap = 6.0f;

inline constexpr const char* fontItalic   = "fonts/GoogleSans-Italic.ttf";
inline constexpr const char* fontRegular  = "fonts/GoogleSans-Regular.ttf";
inline constexpr const char* fontSemiBold = "fonts/GoogleSans-SemiBold.ttf";

inline constexpr const char* notoFontSemiBold  = "fonts/NotoSans-ExtraBold.ttf";
inline constexpr const char* notoFontItalic = "fonts/NotoSans-Italic.ttf";

//inline constexpr SDL_FColor panelColor{ 0.10f, 0.11f, 0.13f, 1.0f }; // the background of the menus and notification cards
inline constexpr SDL_FColor panelColor{ 0.110f, 0.098f, 0.090f, 0.99f };

} // namespace layout