#include "ui/screens/SignInScreen.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include "app/QrCode.h"
#include "ui/layouts/Layout.h"
#include "ui/tiles/IconTile.h"
#include "ui/tiles/TextTile.h"

using namespace layout;

namespace {

constexpr int titleFontSize = 32;
constexpr int bodyFontSize = 24;
constexpr int smallFontSize = 20;
constexpr float maxTextWidth = 1600.0f; // anything longer is cut with an ellipsis

// The codes, in design units
constexpr float codeSide = 310.0f;        // the modules of one code, edge to edge
constexpr float cardPadding = 30.0f;      // the card around the modules (also the quiet zone a scanner needs)
constexpr float cardSize = codeSide + 2.0f * cardPadding;
constexpr float cardTop = 380.0f;
constexpr float headingTop = 325.0f;
constexpr float cardCornerRadius = 16.0f;
constexpr float dotScale = 0.84f;         // a dot's width as a share of its module
constexpr int logoClearRadius = 4;        // modules left out on each side of the middle: the logo and a margin of one module
constexpr float logoSizeInModules = 7.0f;
constexpr float dividerWidth = 1.0f;
constexpr float dividerHeight = 450.0f;
const float createAccountCenterX = Renderer::designWidth * 0.25f;
const float signInCenterX = Renderer::designWidth * 0.75f;
const char* createAccountUrl = "https://retroachievements.org/createaccount.php";
const char* retroAchievementsLogoPath = "icons/retroachievementslogo.svg";
const char* echoLogoPath = "icons/echocolorlogo.svg";

const char* circleButtonPath = "icons/circlebutton.svg";
constexpr float backIconSize = 28.0f;
constexpr float backIconGap = 10.0f;
constexpr float backIconTop = 1020.0f - backIconSize; // the icon's bottom is 120 above the bottom of the 1080 screen

constexpr int waitingDotCount = 3;
constexpr float waitingDotSize = 10.0f;
constexpr float waitingDotGap = 10.0f;
constexpr float waitingDotsTop = 533.0f;           // at rest, so the dots sit on the middle of the screen
constexpr float waitingDotLift = 16.0f;            // how high a dot hops
constexpr float waitingDotPeriodSeconds = 1.2f;    // one full wave
constexpr float waitingDotDelay = 0.9f;            // how far each dot trails the one before it, in radians

// Light modules on a dark card, like the rest of the UI. Phone cameras read this, but some scanner apps only read dark on light:
// set this to false for that (the card turns white and the modules dark).
constexpr bool whiteOnDark = true;

const SDL_FColor darkColor{ 0.110f, 0.098f, 0.090f, 1.0f }; // panelColor, opaque
const SDL_FColor lightColor{ 1.0f, 1.0f, 1.0f, 1.0f };
const SDL_FColor dimColor{ 0.65f, 0.65f, 0.65f, 1.0f };
const SDL_FColor clearColor{ 0.0f, 0.0f, 0.0f, 0.0f };
const SDL_FColor cardColor = whiteOnDark ? darkColor : lightColor;
const SDL_FColor inkColor = whiteOnDark ? lightColor : darkColor;

constexpr double expirySeconds = 600.0;    // the code stops working after this long (10 minutes)
constexpr double signedInSeconds = 2.5;    // how long "Signed in" stays up. The phone's page needs a moment to hear it too.
constexpr float textFadeInSeconds = 0.25f;

double secondsSince(Uint64 ns) { return static_cast<double>(SDL_GetTicksNS() - ns) / 1.0e9; }

std::string withoutScheme(const std::string& url) {
	const size_t schemeEnd = url.find("://");
	return schemeEnd == std::string::npos ? url : url.substr(schemeEnd + 3);
}

} // namespace


void SignInScreen::open(const std::string& url, float rasterScale) {
	clear();
	m_rasterScale = rasterScale;
	m_url = url;
	m_openedAtNs = SDL_GetTicksNS();

	if (!buildCode(createAccountUrl, createAccountCenterX, retroAchievementsLogoPath) || !buildCode(url, signInCenterX, echoLogoPath)) {
		openUnavailable("The sign-in address could not be turned into a code.", rasterScale);
		return;
	}

	std::unique_ptr<Tile> divider = std::make_unique<Tile>((Renderer::designWidth - dividerWidth) * 0.5f, cardTop + (cardSize - dividerHeight) * 0.5f, dividerWidth, dividerHeight, dimColor);
	divider->setInteractable(false);
	m_code.push_back(std::move(divider));

	setState(State::ShowingCode);
}


