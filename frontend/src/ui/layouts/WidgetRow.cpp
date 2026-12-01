#include "ui/layouts/WidgetRow.h"
#include <algorithm>
#include <limits>
#include <cmath>

namespace {

constexpr float widgetY = 800.0f;
constexpr float trophyWidgetX = 120.0f;         // where the trophy widget rests
constexpr float trophyWidgetWidth = 410.0f;
constexpr float trophyWidgetGoneX = -trophyWidgetWidth - 40.0f; // all the way off the left edge, with room to spare
constexpr float controllerWidgetX = 565.0f;     // where the controller widget rests while the trophy widget is shown
constexpr float slideSeconds = 0.25f;

float interpolate(float from, float to, float progress) { return from + (to - from) * progress; }

float easeInOutCubic(float progress) { return progress < 0.5f ? 4.0f * progress * progress * progress : 1.0f - std::pow(-2.0f * progress + 2.0f, 3.0f) / 2.0f; }

} // namespace


void WidgetRow::build(float rasterScale, std::function<std::vector<ControllerStatus>()> controllerStatusSource) {
	clear();
	m_rasterScale = rasterScale;
	m_trophyShown = true;
	m_sliding = false;
	m_trophyX = trophyWidgetX;
	m_controllerX = controllerWidgetX;

	SDL_GPUCommandBuffer* uploadCmd = SDL_AcquireGPUCommandBuffer(m_renderer.device());

	auto trophyWidget = std::make_unique<TrophyWidget>(trophyWidgetX, widgetY, trophyWidgetWidth, 160.0f, m_renderer.rectanglePipeline(), m_renderer.textPipeline(), m_renderer.sampler());
	trophyWidget->setBackgroundColor(SDL_FColor{0.0f, 0.0f, 0.0f, 0.8f})->setCornerRadius(16.0f);
	trophyWidget->setRasterScale(m_rasterScale);
	trophyWidget->build(m_renderer.device(), uploadCmd);
	m_trophyWidget = trophyWidget.get();
	m_trophiesTile = trophyWidget.get();
	m_tiles.push_back(std::move(trophyWidget));

	auto controllerWidget = std::make_unique<ControllerWidget>(controllerWidgetX, widgetY, 160.0f, 160.0f, m_renderer.rectanglePipeline(), m_renderer.textPipeline(), m_renderer.sampler());
	controllerWidget->setStatusSource(std::move(controllerStatusSource))
	                ->setUpdateInterval(2.0f)
	                ->setBackgroundColor(SDL_FColor{0.0f, 0.0f, 0.0f, 0.8f})
	                ->setCornerRadius(16.0f)
	                ->setPadding(16.0f, 16.0f, 16.0f, 16.0f);
	controllerWidget->setRasterScale(m_rasterScale);
	controllerWidget->build(m_renderer.device(), uploadCmd);
	m_controllerWidget = controllerWidget.get();
	m_tiles.push_back(std::move(controllerWidget));

	SDL_SubmitGPUCommandBuffer(uploadCmd);
}

void WidgetRow::clear() {
	if (!m_tiles.empty() && m_renderer.device()) SDL_WaitForGPUIdle(m_renderer.device());

	m_tiles.clear();
	m_trophiesTile = nullptr;
	m_trophyWidget = nullptr;
	m_controllerWidget = nullptr;
}

void WidgetRow::update(float deltaSeconds) {
	updateSlide(deltaSeconds); // before the tiles, so their children follow in the same frame
	for (auto& tile : m_tiles) tile->update(deltaSeconds);
}


bool WidgetRow::isAnimating() const {
	if (m_sliding) return true;
	for (const auto& tile : m_tiles) {
		if (tile->isAnimating()) return true;
	}
	return false;
}


float WidgetRow::secondsUntilWake() const {
	float wake = std::numeric_limits<float>::infinity();
	for (const auto& tile : m_tiles) wake = std::min(wake, tile->secondsUntilWake());
	return wake;
}

void WidgetRow::draw(Renderer::Frame& frame) {
	for (auto& tile : m_tiles) frame.draw(*tile);
}

void WidgetRow::setRasterScale(float rasterScale) {
	m_rasterScale = rasterScale;
	if (!m_trophyWidget && !m_controllerWidget) return;

	SDL_GPUCommandBuffer* uploadCmd = SDL_AcquireGPUCommandBuffer(m_renderer.device());
	if (m_trophyWidget) {
		m_trophyWidget->setRasterScale(m_rasterScale);
		m_trophyWidget->build(m_renderer.device(), uploadCmd);
	}
	if (m_controllerWidget) {
		m_controllerWidget->setRasterScale(m_rasterScale);
		m_controllerWidget->build(m_renderer.device(), uploadCmd);
	}
	SDL_SubmitGPUCommandBuffer(uploadCmd);
}

void WidgetRow::setOpacity(float opacity) {
	for (auto& tile : m_tiles) {
		tile->setDrawOpacity(opacity);
		tile->setVisible(opacity > 0.0f);
	}

	// No controller, no widget. It keeps updating while hidden, so it comes back when one connects.
	if (m_controllerWidget && !m_controllerWidget->isConnected()) m_controllerWidget->setVisible(false);
}

void WidgetRow::requestControllerUpdate() {
	if (m_controllerWidget) m_controllerWidget->requestUpdate();
}


void WidgetRow::setTrophySummary(const TrophySummary& summary) {
	if (m_trophyWidget) m_trophyWidget->setSummary(summary);
}

void WidgetRow::setTrophyShown(bool shown, bool animate) {
	if (!m_trophyWidget || !m_controllerWidget || shown == m_trophyShown) return;
	m_trophyShown = shown;

	m_trophyFromX = m_trophyX;
	m_controllerFromX = m_controllerX;
	m_trophyToX = shown ? trophyWidgetX : trophyWidgetGoneX;
	m_controllerToX = shown ? controllerWidgetX : trophyWidgetX;

	m_sliding = animate;
	m_slideSeconds = animate ? 0.0f : slideSeconds;
	applySlide();
}


void WidgetRow::updateSlide(float deltaSeconds) {
	if (!m_sliding) return;

	m_slideSeconds = std::min(m_slideSeconds + deltaSeconds, slideSeconds);
	if (m_slideSeconds >= slideSeconds) m_sliding = false;
	applySlide();
}


void WidgetRow::applySlide() {
	const float progress = easeInOutCubic(m_slideSeconds / slideSeconds);
	m_trophyX = interpolate(m_trophyFromX, m_trophyToX, progress);
	m_controllerX = interpolate(m_controllerFromX, m_controllerToX, progress);

	m_trophyWidget->setPosition(m_trophyX, widgetY);
	m_controllerWidget->setPosition(m_controllerX, widgetY);
}