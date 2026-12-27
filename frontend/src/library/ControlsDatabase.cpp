#include "library/ControlsDatabase.h"
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>

namespace {

// ordered_json keeps the modes in the order they are written, instead of sorting them by name
using Json = nlohmann::ordered_json;

// The order the guide lists them in
const char* const buttonOrder[] = {
	"dpad", "left_stick", "right_stick", "cross", "circle", "square", "triangle",
	"l1", "l2", "l3", "r1", "r2", "r3", "start", "select",
};

std::string stringAt(const Json& object, const char* key) {
	if (!object.is_object()) return "";
	const auto it = object.find(key);
	return (it != object.end() && it->is_string()) ? it->get<std::string>() : "";
}

std::vector<ControlMode> parseModes(const Json& root) {
	std::vector<ControlMode> modes;
	if (!root.is_object() || !root.contains("modes") || !root["modes"].is_object()) return modes;

	for (const auto& item : root["modes"].items()) {
		if (!item.value().is_object()) continue;

		ControlMode mode;
		mode.name = item.key();

		for (const char* key : buttonOrder) {
			const auto it = item.value().find(key);
			if (it == item.value().end()) continue;

			const std::string label = stringAt(*it, "label"); // empty for null
			if (!label.empty()) mode.buttons.push_back({ key, label });
		}

		const auto combos = root.find("combos");
		if (combos != root.end() && combos->is_object() && combos->contains(mode.name)) {
			for (const Json& combo : (*combos)[mode.name]) {
				const std::string input = stringAt(combo, "input");
				std::string label = stringAt(combo, "label");
				if (label.empty()) label = stringAt(combo, "detail");
				if (!input.empty() && !label.empty()) mode.combos.push_back({ input, label });
			}
		}

		if (!mode.buttons.empty() || !mode.combos.empty()) modes.push_back(std::move(mode));
	}
	return modes;
}

} // namespace

std::vector<ControlMode> loadControls(const std::string& path, const std::string& id) {
	if (id.empty()) return {};

	std::ifstream file(path);
	const std::string prefix = id + "|";

	std::string line;
	while (std::getline(file, line)) {
		if (line.rfind(prefix, 0) != 0) continue;

		const Json root = Json::parse(line.substr(prefix.size()), nullptr, false); // no exceptions
		if (root.is_discarded()) {
			std::cout << "Broken JSON in controls database for: " << id << std::endl;
			return {};
		}
		return parseModes(root);
	}
	return {};
}
