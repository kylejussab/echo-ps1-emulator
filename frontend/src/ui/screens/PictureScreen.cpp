#include "ui/screens/PictureScreen.h"
#include <algorithm>
#include <cmath>
#include "ui/layouts/Layout.h"
#include "ui/screens/TrophyScreenCommon.h"
#include "ui/tiles/IconTile.h"
#include "ui/tiles/TextTile.h"

using namespace layout;

namespace {

constexpr int titleFontSize = 40;
constexpr int labelFontSize = 28;
constexpr int smallFontSize = 20;

constexpr float titleLeft = 120.0f;
constexpr float titleCenterY = 96.0f;

// The test card is 4:3, like the picture it stands for
constexpr float previewLeft = 120.0f;
constexpr float previewTop = 190.0f;
constexpr float previewWidth = 880.0f;
constexpr float previewHeight = 660.0f;
constexpr float previewBorder = 2.0f;

// The rows: 120 from the right edge of the screen, level with the top of the card
constexpr float rowsLeft = 1100.0f;
constexpr float rowsTop = 190.0f;
constexpr float rowWidth = 700.0f;
constexpr float rowHeight = 112.0f;
constexpr float rowCornerRadius = 4.0f;
constexpr float rowPadding = 24.0f;      // inside a row, on the left and the right
constexpr float labelTop = 16.0f;        // from the top of a slider row
constexpr float trackTop = 72.0f;
constexpr float trackHeight = 6.0f;
constexpr float knobSize = 24.0f;
constexpr float tickWidth = 2.0f;
constexpr float tickHeight = 18.0f;

constexpr int sliderStep = 5;

const char* circleButtonPath = "icons/circlebutton.svg";
constexpr float backIconSize = 28.0f;
constexpr float backIconGap = 10.0f;
constexpr float backIconTop = 1020.0f - backIconSize; // the same place as on the sign-in screen

const SDL_FColor textWhite{ 1.0f, 1.0f, 1.0f, 1.0f };
const SDL_FColor textDim{ 0.65f, 0.65f, 0.65f, 1.0f };
const SDL_FColor trackColor{ 0.30f, 0.30f, 0.30f, 1.0f };
const SDL_FColor borderColor{ 0.30f, 0.30f, 0.30f, 1.0f };
const SDL_FColor clearColor{ 0.0f, 0.0f, 0.0f, 0.0f };

// "+25", "-10", "0"
std::string signedText(int value) {
	if (value > 0) return "+" + std::to_string(value);
	return std::to_string(value);
}

} // namespace


void PictureScreen::open(const PictureSettings& current, float rasterScale) {
	clear();
	m_rasterScale = rasterScale;
	m_settings = current;
	m_settings.clamp();
	m_selected = 0;

	m_preview.build();
	m_preview.setPicture(m_settings);

	m_previewFrame = std::make_unique<Tile>(previewLeft - previewBorder, previewTop - previewBorder, previewWidth + 2.0f * previewBorder, previewHeight + 2.0f * previewBorder, borderColor);
	m_previewFrame->setCornerRadius(4.0f)->setInteractable(false);

	m_title = trophyscreen::makeText(m_renderer, "Adjust picture", fontSemiBold, titleFontSize, m_rasterScale, false);

	addRow(Kind::Slider, "Brightness", &PictureSettings::brightness);
	addRow(Kind::Slider, "Contrast", &PictureSettings::contrast);
	addRow(Kind::Slider, "Saturation", &PictureSettings::saturation);
	addRow(Kind::Slider, "Gamma", &PictureSettings::gamma);
	addRow(Kind::Reset, "Reset picture", nullptr);

	m_backLabel = trophyscreen::makeText(m_renderer, "Back", fontSemiBold, smallFontSize, m_rasterScale, false);
	m_backIcon = std::make_unique<IconTile>(0.0f, 0.0f, m_renderer.textPipeline(), m_renderer.sampler());
	m_backIcon->setSvg(circleButtonPath)->setIconSize(backIconSize, backIconSize)->setKeepOriginalColors(true)->setBackgroundColor(clearColor)->setInteractable(false);

	buildTexts();
	applySelection();
}


