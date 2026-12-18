#include "ui/tiles/SettingsTile.h"
#include <algorithm>
#include <utility>
#include "gfx/Renderer.h"
#include "ui/layouts/Layout.h"

namespace {

constexpr float panelWidth = 400.0f;
constexpr float panelCornerRadius = 4.0f;

constexpr float rowHeight = 80.0f;
constexpr float rowCornerRadius = 4.0f;

constexpr float labelLeft = 20.0f;    // from the left edge of the row
constexpr float rightPadding = 20.0f; // from the right edge of the row
constexpr float valueReserve = 90.0f; // room kept on the right of a row that shows a value, so a long label can't run into it
constexpr float detailGap = 2.0f;     // between a label and the smaller line under it

constexpr float subMenuGap = 8.0f;    // space between the list that opens this and this
constexpr float screenMargin = 48.0f; // never closer than this to the screen edge

const SDL_FColor rowFocusedColor{ 0.0f, 0.0f, 0.0f, 0.0f };
const SDL_FColor labelColor{ 1.0f, 1.0f, 1.0f, 1.0f };
const SDL_FColor dimColor{ 0.65f, 0.65f, 0.65f, 1.0f }; // the smaller line, an info row, and a value that is off

bool isSelectable(const SettingsRowInfo& info) { return info.type != SettingsRowType::Info; }

// What a row shows on its right. Empty for none. A cycle shows its current option here and a slider its number, when it exists.
std::string valueTextOf(const SettingsRowInfo& info) {
	switch (info.type) {
	case SettingsRowType::Toggle: {
		const std::string& named = info.on ? info.onText : info.offText;
		if (!named.empty()) return named;
		return info.on ? "On" : "Off";
	}
	case SettingsRowType::Cycle:
		if (info.option < 0 || info.option >= static_cast<int>(info.options.size())) return std::string();
		return info.options[info.option];
		
	case SettingsRowType::Action: return info.value;
	default: return std::string();
	}
}

} // namespace


SettingsTile::SettingsTile(SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler)
	: Tile(0.0f, 0.0f, panelWidth, 0.0f, layout::panelColor),
	  m_rectanglePipeline(rectanglePipeline), m_textPipeline(textPipeline), m_sampler(sampler)
{
	setCornerRadius(panelCornerRadius);
}


SettingsTile* SettingsTile::setFont(const std::string& fontPath, int fontSize) {
	m_fontPath = fontPath;
	m_fontSize = fontSize;
	return this;
}


SettingsTile* SettingsTile::setRows(std::vector<SettingsRowInfo> rowInfos, bool keepSelection) {
	const SettingsRowInfo* previous = selectedRow();
	const std::string previousId = previous ? previous->id : std::string();

	m_rows.clear();
	m_selectedIndex = 0;

	const int detailFontSize = std::max(12, m_fontSize * 3 / 4);

	for (SettingsRowInfo& info : rowInfos) {
		Row row;
		row.info = std::move(info);

		const std::string valueText = valueTextOf(row.info);
		const bool isInfo = row.info.type == SettingsRowType::Info;
		const float labelMaxWidth = width - labelLeft - rightPadding - (valueText.empty() ? 0.0f : valueReserve);

		row.highlight = std::make_unique<Tile>(0.0f, 0.0f, 0.0f, 0.0f, rowFocusedColor);
		row.highlight->setCornerRadius(rowCornerRadius);

		row.label = std::make_unique<TextTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
		row.label->setText(row.info.label)->setFont(m_fontPath, m_fontSize)->setTextColor(isInfo ? dimColor : labelColor);
		if (isInfo) row.label->setWrapWidth(labelMaxWidth); // an info line may be longer than the row, so it breaks instead of being cut
		else row.label->setMaxWidth(labelMaxWidth);
		row.label->setBackgroundColor(SDL_FColor{ 0.0f, 0.0f, 0.0f, 0.0f });
		row.label->setRasterScale(m_rasterScale);

		if (!row.info.detail.empty()) {
			row.detail = std::make_unique<TextTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
			row.detail->setText(row.info.detail)->setFont(m_fontPath, detailFontSize)->setTextColor(dimColor)->setMaxWidth(labelMaxWidth);
			row.detail->setBackgroundColor(SDL_FColor{ 0.0f, 0.0f, 0.0f, 0.0f });
			row.detail->setRasterScale(m_rasterScale);
		}

		if (!valueText.empty()) {
			row.value = std::make_unique<TextTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
			// Only a toggle that is off is dimmed. A cycle always shows a real choice.
			const bool dimValue = row.info.type == SettingsRowType::Toggle && !row.info.on && row.info.offText.empty(); // a named choice isn't "off"
			row.value->setText(valueText)->setFont(m_fontPath, m_fontSize)->setTextColor(dimValue ? dimColor : labelColor);
			row.value->setBackgroundColor(SDL_FColor{ 0.0f, 0.0f, 0.0f, 0.0f });
			row.value->setRasterScale(m_rasterScale);
		}

		m_rows.push_back(std::move(row));
	}

	// The height only depends on the row count, so the panel is the right size before anything is rasterized
	height = static_cast<float>(m_rows.size()) * rowHeight;

	// The selection starts on the first row that can be selected, or goes back to the row it was on
	for (int index = 0; index < static_cast<int>(m_rows.size()); ++index) {
		if (isSelectable(m_rows[index].info)) { m_selectedIndex = index; break; }
	}
	if (keepSelection && !previousId.empty()) {
		for (int index = 0; index < static_cast<int>(m_rows.size()); ++index) {
			if (m_rows[index].info.id == previousId && isSelectable(m_rows[index].info)) { m_selectedIndex = index; break; }
		}
	}

	applySelection();
	layout();
	return this;
}


