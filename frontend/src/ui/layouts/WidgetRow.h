#pragma once

#include <functional>
#include <memory>
#include <vector>
#include "gfx/Renderer.h"
#include "ui/tiles/Tile.h"
#include "ui/widgets/ControllerWidget.h"
#include "ui/widgets/TrophyWidget.h"

// The widgets along the bottom of the Recently Played tab: the trophies and the controller.
class WidgetRow {
public:
	explicit WidgetRow(Renderer& renderer) : m_renderer(renderer) {}

	// Where the controller widget gets its data on every refresh
	void build(float rasterScale, std::function<std::vector<ControllerStatus>()> controllerStatusSource);
	void clear();

	void update(float deltaSeconds);
	bool isAnimating() const;
	float secondsUntilWake() const; // the widgets refresh themselves on a clock
	void draw(Renderer::Frame& frame);
	void setRasterScale(float rasterScale);

	// Fades the widgets, and hides them completely at 0
	void setOpacity(float opacity);

	// Call when a controller is added or removed
	void requestControllerUpdate();

	// What the trophy widget shows
	void setTrophySummary(const TrophySummary& summary);

	// Slides the trophy widget in from the right, with the controller widget moving over to make room. Or slides it out to the left, with the
	// controller widget moving into the space. animate false puts everything where it ends up straight away.
	void setTrophyShown(bool shown, bool animate);

	// For the focus manager. The controller widget isn't interactable, so it has no accessor.
	Tile* trophiesTile() const { return m_trophiesTile; }

private:
	Renderer& m_renderer;
	float m_rasterScale = 1.0f;

	std::vector<std::unique_ptr<Tile>> m_tiles; // draw order
	Tile* m_trophiesTile = nullptr;             // non-owning, owned by m_tiles
	TrophyWidget* m_trophyWidget = nullptr;     // the same tile
	ControllerWidget* m_controllerWidget = nullptr;

	void updateSlide(float deltaSeconds);
	void applySlide();

	bool m_trophyShown = true;  // where the widgets are going, or are
	bool m_sliding = false;
	float m_slideSeconds = 0.0f;
	float m_trophyX = 0.0f;     // where they are now
	float m_controllerX = 0.0f;
	float m_trophyFromX = 0.0f; // and where the slide started and ends
	float m_trophyToX = 0.0f;
	float m_controllerFromX = 0.0f;
	float m_controllerToX = 0.0f;
};
