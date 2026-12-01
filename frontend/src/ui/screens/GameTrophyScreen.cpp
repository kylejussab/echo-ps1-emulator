#include "ui/screens/GameTrophyScreen.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include "achievements/Achievements.h"
#include "achievements/GameTrophies.h"
#include "achievements/Trophy.h"
#include "ui/layouts/Layout.h"
#include "ui/screens/TrophyScreenCommon.h"

using namespace layout;
using namespace trophyscreen;
namespace fs = std::filesystem;

namespace {

// Every position and size below is in design units, taken from the 1920x1080 mockup.
// Row numbers are relative to the row's top left corner, which is also the corner of the selection outline.

// The header (the tier icons and their numbers are the main list's: see TrophyScreenCommon.h)
constexpr float headerCoverX = 85.0f;
constexpr float headerCoverY = 70.0f;
constexpr float headerCoverSize = 50.0f;
constexpr float headerTitleX = 163.0f;
constexpr float headerTitleMaxWidth = 820.0f; // stops short of the platinum icon

constexpr float headerPlatinumX = 1019.0f;

constexpr float progressX = 1145.0f;     // the "5/47", the percentage and the bar under them
constexpr float progressWidth = 184.0f;
constexpr float countCenterY = 93.0f;
constexpr int countFontSize = 21;
constexpr float percentCenterY = 88.0f;
constexpr int percentFontSize = 34;
constexpr float barY = 117.0f;
constexpr float barHeight = 3.0f;
constexpr SDL_FColor barTrackColor{ 0.33f, 0.33f, 0.35f, 1.0f };

// A row
constexpr float coverX = 28.0f;
constexpr float coverY = 25.0f;
constexpr float coverSize = 125.0f;
constexpr SDL_FColor wellColor{ 0.11f, 0.115f, 0.135f, 1.0f };

// The locked trophy, centered on the square. A trophy that is earned but whose picture hasn't arrived shows a plain one.
constexpr float lockedIconWidth = 73.0f;
constexpr float lockedIconHeight = 73.0f;
constexpr float plainIconWidth = 56.0f;
constexpr float plainIconHeight = 56.0f;
constexpr const char* lockedIcon = "icons/lockedtrophy.svg";

constexpr float titleX = 179.0f;
constexpr float titleCenterY = 50.0f;
constexpr int titleFontSize = 32;
constexpr float titleMaxWidthEarned = 590.0f; // stops short of the date
constexpr float titleMaxWidthLocked = 770.0f; // stops short of the divider

constexpr float tierIconX = 179.0f;
constexpr float tierIconWidth = 20.0f;
constexpr float tierIconHeight = 18.0f;
constexpr float tierCenterY = 94.0f;
constexpr float detailTextX = 210.0f;
constexpr int detailFontSize = 20;

constexpr float rarityIconX = 178.0f;
constexpr float rarityIconSize = 23.0f;
constexpr float rarityCenterY = 130.0f;

constexpr float dateRight = 944.0f;
constexpr float dateCenterY = 47.0f;
constexpr int dateFontSize = 21;

constexpr float dividerX = 973.0f;
constexpr float dividerY = 25.0f;
constexpr float dividerWidth = 2.0f;
constexpr float dividerHeight = 125.0f;
constexpr SDL_FColor dividerColor{ 0.40f, 0.40f, 0.42f, 1.0f };

constexpr float descriptionX = 1034.0f;
constexpr float descriptionTop = 41.0f;
constexpr int descriptionFontSize = 26;
constexpr float descriptionWrapWidth = 560.0f;


const char* tierLabel(TrophyTier tier) {
	switch (tier) {
		case TrophyTier::Platinum: return "Platinum";
		case TrophyTier::Gold:     return "Gold";
		case TrophyTier::Silver:   return "Silver";
		case TrophyTier::Bronze:   return "Bronze";
	}
	return "";
}


const char* rarityIconPath(TrophyRarity rarity) {
	switch (rarity) {
		case TrophyRarity::Common:    return "icons/common.svg";
		case TrophyRarity::Uncommon:  return "icons/uncommon.svg";
		case TrophyRarity::Rare:      return "icons/rare.svg";
		case TrophyRarity::VeryRare:  return "icons/veryrare.svg";
		case TrophyRarity::UltraRare: return "icons/ultrarare.svg";
	}
	return "";
}


// "20/10/2026  13:45", in the player's time zone
std::string formatEarnedTime(int64_t unixSeconds) {
	SDL_DateTime dateTime;
	if (!SDL_TimeToDateTime(static_cast<SDL_Time>(unixSeconds) * SDL_NS_PER_SECOND, &dateTime, true)) return std::string();

	char text[48];
	std::snprintf(text, sizeof(text), "%02d/%02d/%04d  %02d:%02d", dateTime.day, dateTime.month, dateTime.year, dateTime.hour, dateTime.minute);
	return text;
}


std::string rarityDescription(float rarity) {
	char percent[16];
	std::snprintf(percent, sizeof(percent), "%.1f", rarity);
	return std::string(trophyRarityLabel(trophyRarityForPercent(rarity))) + " | " + percent + "% of players earned";
}

} // namespace


