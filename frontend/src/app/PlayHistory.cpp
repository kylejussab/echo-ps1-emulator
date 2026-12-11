#include "app/PlayHistory.h"
#include <optional>
#include <SDL3/SDL.h>

void PlayHistory::apply() {
	for (const std::string& id : m_library.allGames()) {
		if (const std::optional<int64_t> lastPlayed = m_userData.lastPlayed(id)) m_library.setLastPlayed(id, *lastPlayed);
		m_library.setTimePlayedSeconds(id, m_userData.timePlayedSeconds(id));
		m_library.setRetroAchievementsId(id, m_userData.retroAchievementsGameId(id));
	}
}


void PlayHistory::recordPlayed(const std::string& gameId) {
	SDL_Time now = 0;
	SDL_GetCurrentTime(&now); // nanoseconds since 1970
	const int64_t timestamp = now / SDL_NS_PER_SECOND;

	m_userData.setLastPlayed(gameId, timestamp);
	m_userData.save(); // right away, so a crash during the game doesn't lose it

	m_library.setLastPlayed(gameId, timestamp);
	if (m_onLastPlayed) m_onLastPlayed(gameId);
}


void PlayHistory::addPlayTime(const std::string& gameId, int64_t seconds) {
	const int64_t total = m_userData.addTimePlayedSeconds(gameId, seconds);
	m_userData.save();

	m_library.setTimePlayedSeconds(gameId, total);
	if (m_onPlayTime) m_onPlayTime(gameId, total);
}

void PlayHistory::setRetroAchievementsGameId(const std::string& gameId, uint32_t retroAchievementsId) {
	m_library.setRetroAchievementsId(gameId, retroAchievementsId); // the trophy screen finds the game through this, whether or not the saved link changed

	if (m_userData.retroAchievementsGameId(gameId) == retroAchievementsId) return;

	m_userData.setRetroAchievementsGameId(gameId, retroAchievementsId);
	m_userData.save();
}

void PlayHistory::setFavorite(const std::string& gameId, bool favorite) {
	if (m_userData.isFavorite(gameId) == favorite) return;

	m_userData.setFavorite(gameId, favorite);
	m_userData.save();
}