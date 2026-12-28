#include "ui/tiles/GameInfoMenuTile.h"
#include "gfx/Renderer.h"
#include "ui/layouts/Layout.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace {

// Design units. The card is 420 wide and everything in it is 24 from the edge.
constexpr float menuWidth = 420.0f;
constexpr float padding = 24.0f;
constexpr float contentWidth = menuWidth - padding * 2.0f;
constexpr float panelCornerRadius = 4.0f; // the same as MenuTile's

constexpr int titleFontSize = 24;
constexpr int synopsisFontSize = 16;
constexpr int detailFontSize = 12; // serial, developer, region, genre
constexpr int ratingFontSize = 16;

constexpr float blockGap = 24.0f;     // serial line to synopsis, synopsis to developer line
constexpr float serialOpacity = 0.5f;

// Not in the design notes, so these are estimates from the export. Tune them against it.
constexpr float titleSerialGap = 0.0f;  // title to serial line
constexpr float infoLineGap = 2.0f;     // between the developer, region and genre lines
constexpr float bulletGap = 4.0f;       // on each side of a "•"
constexpr float ratingLabelGap = 4.0f;  // "4.1/5.0" to the stars

constexpr float starSize = 24.0f;
constexpr float starSideInset = 3.0f;  // the drawn star is this far inside its 24 wide frame, on each side
constexpr int starCount = 5;

constexpr float subMenuGap = 8.0f;     // the same as MenuTile's
constexpr float screenMargin = 48.0f;  // the same as MenuTile's

constexpr const char* fontSemiBold = layout::fontSemiBold;
constexpr const char* fontRegular = layout::fontRegular;
constexpr const char* fontItalic = layout::fontItalic;

constexpr const char* fullStarPath = "icons/fullStar.svg";
constexpr const char* halfStarPath = "icons/halfStar.svg";
constexpr const char* emptyStarPath = "icons/emptyStar.svg";

const char* const bullet = "\xE2\x80\xA2"; // •

const SDL_FColor white{ 1.0f, 1.0f, 1.0f, 1.0f };
const SDL_FColor transparent{ 0.0f, 0.0f, 0.0f, 0.0f };


// "1996-11-14" -> "November 14, 1996". Anything that isn't in that shape is shown as written.
std::string formatReleaseDate(const std::string& date) {
	static const char* const months[] = { "January", "February", "March", "April", "May", "June",
	                                      "July", "August", "September", "October", "November", "December" };

	if (date.size() == 10 && date[4] == '-' && date[7] == '-') {
		const int year = std::atoi(date.substr(0, 4).c_str());
		const int month = std::atoi(date.substr(5, 2).c_str());
		const int day = std::atoi(date.substr(8, 2).c_str());
		if (year > 0 && month >= 1 && month <= 12 && day >= 1 && day <= 31) {
			return std::string(months[month - 1]) + " " + std::to_string(day) + ", " + std::to_string(year);
		}
	}
	return date;
}


// "1 Player", "2 Players", "1-4 Players". Empty when games.db doesn't say.
std::string playersText(const GameInfo& info) {
	if (info.minPlayers <= 0) return "";

	std::string count = std::to_string(info.minPlayers);
	if (info.maxPlayers > info.minPlayers) count += "-" + std::to_string(info.maxPlayers);

	return count + (info.maxPlayers <= 1 ? " Player" : " Players");
}


std::string joinGenres(const std::vector<std::string>& genres) {
	std::string joined;
	for (const std::string& genre : genres) {
		if (!joined.empty()) joined += ", ";
		joined += genre;
	}
	return joined;
}


// The rating in half stars (0 to 10). x.0 to x.3 is an empty star, x.4 to x.7 a half star, x.8 and up a full one.
int ratingInHalfStars(float rating) {
	const int tenths = std::clamp(static_cast<int>(std::lround(rating * 10.0f)), 0, starCount * 10);
	const int whole = tenths / 10;
	const int fraction = tenths % 10;
	return std::min(whole * 2 + (fraction <= 3 ? 0 : (fraction <= 7 ? 1 : 2)), starCount * 2);
}

} // namespace


GameInfoMenuTile::GameInfoMenuTile(SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler)
	: Tile(0.0f, 0.0f, menuWidth, 0.0f, layout::panelColor),
	  m_rectanglePipeline(rectanglePipeline), m_textPipeline(textPipeline), m_sampler(sampler)
{
	setCornerRadius(panelCornerRadius);

	// A see through tile with the focus border, the same as a selected row in MenuTile. Selecting the card does nothing, the border just makes it easy to track.
	m_border = std::make_unique<Tile>(0.0f, 0.0f, 0.0f, 0.0f, transparent);
	m_border->setCornerRadius(panelCornerRadius);
	m_border->setFocused(true);
}


