#pragma once

#include <algorithm>
#include <cmath>

// How a list of tall rows moves when it is longer than the screen: five rows are on screen, and it works out what the selection does when it
// is moved and how the list follows. Shared by the trophy screens, so they behave the same.
//
// Going down, the selection moves to the 4th row and stays there while the list scrolls under it. Going up, it moves to the 2nd row and stays
// there. So there is always a row to see coming in the direction of travel. The list only stops scrolling at its ends: the first rows have
// nothing above them and the last row has nothing beneath it, so there the selection goes on to the 1st or the 5th row.
// A change of direction doesn't move the list until the selection reaches the row next to the edge it is now heading for.
//
// It knows nothing about tiles. The screen turns scroll() and selectorPosition() into positions.
class RowScroller {
public:
	static constexpr int scrollMarginRows = 1; // rows kept in view beyond the selection, in the direction of travel

	// rowPitch: from one row's top to the next row's top (the row and the gap after it). rowHeight: the row itself, without the gap.
	// visibleHeight: the room the list has, from the first row's top down to the lowest point a row may reach.
	void reset(int rowCount, float rowPitch, float rowHeight, float visibleHeight) {
		m_count = rowCount;
		m_rowPitch = rowPitch;

		const float gap = rowPitch - rowHeight;
		m_visibleRows = std::max(1, static_cast<int>(std::floor((visibleHeight + gap) / rowPitch))); // n rows take n * pitch - gap
		m_maxScroll = std::max(0.0f, static_cast<float>(rowCount) * rowPitch - gap - visibleHeight); // the last row's bottom lands on the limit

		m_selected = 0;
		m_topRow = 0;
		m_scroll = m_scrollTarget = 0.0f;
		m_selectorPosition = 0.0f;
	}

	// Stops at the ends
	void move(int step) {
		if (m_count == 0) return;

		const int next = std::clamp(m_selected + step, 0, m_count - 1);
		if (next == m_selected) return;
		m_selected = next;

		const int lastVisible = m_visibleRows - 1;
		if (step > 0 && m_selected - m_topRow > lastVisible - scrollMarginRows) m_topRow = m_selected - (lastVisible - scrollMarginRows);
		else if (step < 0 && m_selected - m_topRow < scrollMarginRows) m_topRow = m_selected - scrollMarginRows;

		m_topRow = std::clamp(m_topRow, 0, std::max(0, m_count - m_visibleRows));
		m_scrollTarget = std::min(static_cast<float>(m_topRow) * m_rowPitch, m_maxScroll);
	}

	// The scroll and the selection outline ease with the same curve, so the outline stays on its row while the list moves
	void update(float deltaSeconds) {
		const float blend = 1.0f - std::exp(-easeSpeed * deltaSeconds);

		m_scroll += (m_scrollTarget - m_scroll) * blend;
		if (std::abs(m_scrollTarget - m_scroll) < 0.5f) m_scroll = m_scrollTarget;

		const float selectedRow = static_cast<float>(m_selected);
		m_selectorPosition += (selectedRow - m_selectorPosition) * blend;
		if (std::abs(selectedRow - m_selectorPosition) < 0.002f) m_selectorPosition = selectedRow;
	}

	bool isAnimating() const { return m_scroll != m_scrollTarget || m_selectorPosition != static_cast<float>(m_selected); }

	int selected() const { return m_selected; }
	int rowCount() const { return m_count; }
	int visibleRows() const { return m_visibleRows; }

	// How far the list has moved up, in design units
	float scroll() const { return m_scroll; }

	// The selection outline's row, as a number that is between two rows while it eases
	float selectorPosition() const { return m_selectorPosition; }

private:
	static constexpr float easeSpeed = 20.0f; // 1/seconds, the same snappiness the game tiles have

	int m_count = 0;
	float m_rowPitch = 1.0f;
	int m_visibleRows = 1;
	float m_maxScroll = 0.0f;
	int m_selected = 0;
	int m_topRow = 0;
	float m_scroll = 0.0f;
	float m_scrollTarget = 0.0f;
	float m_selectorPosition = 0.0f;
};