void PictureScreen::clear() {
	// Textures can't be released while a frame that uses them is still on the GPU
	if (m_renderer.device() && (!m_rows.empty() || m_title)) SDL_WaitForGPUIdle(m_renderer.device());

	m_rows.clear();
	m_title.reset();
	m_previewFrame.reset();
	m_backLabel.reset();
	m_backIcon.reset();
	m_preview.release();
}


void PictureScreen::addRow(Kind kind, const char* label, int PictureSettings::* field) {
	Row row;
	row.kind = kind;
	row.field = field;

	row.highlight = std::make_unique<Tile>(0.0f, 0.0f, rowWidth, rowHeight, clearColor);
	row.highlight->setCornerRadius(rowCornerRadius);

	row.label = trophyscreen::makeText(m_renderer, label, fontRegular, labelFontSize, m_rasterScale, false);

	if (kind == Kind::Slider) {
		row.value = trophyscreen::makeText(m_renderer, signedText(m_settings.*field), fontRegular, labelFontSize, m_rasterScale, false);

		auto shape = [](float radius, SDL_FColor color) {
			std::unique_ptr<Tile> tile = std::make_unique<Tile>(0.0f, 0.0f, 1.0f, 1.0f, color);
			tile->setCornerRadius(radius)->setInteractable(false);
			return tile;
		};
		row.track = shape(trackHeight * 0.5f, trackColor);
		row.tick = shape(0.0f, textDim);
		row.fill = shape(trackHeight * 0.5f, textWhite);
		row.knob = shape(knobSize * 0.5f, textWhite);
	}

	m_rows.push_back(std::move(row));
}


std::vector<TextTile*> PictureScreen::texts() const {
	std::vector<TextTile*> result;
	if (m_title) result.push_back(m_title.get());
	for (const Row& row : m_rows) {
		result.push_back(row.label.get());
		if (row.value) result.push_back(row.value.get());
	}
	if (m_backLabel) result.push_back(m_backLabel.get());
	return result;
}


void PictureScreen::buildTexts() {
	m_renderer.uploadNow([this](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		for (TextTile* text : texts()) {
			text->setRasterScale(m_rasterScale);
			text->build(device, uploadCmd);
		}
		if (m_backIcon) {
			m_backIcon->setRasterScale(m_rasterScale);
			m_backIcon->build(device, uploadCmd);
		}
	});
	placeAll();
}


void PictureScreen::placeAll() {
	if (m_title) m_title->setPosition(titleLeft, titleCenterY - m_title->getHeight() * 0.5f);

	for (size_t index = 0; index < m_rows.size(); ++index) placeRow(m_rows[index], static_cast<int>(index));

	// The icon and the word end 120 from the right edge, as on the sign-in screen
	if (m_backLabel && m_backIcon) {
		const float left = Renderer::designWidth - 120.0f - m_backLabel->getWidth() - backIconGap - backIconSize;
		m_backIcon->setPosition(left, backIconTop);
		m_backLabel->setPosition(left + backIconSize + backIconGap, backIconTop + (backIconSize - m_backLabel->getHeight()) * 0.5f);
	}

	changed();
}


// Puts one row's tiles where they belong. The text is placed with its real height, so this runs again after the text is built.
void PictureScreen::placeRow(Row& row, int index) {
	const float top = rowsTop + static_cast<float>(index) * rowHeight;
	row.highlight->setPosition(rowsLeft, top)->setSize(rowWidth, rowHeight);

	if (row.kind == Kind::Reset) {
		row.label->setPosition(rowsLeft + rowPadding, top + (rowHeight - row.label->getHeight()) * 0.5f);
		return;
	}

	row.label->setPosition(rowsLeft + rowPadding, top + labelTop);
	row.value->setPosition(rowsLeft + rowWidth - rowPadding - row.value->getWidth(), top + labelTop);

	// The slider runs from -100 on the left to 100 on the right, so 0 is the middle, and the bar fills from there to the knob
	const float trackWidth = rowWidth - 2.0f * rowPadding;
	const float trackLeft = rowsLeft + rowPadding;
	const float trackY = top + trackTop;
	const float middle = trackLeft + trackWidth * 0.5f;
	const float fraction = static_cast<float>(m_settings.*row.field - PictureSettings::minimum) / static_cast<float>(PictureSettings::maximum - PictureSettings::minimum);
	const float knobCenter = trackLeft + fraction * trackWidth;

	row.track->setPosition(trackLeft, trackY)->setSize(trackWidth, trackHeight);
	row.tick->setPosition(middle - tickWidth * 0.5f, trackY + (trackHeight - tickHeight) * 0.5f)->setSize(tickWidth, tickHeight);
	row.fill->setPosition(std::min(middle, knobCenter), trackY)->setSize(std::abs(knobCenter - middle), trackHeight);
	row.knob->setPosition(knobCenter - knobSize * 0.5f, trackY + (trackHeight - knobSize) * 0.5f)->setSize(knobSize, knobSize);
}