GameTrophyScreen::GameTrophyScreen(Renderer& renderer, const GameLibrary& library)
	: m_renderer(renderer), m_library(library) {}

GameTrophyScreen::~GameTrophyScreen() = default;


bool GameTrophyScreen::open(const std::string& username, uint32_t retroAchievementsId, float rasterScale) {
	clear();
	m_rasterScale = rasterScale;
	m_retroAchievementsId = retroAchievementsId;

	if (!readRows(username, retroAchievementsId)) return false;

	m_scroller.reset(static_cast<int>(m_rows.size()), rowHeight);
	m_open = true;

	createTiles();
	rasterize();
	return true;
}


void GameTrophyScreen::clear() {
	if (m_renderer.device() && m_open) SDL_WaitForGPUIdle(m_renderer.device());

	m_open = false;
	m_rows.clear();
	m_selector.reset();
	m_headerCover.reset();
	m_headerTitle.reset();
	m_headerPlatinum.reset();
	m_headerCount.reset();
	m_headerPercent.reset();
	m_headerBarTrack.reset();
	m_headerBarFill.reset();
	for (auto& icon : m_headerIcons) icon.reset();
	for (auto& total : m_headerTotals) total.reset();
}


// The platinum first, then the trophies that are earned (newest first), then the ones that aren't, in RetroAchievements' id order
bool GameTrophyScreen::readRows(const std::string& username, uint32_t retroAchievementsId) {
	m_rows.clear();
	m_gold = m_silver = m_bronze = 0;

	const fs::path folder = accountFolder(username);
	if (folder.empty()) return false;

	GameTrophies trophies;
	if (!trophies.load((folder / (std::to_string(retroAchievementsId) + ".txt")).string())) return false;

	m_gameTitle = trophies.title();
	if (m_gameTitle.empty()) {
		const GameInfo* game = m_library.findByRetroAchievementsId(retroAchievementsId);
		m_gameTitle = game ? game->name : "Trophies";
	}

	std::vector<const TrophyRecord*> records;
	float lowestRarity = -1.0f;
	int earnedTrophies = 0;
	for (const auto& entry : trophies.trophies()) {
		const TrophyRecord& record = entry.second;
		records.push_back(&record);

		if (record.rarity >= 0.0f && (lowestRarity < 0.0f || record.rarity < lowestRarity)) lowestRarity = record.rarity;
		if (record.earnedTime == 0) continue;

		++earnedTrophies;
		switch (record.tier) {
			case TrophyTier::Gold:   ++m_gold; break;
			case TrophyTier::Silver: ++m_silver; break;
			default:                 ++m_bronze; break;
		}
	}

	std::sort(records.begin(), records.end(), [](const TrophyRecord* a, const TrophyRecord* b) {
		const bool aEarned = a->earnedTime != 0;
		const bool bEarned = b->earnedTime != 0;
		if (aEarned != bEarned) return aEarned;
		if (aEarned && a->earnedTime != b->earnedTime) return a->earnedTime > b->earnedTime;
		return a->id < b->id;
	});

	// The platinum can't be rarer than the trophy that is hardest to get, since it needs all of them. So it is as rare as the rarest one.
	Row platinum;
	platinum.platinum = true;
	platinum.title = m_gameTitle;
	platinum.description = "Mastered!";
	platinum.tier = TrophyTier::Platinum;
	platinum.earnedTime = trophies.platinumEarnedTime();
	platinum.rarity = lowestRarity;
	m_rows.push_back(std::move(platinum));

	for (const TrophyRecord* record : records) {
		Row row;
		row.title = record->title;
		row.description = record->description;
		row.badgeUrl = record->badgeUrl;
		row.tier = record->tier;
		row.earnedTime = record->earnedTime;
		row.rarity = record->rarity;
		m_rows.push_back(std::move(row));
	}

	// Echo's platinum is one more trophy on top of RetroAchievements' list
	m_earnedCount = earnedTrophies + (trophies.platinumEarnedTime() != 0 ? 1 : 0);
	m_totalCount = static_cast<int>(records.size()) + 1;
	m_percent = static_cast<int>(static_cast<int64_t>(m_earnedCount) * 100 / m_totalCount); // rounded down, so 100% means the platinum is earned
	return true;
}


