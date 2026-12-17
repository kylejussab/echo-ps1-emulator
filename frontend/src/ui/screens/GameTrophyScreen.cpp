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
constexpr float headerCoverSize = 50.0f;
constexpr float headerTitleMaxWidth = 820.0f; // stops short of the platinum icon

constexpr float rowPitch = rowHeight + elementGap; // from one row's top to the next's: the row, then the gap

constexpr float progressWidth = 184.0f;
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

constexpr float titleCenterY = 50.0f;
constexpr int titleFontSize = 32;

constexpr float tierIconWidth = 20.0f;
constexpr float tierIconHeight = 18.0f;
constexpr float tierCenterY = 94.0f;
constexpr int detailFontSize = 20;

constexpr float rarityIconSize = 23.0f;
constexpr float rarityCenterY = 130.0f;

constexpr float dateCenterY = 47.0f;

constexpr float dividerY = 25.0f;
constexpr float dividerWidth = 2.0f;
constexpr float dividerHeight = 125.0f;
constexpr SDL_FColor dividerColor{ 0.40f, 0.40f, 0.42f, 1.0f };

constexpr float descriptionWrapWidth = 560.0f;

constexpr float progressTextToBarGap = 8.0f; // header: the "5/47" and the percentage to the bar under them

// The row, laid out from both edges inwards. Items are elementGap (30) apart, and the right padding is the box art's left padding (coverX).
constexpr float titleX = coverX + coverSize + elementGap;                  // 183
constexpr float descriptionX = rowWidth - coverX - descriptionWrapWidth;   // 1092
constexpr float dividerX = descriptionX - elementGap - dividerWidth;       // 1060
constexpr float dateRight = dividerX - elementGap;                         // 1030, the date ends against the divider
constexpr const char* rowBackgroundIcon = "icons/trophyrowbackground.svg";
constexpr float backgroundX = dividerX;                 // starts at the divider
constexpr float backgroundWidth = rowWidth - dividerX;  // 620, to the end of the row (the height is rowHeight, 175)
constexpr float titleMaxWidthLocked = dividerX - elementGap - titleX;      // 847, stops 30 short of the divider
constexpr float titleMaxWidthEarned = 672.0f;                              // stops short of the date, see below

// The text beside the title keeps its old offsets from it
constexpr float tierIconX = titleX;
constexpr float detailTextX = titleX + 31.0f;
constexpr float rarityIconX = titleX - 1.0f;

constexpr int initialRows = 8;            // built before the screen shows: the ones on screen, plus a few
constexpr int rowsAheadOfSelection = 8;   // always built this far ahead of the selection, so scrolling never outruns the building
constexpr Uint64 buildBudgetNs = 4000000; // what the rest may use each frame: 4 ms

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
	if (unixSeconds == UNKNOWN_EARNED_TIME) return "--/--/----  --:--";
	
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


bool GameTrophyScreen::open(const std::string& username, uint32_t retroAchievementsId, float rasterScale, const std::vector<AchievementLiveState>& liveStates) {
	clear();
	m_rasterScale = rasterScale;
	m_liveStates = liveStates;
	m_retroAchievementsId = retroAchievementsId;

	if (!readRows(username, retroAchievementsId)) return false;

	m_scroller.reset(static_cast<int>(m_rows.size()), rowPitch, rowHeight, Renderer::designHeight - edgeY - listTop);
	m_open = true;

	createTiles();
	rasterize();
	return true;
}


