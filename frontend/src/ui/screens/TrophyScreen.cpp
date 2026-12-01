#include "ui/screens/TrophyScreen.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include "achievements/GameTrophies.h"
#include "achievements/Trophy.h"
#include "ui/layouts/Layout.h"
#include "ui/screens/TrophyScreenCommon.h"
#include "ui/tiles/GameTile.h"

using namespace layout;
using namespace trophyscreen;
namespace fs = std::filesystem;

namespace {

// Every position and size below is in design units, taken from the 1920x1080 mockup.
// Row numbers are relative to the row's top left corner, which is also the corner of the selection outline.

constexpr float headerTitleX = 84.0f;

// A row
constexpr float coverX = 28.0f;
constexpr float coverY = 25.0f;
constexpr float coverSize = 125.0f;
constexpr SDL_FColor blankCoverColor{ 0.18f, 0.18f, 0.20f, 1.0f };

constexpr float titleX = 179.0f;
constexpr float titleCenterY = 68.0f;
constexpr int titleFontSize = 32;
constexpr float titleMaxWidth = 700.0f; // stops short of the platinum icon

constexpr float badgeTop = 99.0f;
constexpr int badgeFontSize = 22;
constexpr float badgePaddingSide = 16.0f;
constexpr float badgePaddingVertical = 2.0f;
constexpr float badgeCornerRadius = 6.0f;
constexpr SDL_FColor badgeColor{ 1.0f, 1.0f, 1.0f, 1.0f };
constexpr SDL_FColor badgeTextColor{ 0.0f, 0.0f, 0.0f, 1.0f };

// GameInfo has no region yet, so every game is NTSC for now
constexpr const char* defaultRegion = "NTSC";

constexpr float percentRight = 1158.0f; // the number ends here and the bar is under it
constexpr float percentCenterY = 81.0f;
constexpr int percentFontSize = 46;

constexpr float barX = 1034.0f;
constexpr float barY = 121.0f;
constexpr float barWidth = 124.0f;
constexpr float barHeight = 3.0f;
constexpr SDL_FColor barTrackColor{ 0.33f, 0.33f, 0.35f, 1.0f };

constexpr float platinumX = 920.0f;
constexpr float platinumY = 60.0f;
constexpr float platinumWidth = 58.0f;
constexpr float platinumHeight = 58.0f;

constexpr float countIconX[3] = { 1208.0f, 1357.0f, 1506.0f };  // gold, silver, bronze
constexpr float countTextX[3] = { 1272.0f, 1421.0f, 1570.0f };
constexpr float countIconY = 70.0f;
constexpr float countIconWidth = 48.0f;
constexpr float countIconHeight = 48.0f;
constexpr float countTextCenterY = 102.0f;
constexpr int countFontSize = 26;

constexpr const char* emptyMessageText = "No trophies yet. Play a game and they'll show up here.";
constexpr int emptyMessageFontSize = 28;
constexpr float emptyMessageY = 480.0f;


std::string lowercase(std::string text) {
	for (char& character : text) character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
	return text;
}


} // namespace


TrophyScreen::TrophyScreen(Renderer& renderer, const GameLibrary& library)
	: m_renderer(renderer), m_library(library) {}

TrophyScreen::~TrophyScreen() = default;


void TrophyScreen::open(const std::string& username, float rasterScale) {
	clear();
	m_rasterScale = rasterScale;

	readRows(username);
	m_scroller.reset(static_cast<int>(m_rows.size()), rowHeight);
	createTiles();
	rasterize();
}


void TrophyScreen::clear() {
	if (m_renderer.device() && (m_headerTitle || !m_rows.empty())) SDL_WaitForGPUIdle(m_renderer.device());

	m_rows.clear();
	m_selector.reset();
	m_headerTitle.reset();
	for (auto& icon : m_headerIcons) icon.reset();
	for (auto& total : m_headerTotals) total.reset();
	m_emptyMessage.reset();
}


