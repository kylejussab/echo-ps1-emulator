#include "ui/tiles/MenuTile.h"
#include "gfx/Renderer.h"
#include "ui/tiles/GameTile.h"
#include "ui/layouts/Layout.h"
#include <algorithm>
#include <utility>

namespace {

// Placeholder values in design units. Replace them with the Figma numbers.
constexpr float menuWidth = 320.0f;
constexpr float panelPaddingTop = 0.0f;
constexpr float panelPaddingBottom = 0.0f;
constexpr float panelPaddingSide = 0.0f;
constexpr float panelCornerRadius = 4.0f;

constexpr float rowHeight = 80.0f;
constexpr float rowGap = 0.0f;
constexpr float rowCornerRadius = 4.0f;

constexpr float iconSize = 20.0f;
constexpr float iconLeft = 20.0f;   // from the left edge of the row
constexpr float labelLeft = 60.0f;  // from the left edge of the row
constexpr float textOnlyLabelLeft = 20.0f;  // the same, for a row without an icon
constexpr float labelRight = 20.0f;

constexpr float artSize = 48.0f;
constexpr float artCornerRadius = 8.0f;
constexpr float artLabelLeft = 88.0f;  // from the left edge of the row, for a row whose icon is box art

constexpr float anchorGap = 24.0f;   // space between the game tile and the menu
constexpr float subMenuGap = 8.0f;   // space between the options menu and a sub menu that opens beside it
constexpr float screenMargin = 48.0f; // the menu never gets closer than this to the screen edge

const SDL_FColor rowFocusedColor{ 0.0f, 0.0f, 0.0f, 0.0f };

float labelLeftOf(const MenuRowInfo& info) {
	if (info.game) return artLabelLeft;
	return info.iconPath.empty() ? textOnlyLabelLeft : labelLeft;
}

float iconSizeOf(const MenuRowInfo& info) { return info.game ? artSize : iconSize; }

} // namespace


MenuTile::MenuTile(SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler)
	: Tile(0.0f, 0.0f, menuWidth, 0.0f, layout::panelColor),
	  m_rectanglePipeline(rectanglePipeline), m_textPipeline(textPipeline), m_sampler(sampler)
{
	setCornerRadius(panelCornerRadius);
}


MenuTile* MenuTile::setFont(const std::string& fontPath, int fontSize) {
	m_fontPath = fontPath;
	m_fontSize = fontSize;
	return this;
}


MenuTile* MenuTile::setImagePipeline(SDL_GPUGraphicsPipeline* imagePipeline) {
	m_imagePipeline = imagePipeline;
	return this;
}


MenuTile* MenuTile::setRows(std::vector<MenuRowInfo> rowInfos, bool keepSelection) {
	const int previousIndex = m_selectedIndex;
	m_rows.clear();
	m_selectedIndex = 0;

	for (MenuRowInfo& info : rowInfos) {
		Row row;
		row.info = std::move(info);

		const float labelMaxWidth = width - panelPaddingSide * 2.0f - labelLeftOf(row.info) - labelRight;

		row.highlight = std::make_unique<Tile>(0.0f, 0.0f, 0.0f, 0.0f, rowFocusedColor);
		row.highlight->setCornerRadius(rowCornerRadius);

		if (row.info.game) {
			// With no box art the tile keeps the random color it was given
			std::unique_ptr<GameTile> art = std::make_unique<GameTile>(0.0f, 0.0f, artSize, artSize, *row.info.game);
			art->setBoxArt(m_rectanglePipeline, m_imagePipeline, m_sampler);
			art->setCornerRadius(artCornerRadius);
			row.icon = std::move(art);
		}
		else if (!row.info.iconPath.empty()) {
			std::unique_ptr<IconTile> svgIcon = std::make_unique<IconTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
			svgIcon->setSvg(row.info.iconPath)->setIconSize(iconSize, iconSize)->setIconColor(row.info.iconColor)->setBackgroundColor(SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f});
			row.icon = std::move(svgIcon);
		}

		if (row.icon) row.icon->setRasterScale(m_rasterScale);

		row.label = std::make_unique<TextTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
		row.label->setText(row.info.label)->setFont(m_fontPath, m_fontSize)->setMaxWidth(labelMaxWidth)->setBackgroundColor(SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f});
		row.label->setRasterScale(m_rasterScale);

		m_rows.push_back(std::move(row));
	}

	// The height only depends on the row count, so the menu is the right size before anything is rasterized
	const float rowCount = static_cast<float>(m_rows.size());
	height = m_rows.empty() ? 0.0f : panelPaddingTop + panelPaddingBottom + rowCount * rowHeight + (rowCount - 1.0f) * rowGap;

	if (keepSelection && !m_rows.empty()) m_selectedIndex = std::min(previousIndex, static_cast<int>(m_rows.size()) - 1);

	applySelection();
	layout();
	return this;
}


