#include "ui/tiles/SavesMenuTile.h"
#include "gfx/Renderer.h"
#include <algorithm>
#include <string>
#include <utility>

namespace {

// Placeholder values in design units. Replace them with the Figma numbers.
constexpr float menuWidth = 380.0f;
constexpr float panelCornerRadius = 4.0f;

constexpr float rowHeight = 80.0f;
constexpr float rowCornerRadius = 4.0f;

constexpr float saveIconSize = 48.0f;
constexpr float saveIconLeft = 16.0f;   // from the left edge of the row
constexpr float saveTextLeft = 80.0f;   // from the left edge of the row
constexpr float saveTextRight = 12.0f;  // space kept free before the save cell's right edge
constexpr float lineGap = 2.0f;         // between the title and the detail line
constexpr int detailFontSize = 18;
constexpr float detailOpacity = 0.6f;

constexpr float deleteCellSize = rowHeight; // a square: as wide as the row is tall
constexpr float deleteIconSize = 24.0f;
constexpr float cellGap = 0.0f;          // between the save cell and the delete cell

constexpr float importTextLeft = 20.0f;
constexpr float importTextRight = 20.0f;

constexpr float anchorGap = 24.0f;   // space between the options menu and this one
constexpr float screenMargin = 48.0f;

const SDL_FColor panelColor{ 0.10f, 0.11f, 0.13f, 1.0f };
const SDL_FColor transparentColor{ 0.0f, 0.0f, 0.0f, 0.0f };
const SDL_FColor deleteIconColor{ 0.75f, 0.30f, 0.30f, 1.0f };

// "Nov 9, 2:41 PM", with the year added for a save from an earlier year. Empty if the time can't be converted.
std::string formatSavedTime(int64_t unixSeconds) {
	static const char* const monthNames[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

	SDL_DateTime saved{};
	if (!SDL_TimeToDateTime(unixSeconds * 1000000000LL, &saved, true)) return "";

	SDL_Time currentTicks = 0;
	SDL_DateTime now{};
	const bool knowsCurrentYear = SDL_GetCurrentTime(&currentTicks) && SDL_TimeToDateTime(currentTicks, &now, true);

	const int hour = (saved.hour % 12 == 0) ? 12 : saved.hour % 12;

	std::string text = std::string(monthNames[saved.month - 1]) + " " + std::to_string(saved.day);
	if (knowsCurrentYear && saved.year != now.year) text += ", " + std::to_string(saved.year);
	text += ", " + std::to_string(hour) + ":" + (saved.minute < 10 ? "0" : "") + std::to_string(saved.minute) + (saved.hour < 12 ? " AM" : " PM");
	return text;
}

} // namespace


SavesMenuTile::SavesMenuTile(SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUGraphicsPipeline* imagePipeline, SDL_GPUSampler* sampler, SDL_GPUSampler* pixelSampler)
	: Tile(0.0f, 0.0f, menuWidth, 0.0f, panelColor),
	  m_rectanglePipeline(rectanglePipeline), m_textPipeline(textPipeline), m_sampler(sampler),
	  m_imagePipeline(imagePipeline), m_pixelSampler(pixelSampler)
{
	setCornerRadius(panelCornerRadius);
}


SavesMenuTile* SavesMenuTile::setFont(const std::string& fontPath, int fontSize) {
	m_fontPath = fontPath;
	m_fontSize = fontSize;
	return this;
}


SavesMenuTile::Row SavesMenuTile::makeSaveRow(const SavesMenuEntry& entry, size_t number) const {
	const MemoryCardFormat::SaveEntry& save = entry.save;
	Row row;
	row.firstBlock = save.firstBlock;

	row.contentHighlight = std::make_unique<Tile>(0.0f, 0.0f, 0.0f, 0.0f, transparentColor);
	row.contentHighlight->setCornerRadius(rowCornerRadius);
	row.deleteHighlight = std::make_unique<Tile>(0.0f, 0.0f, 0.0f, 0.0f, transparentColor);
	row.deleteHighlight->setCornerRadius(rowCornerRadius);

    row.saveIcon = std::make_unique<SaveIconTile>(0.0f, 0.0f, m_imagePipeline, m_pixelSampler);
	row.saveIcon->setIcon(save.iconPalette, save.iconFrames)->setIconSize(saveIconSize, saveIconSize)->setTransparentPixelColor(panelColor);

	const float contentWidth = width - deleteCellSize - cellGap;
	const float textMaxWidth = contentWidth - saveTextLeft - saveTextRight;

	// Saves from a game that left no title still get a name: the file name on the card
	const std::string title = save.title.empty() ? save.filename : save.title;
    row.label = std::make_unique<TextTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
	row.label->setText(MemoryCardFormat::displayName(save, number))->setFont(m_fontPath, m_fontSize)->setMaxWidth(textMaxWidth)->setBackgroundColor(transparentColor);
	row.label->setRasterScale(m_rasterScale);

	const size_t blockCount = save.blocks.size();
	std::string detailText = std::to_string(blockCount) + (blockCount == 1 ? " block" : " blocks");
	if (entry.lastSavedSeconds) {
		const std::string savedText = formatSavedTime(*entry.lastSavedSeconds);
		if (!savedText.empty()) detailText = savedText + " \xC2\xB7 " + detailText;
	}

	row.detail = std::make_unique<TextTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
	row.detail->setText(detailText)->setFont(m_fontPath, detailFontSize)->setMaxWidth(textMaxWidth)->setBackgroundColor(transparentColor);
	row.detail->setRasterScale(m_rasterScale);

	row.deleteIcon = std::make_unique<IconTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
	row.deleteIcon->setSvg("icons/delete.svg")->setIconSize(deleteIconSize, deleteIconSize)->setIconColor(deleteIconColor)->setBackgroundColor(transparentColor);
	row.deleteIcon->setRasterScale(m_rasterScale);

	return row;
}


SavesMenuTile::Row SavesMenuTile::makeImportRow() const {
	Row row;
	row.isImportRow = true;

	row.contentHighlight = std::make_unique<Tile>(0.0f, 0.0f, 0.0f, 0.0f, transparentColor);
	row.contentHighlight->setCornerRadius(rowCornerRadius);

	row.label = std::make_unique<TextTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
	row.label->setText("Import / Export Saves")->setFont(m_fontPath, m_fontSize)->setMaxWidth(width - importTextLeft - importTextRight)->setBackgroundColor(transparentColor);
	row.label->setRasterScale(m_rasterScale);

	return row;
}


SavesMenuTile* SavesMenuTile::setSaves(const std::vector<SavesMenuEntry>& entries, bool keepSelection) {
	const int previousRow = m_selectedRow;
	const int previousColumn = m_selectedColumn;

	m_rows.clear();

	const size_t shownCount = std::min(entries.size(), maxSaveRows);
	for (size_t index = 0; index < shownCount; ++index) {
		m_rows.push_back(makeSaveRow(entries[index], index + 1));
	}
	m_rows.push_back(makeImportRow());

	// The height only depends on the row count, so the menu is the right size before anything is rasterized
	height = static_cast<float>(m_rows.size()) * rowHeight;

	m_selectedRow = keepSelection ? std::min(previousRow, static_cast<int>(m_rows.size()) - 1) : 0;
	m_selectedColumn = keepSelection ? previousColumn : 0;
	m_selectedColumn = std::min(m_selectedColumn, columnCount(m_rows[m_selectedRow]) - 1);

	y = clampedTop(); // the menu gets shorter after a delete, so it may have to move
	applySelection();
	layout();
	return this;
}


void SavesMenuTile::clear() {
	m_rows.clear();
	height = 0.0f;
	m_selectedRow = 0;
	m_selectedColumn = 0;
}


float SavesMenuTile::clampedTop() const {
	const float top = std::min(m_requestedTop, Renderer::designHeight - screenMargin - height);
	return std::max(top, screenMargin);
}


void SavesMenuTile::moveRow(int step) {
	if (m_rows.empty()) return;

	m_selectedRow = std::clamp(m_selectedRow + step, 0, static_cast<int>(m_rows.size()) - 1);
	m_selectedColumn = std::min(m_selectedColumn, columnCount(m_rows[m_selectedRow]) - 1);
	applySelection();
}


bool SavesMenuTile::moveColumn(int step) {
	if (m_rows.empty()) return false;

	const int newColumn = std::clamp(m_selectedColumn + step, 0, columnCount(m_rows[m_selectedRow]) - 1);
	const bool moved = newColumn != m_selectedColumn;
	m_selectedColumn = newColumn;
	applySelection();
	return moved;
}


bool SavesMenuTile::wouldOpenLeftOf(const Tile& anchor) const {
	// No room on the right, so it opens on the left instead
	return anchor.getX() + anchor.getWidth() + anchorGap + width > Renderer::designWidth - screenMargin;
}


void SavesMenuTile::openBeside(const Tile& anchor, float rowTop) {
	m_opensLeftOfAnchor = wouldOpenLeftOf(anchor);

	const float menuX = m_opensLeftOfAnchor ? anchor.getX() - anchorGap - width : anchor.getX() + anchor.getWidth() + anchorGap;

	m_requestedTop = rowTop;
	setPosition(menuX, clampedTop());
	layout();
}


bool SavesMenuTile::isAtTopRowEdgeNextToAnchor() const {
	const int edgeColumn = m_opensLeftOfAnchor ? columnCount(m_rows[0]) - 1 : 0;
	return m_selectedRow == 0 && m_selectedColumn == edgeColumn;
}


SavesMenuChoice SavesMenuTile::activate() const {
	if (m_rows.empty()) return {};

	const Row& row = m_rows[m_selectedRow];
	if (row.isImportRow) return { SavesMenuAction::ImportExport, 0 };
	if (m_selectedColumn == 1) return { SavesMenuAction::DeleteSave, row.firstBlock };
	return {};
}


void SavesMenuTile::applySelection() {
	for (int index = 0; index < static_cast<int>(m_rows.size()); ++index) {
		const bool isSelectedRow = index == m_selectedRow;
		m_rows[index].contentHighlight->setFocused(isSelectedRow && m_selectedColumn == 0);
		if (m_rows[index].deleteHighlight) m_rows[index].deleteHighlight->setFocused(isSelectedRow && m_selectedColumn == 1);
	}
}


// Puts every row's tiles where they belong. The text is centered with its real height, so this runs again after build().
void SavesMenuTile::layout() {
	float rowY = y;

	for (Row& row : m_rows) {
		if (row.isImportRow) {
			row.contentHighlight->setPosition(x, rowY)->setSize(width, rowHeight);
			row.label->setPosition(x + importTextLeft, rowY + (rowHeight - row.label->getHeight()) / 2.0f);
		}
		else {
			const float deleteCellX = x + width - deleteCellSize;

			row.contentHighlight->setPosition(x, rowY)->setSize(deleteCellX - cellGap - x, rowHeight);
			row.deleteHighlight->setPosition(deleteCellX, rowY)->setSize(deleteCellSize, rowHeight);
			row.deleteIcon->setPosition(deleteCellX + (deleteCellSize - deleteIconSize) / 2.0f, rowY + (rowHeight - deleteIconSize) / 2.0f);
			row.saveIcon->setPosition(x + saveIconLeft, rowY + (rowHeight - saveIconSize) / 2.0f);

			// The title and the detail line are centered as one block
			const float blockHeight = row.label->getHeight() + lineGap + row.detail->getHeight();
			const float blockTop = rowY + (rowHeight - blockHeight) / 2.0f;
			row.label->setPosition(x + saveTextLeft, blockTop);
			row.detail->setPosition(x + saveTextLeft, blockTop + row.label->getHeight() + lineGap);
		}

		rowY += rowHeight;
	}
}


void SavesMenuTile::build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) {
	for (Row& row : m_rows) {
		if (row.saveIcon) row.saveIcon->build(gpuDevice, uploadCmd);
		if (row.deleteIcon) row.deleteIcon->build(gpuDevice, uploadCmd);
		row.label->build(gpuDevice, uploadCmd);
		if (row.detail) row.detail->build(gpuDevice, uploadCmd);
	}
	layout();
}