void SignInScreen::openUnavailable(const std::string& reason, float rasterScale) {
	clear();
	m_rasterScale = rasterScale;
	m_openedAtNs = SDL_GetTicksNS();
	setState(State::Unavailable, reason);
}


void SignInScreen::release(std::vector<std::unique_ptr<Tile>>& tiles) {
	// Textures can't be released while a frame that uses them is still on the GPU
	if (!tiles.empty() && m_renderer.device()) SDL_WaitForGPUIdle(m_renderer.device());
	tiles.clear();
}


void SignInScreen::clear() {
	release(m_code);
	release(m_text);
	release(m_dots);
	m_done = false;
	m_expired = false;
	m_detail.clear();
	m_url.clear();
}


bool SignInScreen::buildCode(const std::string& url, float centerX, const char* logoPath) {
	QrCode code;
	if (!QrCode::encode(url, code)) return false;

	SDL_GPUCommandBuffer* uploadCmd = SDL_AcquireGPUCommandBuffer(m_renderer.device());

	const int modules = code.size();
	const float moduleSize = codeSide / static_cast<float>(modules); // the same size on screen whatever the version
	const float cardX = centerX - cardSize * 0.5f;
	const float originX = cardX + cardPadding; // top left of the modules
	const float originY = cardTop + cardPadding;

	auto addShape = [this](float x, float y, float width, float height, float radius, SDL_FColor color) {
		std::unique_ptr<Tile> tile = std::make_unique<Tile>(x, y, width, height, color);
		tile->setCornerRadius(radius)->setInteractable(false);
		m_code.push_back(std::move(tile));
	};

	addShape(cardX, cardTop, cardSize, cardSize, cardCornerRadius, cardColor);

	// The three corner squares: a ring, a gap, and a block in the middle. A scanner finds the code by these, so they stay solid shapes.
	const int cornerModules[3][2] = { { 0, 0 }, { modules - 7, 0 }, { 0, modules - 7 } };
	for (const auto& corner : cornerModules) {
		const float x = originX + static_cast<float>(corner[0]) * moduleSize;
		const float y = originY + static_cast<float>(corner[1]) * moduleSize;
		addShape(x, y, 7.0f * moduleSize, 7.0f * moduleSize, 2.0f * moduleSize, inkColor);
		addShape(x + moduleSize, y + moduleSize, 5.0f * moduleSize, 5.0f * moduleSize, 1.4f * moduleSize, cardColor);
		addShape(x + 2.0f * moduleSize, y + 2.0f * moduleSize, 3.0f * moduleSize, 3.0f * moduleSize, 1.0f * moduleSize, inkColor);
	}

	// Every other dark module is a dot. The ones under the logo are left out.
	const float dot = moduleSize * dotScale;
	const float inset = (moduleSize - dot) * 0.5f;
	const int middle = modules / 2;
	for (int y = 0; y < modules; ++y) {
		for (int x = 0; x < modules; ++x) {
			if (!code.dark(x, y) || code.isFinder(x, y)) continue;
			if (std::abs(x - middle) <= logoClearRadius && std::abs(y - middle) <= logoClearRadius) continue;
			addShape(originX + static_cast<float>(x) * moduleSize + inset, originY + static_cast<float>(y) * moduleSize + inset, dot, dot, dot * 0.5f, inkColor);
		}
	}

	// The logo, centered on the middle module
	const float logoSize = logoSizeInModules * moduleSize;
	std::unique_ptr<IconTile> logo = std::make_unique<IconTile>(0.0f, 0.0f, m_renderer.textPipeline(), m_renderer.sampler());
	logo->setSvg(logoPath)->setIconSize(logoSize, logoSize)->setKeepOriginalColors(true)->setBackgroundColor(clearColor);
	logo->setRasterScale(m_rasterScale);
	logo->build(m_renderer.device(), uploadCmd);
	logo->setPosition(originX + (codeSide - logoSize) * 0.5f, originY + (codeSide - logoSize) * 0.5f);
	m_code.push_back(std::move(logo));

	SDL_SubmitGPUCommandBuffer(uploadCmd);
	return true;
}


void SignInScreen::setState(State state, const std::string& detail) {
	m_state = state;
	m_detail = detail;
	m_stateAtNs = SDL_GetTicksNS();
	buildText();
}