// Makes every tile, with its text and icon set. Nothing is rasterized yet (see rasterize()) and nothing has its place (see layoutHeader() and layoutRows()).
void GameTrophyScreen::createTiles() {
	const float scale = m_rasterScale;
	const GameInfo* game = m_library.findByRetroAchievementsId(m_retroAchievementsId);

	// A game that is in the library shows its box art. One that isn't (or has none) is a dark block.
	auto makeBoxArt = [&](float size) -> std::unique_ptr<GameTile> {
		if (!game) return nullptr;
		auto art = std::make_unique<GameTile>(0.0f, 0.0f, size, size, *game);
		art->setBoxArt(m_renderer.rectanglePipeline(), m_renderer.imagePipeline(), m_renderer.sampler());
		art->setCornerRadius(0.0f);
		art->setBackgroundColor(wellColor);
		art->setInteractable(false);
		return art; // never update() it: GameTile eases back to where it was made
	};

	// The header
	if (auto art = makeBoxArt(headerCoverSize)) m_headerCover = std::move(art);
	else m_headerCover = std::make_unique<Tile>(0.0f, 0.0f, headerCoverSize, headerCoverSize, wellColor);
	m_headerCover->setInteractable(false);

	m_headerTitle = makeText(m_renderer, m_gameTitle, fontRegular, headerTitleFontSize, scale, false);
	m_headerTitle->setMaxWidth(headerTitleMaxWidth);

	m_headerPlatinum = makeTrophyIcon(m_renderer, headerIconWidth, headerIconHeight, trophyTierColor(TrophyTier::Platinum), scale, false, true);
	m_headerCount = makeText(m_renderer, std::to_string(m_earnedCount) + "/" + std::to_string(m_totalCount), fontRegular, countFontSize, scale, false);
	m_headerPercent = makeText(m_renderer, std::to_string(m_percent) + "%", fontRegular, percentFontSize, scale, false);

	const float fraction = static_cast<float>(m_earnedCount) / static_cast<float>(m_totalCount);
	m_headerBarTrack = std::make_unique<Tile>(0.0f, 0.0f, progressWidth, barHeight, barTrackColor);
	m_headerBarFill = std::make_unique<Tile>(0.0f, 0.0f, progressWidth * fraction, barHeight, white);
	m_headerBarFill->setVisible(fraction > 0.0f);
	m_headerBarTrack->setInteractable(false);
	m_headerBarFill->setInteractable(false);

	const int totals[3] = { m_gold, m_silver, m_bronze };
	const TrophyTier tiers[3] = { TrophyTier::Gold, TrophyTier::Silver, TrophyTier::Bronze };
	for (int index = 0; index < 3; ++index) {
		m_headerIcons[index] = makeTrophyIcon(m_renderer, headerIconWidth, headerIconHeight, trophyTierColor(tiers[index]), scale, false);
		m_headerTotals[index] = makeText(m_renderer, std::to_string(totals[index]), fontRegular, headerTotalFontSize, scale, false);
	}

	// The outline round the selected row
	m_selector = std::make_unique<Tile>(listLeft, listTop, rowWidth, rowHeight, transparent);
	m_selector->setCornerRadius(selectorCornerRadius)->setBorder(selectorBorderWidth)->setBorderColor(selectorColor);
	m_selector->setInteractable(false);
	m_selector->setClippedToContent(true);

	for (Row& row : m_rows) {
		row.well = std::make_unique<Tile>(0.0f, 0.0f, coverSize, coverSize, wellColor);
		row.well->setInteractable(false);
		row.well->setClippedToContent(true);

		// The picture is only there once the trophy is earned: the badge, or the game's box art for the platinum
		if (row.earned()) {
			if (row.platinum) {
				if (auto art = makeBoxArt(coverSize)) {
					row.boxArt = art.get();
					row.picture = std::move(art);
				}
			}
			else {
				auto badge = std::make_unique<BadgeTile>(0.0f, 0.0f, coverSize, m_renderer.imagePipeline(), m_renderer.sampler());
				badge->setImagePath(Achievements::cachedBadgePath(row.badgeUrl)); // empty when it isn't on disk yet
				badge->setInteractable(false);
				row.badge = badge.get();
				row.picture = std::move(badge);
			}
			if (row.picture) row.picture->setClippedToContent(true);
		}

		// Shown while there is no picture (see refreshPlaceholders())
		row.placeholder = row.earned()
			? makeTrophyIcon(m_renderer, plainIconWidth, plainIconHeight, white, scale, true)
			: makeIcon(m_renderer, lockedIcon, lockedIconWidth, lockedIconHeight, white, scale, true);

		row.titleText = makeText(m_renderer, row.title, fontRegular, titleFontSize, scale, true);
		row.titleText->setMaxWidth(row.earned() ? titleMaxWidthEarned : titleMaxWidthLocked);

		if(row.tier == TrophyTier::Platinum){
			row.tierIcon = makeTrophyIcon(m_renderer, tierIconWidth, tierIconHeight, trophyTierColor(row.tier), scale, true, true);
		}
		else {
			row.tierIcon = makeTrophyIcon(m_renderer, tierIconWidth, tierIconHeight, trophyTierColor(row.tier), scale, true);
		}
		
		row.tierText = makeText(m_renderer, tierLabel(row.tier), fontRegular, detailFontSize, scale, true);

		if (row.rarity >= 0.0f) {
			row.rarityIcon = makeIcon(m_renderer, rarityIconPath(trophyRarityForPercent(row.rarity)), rarityIconSize, rarityIconSize, white, scale, true);
			row.rarityText = makeText(m_renderer, rarityDescription(row.rarity), fontRegular, detailFontSize, scale, true);
		}

		if (row.earned()) row.dateText = makeText(m_renderer, formatEarnedTime(row.earnedTime), fontRegular, dateFontSize, scale, true);

		row.divider = std::make_unique<Tile>(0.0f, 0.0f, dividerWidth, dividerHeight, dividerColor);
		row.divider->setInteractable(false);
		row.divider->setClippedToContent(true);

		row.descriptionText = makeText(m_renderer, row.description, fontRegular, descriptionFontSize, scale, true);
		row.descriptionText->setWrapWidth(descriptionWrapWidth);
	}
}


