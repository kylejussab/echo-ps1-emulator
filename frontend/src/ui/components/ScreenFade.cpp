#include "ui/components/ScreenFade.h"
#include <algorithm>


void ScreenFade::begin(std::function<void()> atBlack, float outSeconds, float inSeconds) {
	m_atBlack = std::move(atBlack);
	m_outSeconds = std::max(outSeconds, 0.001f); // never divide by zero
	m_inSeconds = std::max(inSeconds, 0.001f);
	m_phase = Phase::Out;
	m_seconds = 0.0f;
	m_overlay.setDrawOpacity(0.0f);
}


void ScreenFade::update(float deltaSeconds) {
	if (m_phase == Phase::None) return;

	m_seconds += deltaSeconds;

	if (m_phase == Phase::Out) {
		const float progress = std::min(m_seconds / m_outSeconds, 1.0f);
		m_overlay.setDrawOpacity(progress);

		if (progress >= 1.0f) {
			if (m_atBlack) m_atBlack();
			m_atBlack = nullptr;
			m_phase = Phase::In;
			m_seconds = 0.0f;
		}
	}
	else {
		const float progress = std::min(m_seconds / m_inSeconds, 1.0f);
		m_overlay.setDrawOpacity(1.0f - progress);
		if (progress >= 1.0f) m_phase = Phase::None;
	}
}


void ScreenFade::draw(Renderer::Frame& frame) {
	if (m_phase == Phase::None) return;

	// The black covers the whole window, bars included. The frame knows how big that is this frame.
	m_overlay.setPosition(0.0f, 0.0f)->setSize(frame.windowWidth(), frame.windowHeight());
	frame.drawInWindow(m_overlay);
}