void SignInScreen::buildText() {
	release(m_text);
	release(m_dots);

	SDL_GPUCommandBuffer* uploadCmd = SDL_AcquireGPUCommandBuffer(m_renderer.device());

	const bool showingCode = m_state == State::ShowingCode;
	const float titleY = showingCode ? 120.0f : 380.0f;
	const float messageY = titleY + 50.0f;

	addText("RetroAchievements x Echo", fontSemiBold, titleFontSize, titleY, lightColor, uploadCmd);

	switch (m_state) {
	case State::ShowingCode:
		addText("Scan the code with your phone camera", fontRegular, bodyFontSize, 160.0f, lightColor, uploadCmd);
		addText("Create an Account", fontSemiBold, bodyFontSize, headingTop, lightColor, uploadCmd, createAccountCenterX);
		addText("Sign In", fontSemiBold, bodyFontSize, headingTop, lightColor, uploadCmd, signInCenterX);
		addText("Or open " + withoutScheme(createAccountUrl), fontRegular, smallFontSize, cardTop + cardSize + 28.0f, dimColor, uploadCmd, createAccountCenterX);
		addText("Or open " + withoutScheme(m_url), fontRegular, smallFontSize, cardTop + cardSize + 28.0f, dimColor, uploadCmd, signInCenterX);
		addText("Your phone must be on the same network as Echo.", fontRegular, smallFontSize, cardTop + cardSize + 56.0f, dimColor, uploadCmd, signInCenterX);
		break;

	case State::PhoneConnected:
		addText("Waiting for you to sign in on your phone.", fontRegular, smallFontSize, messageY, dimColor, uploadCmd);
		break;

	case State::SigningIn:
		addText("Signing in...", fontRegular, bodyFontSize, messageY, lightColor, uploadCmd);
		break;

	case State::Failed:
	addText(m_detail.empty() ? std::string("Something went wrong.") : m_detail, fontRegular, smallFontSize, messageY, dimColor, uploadCmd);
		break;

	case State::SignedIn:
		addText("Signed in as " + m_detail, fontRegular, bodyFontSize, messageY, lightColor, uploadCmd);
		break;

	case State::Unavailable:
		addText("Can't sign in right now", fontRegular, bodyFontSize, messageY, lightColor, uploadCmd);
		addText(m_detail, fontRegular, smallFontSize, messageY + 50.0f, dimColor, uploadCmd);
		break;
	}

	if (m_state != State::SignedIn) addBackHint(uploadCmd);
	if (m_state == State::PhoneConnected || m_state == State::SigningIn || m_state == State::Failed) addWaitingDots();

	SDL_SubmitGPUCommandBuffer(uploadCmd);
}


void SignInScreen::addText(const std::string& text, const char* font, int fontSize, float y, SDL_FColor color, SDL_GPUCommandBuffer* uploadCmd, float centerX) {
	std::unique_ptr<TextTile> tile = std::make_unique<TextTile>(0.0f, y, m_renderer.textPipeline(), m_renderer.sampler());
	tile->setRasterScale(m_rasterScale);
	tile->setText(text)->setFont(font, fontSize)->setMaxWidth(maxTextWidth)->setTextColor(color);
	tile->setBackgroundColor(clearColor)->setInteractable(false);
	tile->build(m_renderer.device(), uploadCmd);

	// Centered, once the width is known
	tile->setPosition(centerX - tile->getWidth() * 0.5f, y);

	tile->setOpacity(0.0f);
	tile->fadeTo(1.0f, textFadeInSeconds);
	m_text.push_back(std::move(tile));
}


void SignInScreen::addBackHint(SDL_GPUCommandBuffer* uploadCmd) {
	addText("Back", fontSemiBold, smallFontSize, backIconTop, lightColor, uploadCmd);
	Tile& label = *m_text.back();

	// The icon and the word end 120 from the right edge
	const float left = Renderer::designWidth - 120.0f - label.getWidth() - backIconGap - backIconSize;
	label.setPosition(left + backIconSize + backIconGap, backIconTop + (backIconSize - label.getHeight()) * 0.5f);

	std::unique_ptr<IconTile> icon = std::make_unique<IconTile>(0.0f, 0.0f, m_renderer.textPipeline(), m_renderer.sampler());
	icon->setSvg(circleButtonPath)->setIconSize(backIconSize, backIconSize)->setKeepOriginalColors(true)->setBackgroundColor(clearColor)->setInteractable(false);
	icon->setRasterScale(m_rasterScale);
	icon->build(m_renderer.device(), uploadCmd);
	icon->setPosition(left, backIconTop);

	icon->setDrawOpacity(0.0f);
	m_text.push_back(std::move(icon));
}