void GameTrophyScreen::forEachTile(const std::function<void(Tile&)>& visit) {
	if (m_headerCover) visit(*m_headerCover);
	if (m_headerTitle) visit(*m_headerTitle);
	if (m_headerPlatinum) visit(*m_headerPlatinum);
	if (m_headerCount) visit(*m_headerCount);
	if (m_headerPercent) visit(*m_headerPercent);
	for (auto& icon : m_headerIcons) if (icon) visit(*icon);
	for (auto& total : m_headerTotals) if (total) visit(*total);

	for (Row& row : m_rows) {
		if (row.picture) visit(*row.picture);
		visit(*row.placeholder);
		visit(*row.titleText);
		visit(*row.tierIcon);
		visit(*row.tierText);
		if (row.rarityIcon) visit(*row.rarityIcon);
		if (row.rarityText) visit(*row.rarityText);
		if (row.dateText) visit(*row.dateText);
		visit(*row.descriptionText);
	}
}


// Text, icons and pictures are baked at the window's scale. Their sizes are known afterwards, so the layout follows.
void GameTrophyScreen::rasterize() {
	m_renderer.uploadNow([this](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		forEachTile([&](Tile& tile) {
			tile.setRasterScale(m_rasterScale);
			tile.build(device, uploadCmd);
		});
	});

	refreshPlaceholders();
	layoutHeader();
	layoutRows();
}


