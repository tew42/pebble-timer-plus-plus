//! @file drawing.h
//! @brief Main drawing code
//!
//! @author Eric D. Phillips
//! @author Thomas Winkler (tew42)
//! @date August 29, 2015

#pragma once
#include <pebble.h>

//! Hop the selected digits, and stretch the focus box after them
//! Call after drawing_update(): a layout change sends any hop home.
//! @param upward True to hop up
void drawing_start_bounce_animation(bool upward);

//! Shake the digits and the focus box sideways once, for a press which was heard and refused
void drawing_start_shake_animation(void);

//! Shrink the focus layer while select is held, hinting at the reset the hold will perform
void drawing_start_reset_animation(void);

//! Return the focus layer to full size, once the hold has ended or performed its reset
void drawing_stop_reset_animation(void);

//! Get the progress ring's inner radius, the edge of the disc the digits sit on
//! main.c sizes the touch dead zone against it.
//! @return The radius in pixels, scaled for the display
int16_t drawing_ring_radius(void);

//! Render everything to the screen
void drawing_render(Layer *layer, GContext *ctx);

//! Recompute the layout and the progress ring
//! The ring snaps, so it moves only when the digits do.
void drawing_update(void);

//! Update the drawing state, animating the progress ring to its new position
//! For jumps the user caused; scheduled refreshes use drawing_update()
void drawing_update_animated(void);

//! Initialize the drawing state
//! @param layer The layer drawn on, laid out against and refreshed by the animations
void drawing_initialize(Layer *layer);

//! Cancel the running animations
void drawing_terminate(void);