void GameTrophyScreen::clear() {
	if (m_renderer.device() && m_open) SDL_WaitForGPUIdle(m_renderer.device());

	m_builtRows = 0;
	m_open = false;
	m_rows.clear();
	m_liveStates.clear();
	m_selector.reset();
	m_rowBackground.reset();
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


// The platinum first, then the trophies in RetroAchievements' order (by id)
bool GameTrophyScreen::readRows(const std::string& username, uint32_t retroAchievementsId) {
	m_rows.clear();
	m_gold = m_silver = m_bronze = 0;

	const fs::path folder = accountFolder(username);
	if (folder.empty()) return false;

	GameTrophies trophies;
	if (!trophies.load((folder / (std::to_string(retroAchievementsId) + ".txt")).string())) return false;

	const GameInfo* game = m_library.findByRetroAchievementsId(retroAchievementsId);
	if (game && !game->name.empty()) m_gameTitle = game->name;
	else m_gameTitle = trophies.title();
	if (m_gameTitle.empty()) m_gameTitle = "Trophies";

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

	// RetroAchievements' own order, whatever has been earned. The list never moves when a trophy is earned.
	std::sort(records.begin(), records.end(), [](const TrophyRecord* a, const TrophyRecord* b) {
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

		row.id = record->id;

		// A locked trophy of the game that is running shows what it is doing right now
		if (!row.earned()) {
			for (const AchievementLiveState& live : m_liveStates) {
				if (live.id != row.id) continue;

				if (!live.measuredProgress.empty()) row.measuredPercent = live.measuredPercent;
				if (live.primed) row.statusText = live.measuredProgress.empty() ? std::string("Challenge active") : "Challenge active | " + live.measuredProgress;
				else row.statusText = live.measuredProgress;
				break;
			}
		}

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

	m_headerTitle = makeText(m_renderer, m_gameTitle, fontRegular, headingFontSize, scale, false);
	m_headerTitle->setMaxWidth(headerTitleMaxWidth);

	m_headerPlatinum = makeTrophyIcon(m_renderer, headerIconWidth, headerIconHeight, trophyTierColor(TrophyTier::Platinum), scale, false, true);
	m_headerCount = makeText(m_renderer, std::to_string(m_earnedCount) + "/" + std::to_string(m_totalCount), fontRegular, headingFontSize, scale, false);
	m_headerPercent = makeText(m_renderer, std::to_string(m_percent) + "%", fontRegular, headingFontSize, scale, false);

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
		m_headerTotals[index] = makeText(m_renderer, std::to_string(totals[index]), fontRegular, headingFontSize, scale, false);
	}

	// The outline round the selected row
	m_selector = std::make_unique<Tile>(listLeft, listTop, rowWidth, rowHeight, transparent);
	m_selector->setCornerRadius(selectorCornerRadius)->setBorder(selectorBorderWidth)->setBorderColor(selectorColor);
	m_selector->setInteractable(false);
	m_selector->setClippedToContent(true);

	m_rowBackground = makeIcon(m_renderer, rowBackgroundIcon, backgroundWidth, rowHeight, white, scale, true);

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

		if (row.earned()) row.dateText = makeText(m_renderer, formatEarnedTime(row.earnedTime), fontRegular, detailFontSize, scale, true);

		if (!row.statusText.empty()) {
			row.statusTextTile = makeText(m_renderer, row.statusText, fontRegular, detailFontSize, scale, true);
			row.titleText->setMaxWidth(titleMaxWidthEarned); // room beside the title for it, like the date
		}

		if (row.measuredPercent >= 0.0f) {
			const float fraction = std::clamp(row.measuredPercent / 100.0f, 0.0f, 1.0f);
			row.progressTrack = std::make_unique<Tile>(0.0f, 0.0f, progressWidth, barHeight, barTrackColor);
			row.progressFill = std::make_unique<Tile>(0.0f, 0.0f, progressWidth * fraction, barHeight, white);
			row.progressFill->setVisible(fraction > 0.0f);
			for (Tile* bar : { row.progressTrack.get(), row.progressFill.get() }) {
				bar->setInteractable(false);
				bar->setClippedToContent(true);
			}
		}
	
		row.divider = std::make_unique<Tile>(0.0f, 0.0f, dividerWidth, dividerHeight, dividerColor);
		row.divider->setInteractable(false);
		row.divider->setClippedToContent(true);

		row.descriptionText = makeText(m_renderer, row.description, fontRegular, detailFontSize, scale, true);
		row.descriptionText->setWrapWidth(descriptionWrapWidth);
	}
}


void GameTrophyScreen::forEachHeaderTile(const std::function<void(Tile&)>& visit) {
	if (m_headerCover) visit(*m_headerCover);
	if (m_headerTitle) visit(*m_headerTitle);
	if (m_headerPlatinum) visit(*m_headerPlatinum);
	if (m_headerCount) visit(*m_headerCount);
	if (m_headerPercent) visit(*m_headerPercent);
	for (auto& icon : m_headerIcons) if (icon) visit(*icon);
	for (auto& total : m_headerTotals) if (total) visit(*total);
	if (m_rowBackground) visit(*m_rowBackground);
}


void GameTrophyScreen::forEachRowTile(Row& row, const std::function<void(Tile&)>& visit) {
	if (row.picture) visit(*row.picture);
	visit(*row.placeholder);
	visit(*row.titleText);
	visit(*row.tierIcon);
	visit(*row.tierText);
	if (row.rarityIcon) visit(*row.rarityIcon);
	if (row.rarityText) visit(*row.rarityText);
	if (row.dateText) visit(*row.dateText);
	if (row.statusTextTile) visit(*row.statusTextTile);
	visit(*row.descriptionText);
}


void GameTrophyScreen::forEachTile(const std::function<void(Tile&)>& visit) {
	forEachHeaderTile(visit);
	for (Row& row : m_rows) forEachRowTile(row, visit);
}


// Text, icons and pictures are baked at the window's scale. The header and the first rows are baked now; the rest are baked as they are needed (see update()).
void GameTrophyScreen::rasterize() {
	m_builtRows = 0;

	m_renderer.uploadNow([this](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		forEachHeaderTile([&](Tile& tile) {
			tile.setRasterScale(m_rasterScale);
			tile.build(device, uploadCmd);
		});
	});

	buildRows(initialRows);
	layoutHeader();
	layoutRows();
}

void GameTrophyScreen::buildRows(int upTo) {
	upTo = std::min(upTo, static_cast<int>(m_rows.size()));
	if (upTo <= m_builtRows) return;

	m_renderer.uploadNow([&](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		for (int index = m_builtRows; index < upTo; ++index) {
			forEachRowTile(m_rows[index], [&](Tile& tile) {
				tile.setRasterScale(m_rasterScale);
				tile.build(device, uploadCmd);
			});
		}
	});

	m_builtRows = upTo;
	refreshPlaceholders();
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
		if (row.badge && !row.badgeUrl.empty() && Achievements::cachedBadgePath(row.badgeUrl).empty()) urls.push_back(row.badgeUrl);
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
		for (int index = 0; index < m_builtRows; ++index) {
			if (m_rows[index].badge) m_rows[index].badge->build(device, uploadCmd);
		}
	});
	refreshPlaceholders();
}