void GameTrophyScreen::setRasterScale(float rasterScale) {
	m_rasterScale = rasterScale;
	if (m_open) rasterize();
}


// The placeholder only shows where there is no picture: a trophy that isn't earned, or a badge that hasn't arrived
void GameTrophyScreen::refreshPlaceholders() {
	for (Row& row : m_rows) {
		const bool hasPicture = (row.badge && row.badge->hasImage()) || (row.boxArt && row.boxArt->hasBoxArt());
		row.placeholder->setVisible(!hasPicture);
	}
}


std::vector<std::string> GameTrophyScreen::missingBadgeUrls() const {
	std::vector<std::string> urls;
	for (const Row& row : m_rows) {
		if (row.badge && !row.badge->hasImage() && !row.badgeUrl.empty()) urls.push_back(row.badgeUrl);
	}
	return urls;
}


void GameTrophyScreen::badgeDownloaded(const std::string& imageUrl, const std::string& path) {
	if (!m_open) return; // the screen was left while it downloaded

	bool changed = false;
	for (Row& row : m_rows) {
		if (!row.badge || row.badgeUrl != imageUrl) continue;
		row.badge->setImagePath(path);
		changed = true;
	}
	if (!changed) return;

	m_renderer.uploadNow([this](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		for (Row& row : m_rows) {
			if (row.badge) row.badge->build(device, uploadCmd);
		}
	});
	refreshPlaceholders();
}


void GameTrophyScreen::layoutHeader() {
	if (!m_headerTitle) return;

	m_headerCover->setPosition(headerCoverX, headerCoverY);
	m_headerTitle->setPosition(headerTitleX, headerTitleCenterY - m_headerTitle->getHeight() / 2.0f);

	m_headerPlatinum->setPosition(headerPlatinumX, headerIconTop);

	m_headerCount->setPosition(progressX, countCenterY - m_headerCount->getHeight() / 2.0f);
	m_headerPercent->setPosition(progressX + progressWidth - m_headerPercent->getWidth(), percentCenterY - m_headerPercent->getHeight() / 2.0f); // right aligned
	m_headerBarTrack->setPosition(progressX, barY);
	m_headerBarFill->setPosition(progressX, barY);

	for (int index = 0; index < 3; ++index) {
		const float left = headerIconLeft[index + 1]; // the main list's gold, silver and bronze
		m_headerIcons[index]->setPosition(left, headerIconTop);
		m_headerTotals[index]->setPosition(left + headerTotalOffsetX, headerTotalCenterY - m_headerTotals[index]->getHeight() / 2.0f);
	}
}


// Where row `index` is on screen right now. The index is a float so the selection outline can be between two rows.
float GameTrophyScreen::rowTop(float index) const {
	return listTop + index * rowHeight - m_scroller.scroll();
}