void MenuTile::openBeside(const Tile& anchor) {
	placeBeside(anchor, anchor.getY(), anchorGap);
}


void MenuTile::openBeside(const Tile& anchor, float rowTop) {
	placeBeside(anchor, rowTop, subMenuGap);
}


bool MenuTile::wouldOpenLeftOf(const Tile& anchor) const {
	return hasNoRoomOnRight(anchor, subMenuGap);
}


// No room on the right (the last column of the grid) means it opens on the left instead
bool MenuTile::hasNoRoomOnRight(const Tile& anchor, float gap) const {
	return anchor.getX() + anchor.getWidth() + gap + width > Renderer::designWidth - screenMargin;
}


void MenuTile::placeBeside(const Tile& anchor, float top, float gap) {
	m_opensLeftOfAnchor = hasNoRoomOnRight(anchor, gap);

	const float menuX = m_opensLeftOfAnchor ? anchor.getX() - gap - width : anchor.getX() + anchor.getWidth() + gap;

	float menuY = std::min(top, Renderer::designHeight - screenMargin - height);
	menuY = std::max(menuY, screenMargin);

	setPosition(menuX, menuY);
	layout();
}


void MenuTile::openAbove(float centerX, float bottomY) {
	const float menuX = std::clamp(centerX - width / 2.0f, screenMargin, Renderer::designWidth - screenMargin - width);
	const float menuY = std::max(bottomY - anchorGap - height, screenMargin);

	setPosition(menuX, menuY);
	layout();
}


void MenuTile::moveSelection(int step) {
	if (m_rows.empty()) return;

	m_selectedIndex = std::clamp(m_selectedIndex + step, 0, static_cast<int>(m_rows.size()) - 1);
	applySelection();
}


const MenuRowInfo* MenuTile::selectedRow() const {
	if (m_rows.empty()) return nullptr;
	return &m_rows[m_selectedIndex].info;
}


float MenuTile::selectedRowTop() const {
	return y + panelPaddingTop + static_cast<float>(m_selectedIndex) * (rowHeight + rowGap);
}


void MenuTile::applySelection() {
	for (int index = 0; index < static_cast<int>(m_rows.size()); ++index) {
		m_rows[index].highlight->setFocused(m_selectionVisible && index == m_selectedIndex);
	}
}


// Puts every row's tiles where they belong. The text is centered with its real height, so this runs again after build().
void MenuTile::layout() {
	const float rowX = x + panelPaddingSide;
	float rowY = y + panelPaddingTop;

	for (Row& row : m_rows) {
		row.highlight->setPosition(rowX, rowY)->setSize(width - panelPaddingSide * 2.0f, rowHeight);
		if (row.icon) row.icon->setPosition(rowX + iconLeft, rowY + (rowHeight - iconSizeOf(row.info)) / 2.0f);
		row.label->setPosition(rowX + labelLeftOf(row.info), rowY + (rowHeight - row.label->getHeight()) / 2.0f);

		rowY += rowHeight + rowGap;
	}
}


void MenuTile::build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) {
	for (Row& row : m_rows) {
		if (row.icon) row.icon->build(gpuDevice, uploadCmd);
		row.label->build(gpuDevice, uploadCmd);
	}
	layout();
}


void MenuTile::setRasterScale(float scale) {
	m_rasterScale = scale > 0.0f ? scale : 1.0f;
	for (Row& row : m_rows) {
		if (row.icon) row.icon->setRasterScale(m_rasterScale);
		row.label->setRasterScale(m_rasterScale);
	}
}


// The menu fades as one piece, so its draw opacity goes down to everything inside it
void MenuTile::update(float /*deltaSeconds*/) {
	for (Row& row : m_rows) {
		row.highlight->setDrawOpacity(drawOpacity);
		if (row.icon) row.icon->setDrawOpacity(drawOpacity);
		row.label->setDrawOpacity(drawOpacity);
		row.label->setOpacity(drawOpacity);
	}
}


void MenuTile::Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth, float designHeight) const {
	Tile::Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);

	for (const Row& row : m_rows) {
		// The previous row's text left the text pipeline bound, and the highlight and the icon's background are plain rectangles
		SDL_BindGPUGraphicsPipeline(renderPass, m_rectanglePipeline);

		if (row.highlight->isFocused()) {
			row.highlight->Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);
		}
		if (row.icon) row.icon->Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);
		// A box art icon leaves the image pipeline bound, and the label's background is a plain rectangle
		SDL_BindGPUGraphicsPipeline(renderPass, m_rectanglePipeline);
		row.label->Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);
	}
}

void MenuTile::setSelectionVisible(bool visible) {
	m_selectionVisible = visible;
	applySelection();
}