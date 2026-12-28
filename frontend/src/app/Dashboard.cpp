#include "app/Dashboard.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <limits>
#include <optional>
#include "ui/layouts/Layout.h"

using namespace layout;

namespace {

constexpr float launchGrowSeconds = 0.45f;
constexpr float launchEndSize = Renderer::designHeight; // the tile ends up a square this big, centred

constexpr float launchFadeStartFraction = 0.4f; // how far through the grow the black fade begins (1.0 = only after it lands)

constexpr float trophyLandSeconds = 0.4f; // how long the selection has to stay on a game before its trophies are looked at

constexpr float ambientFadeSeconds = 0.3f;

float interpolate(float from, float to, float progress) { return from + (to - from) * progress; }

float easeInOutCubic(float progress) { return progress < 0.5f ? 4.0f * progress * progress * progress : 1.0f - std::pow(-2.0f * progress + 2.0f, 3.0f) / 2.0f; }

// The folder the game lives in: where disc 1's .cue is. Its art sits there too.
std::string gameFolderOfCue(const std::string& cuePath) {
	return std::filesystem::path(cuePath).parent_path().string();
}

std::string gameFolderOf(const GameInfo* game) {
	if (!game || game->discs.empty()) return std::string();
	return gameFolderOfCue(game->discs.front().discPath);
}

} // namespace


Dashboard::Dashboard(Renderer& renderer, const GameLibrary& library, const GameSession& session)
	: m_renderer(renderer), m_library(library), m_session(session) {}


void Dashboard::send(const Request& request) const {
	if (m_onRequest) m_onRequest(request);
}


void Dashboard::create(float rasterScale, std::function<std::vector<ControllerStatus>()> controllerStatusSource, std::function<std::optional<TrophySummary>(const std::string&)> trophySummarySource) {
 	m_rasterScale = rasterScale;
	m_trophySummarySource = std::move(trophySummarySource);

	m_background = std::make_unique<GameBackground>(m_renderer.device(), m_renderer.rectanglePipeline(), m_renderer.imagePipeline(), m_renderer.textPipeline(), m_renderer.sampler());
	m_ambient = std::make_unique<AmbientBackground>(m_renderer.device(), m_renderer.rectanglePipeline(), m_renderer.imagePipeline(), m_renderer.sampler());
	m_background->setCreditFont(fontItalic, 20);
	m_background->setRasterScale(m_rasterScale);

	m_focus.setComponent(FocusManager::RowCollection, &m_collectionGrid);
	m_focus.setComponent(FocusManager::RowGames, &m_recentlyPlayedRow);

	rebuildLibrary();

	m_navBar.build(m_rasterScale);
	m_focus.addTile(FocusManager::RowNav, m_navBar.recentlyPlayedTab());
	m_focus.addTile(FocusManager::RowNav, m_navBar.collectionTab());
	m_focus.addTile(FocusManager::RowNav, m_navBar.settingsIcon());
	m_focus.addTile(FocusManager::RowNav, m_navBar.trophiesIcon());

	// Moving up out of a tab's content lands on that tab, whichever tile was selected
	m_focus.setLeaveTarget(FocusManager::RowGames, m_navBar.recentlyPlayedTab());
	m_focus.setLeaveTarget(FocusManager::RowCollection, m_navBar.collectionTab());

	m_widgetRow.build(m_rasterScale, std::move(controllerStatusSource));
	m_focus.addTile(FocusManager::RowWidgets, m_widgetRow.trophiesTile());

	applyTabVisibility();

	// Start on the games row, or on the nav row when there are no games to focus
	m_focus.focusRow(m_recentlyPlayedRow.empty() ? FocusManager::RowNav : FocusManager::RowGames, false);
}


void Dashboard::release() {
	m_navBar.clear();
	m_widgetRow.clear();
	m_collectionGrid.clear();
	m_recentlyPlayedRow.clear();
	m_emptyState.clear();
	m_ambient.reset();
	m_background.reset();
}


void Dashboard::rebuildLibrary() {
	m_recentlyPlayedRow.build(m_library, m_rasterScale);
	m_collectionGrid.build(m_library, m_rasterScale);
	m_emptyState.build(m_library, m_rasterScale);

	m_trophiesStale = true;
	applyTabVisibility();
}