// One row for every trophy file of the account, newest earned trophy first. Games with nothing earned follow, A to Z.
void TrophyScreen::readRows(const std::string& username) {
	m_rows.clear();

	const fs::path folder = accountFolder(username);
	if (folder.empty()) return;

	std::error_code error;
	for (fs::directory_iterator it(folder, error); !error && it != fs::directory_iterator(); it.increment(error)) {
		const fs::path& path = it->path();
		if (path.extension() != ".txt") continue; // also skips a file that is half written (".txt.tmp")

		// Named by the RetroAchievements game id
		const std::string stem = path.stem().string();
		if (stem.empty() || !std::all_of(stem.begin(), stem.end(), [](unsigned char character) { return std::isdigit(character) != 0; })) continue;

		GameTrophies trophies;
		if (!trophies.load(path.string())) continue;

		Row row;
		row.retroAchievementsId = static_cast<uint32_t>(std::strtoull(stem.c_str(), nullptr, 10));

		row.title = trophies.title();
		if (row.title.empty()) {
			const GameInfo* game = m_library.findByRetroAchievementsId(row.retroAchievementsId);
			row.title = game ? game->name : stem;
		}

		for (const auto& entry : trophies.trophies()) {
			const TrophyRecord& trophy = entry.second;
			++row.total;
			if (trophy.earnedTime == 0) continue;

			++row.earned;
			row.lastEarned = std::max(row.lastEarned, trophy.earnedTime);

			switch (trophy.tier) {
				case TrophyTier::Gold:   ++row.gold; break;
				case TrophyTier::Silver: ++row.silver; break;
				default:                 ++row.bronze; break;
			}
		}

		row.platinum = trophies.platinumEarnedTime() != 0;
		if (row.platinum) row.lastEarned = std::max(row.lastEarned, trophies.platinumEarnedTime());

		// Echo's platinum is one more trophy on top of RetroAchievements' list. Rounded down, so 100% means the platinum is earned too.
		const int64_t earnedWithPlatinum = row.earned + (row.platinum ? 1 : 0);
		const int64_t totalWithPlatinum = row.total + 1;
		row.percent = static_cast<int>(earnedWithPlatinum * 100 / totalWithPlatinum);

		m_rows.push_back(std::move(row));
	}

	std::sort(m_rows.begin(), m_rows.end(), [](const Row& a, const Row& b) {
		if (a.lastEarned != b.lastEarned) return a.lastEarned > b.lastEarned;
		return lowercase(a.title) < lowercase(b.title);
	});
}