void GameTrophyScreen::layoutHeader() {
	if (!m_headerTitle) return;

	// One header row, like the main list: its top is on the top edge, it is as tall as the tallest thing in it, and everything is centered on it.
	const float headerHeight = std::max<float>({ m_headerTitle->getHeight(), headerCoverSize, headerIconHeight });
	const float rowCenterY = edgeY + headerHeight / 2.0f;
	const float iconTop = rowCenterY - headerIconHeight / 2.0f;
	const float iconBottom = iconTop + headerIconHeight;

	m_headerCover->setPosition(edgeX, rowCenterY - headerCoverSize / 2.0f);
	m_headerTitle->setPosition(edgeX + headerCoverSize + elementGap, rowCenterY - m_headerTitle->getHeight() / 2.0f);

	// The right side, from the right edge inwards, 30 between items: platinum, progress, gold, silver, bronze (each trophy with its count)
	float right = Renderer::designWidth - edgeX;

	for (int index = 2; index >= 0; --index) { // bronze first
		const float totalLeft = right - m_headerTotals[index]->getWidth();
		const float iconLeft = totalLeft - headerIconToCountGap - headerIconWidth;

		m_headerTotals[index]->setPosition(totalLeft, iconBottom - m_headerTotals[index]->getHeight()); // bottom on the icon's bottom
		m_headerIcons[index]->setPosition(iconLeft, iconTop);

		right = iconLeft - elementGap;
	}

	// Progress: the bar's bottom is on the icons' bottom, with the "5/47" (left) and the percentage (right) on the line above it
	const float barLeft = right - progressWidth;
	const float barTop = iconBottom - barHeight;
	const float textBottom = barTop - progressTextToBarGap;

	m_headerBarTrack->setPosition(barLeft, barTop);
	m_headerBarFill->setPosition(barLeft, barTop);
	m_headerCount->setPosition(barLeft, textBottom - m_headerCount->getHeight());
	m_headerPercent->setPosition(right - m_headerPercent->getWidth(), textBottom - m_headerPercent->getHeight());
	right = barLeft - elementGap;

	m_headerPlatinum->setPosition(right - headerIconWidth, iconTop);
}