void SavesMenuTile::setRasterScale(float scale) {
	m_rasterScale = scale > 0.0f ? scale : 1.0f;
	for (Row& row : m_rows) {
		if (row.deleteIcon) row.deleteIcon->setRasterScale(m_rasterScale);
		row.label->setRasterScale(m_rasterScale);
		if (row.detail) row.detail->setRasterScale(m_rasterScale);
	}
}


// The menu fades as one piece, so its draw opacity goes down to everything inside it
void SavesMenuTile::update(float deltaSeconds) {
	for (Row& row : m_rows) {
		row.contentHighlight->setDrawOpacity(drawOpacity);
		if (row.deleteHighlight) row.deleteHighlight->setDrawOpacity(drawOpacity);

		if (row.saveIcon) {
			row.saveIcon->setDrawOpacity(drawOpacity);
			row.saveIcon->update(deltaSeconds); // plays the icon's animation
		}
		if (row.deleteIcon) row.deleteIcon->setDrawOpacity(drawOpacity);

		row.label->setOpacity(drawOpacity);
		if (row.detail) row.detail->setOpacity(detailOpacity * drawOpacity);
	}
}


float SavesMenuTile::secondsUntilWake() const {
	float wake = std::numeric_limits<float>::infinity();
	for (const Row& row : m_rows) {
		if (row.saveIcon) wake = std::min(wake, row.saveIcon->secondsUntilWake());
	}
	return wake;
}


void SavesMenuTile::Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth, float designHeight) const {
	Tile::Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);

	for (const Row& row : m_rows) {
		// The previous row's text left the text pipeline bound, and the highlights are plain rectangles
		SDL_BindGPUGraphicsPipeline(renderPass, m_rectanglePipeline);

		if (row.contentHighlight->isFocused()) {
			row.contentHighlight->Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);
		}
		if (row.deleteHighlight && row.deleteHighlight->isFocused()) {
			row.deleteHighlight->Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);
		}

		if (row.saveIcon) row.saveIcon->Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);

		row.label->Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);
		if (row.detail) row.detail->Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);

		if (row.deleteIcon) {
			SDL_BindGPUGraphicsPipeline(renderPass, m_rectanglePipeline);
			row.deleteIcon->Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);
		}
	}
}
