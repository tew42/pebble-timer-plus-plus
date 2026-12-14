//! @file timer.h
//! @brief Data and controls for timer
//!
//! @author Eric D. Phillips
//! @author Thomas Winkler (tew42)
//! @date October 26, 2015

#include <pebble.h>

//! Get the timer value as the digits show it, in whole seconds
//! Counting down rounds up, so a timer set to 1:50 reads 1:50 for a full second; counting up
//! rounds down, so a stopwatch reads the seconds it has completed
int64_t timer_get_display_ms(void);

//! Round a value to the second the digits would show it as, by the rule above
//! @param value_ms Time remaining while counting down, or minus the time counted up
//! @return The shown value, never negative
int64_t timer_display_of_ms(int64_t value_ms);

//! Get the displayed value divided into hours, minutes and seconds
void timer_get_time_parts(uint16_t *hr, uint16_t *min, uint16_t *sec);

//! Get the milliseconds below the shown seconds of a held split, 0 to 999
//! @return True if a split is being shown, in which case ms was written
bool timer_get_held_fraction_ms(uint16_t *ms);

//! Get the live, unrounded value: time remaining, or time counted up past zero
int64_t timer_get_value_ms(void);

//! Get the length the timer was set to, zero when there is none
int64_t timer_get_length_ms(void);

//! Check whether the timer has elapsed and its alert window is still open
//! The alert is a state as well as a noise: while it stands, select hands the set time back
bool timer_is_alerting(void);

//! Check whether the alert is buzzing; a held alert stands far longer than it buzzes
bool timer_is_vibrating(void);

//! Call off the buzzing without ending the alert
void timer_silence(void);

//! Check whether the timer counts up: a stopwatch, a timer past zero, or zero itself
bool timer_is_chrono(void);

//! Check whether the time shown is a stopwatch run rather than a timer
//! Zero counts as a timer: it is where a length is dialed from, and where a stopwatch starts
bool timer_shows_run(void);

//! Hold the shown time while the clock keeps running; only taken while counting up
void timer_split_hold(void);

//! Release a held shown time, if one is held
void timer_split_release(void);

//! Check whether the shown time is being held
bool timer_is_split(void);

bool timer_is_paused(void);

//! Buzz while the elapsed timer is inside its alert window, and end the alert when it is due
//! The buzz lasts thirty seconds. Unheld, the alert ends with it, and the overrun carries on as a
//! stopwatch; held, it stands for five minutes and then the timer is rewound to its length.
//! @return True if a held alert this session sounded has just run out, the timer now rewound
bool timer_check_elapsed(bool hold);

//! Step the field being edited, on the displayed value, keeping any sub-second remainder
//! Seconds wrap at a minute, minutes at an hour and hours at a hundred; hours never carry.
//! @param increment The signed step in milliseconds, whose size picks the field
//! @param carry True to carry into the next place up where the field runs past its top or bottom
//! @return True if the carry was made
bool timer_increment(int64_t increment, bool carry);

//! Add ms to the run, back-dating a start for instant start; may carry a countdown past zero
void timer_add_elapsed(int64_t ms);

//! A start after timer_rewind(true) runs from the start it kept
void timer_toggle_play_pause(void);

//! Check whether a start now would run; false only while a kept start's end is already past
bool timer_can_start(void);

//! Get the start kept by timer_rewind(true), in epoch milliseconds, or zero when there is none
int64_t timer_get_origin_ms(void);

//! Rewind the timer to its length, paused
//! @param keep_start True to keep a running timer's start, so the next start finishes on the
//!   original schedule
void timer_rewind(bool keep_start);

//! Reset the timer to zero
void timer_reset(void);

//! The key the timer's layout version is stored under; it exists once the app has run and closed
#define TIMER_PERSIST_VERSION_KEY 4342896

void timer_persist_store(void);

void timer_persist_read(void);
