#pragma once

#include <memory>
#include <string>
#include <vector>
#include <SDL3/SDL.h>
#include "gfx/PicturePreview.h"
#include "gfx/PictureSettings.h"
#include "gfx/Renderer.h"
#include "input/ControllerInput.h"
#include "ui/tiles/IconTile.h"
#include "ui/tiles/TextTile.h"
#include "ui/tiles/Tile.h"

// The screen the settings menu's "Adjust picture" opens: a test card on the left, drawn through the game's own shader, and on the right a slider for
// brightness, contrast, saturation and gamma, and a Reset picture row. The card changes as a slider moves.
//
// It only holds and shows the sliders. App opens it with the saved values, feeds it the controller (handleNav), and when Circle is pressed reads
// settings() back, saves them and hands them to the GameView. Circle itself (leaving) is App's, like on the sign-in screen.
//
// Controls: Up and Down pick a row. Left and Right move a slider by 5. Select puts the slider on the row back to 0, or on the Reset picture row resets all four.
class PictureScreen {
public:
	explicit PictureScreen(Renderer& renderer) : m_renderer(renderer), m_preview(renderer) {}

	// Builds the screen with these slider values and the first row selected
	void open(const PictureSettings& current, float rasterScale);

	// Releases every tile and the test card (and so every GPU texture). Has to happen before the renderer shuts down.
	void clear();

	// Up, Down, Left, Right and Select. Back is not handled here.
	void handleNav(NavInput nav);

	// The sliders as they are now
	const PictureSettings& settings() const { return m_settings; }

	void draw(Renderer::Frame& frame);
	void setRasterScale(float rasterScale);

private:
	enum class Kind { Slider, Reset };

	struct Row {
		Kind kind = Kind::Slider;
		int PictureSettings::* field = nullptr;   // which slider (Slider rows only)
		std::unique_ptr<Tile> highlight;          // the focus outline, only drawn while the row is selected
		std::unique_ptr<TextTile> label;
		std::unique_ptr<TextTile> value;          // "+25". Slider rows only.
		std::unique_ptr<Tile> track, tick, fill, knob; // Slider rows only. The fill runs from the middle to the knob.
	};

	void addRow(Kind kind, const char* label, int PictureSettings::* field);
	std::vector<TextTile*> texts() const;
	void buildTexts();                 // rasterizes every text and icon, then places everything
	void placeRow(Row& row, int index);
	void placeAll();
	void applySelection();
	void select(int index);
	void adjust(Row& row, int delta);
	void setSliderValue(Row& row, int value);
	void resetAll();
	void changed();                    // a slider moved: the card and the Reset row follow
	void refreshValueText(Row& row);

	Renderer& m_renderer;
	PicturePreview m_preview;
	PictureSettings m_settings;
	float m_rasterScale = 1.0f;
	int m_selected = 0;

	std::unique_ptr<Tile> m_previewFrame;
	std::unique_ptr<TextTile> m_title;
	std::vector<Row> m_rows;

	std::unique_ptr<TextTile> m_backLabel;
	std::unique_ptr<IconTile> m_backIcon;
};
