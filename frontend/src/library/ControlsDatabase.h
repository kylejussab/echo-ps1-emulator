#pragma once

#include <string>
#include <vector>

// One line of the control guide
struct ControlLine {
	std::string input; // a button key ("cross", "left_stick"), or a combo as written ("L2 + R2")
	std::string label; // what it does
};

// One control scheme of a game, like "In Car" or "On Foot"
struct ControlMode {
	std::string name;
	std::vector<ControlLine> buttons; // in the order they are listed. Buttons that do nothing are left out.
	std::vector<ControlLine> combos;
};

// Reads one layout from controls.db, where each line is: id|{json}
// Returns an empty list if the id is empty, the file or line is missing, or the JSON is broken.
std::vector<ControlMode> loadControls(const std::string& path, const std::string& id);