// Makes every tile, with its text and icon set. Nothing is rasterized yet (see rasterize()) and nothing has its place (see layoutHeader() and layoutRows()).
void TrophyScreen::createTiles() {
	const float scale = m_rasterScale;

	// The header: what the rows below add up to
	int gold = 0, silver = 0, bronze = 0, platinum = 0;
	for (const Row& row : m_rows) {
		gold += row.gold;
		silver += row.silver;
		bronze += row.bronze;
		if (row.platinum) ++platinum;
	}
	const int totals[4] = { platinum, gold, silver, bronze };
	const TrophyTier tiers[4] = { TrophyTier::Platinum, TrophyTier::Gold, TrophyTier::Silver, TrophyTier::Bronze };

	m_headerTitle = makeText(m_renderer, "Trophies", fontSemiBold, headerTitleFontSize, scale, false);
	for (int index = 0; index < 4; ++index) {
		if (index == 0){
			m_headerIcons[index] = makeTrophyIcon(m_renderer, platinumWidth, platinumHeight, trophyTierColor(tiers[index]), scale, false, true);
		}
		else {
			m_headerIcons[index] = makeTrophyIcon(m_renderer, headerIconWidth, headerIconHeight, trophyTierColor(tiers[index]), scale, false);
		}
		
		m_headerTotals[index] = makeText(m_renderer, std::to_string(totals[index]), fontRegular, headerTotalFontSize, scale, false);
	}

	if (m_rows.empty()) {
		m_emptyMessage = makeText(m_renderer, emptyMessageText, fontRegular, emptyMessageFontSize, scale, false);
		return;
	}

	// The outline round the selected row
	m_selector = std::make_unique<Tile>(listLeft, listTop, rowWidth, rowHeight, transparent);
	m_selector->setCornerRadius(selectorCornerRadius)->setBorder(selectorBorderWidth)->setBorderColor(selectorColor);
	m_selector->setInteractable(false);
	m_selector->setClippedToContent(true);

	for (Row& row : m_rows) {
		// A game that is in the library shows its box art. One that isn't (or has none) is a dark block.
		if (const GameInfo* game = m_library.findByRetroAchievementsId(row.retroAchievementsId)) {
			auto art = std::make_unique<GameTile>(0.0f, 0.0f, coverSize, coverSize, *game);
			art->setBoxArt(m_renderer.rectanglePipeline(), m_renderer.imagePipeline(), m_renderer.sampler());
			art->setCornerRadius(0.0f);
			art->setBackgroundColor(blankCoverColor);
			row.cover = std::move(art); // never update() it: GameTile eases back to where it was made
		}
		else {
			row.cover = std::make_unique<Tile>(0.0f, 0.0f, coverSize, coverSize, blankCoverColor);
		}
		row.cover->setInteractable(false);
		row.cover->setClippedToContent(true);

		row.titleText = makeText(m_renderer, row.title, fontRegular, titleFontSize, scale, true);
		row.titleText->setMaxWidth(titleMaxWidth);

		row.regionBadge = makeText(m_renderer, defaultRegion, fontSemiBold, badgeFontSize, scale, true);
		row.regionBadge->setTextColor(badgeTextColor);
		row.regionBadge->setPadding(badgePaddingSide, badgePaddingSide, badgePaddingVertical, badgePaddingVertical)
			->setBackgroundColor(badgeColor)
			->setCornerRadius(badgeCornerRadius);

		row.percentText = makeText(m_renderer, std::to_string(row.percent) + "%", fontRegular, percentFontSize, scale, true);

		// The bar under the percentage: a track, and the part of it that is earned
		const float fraction = static_cast<float>(row.earned + (row.platinum ? 1 : 0)) / static_cast<float>(row.total + 1);
		row.barTrack = std::make_unique<Tile>(0.0f, 0.0f, barWidth, barHeight, barTrackColor);
		row.barFill = std::make_unique<Tile>(0.0f, 0.0f, barWidth * fraction, barHeight, white);
		row.barFill->setVisible(fraction > 0.0f);
		for (Tile* bar : { row.barTrack.get(), row.barFill.get() }) {
			bar->setInteractable(false);
			bar->setClippedToContent(true);
		}

		if (row.platinum) {
			row.platinumIcon = makeTrophyIcon(m_renderer, platinumWidth, platinumHeight, trophyTierColor(TrophyTier::Platinum), scale, true, true);
		}

		const int counts[3] = { row.gold, row.silver, row.bronze };
		const TrophyTier countTiers[3] = { TrophyTier::Gold, TrophyTier::Silver, TrophyTier::Bronze };
		for (int index = 0; index < 3; ++index) {
			row.countIcons[index] = makeTrophyIcon(m_renderer, countIconWidth, countIconHeight, trophyTierColor(countTiers[index]), scale, true);
			row.countTexts[index] = makeText(m_renderer, std::to_string(counts[index]), fontRegular, countFontSize, scale, true);
		}
	}
}


void TrophyScreen::forEachTile(const std::function<void(Tile&)>& visit) {
	if (m_headerTitle) visit(*m_headerTitle);
	for (auto& icon : m_headerIcons) if (icon) visit(*icon);
	for (auto& total : m_headerTotals) if (total) visit(*total);
	if (m_emptyMessage) visit(*m_emptyMessage);

	for (Row& row : m_rows) {
		visit(*row.cover);
		visit(*row.titleText);
		visit(*row.regionBadge);
		visit(*row.percentText);
		if (row.platinumIcon) visit(*row.platinumIcon);
		for (auto& icon : row.countIcons) visit(*icon);
		for (auto& text : row.countTexts) visit(*text);
	}
}


// Text, icons and box art are baked at the window's scale. Their sizes are known afterwards, so the layout follows.
void TrophyScreen::rasterize() {
	m_renderer.uploadNow([this](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		forEachTile([&](Tile& tile) {
			tile.setRasterScale(m_rasterScale);
			tile.build(device, uploadCmd);
		});
	});

	layoutHeader();
	layoutRows();
}


void TrophyScreen::setRasterScale(float rasterScale) {
	m_rasterScale = rasterScale;
	if (m_headerTitle) rasterize(); // only when the screen is open
}