void Dashboard::rebuildRecentlyPlayed() {
	m_recentlyPlayedRow.build(m_library, m_rasterScale);
}


void Dashboard::setTimePlayedSeconds(const std::string& gameId, int64_t seconds) {
	m_recentlyPlayedRow.setTimePlayedSeconds(gameId, seconds);
	m_collectionGrid.setTimePlayedSeconds(gameId, seconds);
}


void Dashboard::setRasterScale(float scale) {
	m_rasterScale = scale;

	m_navBar.setRasterScale(m_rasterScale);
	m_widgetRow.setRasterScale(m_rasterScale);
	m_collectionGrid.setRasterScale(m_rasterScale);
	m_recentlyPlayedRow.setRasterScale(m_rasterScale);
	m_emptyState.setRasterScale(m_rasterScale);
	m_background->setRasterScale(m_rasterScale);
}


void Dashboard::landOnGame() {
	// The first tile of Recently Played is the game that was just played
	setActiveTab(Tab::RecentlyPlayed);
	m_recentlyPlayedRow.jumpToFirst();
	m_focus.focusRow(FocusManager::RowGames, false);
}


void Dashboard::setActiveTab(Tab tab) {
	if (!m_tabs.setActive(tab)) return;

	m_navBar.setActiveTab(tab);

	// Each row belongs to one tab
	const bool recent = (tab == Tab::RecentlyPlayed);
	m_focus.setRowEnabled(FocusManager::RowCollection, !recent);
	m_focus.setRowEnabled(FocusManager::RowGames, recent);
	m_focus.setRowEnabled(FocusManager::RowWidgets, recent && m_trophyWidgetShown);

	applyTabVisibility();
}


void Dashboard::applyTabVisibility() {
	const float recentOpacity = m_tabs.opacity(Tab::RecentlyPlayed);

	m_recentlyPlayedRow.setOpacity(recentOpacity);
	m_collectionGrid.setOpacity(m_tabs.opacity(Tab::Collection));

	// The widgets sit with the Recently Played tab
	m_widgetRow.setOpacity(recentOpacity);

	m_background->setOpacity(recentOpacity);
}


void Dashboard::handleNav(NavInput nav) {
	// Circle on the settings or trophies icon goes back to the games of the tab that is showing. Circle on a game in the collection grid goes up to the Collection tab.
	if (nav == NavInput::Back) {
		const Tile* focused = m_focus.focusedTile();
		const bool onIcon = focused && (focused == m_navBar.settingsIcon() || focused == m_navBar.trophiesIcon() || focused == m_widgetRow.trophiesTile());
		if (onIcon) m_focus.focusRow(m_tabs.isActive(Tab::RecentlyPlayed) ? FocusManager::RowGames : FocusManager::RowCollection);
		if (m_focus.currentRow() == FocusManager::RowCollection) m_focus.focusTile(m_navBar.collectionTab());
		return;
	}

	if (nav == NavInput::Options) {
		GameTile* tile = nullptr;
		if (m_focus.currentRow() == FocusManager::RowGames) tile = m_recentlyPlayedRow.selectedTile();
		else if (m_focus.currentRow() == FocusManager::RowCollection) tile = m_collectionGrid.selectedTile();

		if (tile) {
			Request request;
			request.type = Request::Type::OpenOptions;
			request.tile = tile;
			send(request);
		}
		return;
	}

	// X on a tab selects it. Moving onto it only highlights it.
	if (nav == NavInput::Select) {
		if (const std::optional<Tab> tab = m_navBar.tabOf(m_focus.focusedTile())) {
			setActiveTab(*tab);
			return;
		}
	}

	// X on the settings icon opens the settings menu, beside the icon
	if (nav == NavInput::Select) {
		const Tile* focused = m_focus.focusedTile();
		if (focused && focused == m_navBar.settingsIcon()) {
			Request request;
			request.type = Request::Type::OpenSettings;
			request.anchor = focused;
			send(request);
			return;
		}
	}

	// X on either trophy icon opens the trophy screen
	if (nav == NavInput::Select) {
		const Tile* focused = m_focus.focusedTile();
		if (focused && (focused == m_navBar.trophiesIcon() || focused == m_widgetRow.trophiesTile())) {
			Request request;
			request.type = Request::Type::OpenTrophies;
			// The widget goes to the game it is showing. The nav bar's icon goes to the list.
			if (focused == m_widgetRow.trophiesTile()) request.gameId = m_trophyWidgetGameId;
			send(request);
			return;
		}
	}

	// X on a game starts it (or, if it's the game that's idling, goes back to it). Everywhere else Select behaves as before.
	if (nav == NavInput::Select) {
		const GameInfo* game = nullptr;
		GameTile* tile = nullptr;
		if (m_focus.currentRow() == FocusManager::RowGames) {
			game = m_recentlyPlayedRow.selectedGame();
			tile = m_recentlyPlayedRow.selectedTile();
		}
		else if (m_focus.currentRow() == FocusManager::RowCollection) {
			game = m_collectionGrid.selectedGame();
			tile = m_collectionGrid.selectedTile();
		}

		// Disc 1 for now. Picking a disc for multi-disc games comes later.
		if (game && !game->discs.empty()) {
			const std::string& cuePath = game->discs.front().discPath;

			if (!m_session.isLoaded()) {
				beginLaunch(cuePath, tile);
			}
			else if (game->id == m_session.gameId()) {
				Request request;
				request.type = Request::Type::ResumeGame;
				send(request);
			}
			else {
				// One game at a time, so the loaded one has to close first. App asks the player.
				Request request;
				request.type = Request::Type::ReplaceGame;
				request.gameId = game->id;
				send(request);
			}
			return;
		}
	}

	if (nav == NavInput::Search) m_focus.focusTile(m_navBar.settingsIcon());
	else m_focus.navigate(nav);
}


