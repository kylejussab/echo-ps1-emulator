#include "achievements/GameTrophies.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <vector>
#include <sstream>
#include "achievements/Signature.h"

namespace {

// Tabs and newlines would break the file's lines, so they are written as \t and \n (and a backslash as \\)
std::string escape(const std::string& text) {
	std::string escaped;
	for (const char character : text) {
		switch (character) {
			case '\\': escaped += "\\\\"; break;
			case '\t': escaped += "\\t"; break;
			case '\n': escaped += "\\n"; break;
			case '\r': escaped += "\\r"; break;
			default: escaped += character; break;
		}
	}
	return escaped;
}


std::string unescape(const std::string& text) {
	std::string unescaped;
	for (size_t index = 0; index < text.size(); ++index) {
		if (text[index] != '\\' || index + 1 >= text.size()) {
			unescaped += text[index];
			continue;
		}

		++index;
		switch (text[index]) {
			case 't': unescaped += '\t'; break;
			case 'n': unescaped += '\n'; break;
			case 'r': unescaped += '\r'; break;
			default: unescaped += text[index]; break; // a backslash, or anything unknown
		}
	}
	return unescaped;
}


// A trophy's line holds eight fields: id, points, tier, earned time, badge url, title, description, rarity. Fields after the eighth are ignored, so later versions can add some.
// Files from before the rarity was kept have seven. Their trophies have no rarity until the next sync.
bool parseTrophy(const std::string& line, TrophyRecord& record) {
	std::vector<std::string> fields;
	size_t start = 0;
	while (true) {
		const size_t tab = line.find('\t', start);
		fields.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
		if (tab == std::string::npos) break;
		start = tab + 1;
	}
	if (fields.size() < 7) return false;

	record.id = static_cast<uint32_t>(std::strtoull(fields[0].c_str(), nullptr, 10));
	if (record.id == 0) return false;

	record.points = static_cast<uint32_t>(std::strtoull(fields[1].c_str(), nullptr, 10));

	const long long tierNumber = std::strtoll(fields[2].c_str(), nullptr, 10);
	record.tier = (tierNumber >= 0 && tierNumber <= static_cast<long long>(TrophyTier::Gold)) ? static_cast<TrophyTier>(tierNumber) : TrophyTier::Bronze;

	record.earnedTime = std::strtoll(fields[3].c_str(), nullptr, 10);
	record.badgeUrl = unescape(fields[4]);
	record.title = unescape(fields[5]);
	record.description = unescape(fields[6]);
	record.rarity = fields.size() > 7 ? std::strtof(fields[7].c_str(), nullptr) : -1.0f;
	return true;
}

constexpr char SIGNATURE_MARKER[] = "\nsignature=";


// What a file is signed for besides its text: the account folder and the game id from its path
std::string ownerOf(const std::filesystem::path& path) {
	return path.parent_path().filename().string() + "/" + path.stem().string() + "\n";
}

} // namespace


bool GameTrophies::setGame(const std::string& title, const std::string& imageUrl) {
	if (m_title == title && m_imageUrl == imageUrl) return false;

	m_title = title;
	m_imageUrl = imageUrl;
	return true;
}


bool GameTrophies::merge(const TrophyRecord& incoming) {
	auto found = m_trophies.find(incoming.id);
	if (found == m_trophies.end()) {
		m_trophies.emplace(incoming.id, incoming);
		return true;
	}

	TrophyRecord& existing = found->second;

	const bool wasEarned = existing.earnedTime != 0;
	const bool becomesEarned = !wasEarned && incoming.earnedTime != 0;

	// An earned trophy keeps its tier, so retuning the thresholds never changes what the player already has
	const TrophyTier tier = wasEarned ? existing.tier : incoming.tier;

	const bool changed = becomesEarned || existing.title != incoming.title || existing.description != incoming.description
		|| existing.points != incoming.points || existing.badgeUrl != incoming.badgeUrl || existing.tier != tier || std::abs(existing.rarity - incoming.rarity) > 0.005f; // saved with two decimals, so a smaller difference is only rounding
	if (!changed) return false;

	existing.title = incoming.title;
	existing.description = incoming.description;
	existing.points = incoming.points;
	existing.badgeUrl = incoming.badgeUrl;
	existing.rarity = incoming.rarity; // the unlock rate moves as more players earn it
	existing.tier = tier;
	if (becomesEarned) existing.earnedTime = incoming.earnedTime;
	return true;
}


