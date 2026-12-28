#include "ui/components/FrameRateHud.h"
#include <algorithm>
#include <cstdio>
#include "ui/layouts/Layout.h"

// Where it sits: the top left corner, the same distance in from the edge as the notification cards and the achievements hud
static constexpr float leftMargin = 20.0f;
static constexpr float topMargin = 20.0f;

static constexpr float padding = 12.0f;      // inside the backing, on every side
static constexpr float lineGap = 4.0f;       // between the two lines
static constexpr float cornerRadius = 8.0f;
static constexpr int fontSize = 18;
static constexpr SDL_FColor transparentColor{ 0.0f, 0.0f, 0.0f, 0.0f };

namespace {

// "59.90", or dashes before the first second has been measured
std::string rateText(double rate) {
	if (rate <= 0.0) return "--";

	char buffer[32];
	std::snprintf(buffer, sizeof(buffer), "%.2f", rate);
	return buffer;
}

} // namespace


void FrameRateHud::setVisible(bool visible) {
	if (m_visible == visible) return;
	m_visible = visible;
	if (!m_visible) release();
}


void FrameRateHud::setRasterScale(float scale) {
	m_rasterScale = scale > 0.0f ? scale : 1.0f;
	if (!m_emulatorText) return;

	m_renderer.uploadNow([this](SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCommandBuffer) {
		for (TextTile* tile : { m_emulatorText.get(), m_displayText.get() }) {
			tile->setRasterScale(m_rasterScale);
			tile->build(gpuDevice, uploadCommandBuffer);
		}
	});
	arrange();
}


void FrameRateHud::release() {
	m_backing.reset();
	m_emulatorText.reset();
	m_displayText.reset();
	m_emulatorShown.clear();
	m_displayShown.clear();
}


std::unique_ptr<TextTile> FrameRateHud::makeText() {
	std::unique_ptr<TextTile> tile = std::make_unique<TextTile>(0.0f, 0.0f, m_renderer.textPipeline(), m_renderer.sampler());
	tile->setFont(layout::fontRegular, fontSize);
	tile->setBackgroundColor(transparentColor);
	return tile;
}


void FrameRateHud::buildText(TextTile& tile) {
	m_renderer.uploadNow([this, &tile](SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCommandBuffer) {
		tile.setRasterScale(m_rasterScale);
		tile.build(gpuDevice, uploadCommandBuffer);
	});
}


void FrameRateHud::update(double emulatorFps, double consoleFps, double displayFps) {
	if (!m_visible) return;

	// "Emulator  59.90 / 59.82". With no console rate (nothing loaded) there is nothing to compare with, so the slash is left out.
	std::string emulatorLine = "Emulator  " + rateText(emulatorFps);
	if (consoleFps > 0.0) emulatorLine += " / " + rateText(consoleFps);
	const std::string displayLine = "Display  " + rateText(displayFps);

	if (!m_emulatorText) {
		m_backing = std::make_unique<Tile>(0.0f, 0.0f, 0.0f, 0.0f, layout::panelColor);
		m_backing->setCornerRadius(cornerRadius);
		m_emulatorText = makeText();
		m_displayText = makeText();
	}

	bool changed = false;
	if (emulatorLine != m_emulatorShown) {
		m_emulatorText->setText(emulatorLine);
		buildText(*m_emulatorText);
		m_emulatorShown = emulatorLine;
		changed = true;
	}
	if (displayLine != m_displayShown) {
		m_displayText->setText(displayLine);
		buildText(*m_displayText);
		m_displayShown = displayLine;
		changed = true;
	}

	if (changed) arrange();
}


// The backing is as wide as the wider line, and the two lines are stacked and left aligned inside it
void FrameRateHud::arrange() {
	const float textWidth = std::max(m_emulatorText->getWidth(), m_displayText->getWidth());
	const float textHeight = m_emulatorText->getHeight() + lineGap + m_displayText->getHeight();

	m_backing->setPosition(leftMargin, topMargin)->setSize(textWidth + 2.0f * padding, textHeight + 2.0f * padding);
	m_emulatorText->setPosition(leftMargin + padding, topMargin + padding);
	m_displayText->setPosition(leftMargin + padding, topMargin + padding + m_emulatorText->getHeight() + lineGap);
}


void FrameRateHud::draw(Renderer::Frame& frame) {
	if (!m_visible || !m_emulatorText) return;

	frame.draw(*m_backing);
	frame.draw(*m_emulatorText);
	frame.draw(*m_displayText);
}