void Dashboard::beginLaunch(const std::string& cuePath, GameTile* tile) {
	m_launchTile = tile;
	m_launchCuePath = cuePath;
	m_launchSeconds = 0.0f;
	m_launchFadeRequested = false;
	m_launchStartRect = SDL_FRect{ tile->getX(), tile->getY(), tile->getWidth(), tile->getHeight() };
	m_launchWasClipped = tile->isClippedToContent();
	m_launchStartCornerRadius = tile->getCornerRadius();
	m_launchWasFocused = tile->isFocused();
	tile->setFocused(false); // no focus border while it grows
	m_launchDim.setDrawOpacity(0.0f);

	tile->setDriven(true);
	tile->setClippedToContent(false); // the grid cuts tiles off above the navigation, and a growing tile must not be cut
}


GameTile* Dashboard::selectedTileOf(const std::string& gameId) {
	GameTile* tile = nullptr;
	if (m_focus.currentRow() == FocusManager::RowGames) tile = m_recentlyPlayedRow.selectedTile();
	else if (m_focus.currentRow() == FocusManager::RowCollection) tile = m_collectionGrid.selectedTile();

	return (tile && tile->getInfo().id == gameId) ? tile : nullptr;
}


void Dashboard::updateLaunch(float deltaSeconds) {
	if (!isLaunching()) return;

	m_launchSeconds = std::min(m_launchSeconds + deltaSeconds, launchGrowSeconds);
	const float progress = easeInOutCubic(m_launchSeconds / launchGrowSeconds);

	const float endX = (Renderer::designWidth - launchEndSize) * 0.5f;
	const float endY = (Renderer::designHeight - launchEndSize) * 0.5f;
	m_launchTile->placeAt(interpolate(m_launchStartRect.x, endX, progress),
	                      interpolate(m_launchStartRect.y, endY, progress),
	                      interpolate(m_launchStartRect.w, launchEndSize, progress),
	                      interpolate(m_launchStartRect.h, launchEndSize, progress));

	m_launchTile->setCornerRadius(interpolate(m_launchStartCornerRadius, 0.0f, progress));

	// Everything else on the dashboard melts into the background while the tile grows
	m_launchDim.setDrawOpacity(progress);

	// The title is gone by the time the tile is halfway grown
	m_launchTile->setLaunchLabelScale(1.0f - std::min(1.0f, progress * 2.0f));

	// Normally the tile only has to grow part of the way before the black fade starts. When the tile is held over a starting game
	// (fast boot), the request goes out once it has fully landed instead.
	const float requestAtSeconds = m_holdLaunch ? launchGrowSeconds : launchGrowSeconds * launchFadeStartFraction;

	// App starts the game (and the fade, if there is one). It is told once.
	if (!m_launchFadeRequested && m_launchSeconds >= requestAtSeconds) {
		m_launchFadeRequested = true;

		Request request;
		request.type = Request::Type::StartGame;
		request.holdSplash = m_holdLaunch;
		request.tile = m_launchTile;
		request.cuePath = m_launchCuePath;
		request.gameId = m_launchTile->getInfo().id;
		request.gameName = m_launchTile->getGameName();
		for (const auto& disc : m_launchTile->getInfo().discs) request.discCuePaths.push_back(disc.discPath);
		send(request);
	}
}