bool SettingsTile::hasNoRoomOnRight(const Tile& anchor) const {
	return anchor.getX() + anchor.getWidth() + subMenuGap + width > Renderer::designWidth - screenMargin;
}


bool SettingsTile::wouldOpenLeftOf(const Tile& anchor) const {
	return hasNoRoomOnRight(anchor);
}


void SettingsTile::openBeside(const Tile& anchor, float rowTop) {
	m_opensLeftOfAnchor = hasNoRoomOnRight(anchor);

	const float panelX = m_opensLeftOfAnchor ? anchor.getX() - subMenuGap - width : anchor.getX() + anchor.getWidth() + subMenuGap;

	float panelY = std::min(rowTop, Renderer::designHeight - screenMargin - height);
	panelY = std::max(panelY, screenMargin);

	setPosition(panelX, panelY);
	layout();
}


void SettingsTile::moveSelection(int step) {
	if (m_rows.empty() || step == 0) return;

	const int direction = step > 0 ? 1 : -1;
	for (int index = m_selectedIndex + direction; index >= 0 && index < static_cast<int>(m_rows.size()); index += direction) {
		if (isSelectable(m_rows[index].info)) {
			m_selectedIndex = index;
			break;
		}
	}
	applySelection();
}


const SettingsRowInfo* SettingsTile::selectedRow() const {
	if (m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(m_rows.size())) return nullptr;
	if (!isSelectable(m_rows[m_selectedIndex].info)) return nullptr;
	return &m_rows[m_selectedIndex].info;
}


void SettingsTile::setSelectionVisible(bool visible) {
	m_selectionVisible = visible;
	applySelection();
}


void SettingsTile::applySelection() {
	for (int index = 0; index < static_cast<int>(m_rows.size()); ++index) {
		const bool selected = index == m_selectedIndex && isSelectable(m_rows[index].info);
		m_rows[index].highlight->setFocused(m_selectionVisible && selected);
	}
}


// Puts every row's tiles where they belong. The text is centered with its real height, so this runs again after build().
void SettingsTile::layout() {
	float rowY = y;

	for (Row& row : m_rows) {
		row.highlight->setPosition(x, rowY)->setSize(width, rowHeight);

		// The label and the smaller line under it are centered in the row as one block
		const float labelHeight = row.label->getHeight();
		const float detailHeight = row.detail ? row.detail->getHeight() : 0.0f;
		const float blockHeight = labelHeight + (row.detail ? detailGap + detailHeight : 0.0f);
		const float labelY = rowY + (rowHeight - blockHeight) / 2.0f;

		row.label->setPosition(x + labelLeft, labelY);
		if (row.detail) row.detail->setPosition(x + labelLeft, labelY + labelHeight + detailGap);

		// The value sits against the right edge
		if (row.value) row.value->setPosition(x + width - rightPadding - row.value->getWidth(), rowY + (rowHeight - row.value->getHeight()) / 2.0f);

		rowY += rowHeight;
	}
}


void SettingsTile::build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) {
	for (Row& row : m_rows) {
		row.label->build(gpuDevice, uploadCmd);
		if (row.detail) row.detail->build(gpuDevice, uploadCmd);
		if (row.value) row.value->build(gpuDevice, uploadCmd);
	}
	layout();
}


void SettingsTile::setRasterScale(float scale) {
	m_rasterScale = scale > 0.0f ? scale : 1.0f;
	for (Row& row : m_rows) {
		row.label->setRasterScale(m_rasterScale);
		if (row.detail) row.detail->setRasterScale(m_rasterScale);
		if (row.value) row.value->setRasterScale(m_rasterScale);
	}
}


// The panel fades as one piece, so its draw opacity goes down to everything inside it
void SettingsTile::update(float /*deltaSeconds*/) {
	for (Row& row : m_rows) {
		row.highlight->setDrawOpacity(drawOpacity);
		for (TextTile* text : { row.label.get(), row.detail.get(), row.value.get() }) {
			if (!text) continue;
			text->setDrawOpacity(drawOpacity);
			text->setOpacity(drawOpacity);
		}
	}
}


void SettingsTile::Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth, float designHeight) const {
	Tile::Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);

	for (const Row& row : m_rows) {
		// The previous text left the text pipeline bound, and the highlight and each text's background are plain rectangles
		SDL_BindGPUGraphicsPipeline(renderPass, m_rectanglePipeline);
		if (row.highlight->isFocused()) row.highlight->Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);

		for (const TextTile* text : { row.label.get(), row.detail.get(), row.value.get() }) {
			if (!text) continue;
			SDL_BindGPUGraphicsPipeline(renderPass, m_rectanglePipeline);
			text->Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);
		}
	}
}
