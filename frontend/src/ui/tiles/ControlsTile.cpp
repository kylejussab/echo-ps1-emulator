#include "ui/tiles/ControlsTile.h"
#include "gfx/Renderer.h"
#include "ui/layouts/Layout.h"
#include <algorithm>
#include <cctype>

namespace {

// Design units, from the mockup
constexpr float padding = 40.0f;
constexpr float panelHeight = 455.0f;
constexpr float cornerRadiusPanel = 4.0f; // the same as the menus
constexpr float screenMargin = 48.0f;
constexpr float anchorGap = 24.0f;

constexpr float artWidth = 480.0f;
constexpr float artHeight = 281.0f;
constexpr float artTop = 134.0f;
constexpr float artGap = 40.0f;           // between the button list and the drawing

constexpr int headingSize = 24;
constexpr int textSize = 16;
constexpr float controlsHeadingY = 63.0f; // centre lines
constexpr float modeHeadingY = 52.0f;
constexpr float pageRowY = 84.0f;
constexpr float firstLineY = 157.0f;
constexpr float linePitch = 40.0f;

constexpr int linesPerColumn = 7;
constexpr int minColumns = 2;             // the mockup's width, even for a short list
constexpr float minColumnWidth = 211.0f;
constexpr float columnGap = 24.0f;

constexpr float iconBox = 24.0f;
constexpr float iconGap = 8.0f;
constexpr float pagerGap = 16.0f;
constexpr float iconOpacity = 0.8f;

const SDL_FColor clear{ 0.0f, 0.0f, 0.0f, 0.0f };

// "cross" or "Cross Button" -> "crossbutton.svg". Empty if there is no icon for it.
std::string iconFileFor(std::string name) {
	std::string key;
	for (unsigned char c : name) {
		if (std::isalnum(c)) key += static_cast<char>(std::tolower(c));
	}

	const size_t button = key.find("button");
	if (button != std::string::npos && (key.substr(button) == "button" || key.substr(button) == "buttons")) key.erase(button);

	if (key == "dpadup" || key == "dpaddown" || key == "dpadleft" || key == "dpadright") key.erase(0, 4);
	if (key == "leftanalogstick") return "leftstickbutton.svg";
	if (key == "rightanalogstick") return "rightstickbutton.svg";

	if (key == "dpad") return "dpad.svg";
	if (key == "x") key = "cross";
	if (key == "leftstick") return "leftstickbutton.svg";
	if (key == "rightstick") return "rightstickbutton.svg";

	for (const char* known : { "cross", "circle", "square", "triangle", "l1", "l2", "l3", "r1", "r2", "r3",
	                           "start", "select", "up", "down", "left", "right" }) {
		if (key == known) return key + "button.svg";
	}
	return "";
}

// "L1 or R1 + Cross" -> { "L1", "/", "R1", "+", "Cross" }
std::vector<std::string> splitCombo(std::string text) {
	for (size_t position = text.find(" or "); position != std::string::npos; position = text.find(" or ", position)) {
		text.replace(position, 4, "/");
	}

	std::vector<std::string> tokens;
	size_t start = 0;
	while (start <= text.size()) {
		size_t end = text.find_first_of("+/", start);
		if (end == std::string::npos) end = text.size();

		const std::string piece = text.substr(start, end - start);
		const size_t first = piece.find_first_not_of(' ');
		if (first != std::string::npos) tokens.push_back(piece.substr(first, piece.find_last_not_of(' ') - first + 1));
		if (end < text.size()) tokens.push_back(text.substr(end, 1));
		start = end + 1;
	}
	return tokens;
}

} // namespace


ControlsTile::ControlsTile(SDL_GPUGraphicsPipeline* rectanglePipeline, SDL_GPUGraphicsPipeline* textPipeline, SDL_GPUSampler* sampler)
	: Tile(0.0f, 0.0f, 0.0f, panelHeight, layout::panelColor),
	  m_rectanglePipeline(rectanglePipeline), m_textPipeline(textPipeline), m_sampler(sampler) {
	setCornerRadius(cornerRadiusPanel);
	setFocused(true); // the outline: this panel has the controller
}


void ControlsTile::setModes(std::vector<ControlMode> modes) {
	m_modes = std::move(modes);
	m_page = 0;
}


std::unique_ptr<TextTile> ControlsTile::makeText(const std::string& text, int size, SDL_GPUDevice* device, SDL_GPUCommandBuffer* cmd) const {
	auto tile = std::make_unique<TextTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
	tile->setText(text)->setFont(layout::fontSemiBold, size);
	tile->setBackgroundColor(clear);
	tile->setRasterScale(m_rasterScale);
	tile->build(device, cmd);
	return tile;
}


std::unique_ptr<IconTile> ControlsTile::makeIcon(const std::string& file, float iconWidth, float iconHeight, SDL_GPUDevice* device, SDL_GPUCommandBuffer* cmd) const {
	auto tile = std::make_unique<IconTile>(0.0f, 0.0f, m_textPipeline, m_sampler);
	tile->setSvg("icons/controls/" + file)->setIconSize(iconWidth, iconHeight);
	tile->setBackgroundColor(clear);
	tile->setRasterScale(m_rasterScale);
	tile->build(device, cmd);
	return tile;
}


