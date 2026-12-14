//! @file settings.h
//! @brief User settings from the Clay configuration page, cached in persistent storage
//!
//! Two coarse update modes each apply at or above a threshold of the shown value,
//! timer_get_display_ms(), masking the seconds digits they do not refresh.
//!
//! @author Thomas Winkler (tew42)
//! @date September 3, 2026

#pragma once
#include <pebble.h>

//! Setting value meaning off; must match NEVER in src/pkjs/index.js and src/pkjs/config.json
#define SETTINGS_NEVER 255

//! Threshold bounds; values outside are rejected, so they must cover src/pkjs/config.json
#define SETTINGS_TEN_SECOND_MIN_SEC 20
#define SETTINGS_MINUTE_MIN_MIN 1
#define SETTINGS_TEN_SECOND_MAX_SEC 120
#define SETTINGS_MINUTE_MAX_MIN 10
//! Instant start window bounds in seconds; must match the options in src/pkjs/config.json
#define SETTINGS_INSTANT_START_MIN_SEC 5
#define SETTINGS_INSTANT_START_MAX_SEC 10

//! Default accents as 0xRRGGBB, valid in both palettes; must match src/pkjs/config.json
#define SETTINGS_TIMER_RGB_DEFAULT 0x00FF00
#define SETTINGS_CHRONO_RGB_DEFAULT 0x00FF00

//! Load the settings and open AppMessage to receive updates from the phone
//! @param on_change Called whenever arriving settings change something
void settings_initialize(void (*on_change)(void));

//! Stop receiving settings updates
void settings_terminate(void);

//! Get the number of trailing seconds digits which should be replaced by the placeholder glyph
//! @param value_ms The shown time in milliseconds, from timer_get_display_ms()
//! @return 0 when the seconds are live, 1 when updating every ten seconds, 2 every minute
uint8_t settings_masked_second_digits(int64_t value_ms);

//! Get how long the display holds each frame at a certain shown time
//! @param value_ms The shown time in milliseconds, from timer_get_display_ms()
//! @return The refresh interval in milliseconds, MSEC_IN_SEC while the seconds are live
uint32_t settings_refresh_step_ms(int64_t value_ms);

//! Get the instant start window: the wait at zero before the stopwatch starts by itself, and the
//! longest pause between presses that the start's credit survives
//! @return True if instant start is on, in which case window_ms was written
bool settings_instant_start_ms(uint32_t *window_ms);

//! Get whether a timer run past zero carries on as a stopwatch
//! If not, the alert stands for five minutes, and select hands the length back for editing with
//! the run's start kept.
bool settings_overrun_chrono(void);

//! Get whether either coarse update mode is on, which decides the palette
//! Coarse mode draws a band and offers 24 accents; otherwise any accent but black or white.
bool settings_coarse(void);

//! Get the accent for a counting direction, moved into the palette in force
//! Coarse mode moves a color to the nearest of its 24; black and white become the default.
//! @param chrono True for counting up
//! @return The color as 0xRRGGBB
uint32_t settings_accent_rgb(bool chrono);

//! Get the band drawn with a counting direction's coarse mode accent, as 0xRRGGBB
//! @param chrono True for counting up
uint32_t settings_band_rgb(bool chrono);

//! Get how long until the display next needs refreshing, in milliseconds
//! @param value_ms The exact timer_get_value_ms(); unlike the functions above, this one rounds it
//! @param counting_up True if the value is increasing, as it is in stopwatch mode
uint32_t settings_next_refresh_ms(int64_t value_ms, bool counting_up);
