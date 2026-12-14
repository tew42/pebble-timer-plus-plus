//! @file animation.h
//! @brief Animated values on PropertyAnimation, one animation per value, named by its pointer
//!
//! @author Eric D. Phillips
//! @author Thomas Winkler (tew42)
//! @date September 1, 2015

#pragma once
#include <pebble.h>

//! Move a GRect to where it belongs, replacing whatever was moving it
//! @param duration In milliseconds
void animation_rect_start(GRect *target, GRect to, uint32_t duration, AnimationCurve curve);

//! Move an integer to a new value, replacing whatever was moving it
//! @param duration In milliseconds
void animation_int16_start(int16_t *target, int16_t to, uint32_t duration, AnimationCurve curve);

//! Send an integer out to `peak` and back to zero, as a single animation
void animation_int16_bounce(int16_t *target, int16_t peak, uint32_t out_ms, uint32_t back_ms,
                            uint32_t delay_ms);

//! Swing an integer out to `amplitude`, across to minus that and back to zero, as one animation
//! @param leg_ms The swing out and the swing back; the crossing takes twice that
void animation_int16_shake(int16_t *target, int16_t amplitude, uint32_t leg_ms);

//! Cancel whatever is animating a value, leaving it where it is
void animation_stop(void *target);

//! Cancel every animation this app started
void animation_stop_all(void);

//! Point the animations at the layer they mark dirty on every frame
void animation_initialize(Layer *layer);