void ControlsTile::build(SDL_GPUDevice* gpuDevice, SDL_GPUCommandBuffer* uploadCmd) {
	m_shared.clear();
	m_pages.clear();

	auto add = [](Parts& parts, std::unique_ptr<Tile> tile, float dx, float dy) {
		parts.push_back({ std::move(tile), dx, dy });
	};
	auto addCentered = [&add](Parts& parts, std::unique_ptr<Tile> tile, float centerX, float centerY) {
		const float dx = centerX - tile->getWidth() / 2.0f;
		const float dy = centerY - tile->getHeight() / 2.0f;
		add(parts, std::move(tile), dx, dy);
	};
	auto addIcon = [&](Parts& parts, const std::string& file, float left, float centerY) {
		auto icon = makeIcon(file, iconBox, iconBox, gpuDevice, uploadCmd);
		icon->setDrawOpacity(iconOpacity);
		add(parts, std::move(icon), left, centerY - iconBox / 2.0f);
	};

	// Every mode is measured first, so the panel keeps one size while flipping between them
	int columns = minColumns;
	float columnWidth = minColumnWidth;

	struct Line { Parts parts; float width = 0.0f; };
	std::vector<std::vector<Line>> pageLines;

	for (const ControlMode& mode : m_modes) {
		std::vector<Line> lines;

		auto addLine = [&](const std::vector<std::string>& inputs, const std::string& label) {
			Line line;
			float x = 0.0f;

			auto addInline = [&](std::unique_ptr<TextTile> text) {
				const float w = text->getWidth();
				const float h = text->getHeight();
				add(line.parts, std::move(text), x, -h / 2.0f);
				x += w + iconGap;
			};

			for (size_t i = 0; i < inputs.size(); ++i) {

				const std::string file = iconFileFor(inputs[i]);
				if (file.empty()) addInline(makeText(inputs[i], textSize, gpuDevice, uploadCmd)); // no icon: spell it out
				else {
					addIcon(line.parts, file, x, 0.0f);
					x += iconBox + iconGap;
				}
			}
			addInline(makeText(label, textSize, gpuDevice, uploadCmd));

			line.width = x - iconGap;
			columnWidth = std::max(columnWidth, line.width);
			lines.push_back(std::move(line));
		};

		for (const ControlLine& button : mode.buttons) addLine({ button.input }, button.label);
		for (const ControlLine& combo : mode.combos) addLine(splitCombo(combo.input), combo.label);

		columns = std::max(columns, (static_cast<int>(lines.size()) + linesPerColumn - 1) / linesPerColumn);
		pageLines.push_back(std::move(lines));
	}

	const float listWidth = columns * columnWidth + (columns - 1) * columnGap;
	const float artLeft = padding + listWidth + artGap;
	width = artLeft + artWidth + padding;

	addCentered(m_shared, makeText("Controls", headingSize, gpuDevice, uploadCmd), artLeft + artWidth / 2.0f, controlsHeadingY);

	auto art = makeIcon("controls.svg", artWidth, artHeight, gpuDevice, uploadCmd);
	art->setKeepOriginalColors(true);
	add(m_shared, std::move(art), artLeft, artTop);

	const bool paged = m_modes.size() > 1;
	const float listCenter = padding + listWidth / 2.0f;

	for (size_t page = 0; page < m_modes.size(); ++page) {
		Parts parts;
		addCentered(parts, makeText(m_modes[page].name, headingSize, gpuDevice, uploadCmd), listCenter, paged ? modeHeadingY : controlsHeadingY);

		if (paged) {
			auto count = makeText(std::to_string(page + 1) + "/" + std::to_string(m_modes.size()), textSize, gpuDevice, uploadCmd);
			const float half = count->getWidth() / 2.0f;
			addCentered(parts, std::move(count), listCenter, pageRowY);
			addIcon(parts, "l1button.svg", listCenter - half - pagerGap - iconBox, pageRowY);
			addIcon(parts, "r1button.svg", listCenter + half + pagerGap, pageRowY);
		}

		for (size_t i = 0; i < pageLines[page].size(); ++i) {
			const float left = padding + (i / linesPerColumn) * (columnWidth + columnGap);
			const float centerY = firstLineY + (i % linesPerColumn) * linePitch;
			for (Part& part : pageLines[page][i].parts) add(parts, std::move(part.tile), left + part.dx, centerY + part.dy);
		}

		m_pages.push_back(std::move(parts));
	}

	layout();
}


void ControlsTile::openAbove(float centerX, float bottomY) {
	// A very wide panel has no valid range to clamp to, so the left margin wins
	const float maxX = std::max(screenMargin, Renderer::designWidth - screenMargin - width);
	setPosition(std::clamp(centerX - width / 2.0f, screenMargin, maxX), std::max(bottomY - anchorGap - height, screenMargin));
	layout();
}


void ControlsTile::changePage(int step) {
	const int count = static_cast<int>(m_pages.size());
	if (count > 1) m_page = (m_page + step + count) % count;
}


void ControlsTile::layout() {
	for (Part& part : m_shared) part.tile->setPosition(x + part.dx, y + part.dy);
	for (Parts& parts : m_pages) {
		for (Part& part : parts) part.tile->setPosition(x + part.dx, y + part.dy);
	}
}


void ControlsTile::Draw(SDL_GPUCommandBuffer* cmdBuffer, SDL_GPURenderPass* renderPass, float pixelsPerUnit, float designWidth, float designHeight) const {
	Tile::Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);

	auto drawParts = [&](const Parts& parts) {
		for (const Part& part : parts) {
			// Text and icons leave their own pipeline bound, and an icon draws a rectangle behind itself first
			SDL_BindGPUGraphicsPipeline(renderPass, m_rectanglePipeline);
			part.tile->Draw(cmdBuffer, renderPass, pixelsPerUnit, designWidth, designHeight);
		}
	};

	drawParts(m_shared);
	if (m_page < static_cast<int>(m_pages.size())) drawParts(m_pages[m_page]);
}