// Where row `index` is on screen right now. The index is a float so the selection outline can be between two rows.
float GameTrophyScreen::rowTop(float index) const {
	return listTop + index * rowPitch - m_scroller.scroll();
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

		if (row.statusTextTile) row.statusTextTile->setPosition(listLeft + dateRight - row.statusTextTile->getWidth(), top + dateCenterY - row.statusTextTile->getHeight() / 2.0f);
		if (row.progressTrack) {
			const float barY = top + dateCenterY + row.tierText->getHeight() / 2.0f + progressTextToBarGap;
			row.progressTrack->setPosition(listLeft + dateRight - progressWidth, barY);
			row.progressFill->setPosition(listLeft + dateRight - progressWidth, barY);
		}	

		row.divider->setPosition(listLeft + dividerX, top + dividerY);

		// The first line sits on the date's line, so the tops line up. Both are the same size, so one line is as tall as the tier text. A locked trophy has no date, so the tier text is used for the height.
		row.descriptionText->setPosition(listLeft + descriptionX, top + dateCenterY - row.tierText->getHeight() / 2.0f);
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

	if (m_open) {
		// What the selection needs comes first, whatever it costs...
		buildRows(static_cast<int>(m_scroller.selected()) + rowsAheadOfSelection);

		// ...then the rest, as much as fits in a few milliseconds a frame
		const Uint64 start = SDL_GetTicksNS();
		while (m_builtRows < static_cast<int>(m_rows.size()) && SDL_GetTicksNS() - start < buildBudgetNs) buildRows(m_builtRows + 1);
	}

	layoutRows();
}


bool GameTrophyScreen::isAnimating() const {
	return m_scroller.isAnimating() || (m_open && m_builtRows < static_cast<int>(m_rows.size()));
}


void GameTrophyScreen::draw(Renderer::Frame& frame) {
	if (!m_open) return;

	// The rows are clipped at the content line, so they slide under the header instead of over it. A row that is nowhere near the screen isn't drawn at all.
	for (size_t index = 0; index < m_rows.size(); ++index) {
		if (static_cast<int>(index) >= m_builtRows) break;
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

		if (row.statusTextTile) frame.draw(*row.statusTextTile);
		if (row.progressTrack) {
			frame.draw(*row.progressTrack);
			if (row.progressFill->isVisible()) frame.draw(*row.progressFill);
		}

		// One tile serves every row: it is moved and tinted for this row and drawn before the next row changes it
		if (m_rowBackground) {
			m_rowBackground->setPosition(listLeft + backgroundX, top);
			m_rowBackground->setIconColor(trophyTierColor(row.tier));
			frame.draw(*m_rowBackground);
		}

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


void GameTrophyScreen::setOpacity(float opacity) {
	forEachTile([&](Tile& tile) { trophyscreen::setTileOpacity(tile, opacity); });
	if (m_selector) trophyscreen::setTileOpacity(*m_selector, opacity);
	if (m_headerBarTrack) trophyscreen::setTileOpacity(*m_headerBarTrack, opacity);
	if (m_headerBarFill) trophyscreen::setTileOpacity(*m_headerBarFill, opacity);
	for (Row& row : m_rows) {
		if (row.well) trophyscreen::setTileOpacity(*row.well, opacity);
		if (row.divider) trophyscreen::setTileOpacity(*row.divider, opacity);
		if (row.progressTrack) trophyscreen::setTileOpacity(*row.progressTrack, opacity);
		if (row.progressFill) trophyscreen::setTileOpacity(*row.progressFill, opacity);
	}
}