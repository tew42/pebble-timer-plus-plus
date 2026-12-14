//! @file main.h
//! @brief Main logic for Timer++
//!
//! @author Eric D. Phillips
//! @date August 27, 2015

#pragma once
#include <pebble.h>

#define BUTTON_HOLD_RESET_MS 750

//! Touch controls are built only with PBL_TOUCH; must match TOUCH_PLATFORMS in wscript
#ifdef PBL_TOUCH
#define APP_TOUCH_CONTROLS 1
#else
#define APP_TOUCH_CONTROLS 0
#endif

// Which field the buttons are pointed at while the time is being set
typedef enum { FieldHr, FieldMin, FieldSec } Field;

//! Get the field the buttons are pointed at
//! Only meaningful while timer_is_paused().
Field main_get_field(void);

//! Get the credit an instant start would give a clock started now
//! Anything projecting forwards from the shown time must subtract it.
//! @return The credit in milliseconds, zero unless the instant start window is open
int64_t main_instant_credit_ms(void);

//! Check whether a peek is showing the exact time; nothing is masked while it lasts
bool main_is_peeking(void);
