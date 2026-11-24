#pragma once

#include <limits>
#include "gfx/Renderer.h"
#include "input/ControllerInput.h"

// Something that opens on top of a screen and takes the controller while it is open: a menu, the control center.
//
// App keeps its overlays in one list, topmost first, so it never has to name them one by one: the controller goes to the first one that is
// open, every overlay is updated and drawn on every frame it is asked to (a closed one does nothing), and closeAllOverlays() clears the lot.
class Overlay {
public:
	virtual ~Overlay() = default;

	// Gives the controller to the overlay while it is open. Returns whether it took it: an open overlay takes everything.
	virtual bool handleNav(NavInput nav) = 0;

	// Closes the overlay, and whatever it opened. immediate skips a fade out, for the overlays that have one. Does nothing if it is closed.
	virtual void close(bool immediate) = 0;

	virtual void update(float deltaSeconds) = 0;
	virtual void draw(Renderer::Frame& frame) = 0;

	// Something of it is still moving. Must mirror update(): false once it is closed and gone.
	virtual bool isAnimating() const = 0;

	// Seconds until something that runs on a clock needs a frame. Infinity for an overlay with nothing like that.
	virtual float secondsUntilWake() const { return std::numeric_limits<float>::infinity(); }
};