bool GameTrophies::awardPlatinumIfComplete() {
	if (m_platinumEarnedTime != 0 || m_trophies.empty()) return false;

	// The platinum is dated by the trophy that completed the set
	int64_t latestEarnedTime = 0;
	for (const auto& entry : m_trophies) {
		if (entry.second.earnedTime == 0) return false;
		latestEarnedTime = std::max(latestEarnedTime, entry.second.earnedTime);
	}

	m_platinumEarnedTime = latestEarnedTime;
	return true;
}


TrophySummary GameTrophies::summary() const {
	TrophySummary summary;
	for (const auto& entry : m_trophies) {
		const TrophyRecord& trophy = entry.second;
		if (trophy.earnedTime == 0) continue;

		switch (trophy.tier) {
			case TrophyTier::Gold:   ++summary.gold; break;
			case TrophyTier::Silver: ++summary.silver; break;
			default:                 ++summary.bronze; break;
		}
	}

	// Echo's platinum is one more trophy on top of RetroAchievements' list
	summary.platinum = m_platinumEarnedTime != 0 ? 1 : 0;
	summary.earned = summary.gold + summary.silver + summary.bronze + summary.platinum;
	summary.total = static_cast<int>(m_trophies.size()) + 1;
	summary.percent = static_cast<int>(static_cast<int64_t>(summary.earned) * 100 / summary.total);
	return summary;
}


bool GameTrophies::load(const std::string& filePath) {
	std::ifstream file(filePath, std::ios::binary);
	if (!file) return false;

	std::ostringstream contents;
	contents << file.rdbuf();
	const std::string text = contents.str();

	*this = GameTrophies();

	// The last line signs everything before it. A file without a genuine signature was edited, or is from before files were signed, and counts as no file: the game's next sync makes a new one from the server.
	const size_t signatureStart = text.rfind(SIGNATURE_MARKER);
	if (signatureStart == std::string::npos) return false;

	const std::string body = text.substr(0, signatureStart + 1);
	std::string signatureText = text.substr(signatureStart + sizeof(SIGNATURE_MARKER) - 1);
	while (!signatureText.empty() && (signatureText.back() == '\n' || signatureText.back() == '\r')) signatureText.pop_back();

	if (signatureText != signature::hexOf(signature::of(ownerOf(std::filesystem::path(filePath)) + body))) return false;

	std::istringstream lines(body);
	std::string line;
	while (std::getline(lines, line)) {
		if (!line.empty() && line.back() == '\r') line.pop_back();

		const size_t separator = line.find('=');
		if (separator == std::string::npos || line[0] == '#') continue;

		const std::string key = line.substr(0, separator);
		const std::string value = line.substr(separator + 1);

		if (key == "game.title") {
			m_title = unescape(value);
		}
		else if (key == "game.imageUrl") {
			m_imageUrl = unescape(value);
		}
		else if (key == "platinum.earned") {
			m_platinumEarnedTime = std::strtoll(value.c_str(), nullptr, 10);
		}
		else if (key == "trophy") {
			TrophyRecord record;
			if (parseTrophy(value, record)) m_trophies[record.id] = record;
		}
	}
	return true;
}


std::string GameTrophies::serialize() const {
	std::ostringstream text;
	text << "# Echo trophies\n";
	text << "game.title=" << escape(m_title) << '\n';
	text << "game.imageUrl=" << escape(m_imageUrl) << '\n';
	text << "platinum.earned=" << m_platinumEarnedTime << '\n';

	for (const auto& entry : m_trophies) {
		const TrophyRecord& trophy = entry.second;
		char rarity[32];
		std::snprintf(rarity, sizeof(rarity), "%.2f", trophy.rarity);

		text << "trophy=" << trophy.id << '\t' << trophy.points << '\t' << static_cast<int>(trophy.tier) << '\t' << trophy.earnedTime << '\t'
			<< escape(trophy.badgeUrl) << '\t' << escape(trophy.title) << '\t' << escape(trophy.description) << '\t' << rarity << '\n';
	}
	return text.str();
}


bool GameTrophies::save(const std::string& filePath) const {
	const std::filesystem::path path(filePath);
	std::error_code error;
	std::filesystem::create_directories(path.parent_path(), error);

	const std::string body = serialize();

	// Written beside the real file and then moved over it, so a crash half way through can't leave a broken file behind
	const std::string temporaryPath = filePath + ".tmp";
	std::ofstream file(temporaryPath, std::ios::binary | std::ios::trunc);
	if (!file) return false;

	file << body << "signature=" << signature::hexOf(signature::of(ownerOf(path) + body)) << '\n';

	file.close();
	if (file.fail()) return false;

	std::filesystem::rename(temporaryPath, path, error);
	return !error;
}

