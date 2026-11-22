#include "ui/screens/CrashScreen.h"
#include "ui/tiles/TextTile.h"
#include "ui/layouts/Layout.h"

using namespace layout;

namespace {

constexpr int headlineFontSize = 48;
constexpr int detailFontSize = 26;
constexpr int nextStepsFontSize = 20;
constexpr int buttonFontSize = 26;

constexpr float headlineX = 225.0f;
constexpr float headlineY = 220.0f;
constexpr float subheadingY = 380.0f;
constexpr float detailY = 420.0f;
constexpr float nextStepsOneY = 620.0f;
constexpr float nextStepsTwoY = 650.0f;
constexpr float buttonY = 780.0f;

constexpr float maxTextWidth = 1600.0f; // anything longer is cut with an ellipsis
constexpr float crashFadeInSeconds = 0.4f;

} // namespace

void CrashScreen::build(const std::string& gameName, const std::string& message, float rasterScale) {
	clear();
	m_rasterScale = rasterScale;

	SDL_GPUCommandBuffer* uploadCmd = SDL_AcquireGPUCommandBuffer(m_renderer.device());

    const std::string headline = "Well, that's on us...";
	const std::string subheading = "Echo ran into something it wasn't quite prepared for while playing " + (gameName.empty() ? std::string("the game") : gameName) + ".";
    const std::string nextStepsOne = "If you're a developer or just curious about emulation, feel free to dive into Echo's code and see if you can figure out what went wrong.";
    const std::string nextStepsTwo = "Found a find a fix? We'd love for you to make a contribution to Echo so other players don't run into the same issue.";

	addText(headline, fontSemiBold, headlineFontSize, maxTextWidth, headlineY, false, uploadCmd, headlineX);
    addText(subheading, fontRegular, detailFontSize, maxTextWidth, subheadingY, false, uploadCmd);
	addText(message, fontRegular, detailFontSize, maxTextWidth, detailY, false, uploadCmd);
    addText(nextStepsOne, fontItalic, nextStepsFontSize, maxTextWidth, nextStepsOneY, false, uploadCmd);
    addText(nextStepsTwo, fontItalic, nextStepsFontSize, maxTextWidth, nextStepsTwoY, false, uploadCmd);
	addText("Return to Dashboard", fontSemiBold, buttonFontSize, 0.0f, buttonY, true, uploadCmd);

	SDL_SubmitGPUCommandBuffer(uploadCmd);
}

void CrashScreen::clear() {
	if (!m_tiles.empty() && m_renderer.device()) SDL_WaitForGPUIdle(m_renderer.device());
	m_tiles.clear();
}

void CrashScreen::update(float deltaSeconds) {
	for (auto& tile : m_tiles) tile->update(deltaSeconds);
}


bool CrashScreen::isAnimating() const {
	for (const auto& tile : m_tiles) {
		if (tile->isAnimating()) return true;
	}
	return false;
}

void CrashScreen::draw(Renderer::Frame& frame) {
	for (auto& tile : m_tiles) frame.draw(*tile);
}

void CrashScreen::setRasterScale(float rasterScale) {
	m_rasterScale = rasterScale;
	if (m_tiles.empty()) return;

	SDL_GPUCommandBuffer* uploadCmd = SDL_AcquireGPUCommandBuffer(m_renderer.device());
	for (auto& tile : m_tiles) {
		tile->setRasterScale(m_rasterScale);
		tile->build(m_renderer.device(), uploadCmd);
	}
	SDL_SubmitGPUCommandBuffer(uploadCmd);
}

void CrashScreen::addText(const std::string& text, const char* font, int fontSize, float maxWidth, float y, bool isButton, SDL_GPUCommandBuffer* uploadCmd, float startingX) {
	auto tile = std::make_unique<TextTile>(0.0f, y, m_renderer.textPipeline(), m_renderer.sampler());
    
	tile->setRasterScale(m_rasterScale);

	tile->setText(text)->setFont(font, fontSize)->setMaxWidth(maxWidth);

	if (isButton) {
		// Styled like a focused tab in the navigation bar (same padding, corner radius and border), with the border fully visible
		tile->setPadding(20.0f, 20.0f, 20.0f, 20.0f)
		    ->setBackgroundColor(SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f})
		    ->setCornerRadius(6.0f)
		    ->setBorder(2.0f)
		    ->setBorderColor(SDL_FColor{1.0f, 1.0f, 1.0f, 1.0f});
	}
	else {
		tile->setBackgroundColor(SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f})->setInteractable(false);
	}

	tile->build(m_renderer.device(), uploadCmd);

    if (startingX != 0.0f){
        tile->setPosition(startingX, y);
    }
    else {
        // Centered horizontally, once the width is known
        tile->setPosition((Renderer::designWidth - tile->getWidth()) * 0.5f, y);
    }
	

	tile->setOpacity(0.0f);
	tile->fadeTo(1.0f, crashFadeInSeconds);

	m_tiles.push_back(std::move(tile));
}