void Dashboard::finishLaunch() {
	if (!m_launchTile) return;

	// The screen is black, so the tile can go back where it belongs and the console can take its time starting
	m_launchTile->setDriven(false);
	m_launchTile->snapToTarget();
	m_launchTile->setCornerRadius(m_launchStartCornerRadius);
	m_launchTile->setFocused(m_launchWasFocused);
	m_launchTile->setClippedToContent(m_launchWasClipped);
	m_launchTile->setLaunchLabelScale(1.0f); // the title is back when the dashboard is
	m_launchTile = nullptr;
	m_launchDim.setDrawOpacity(0.0f);
}


void Dashboard::update(float deltaSeconds) {
	updateLaunch(deltaSeconds);

	m_tabs.update(deltaSeconds);
	applyTabVisibility();

	const GameInfo* featuredGame = m_recentlyPlayedRow.selectedGame();
	m_background->setGame(featuredGame ? featuredGame->id : std::string(), gameFolderOf(featuredGame));
	// The background and the launch dim layer cover the whole window, bars included
	const SDL_FPoint windowSize = m_renderer.windowSizeInDesignUnits();
	m_background->setWindowSize(windowSize.x, windowSize.y);
	m_launchDim.setPosition(0.0f, 0.0f)->setSize(windowSize.x, windowSize.y);
	m_background->update(deltaSeconds);
	const float ambientTarget = m_background->wantsAmbient() ? 1.0f : 0.0f;
	const float ambientStep = deltaSeconds / ambientFadeSeconds;
	m_ambientAmount = ambientTarget > m_ambientAmount ? std::min(m_ambientAmount + ambientStep, ambientTarget) : std::max(m_ambientAmount - ambientStep, ambientTarget);

	// Always there on the Collection tab; on Recently Played only as far as the game's own background leaves room
	const float recentOpacity = m_tabs.opacity(Tab::RecentlyPlayed);
	m_ambient->setVisibility((1.0f - recentOpacity) + recentOpacity * m_ambientAmount);
	m_ambient->setWindowSize(windowSize.x, windowSize.y);
	m_ambient->update(deltaSeconds);


	// The trophy widget follows the featured game
	updateTrophyWidget(featuredGame);

	m_navBar.update(deltaSeconds);
	m_widgetRow.update(deltaSeconds);

	m_collectionGrid.update(deltaSeconds);

	// The featured game is suspended when it is the loaded game and the console is paused behind the dashboard
	const bool isFeaturedGameSuspended = m_session.isLoaded() && featuredGame && featuredGame->id == m_session.gameId();
	m_recentlyPlayedRow.setSuspended(isFeaturedGameSuspended);

	m_recentlyPlayedRow.update(deltaSeconds);
	m_emptyState.update(deltaSeconds);
}


void Dashboard::draw(Renderer::Frame& frame) {
	frame.drawInWindow(*m_ambient);
	frame.drawInWindow(*m_background);
	m_navBar.draw(frame);
	m_widgetRow.draw(frame);
	m_collectionGrid.draw(frame);
	m_recentlyPlayedRow.draw(frame);
	m_emptyState.draw(frame);
}


void Dashboard::drawLaunch(Renderer::Frame& frame) {
	if (!isLaunching()) return;

	frame.drawInWindow(m_launchDim);
	frame.draw(*m_launchTile); // on top of the dim layer, so it isn't dimmed itself
}