void GameTrophyScreen::layoutRows() {
	for (size_t index = 0; index < m_rows.size(); ++index) {
		Row& row = m_rows[index];
		const float top = rowTop(static_cast<float>(index));

		row.well->setPosition(listLeft + coverX, top + coverY);
		if (row.picture) row.picture->setPosition(listLeft + coverX, top + coverY);

		const float iconWidth = row.earned() ? plainIconWidth : lockedIconWidth;
		const float iconHeight = row.earned() ? plainIconHeight : lockedIconHeight;
		row.placeholder->setPosition(listLeft + coverX + (coverSize - iconWidth) / 2.0f, top + coverY + (coverSize - iconHeight) / 2.0f);

		row.titleText->setPosition(listLeft + titleX, top + titleCenterY - row.titleText->getHeight() / 2.0f);

		row.tierIcon->setPosition(listLeft + tierIconX, top + tierCenterY - tierIconHeight / 2.0f);
		row.tierText->setPosition(listLeft + detailTextX, top + tierCenterY - row.tierText->getHeight() / 2.0f);

		if (row.rarityIcon) row.rarityIcon->setPosition(listLeft + rarityIconX, top + rarityCenterY - rarityIconSize / 2.0f);
		if (row.rarityText) row.rarityText->setPosition(listLeft + detailTextX, top + rarityCenterY - row.rarityText->getHeight() / 2.0f);

		// Right aligned, against the divider
		if (row.dateText) row.dateText->setPosition(listLeft + dateRight - row.dateText->getWidth(), top + dateCenterY - row.dateText->getHeight() / 2.0f);

		row.divider->setPosition(listLeft + dividerX, top + dividerY);
		row.descriptionText->setPosition(listLeft + descriptionX, top + descriptionTop);
	}

	if (m_selector) m_selector->setPosition(listLeft, rowTop(m_scroller.selectorPosition()));
}


void GameTrophyScreen::handleNav(NavInput nav) {
	if (nav == NavInput::Up) m_scroller.move(-1);
	else if (nav == NavInput::Down) m_scroller.move(1);
	// Nothing else does anything here yet
}


void GameTrophyScreen::update(float deltaSeconds) {
	m_scroller.update(deltaSeconds);
	layoutRows();
}


bool GameTrophyScreen::isAnimating() const {
	return m_scroller.isAnimating();
}


void GameTrophyScreen::draw(Renderer::Frame& frame) {
	if (!m_open) return;

	// The rows are clipped at the content line, so they slide under the header instead of over it. A row that is nowhere near the screen isn't drawn at all.
	for (size_t index = 0; index < m_rows.size(); ++index) {
		const float top = rowTop(static_cast<float>(index));
		if (top + rowHeight <= contentClipTop || top >= Renderer::designHeight) continue;

		Row& row = m_rows[index];
		frame.draw(*row.well);
		if (row.picture) frame.draw(*row.picture);
		frame.draw(*row.placeholder);
		frame.draw(*row.titleText);
		frame.draw(*row.tierIcon);
		frame.draw(*row.tierText);
		if (row.rarityIcon) frame.draw(*row.rarityIcon);
		if (row.rarityText) frame.draw(*row.rarityText);
		if (row.dateText) frame.draw(*row.dateText);
		frame.draw(*row.divider);
		frame.draw(*row.descriptionText);
	}

	if (m_selector) frame.draw(*m_selector);

	frame.draw(*m_headerCover);
	frame.draw(*m_headerTitle);
	frame.draw(*m_headerPlatinum);
	frame.draw(*m_headerCount);
	frame.draw(*m_headerPercent);
	frame.draw(*m_headerBarTrack);
	if (m_headerBarFill->isVisible()) frame.draw(*m_headerBarFill);
	for (int index = 0; index < 3; ++index) {
		frame.draw(*m_headerIcons[index]);
		frame.draw(*m_headerTotals[index]);
	}
}