// A wrapWidth of 0 leaves the text on one line. Only the title and synopsis wrap.
TextTile* GameInfoMenuTile::addText(const std::string& text, const char* fontPath, int fontSize, float wrapWidth, float opacity) {
	std::unique_ptr<TextTile> tile = std::make_unique<TextTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
	tile->setText(text)->setFont(fontPath, fontSize);
	if (wrapWidth > 0.0f) tile->setWrapWidth(wrapWidth);
	tile->setBackgroundColor(transparent);
	tile->setOpacity(opacity);
	tile->setRasterScale(m_rasterScale);

	TextTile* raw = tile.get();
	m_texts.push_back({ std::move(tile), opacity });
	return raw;
}


// "first • second". Either side can be empty, and then the bullet goes too.
GameInfoMenuTile::Line GameInfoMenuTile::makeLine(const std::string& first, const char* firstFont, const std::string& second, const char* secondFont, float opacity) {
	Line line;
	if (!first.empty()) line.parts.push_back(addText(first, firstFont, detailFontSize, 0.0f, opacity));
	if (!first.empty() && !second.empty()) line.parts.push_back(addText(bullet, fontRegular, detailFontSize, 0.0f, opacity));
	if (!second.empty()) line.parts.push_back(addText(second, secondFont, detailFontSize, 0.0f, opacity));
	return line;
}


void GameInfoMenuTile::addStars(float rating) {
	const int halves = ratingInHalfStars(rating);

	for (int index = 0; index < starCount; ++index) {
		const char* svg = halves >= 2 * (index + 1) ? fullStarPath : (halves == 2 * index + 1 ? halfStarPath : emptyStarPath);

		std::unique_ptr<IconTile> star = std::make_unique<IconTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
		star->setSvg(svg)->setIconSize(starSize, starSize)->setIconColor(white)->setBackgroundColor(transparent);
		star->setRasterScale(m_rasterScale);
		m_stars.push_back(std::move(star));
	}
}


GameInfoMenuTile* GameInfoMenuTile::setGame(const GameInfo& info) {
	clear();

	m_title = addText(info.name, fontSemiBold, titleFontSize, contentWidth, 1.0f);

	// The serial of the first disc, and how many discs the game has. games.db's count wins, the scanned discs are the fallback.
	const std::string serial = info.discs.empty() ? "" : info.discs.front().serial;
	const int discCount = info.discCount > 0 ? info.discCount : static_cast<int>(info.discs.size());
	const std::string discText = discCount > 0 ? std::to_string(discCount) + (discCount == 1 ? " Disc" : " Discs") : "";
	m_serialLine = makeLine(serial, fontRegular, discText, fontRegular, serialOpacity);

	if (!info.synopsis.empty()) m_synopsis = addText(info.synopsis, fontRegular, synopsisFontSize, contentWidth, 1.0f);

	m_developerLine = makeLine(info.developer, fontRegular, "", fontRegular, 1.0f);
	m_regionLine = makeLine(info.regionName, fontRegular, formatReleaseDate(info.releaseDate), fontItalic, 1.0f);
	m_genreLine = makeLine(joinGenres(info.genres), fontRegular, playersText(info), fontItalic, 1.0f);

	if (info.rating > 0.0f) {
		char label[16];
		std::snprintf(label, sizeof(label), "%.1f/5.0", std::min(info.rating, 5.0f));
		m_ratingLabel = addText(label, fontRegular, ratingFontSize, 0.0f, 1.0f);
		addStars(info.rating);
	}

	return this;
}


void GameInfoMenuTile::clear() {
	m_title = nullptr;
	m_synopsis = nullptr;
	m_ratingLabel = nullptr;
	m_serialLine = Line{};
	m_developerLine = Line{};
	m_regionLine = Line{};
	m_genreLine = Line{};

	m_texts.clear();
	m_stars.clear();
	height = 0.0f;
}


bool GameInfoMenuTile::hasNoRoomOnRight(const Tile& anchor) const {
	return anchor.getX() + anchor.getWidth() + subMenuGap + width > Renderer::designWidth - screenMargin;
}


bool GameInfoMenuTile::wouldOpenLeftOf(const Tile& anchor) const {
	return hasNoRoomOnRight(anchor);
}


void GameInfoMenuTile::openBeside(const Tile& anchor, float rowTop) {
	m_opensLeftOfAnchor = hasNoRoomOnRight(anchor);
	m_requestedTop = rowTop;

	const float menuX = m_opensLeftOfAnchor ? anchor.getX() - subMenuGap - width : anchor.getX() + anchor.getWidth() + subMenuGap;
	setPosition(menuX, y);
	layout();
}


