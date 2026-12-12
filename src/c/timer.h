//! @file timer.h
//! @brief Data and controls for timer
//!
//! Contains data and all functions for setting and accessing
//! a timer. Also saves and loads timers between closing and reopening.
//!
//! @author Eric D. Phillips
//! @author Thomas Winkler (tew42) (shown value, split, persistence)
//! @date October 26, 2015
//! @bugs No known bugs

#include <pebble.h>

//! Get the timer value as the digits show it, rounded to a whole second
//! Counting down rounds up, so a timer set to 1:50 reads 1:50 for a full second; counting up
//! rounds down, so a stopwatch reads the seconds it has actually completed
//! @return The displayed value in milliseconds, always a whole number of seconds
int64_t timer_get_display_ms(void);

//! Round a value to the second the digits would show it as, by the rule above
//! @param value_ms Time remaining while counting down, or the negated time run while counting up
//! @return The displayed value in milliseconds, never negative
int64_t timer_display_of_ms(int64_t value_ms);

//! Get the displayed value divided into time parts
//! This decomposes the number the digits show, not the one behind them: a value whose rounding
//! carries it into the next place has already put that place on the screen, and a field the user
//! cannot see is not one the buttons should be pointed at.
//! @param hr A pointer to where to store the hour value of the timer
//! @param min A pointer to where to store the minute value of the timer
//! @param sec A pointer to where to store the second value of the timer
void timer_get_time_parts(uint16_t *hr, uint16_t *min, uint16_t *sec);

//! Get the milliseconds the digits are not showing, where they are worth showing
//! A split is the one place the millisecond the clock keeps underneath is worth reading: it is a
//! reading taken deliberately, of a clock which is still going. A moving reading is too fast to
//! read, and a time which is being dialed is being written rather than read.
//! @param ms A pointer to where to store the milliseconds, 0 to 999
//! @return True if a split is being shown, in which case ms was written
bool timer_get_held_fraction_ms(uint16_t *ms);

//! Get the timer time in milliseconds
//! @return The current value of the timer in milliseconds
int64_t timer_get_value_ms(void);

//! Get the total timer time in milliseconds
//! @return The total value of the timer in milliseconds
int64_t timer_get_length_ms(void);

//! Check whether the timer has just elapsed and is still owed its alert
//! The alert is a state as well as a noise: while it stands, select hands the set time back
//! @return True if the timer is inside its alert window
bool timer_is_alerting(void);

//! Check if the timer is vibrating
//! @return True if the timer is currently vibrating
bool timer_is_vibrating(void);

//! Call off the buzzing without ending the alert
//! Any button stops the noise; leaving the alert standing keeps the next press free to mean what
//! it usually means
void timer_silence(void);

//! Check if timer is in stopwatch mode
//! @return True if it is counting up as a stopwatch
bool timer_is_chrono(void);

//! Check whether the time shown is a stopwatch run rather than a timer
//! Zero counts as a timer: it is where a length is dialed from, and where a stopwatch starts
//! @return True if the shown time is a run which has got somewhere
bool timer_shows_run(void);

//! Hold the shown time where it is while the clock underneath keeps running
//! A split is a display hold, not a pause: nothing stops, so releasing it reveals the time that
//! passed meanwhile. Only ever taken while counting up, where losing real time to a pause would
//! defeat the point of a stopwatch.
void timer_split_hold(void);

//! Release a held shown time, if one is held
void timer_split_release(void);

//! Check whether the shown time is being held
//! @return True if a split is being shown rather than the live time
bool timer_is_split(void);

//! Check if timer or stopwatch is paused
//! @return True if the timer is paused
bool timer_is_paused(void);

//! Check if the timer is elapsed and vibrate if this is the first call after elapsing
//! The buzz lasts thirty seconds. Unheld, the alert ends with it, and the overrun carries on as a
//! stopwatch; held, it stands for five minutes and then the timer is rewound to its length.
//! @param hold True to hold the alert rather than let the overrun become a stopwatch
//! @return True if a held alert this session sounded has just run out, the timer now rewound
bool timer_check_elapsed(bool hold);

//! Increment the field of the displayed value currently being edited
//! A field wraps inside its own place: seconds roll over at a minute, minutes at an hour and hours
//! at a hundred of them. The carry is of one of that place, so there is none to be had on the
//! hours, and none which would run past their top.
//! The step is taken on the displayed value and any sub-second remainder put back afterwards, so
//! the field stepped is the one the digits show and a paused stopwatch keeps its milliseconds.
//! @param increment The amount to increment by, which also says which field is being set
//! @param carry True to take the next place up where the field runs past its top or bottom,
//!   rather than wrapping inside it. Worth asking for here rather than adding the next place
//!   afterwards: the wrap goes through zero, and a stopwatch run stops being one there.
//! @return True if the carry was made. Neither button asks: they set a field and let the value
//!   say what happened. It is the operation's own answer, though, and not derivable from the
//!   value alone once a wrap and a carry can land on the same number, so it is what timertest
//!   asserts the carry rules against.
bool timer_increment(int64_t increment, bool carry);

//! Tell the timer that the clock has already run this much
//! Back-dating a start, which is what instant start spends its budget on. Both directions fall
//! out of the one operation: the run is what the value is measured against either way.
//! @param ms The milliseconds to add to the run, which may carry a countdown past zero
void timer_add_elapsed(int64_t ms);

//! Toggle play pause state for timer
//! A start from an edit made after the alert runs from the start the timer kept there
void timer_toggle_play_pause(void);

//! Check whether a start now would have somewhere to run to
//! @return False only while a kept start puts the end of the length in the past
bool timer_can_start(void);

//! Get the start the timer is keeping from before its alert, while it is edited
//! @return The epoch in milliseconds, or zero when there is none
int64_t timer_get_origin_ms(void);

//! Rewind the timer back to its original value
//! @param keep_start True to keep the start of the run, so that a start from the edit runs from it
//!   and finishes on the original schedule; false to begin afresh, as a new start always has
void timer_rewind(bool keep_start);

//! Reset the timer to zero
void timer_reset(void);

//! The key the timer's layout version is stored under. Every version since 2015 stores the timer
//! when the app closes, so the key existing means the app has been installed and run before.
#define TIMER_PERSIST_VERSION_KEY 4342896

//! Save the timer to persistent storage
void timer_persist_store(void);

//! Read the timer from persistent storage
void timer_persist_read(void);