void SignInScreen::addWaitingDots() {
	const float rowWidth = waitingDotCount * waitingDotSize + (waitingDotCount - 1) * waitingDotGap;
	const float left = (Renderer::designWidth - rowWidth) * 0.5f;

	for (int dot = 0; dot < waitingDotCount; ++dot) {
		std::unique_ptr<Tile> tile = std::make_unique<Tile>(left + static_cast<float>(dot) * (waitingDotSize + waitingDotGap), waitingDotsTop, waitingDotSize, waitingDotSize, dimColor);
		tile->setCornerRadius(waitingDotSize * 0.5f)->setInteractable(false)->setDrawOpacity(0.0f);
		m_dots.push_back(std::move(tile));
	}
}


bool SignInScreen::takeExpired() {
	const bool expired = m_expired;
	m_expired = false;
	return expired;
}


void SignInScreen::update(float deltaSeconds) {
	for (std::unique_ptr<Tile>& tile : m_text) tile->update(deltaSeconds);

	// The Back icon (last in m_text) can't fade itself, so it follows the title (first in m_text)
	if (m_state != State::SignedIn && !m_text.empty()) m_text.back()->setDrawOpacity(static_cast<TextTile&>(*m_text.front()).getOpacity());

	// Each waiting dot hops a little after the one to its left
	for (size_t dot = 0; dot < m_dots.size(); ++dot) {
		const float angle = static_cast<float>(secondsSince(m_stateAtNs)) / waitingDotPeriodSeconds * 2.0f * SDL_PI_F - static_cast<float>(dot) * waitingDotDelay;
		const float lift = std::max(0.0f, std::sin(angle)) * waitingDotLift;
		m_dots[dot]->setPosition(m_dots[dot]->getX(), waitingDotsTop - lift);
		m_dots[dot]->setDrawOpacity(static_cast<TextTile&>(*m_text.front()).getOpacity());
	}

	// The two timers run on the clock, not on frames, and secondsUntilWake() makes sure a frame comes when one is due
	if (m_state == State::SignedIn) {
		if (secondsSince(m_stateAtNs) >= signedInSeconds) m_done = true;
		return;
	}

	const bool waiting = m_state == State::ShowingCode || m_state == State::PhoneConnected || m_state == State::SigningIn || m_state == State::Failed;
	if (waiting && secondsSince(m_openedAtNs) >= expirySeconds) {
		m_expired = true;
		setState(State::Unavailable, "The code expired. Go back and try again.");
	}
}


bool SignInScreen::isAnimating() const {
	if (!m_dots.empty()) return true;

	for (const std::unique_ptr<Tile>& tile : m_text) {
		if (tile->isAnimating()) return true;
	}
	return false;
}


float SignInScreen::secondsUntilWake() const {
	if (m_done) return std::numeric_limits<float>::infinity();

	double remaining = std::numeric_limits<double>::infinity();
	if (m_state == State::SignedIn) {
		remaining = signedInSeconds - secondsSince(m_stateAtNs);
	}
	else if (m_state != State::Unavailable) {
		remaining = expirySeconds - secondsSince(m_openedAtNs);
	}

	if (!std::isfinite(remaining)) return std::numeric_limits<float>::infinity();
	return static_cast<float>(std::max(0.0, remaining));
}


void SignInScreen::draw(Renderer::Frame& frame) {
	if (m_state == State::ShowingCode) {
		for (std::unique_ptr<Tile>& tile : m_code) frame.draw(*tile);
	}
	for (std::unique_ptr<Tile>& tile : m_text) frame.draw(*tile);
	for (std::unique_ptr<Tile>& tile : m_dots) frame.draw(*tile);
}


void SignInScreen::setRasterScale(float rasterScale) {
	m_rasterScale = rasterScale;
	if (m_code.empty() && m_text.empty()) return;

	SDL_GPUCommandBuffer* uploadCmd = SDL_AcquireGPUCommandBuffer(m_renderer.device());
	for (std::vector<std::unique_ptr<Tile>>* tiles : { &m_code, &m_text }) {
		for (std::unique_ptr<Tile>& tile : *tiles) {
			tile->setRasterScale(m_rasterScale);
			tile->build(m_renderer.device(), uploadCmd);
		}
	}
	SDL_SubmitGPUCommandBuffer(uploadCmd);
}