float GameInfoMenuTile::clampedTop() const {
	const float top = std::min(m_requestedTop, Renderer::designHeight - screenMargin - height);
	return std::max(top, screenMargin);
}


// Puts the pieces of a line side by side starting at left, with their tops level. Returns the height of the line.
float GameInfoMenuTile::placeLine(const Line& line, float left, float top) {
	float lineHeight = 0.0f;
	float cursor = left;

	for (TextTile* part : line.parts) {
		part->setPosition(cursor, top);
		cursor += part->getWidth() + bulletGap;
		lineHeight = std::max(lineHeight, part->getHeight());
	}
	return lineHeight;
}


// Puts everything where it belongs for a card whose top edge is at top, and returns how tall the card has to be
float GameInfoMenuTile::arrange(float top) {
	const float left = x + padding;
	float cursor = top + padding;

	m_title->setPosition(left, cursor);
	cursor += m_title->getHeight() + titleSerialGap;

	cursor += placeLine(m_serialLine, left, cursor);

	if (m_synopsis) {
		cursor += blockGap;
		m_synopsis->setPosition(left, cursor);
		cursor += m_synopsis->getHeight();
	}

	Line* detailLines[] = { &m_developerLine, &m_regionLine, &m_genreLine };
	const bool hasDetails = m_ratingLabel || std::any_of(std::begin(detailLines), std::end(detailLines), [](const Line* line) { return !line->empty(); });
	if (!hasDetails) return cursor - top + padding;

	// The developer, region and genre lines stack on the left from the same top
	const float detailsTop = cursor + blockGap;
	float leftBottom = detailsTop;
	bool isFirst = true;
	for (Line* line : detailLines) {
		if (line->empty()) continue;
		if (!isFirst) leftBottom += infoLineGap;
		leftBottom += placeLine(*line, left, leftBottom);
		isFirst = false;
	}

	// The rating sits on the right, its stars level with the bottom of the last line. If it is taller than the lines, the card grows to fit it.
	float detailsBottom = leftBottom;
	if (m_ratingLabel) {
		const float ratingHeight = m_ratingLabel->getHeight() + ratingLabelGap + starSize;
		detailsBottom = std::max(leftBottom, detailsTop + ratingHeight);

		const float right = x + width - padding;
		const float starsRight = right + starSideInset;
		const float starsTop = detailsBottom - starSize;
		for (int index = 0; index < static_cast<int>(m_stars.size()); ++index) {
			m_stars[index]->setPosition(starsRight - starSize * static_cast<float>(starCount - index), starsTop);
		}
		m_ratingLabel->setPosition(right - m_ratingLabel->getWidth(), starsTop - ratingLabelGap - m_ratingLabel->getHeight());
	}

	return detailsBottom - top + padding;
}


// The height comes from the text, so the card is measured first, then kept on screen, then everything is placed for real
void GameInfoMenuTile::layout() {
	if (!m_title) return;

	height = arrange(y);
	setPosition(x, clampedTop());
	arrange(y);

	m_border->setPosition(x, y)->setSize(width, height);
}


void GameInfoMenuTile::build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) {
	for (Text& text : m_texts) text.tile->build(gpuDevice, uploadCmd);
	for (std::unique_ptr<IconTile>& star : m_stars) star->build(gpuDevice, uploadCmd);
	layout();
}


void GameInfoMenuTile::setRasterScale(float scale) {
	m_rasterScale = scale > 0.0f ? scale : 1.0f;
	for (Text& text : m_texts) text.tile->setRasterScale(m_rasterScale);
	for (std::unique_ptr<IconTile>& star : m_stars) star->setRasterScale(m_rasterScale);
}


// The card fades as one piece, so its draw opacity goes down to everything inside it
void GameInfoMenuTile::update(float /*deltaSeconds*/) {
	m_border->setDrawOpacity(drawOpacity);
	for (Text& text : m_texts) {
		text.tile->setDrawOpacity(drawOpacity);
		text.tile->setOpacity(text.opacity * drawOpacity);
	}
	for (std::unique_ptr<IconTile>& star : m_stars) star->setDrawOpacity(drawOpacity);
}


void GameInfoMenuTile::Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth, float designHeight) const {
	Tile::Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);

	// The text and icons leave the text pipeline bound, and their backgrounds are plain rectangles
	auto drawChild = [&](const Tile& child) {
		SDL_BindGPUGraphicsPipeline(renderPass, m_rectanglePipeline);
		child.Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);
	};

	for (const Text& text : m_texts) drawChild(*text.tile);
	for (const std::unique_ptr<IconTile>& star : m_stars) drawChild(*star);

	// Last, so the border is over everything
	drawChild(*m_border);
}