void TrophyScreen::layoutHeader() {
	if (!m_headerTitle) return;

	m_headerTitle->setPosition(headerTitleX, headerTitleCenterY - m_headerTitle->getHeight() / 2.0f);

	for (int index = 0; index < 4; ++index) {
		m_headerIcons[index]->setPosition(headerIconLeft[index], headerIconTop);
		m_headerTotals[index]->setPosition(headerIconLeft[index] + headerTotalOffsetX, headerTotalCenterY - m_headerTotals[index]->getHeight() / 2.0f);
	}

	if (m_emptyMessage) m_emptyMessage->setPosition((Renderer::designWidth - m_emptyMessage->getWidth()) / 2.0f, emptyMessageY);
}


// Where row `index` is on screen right now. The index is a float so the selection outline can be between two rows.
float TrophyScreen::rowTop(float index) const {
	return listTop + index * rowHeight - m_scroller.scroll();
}


void TrophyScreen::layoutRows() {
	for (size_t index = 0; index < m_rows.size(); ++index) {
		Row& row = m_rows[index];
		const float top = rowTop(static_cast<float>(index));

		row.cover->setPosition(listLeft + coverX, top + coverY);

		row.titleText->setPosition(listLeft + titleX, top + titleCenterY - row.titleText->getHeight() / 2.0f);
		row.regionBadge->setPosition(listLeft + titleX, top + badgeTop);

		// Right aligned, so the digits stay put when the number gets longer
		row.percentText->setPosition(listLeft + percentRight - row.percentText->getWidth(), top + percentCenterY - row.percentText->getHeight() / 2.0f);
		row.barTrack->setPosition(listLeft + barX, top + barY);
		row.barFill->setPosition(listLeft + barX, top + barY);

		if (row.platinumIcon) row.platinumIcon->setPosition(listLeft + platinumX, top + platinumY);

		for (int count = 0; count < 3; ++count) {
			row.countIcons[count]->setPosition(listLeft + countIconX[count], top + countIconY);
			row.countTexts[count]->setPosition(listLeft + countTextX[count], top + countTextCenterY - row.countTexts[count]->getHeight() / 2.0f);
		}
	}

	if (m_selector) m_selector->setPosition(listLeft, rowTop(m_scroller.selectorPosition()));
}


void TrophyScreen::handleNav(NavInput nav) {
	if (nav == NavInput::Up) m_scroller.move(-1);
	else if (nav == NavInput::Down) m_scroller.move(1);
	else if (nav == NavInput::Select && !m_rows.empty() && m_onOpenGame) m_onOpenGame(selectedRetroAchievementsId());
	// Nothing else does anything here yet
}


void TrophyScreen::update(float deltaSeconds) {
	m_scroller.update(deltaSeconds);
	layoutRows();
}


bool TrophyScreen::isAnimating() const {
	return m_scroller.isAnimating();
}


void TrophyScreen::draw(Renderer::Frame& frame) {
	// The rows are clipped at the content line, so they slide under the header instead of over it. A row that is nowhere near the screen isn't drawn at all.
	for (size_t index = 0; index < m_rows.size(); ++index) {
		const float top = rowTop(static_cast<float>(index));
		if (top + rowHeight <= contentClipTop || top >= Renderer::designHeight) continue;

		Row& row = m_rows[index];
		frame.draw(*row.cover);
		frame.draw(*row.titleText);
		frame.draw(*row.regionBadge);
		frame.draw(*row.percentText);
		frame.draw(*row.barTrack);
		frame.draw(*row.barFill);
		if (row.platinumIcon) frame.draw(*row.platinumIcon);
		for (int count = 0; count < 3; ++count) {
			frame.draw(*row.countIcons[count]);
			frame.draw(*row.countTexts[count]);
		}
	}

	if (m_selector) frame.draw(*m_selector);

	if (m_headerTitle) frame.draw(*m_headerTitle);
	for (int index = 0; index < 4; ++index) {
		if (m_headerIcons[index]) frame.draw(*m_headerIcons[index]);
		if (m_headerTotals[index]) frame.draw(*m_headerTotals[index]);
	}
	if (m_emptyMessage) frame.draw(*m_emptyMessage);
}


uint32_t TrophyScreen::selectedRetroAchievementsId() const {
	if (m_rows.empty()) return 0;
	return m_rows[m_scroller.selected()].retroAchievementsId;
}