void PictureScreen::applySelection() {
	for (size_t index = 0; index < m_rows.size(); ++index) m_rows[index].highlight->setFocused(static_cast<int>(index) == m_selected);
}


void PictureScreen::select(int index) {
	m_selected = std::clamp(index, 0, static_cast<int>(m_rows.size()) - 1);
	applySelection();
}


void PictureScreen::handleNav(NavInput nav) {
	if (m_rows.empty()) return;
	Row& row = m_rows[m_selected];

	switch (nav) {
	case NavInput::Up:
		select(m_selected - 1);
		break;

	case NavInput::Down:
		select(m_selected + 1);
		break;

	case NavInput::Left:
		adjust(row, -sliderStep);
		break;

	case NavInput::Right:
		adjust(row, sliderStep);
		break;

	case NavInput::Select:
		if (row.kind == Kind::Reset) resetAll();
		else setSliderValue(row, 0);
		break;

	default:
		break; // Back is App's
	}
}


void PictureScreen::adjust(Row& row, int delta) {
	if (row.kind != Kind::Slider) return;
	setSliderValue(row, m_settings.*row.field + delta);
}


void PictureScreen::setSliderValue(Row& row, int value) {
	value = std::clamp(value, PictureSettings::minimum, PictureSettings::maximum);
	if (m_settings.*row.field == value) return;

	m_settings.*row.field = value;
	refreshValueText(row);
	placeRow(row, static_cast<int>(&row - m_rows.data()));
	changed();
}


void PictureScreen::resetAll() {
	if (m_settings.isDefault()) return;

	m_settings = PictureSettings{};
	for (size_t index = 0; index < m_rows.size(); ++index) {
		Row& row = m_rows[index];
		if (row.kind != Kind::Slider) continue;
		refreshValueText(row);
		placeRow(row, static_cast<int>(index));
	}
	changed();
}


// The number is new text, so it is rasterized again (about as often as an arrow repeats)
void PictureScreen::refreshValueText(Row& row) {
	row.value->setText(signedText(m_settings.*row.field));
	m_renderer.uploadNow([this, &row](SDL_GPUDevice* device, SDL_GPUCommandBuffer* uploadCmd) {
		row.value->setRasterScale(m_rasterScale);
		row.value->build(device, uploadCmd);
	});
}


// What follows from the sliders: the test card, and the Reset row, which is dim while there is nothing to reset
void PictureScreen::changed() {
	m_preview.setPicture(m_settings);
	for (Row& row : m_rows) {
		if (row.kind == Kind::Reset) row.label->setTextColor(m_settings.isDefault() ? textDim : textWhite);
	}
}


void PictureScreen::draw(Renderer::Frame& frame) {
	if (!m_title) return;

	frame.draw(*m_previewFrame);
	frame.draw(m_preview, previewLeft, previewTop, previewWidth, previewHeight);
	frame.draw(*m_title);

	for (Row& row : m_rows) {
		if (row.highlight->isFocused()) frame.draw(*row.highlight);
		frame.draw(*row.label);

		if (row.kind != Kind::Slider) continue;
		frame.draw(*row.value);
		frame.draw(*row.track);
		frame.draw(*row.tick);
		if (row.fill->getWidth() >= 1.0f) frame.draw(*row.fill);
		frame.draw(*row.knob);
	}

	frame.draw(*m_backIcon);
	frame.draw(*m_backLabel);
}


void PictureScreen::setRasterScale(float rasterScale) {
	m_rasterScale = rasterScale;
	if (m_rows.empty()) return;
	buildTexts();
}
