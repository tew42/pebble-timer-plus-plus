//! @file main.h
//! @brief Main logic for Timer++
//!
//! Contains the higher level logic code
//!
//! @author Eric D. Phillips
//! @date August 27, 2015
//! @bugs No known bugs

#pragma once
#include <pebble.h>

#define BUTTON_HOLD_RESET_MS 750

//! Whether this build carries the touch controls at all, to save code size where there is no touch
//! Must agree with TOUCH_PLATFORMS in wscript, which drops rotary_kit.c from other builds.
#ifdef PBL_TOUCH
#define APP_TOUCH_CONTROLS 1
#else
#define APP_TOUCH_CONTROLS 0
#endif

// Which field the buttons are pointed at while the time is being set
typedef enum { FieldHr, FieldMin, FieldSec } Field;

//! Get the field the buttons are pointed at
//! Only meaningful while timer_is_paused().
//! @return The selected Field
Field main_get_field(void);

//! Get the credit an instant start would give the clock if it started this instant
//! Zero unless the instant start window is open. Anything projecting forwards from the shown
//! time must subtract it.
//! @return The pending credit in milliseconds
int64_t main_instant_credit_ms(void);

//! Check whether the exact time is being shown for a moment at the user's asking
//! Nothing is masked while a peek lasts.
//! @return True if a peek is in progress
bool main_is_peeking(void);