// The empty-state text never animates, so it isn't asked
const char* Dashboard::animatingComponent() const {
	if (isLaunching()) return "launch animation";
	if (m_tabs.isAnimating()) return "tab fade";
	if (m_background && m_background->isAnimating()) return "background";
	if (m_navBar.isAnimating()) return "nav bar";
	if (m_widgetRow.isAnimating()) return "widgets";
	if (m_collectionGrid.isAnimating()) return "collection grid";
	if (m_recentlyPlayedRow.isAnimating()) return "recently played row";

	return nullptr;
}


void Dashboard::snapBackgroundTo(const std::string& gameId, const std::string& cuePath) {
	if (m_background) m_background->snapTo(gameId, gameFolderOfCue(cuePath));
}


// The trophy widget only reacts once the selection has stayed on a game for a moment. A game that has a list shows its numbers (sliding in
// first, if the widget was hidden); one that hasn't slides the widget away. Selecting past games in between changes nothing.
void Dashboard::updateTrophyWidget(const GameInfo* featuredGame) {
	const std::string gameId = featuredGame ? featuredGame->id : std::string();
	const Uint64 now = SDL_GetTicksNS();

	if (m_trophyEvaluated && gameId != m_trophyLandingId) {
		m_trophyLandingId = gameId;
		m_trophyLandAtNs = now + static_cast<Uint64>(trophyLandSeconds * static_cast<float>(SDL_NS_PER_SECOND));
		m_trophyWaiting = true;
	}

	// The first look is at once and doesn't animate. After that a look is due when the selection has landed, or, with the selection
	// where it was, when the files may have changed (see refreshTrophies()).
	const bool first = !m_trophyEvaluated;
	bool look = first;
	if (m_trophyWaiting) look = look || now >= m_trophyLandAtNs;
	else look = look || m_trophiesStale;
	if (!look) return;

	m_trophyEvaluated = true;
	m_trophiesStale = false;
	m_trophyWaiting = false;
	m_trophyLandingId = gameId;
	m_trophyWidgetGameId = gameId;

	std::optional<TrophySummary> summary;
	if (!gameId.empty() && m_trophySummarySource) summary = m_trophySummarySource(gameId);
	const bool hasList = summary.has_value();

	// A game without a list keeps the old numbers while the widget slides away, rather than flashing zeros
	if (hasList) m_widgetRow.setTrophySummary(*summary);

	// A hidden widget can't hold the focus, and nothing can move onto it
	if (!hasList && m_focus.focusedTile() == m_widgetRow.trophiesTile()) m_focus.focusRow(FocusManager::RowGames);
	m_trophyWidgetShown = hasList;
	m_focus.setRowEnabled(FocusManager::RowWidgets, hasList && m_tabs.isActive(Tab::RecentlyPlayed));

	m_widgetRow.setTrophyShown(hasList, !first);
}


// The widgets refresh themselves on a clock, and so does the wait for the selection to land on a game
float Dashboard::secondsUntilWake() const {
	float wake = m_widgetRow.secondsUntilWake();
	wake = std::min(wake, m_ambient->secondsUntilWake());

	if (m_trophyWaiting) {
		const Uint64 now = SDL_GetTicksNS();
		const float remaining = m_trophyLandAtNs > now ? static_cast<float>(m_trophyLandAtNs - now) / static_cast<float>(SDL_NS_PER_SECOND) : 0.0f;
		wake = std::min(wake, remaining);
	}
	return wake;
}


void Dashboard::updateAmbient(float deltaSeconds) {
	const SDL_FPoint windowSize = m_renderer.windowSizeInDesignUnits();
	m_ambient->setVisibility(1.0f);
	m_ambient->setWindowSize(windowSize.x, windowSize.y);
	m_ambient->update(deltaSeconds);
}

void Dashboard::drawAmbient(Renderer::Frame& frame) {
	frame.drawInWindow(*m_ambient);
}

float Dashboard::ambientSecondsUntilWake() const {
	return m_ambient ? m_ambient->secondsUntilWake() : std::numeric_limits<float>::infinity();
}