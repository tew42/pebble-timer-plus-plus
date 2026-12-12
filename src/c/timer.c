// @file timer.c
// @brief Data and controls for timer
//
// Contains data and all functions for setting and accessing
// a timer. Also saves and loads timers between closing and reopening.
//
// @author Eric D. Phillips
// @author Thomas Winkler (tew42) (shown value, split, persistence)
// @date October 26, 2015
// @bugs No known bugs

#include "timer.h"
#include "utility.h"

#define PERSIST_VERSION 4
#define PERSIST_TIMER_KEY 58734
// How long the elapse alert buzzes. The buzz is re-enqueued from the display refresh, which
// main.c keeps at one second while timer_is_vibrating(), whatever the coarse update modes say.
#define VIBRATION_LENGTH_MS 30000
// How long the alert stands when the overrun is not to become a stopwatch
#define ALARM_HOLD_MS (5 * MSEC_IN_MIN)

static const uint32_t vibe_sequence[] = {150, 200, 300};
static const VibePattern vibe_pattern = {
    .durations = vibe_sequence,
    .num_segments = ARRAY_LENGTH(vibe_sequence),
};

// The shown value is target_ms minus the run; its sign says which way the display reads.
typedef struct {
  int64_t target_ms; //< Length the timer was set to; zero means it was never a timer
  int64_t anchor_ms; //< Running: the epoch the run started at. Held: the run itself
  bool running;      //< Which of the two anchor_ms holds
  bool can_vibrate;  //< Flag used to tell when the timer has completed
} Timer;
static Timer timer_data;

// This structure's bytes are persisted as they are, so a change of layout must bump
// PERSIST_VERSION. 24 bytes is two int64_t, two bool and six of tail padding.
_Static_assert(sizeof(Timer) == 24, "the persisted Timer changed shape; bump PERSIST_VERSION");

// A split holds the shown time while the clock runs on. Display state, so not persisted.
static int64_t split_value_ms;
static bool split_active;

// The start a timer keeps while it is being edited after its alert, zero when there is none, so a
// start from the edit finishes on the original schedule. Not persisted.
static int64_t origin_ms;

// Whether the elapse alert has sounded in this session. Not persisted: a new session which finds
// the alert window already past must still sound it once.
static bool has_vibrated;

// Enqueues still owed to an alert sounded after its window had already closed. The SDK silently
// drops vibes_enqueue_custom_pattern while another pattern is playing, so one try is not enough.
#define LATE_ALERT_TRIES 2
static uint8_t late_tries;

// Whether the buzzing has been called off. This stops the noise without ending the alert state.
static bool silenced;

////////////////////////////////////////////////////////////////////////////////////////////////////
// API Functions
//

// How much of the timer has run
static int64_t prv_elapsed_ms(void) {
  return timer_data.running ? (int64_t)epoch() - timer_data.anchor_ms : timer_data.anchor_ms;
}

// Put the run at a given length, in whichever form the anchor currently takes
static void prv_set_elapsed_ms(int64_t elapsed_ms) {
  timer_data.anchor_ms = timer_data.running ? (int64_t)epoch() - elapsed_ms : elapsed_ms;
}

// Get the signed timer value from a single reading of the clock
// Positive is time remaining, zero or below is time elapsed past zero.
static int64_t prv_signed_value_ms(void) { return timer_data.target_ms - prv_elapsed_ms(); }

// Set the time the digits show, keeping which way they read
// A stopwatch reading moves the run. A timer reading moves within the run first, and only changes
// the length once there is no run left to give back.
static void prv_set_display_value_ms(int64_t value_ms) {
  if (timer_shows_run()) {
    timer_data.target_ms = 0;
    prv_set_elapsed_ms(value_ms);
    return;
  }
  const int64_t step_ms = value_ms - prv_signed_value_ms();
  const int64_t elapsed_ms = prv_elapsed_ms();
  if (elapsed_ms > 0 && step_ms <= elapsed_ms) {
    prv_set_elapsed_ms(elapsed_ms - step_ms);
  } else {
    timer_data.target_ms = value_ms;
    prv_set_elapsed_ms(0);
  }
}

// Round a signed value to the second the digits would show
// The two directions round opposite ways, so each displayed second lasts a whole second either
// side of the moment the timer elapses
int64_t timer_display_of_ms(int64_t value_ms) {
  if (value_ms <= 0) {
    // counting up, so show the seconds that have actually completed
    return -value_ms / MSEC_IN_SEC * MSEC_IN_SEC;
  }
  return (value_ms + MSEC_IN_SEC - 1) / MSEC_IN_SEC * MSEC_IN_SEC;
}

// Get the timer value as the digits show it
// A split is only ever taken counting up, so its held reading rounds the way counting up does
int64_t timer_get_display_ms(void) {
  return timer_display_of_ms(split_active ? -split_value_ms : prv_signed_value_ms());
}

// Get the displayed value divided into time parts
// Decomposes the rounded value the digits show, since that is what the editing controls act on
void timer_get_time_parts(uint16_t *hr, uint16_t *min, uint16_t *sec) {
  const int64_t value = timer_get_display_ms();
  (*hr) = value / MSEC_IN_HR;
  (*min) = value % MSEC_IN_HR / MSEC_IN_MIN;
  (*sec) = value % MSEC_IN_MIN / MSEC_IN_SEC;
}

// Get the milliseconds the digits are not showing, where they are worth showing
bool timer_get_held_fraction_ms(uint16_t *ms) {
  if (!split_active) {
    return false;
  }
  (*ms) = (uint16_t)(split_value_ms % MSEC_IN_SEC);
  return true;
}

// Get the timer time in milliseconds, counting down to zero and then back up again
int64_t timer_get_value_ms(void) {
  const int64_t value = prv_signed_value_ms();
  return (value < 0) ? -value : value;
}

// Get the total timer time in milliseconds
int64_t timer_get_length_ms(void) { return timer_data.target_ms; }

// Check whether the timer has just elapsed and is still owed its alert
bool timer_is_alerting(void) {
  return timer_is_chrono() && !timer_is_paused() && timer_data.can_vibrate;
}

// Check if the timer is vibrating
// Only for the length of the buzz: a held alert stands far longer than it sounds
bool timer_is_vibrating(void) {
  return timer_is_alerting() && !silenced &&
         (timer_get_value_ms() <= VIBRATION_LENGTH_MS || late_tries > 0);
}

// Call off the buzzing, leaving the alert itself standing
void timer_silence(void) { silenced = true; }

// Check if timer is in stopwatch mode
bool timer_is_chrono(void) { return prv_signed_value_ms() <= 0; }

// Check whether the time shown is a stopwatch run rather than a timer
bool timer_shows_run(void) { return timer_is_chrono() && timer_get_value_ms() > 0; }

// Hold the shown time where it is
void timer_split_hold(void) {
  split_value_ms = timer_get_value_ms(); // still the live one, the hold is not up yet
  split_active = true;
}

// Release a held shown time
void timer_split_release(void) { split_active = false; }

// Check whether the shown time is being held
bool timer_is_split(void) { return split_active; }

// Check if timer or stopwatch is paused
bool timer_is_paused(void) { return !timer_data.running; }

// Check if the timer is elapsed and vibrate if this is the first call after elapsing
bool timer_check_elapsed(bool hold) {
  if (!timer_is_alerting()) {
    return false;
  }
  // Unless the alert is held, the window closes when the buzz ends, with no last burst: the
  // next call can be a whole minute later under the coarse cadences.
  const int64_t value_ms = timer_get_value_ms();
  const bool past_window = value_ms > VIBRATION_LENGTH_MS;
  // A session which only started after the window closed has not sounded the alert at all; it
  // gets a few tries, ended by a silencing button press.
  if (silenced) {
    late_tries = 0;
  } else if (past_window && !has_vibrated) {
    late_tries = LATE_ALERT_TRIES;
  }
  const bool sounding_late = late_tries > 0;
  // A held alert stands until ALARM_HOLD_MS and then puts the length back. Only a session which
  // sounded the alert reports that it ran out.
  if (hold && value_ms >= ALARM_HOLD_MS) {
    const bool sounded = has_vibrated;
    timer_rewind(false);
    return sounded;
  }
  if (!hold && past_window && !sounding_late) {
    timer_data.can_vibrate = false;
  }
  if (silenced || (past_window && has_vibrated && !sounding_late)) {
    return false;
  }
  if (sounding_late) {
    late_tries--;
  }
  has_vibrated = true;
  vibes_enqueue_custom_pattern(vibe_pattern);
  return false;
}

// Increment timer value currently being edited
// `carry` is handled here rather than by a second increment after the wrap, since the wrap can
// pass through zero, where a stopwatch run stops being one.
bool timer_increment(int64_t increment, bool carry) {
  // identify increment class, which is also the place the field wraps inside
  int64_t interval;
  if (llabs(increment) < MSEC_IN_MIN) {
    interval = MSEC_IN_MIN;
  } else if (llabs(increment) < MSEC_IN_HR) {
    interval = MSEC_IN_HR;
  } else {
    interval = MSEC_IN_HR * 100;
  }
  // Step the number the digits show, which rounding may have carried into a place the value has
  // not reached, then put the sub-second remainder back.
  const int64_t display_ms = timer_get_display_ms();
  const int64_t remainder_ms = timer_get_value_ms() - display_ms;
  const int64_t place_ms = display_ms % interval;
  const int64_t step_ms = (place_ms + interval + increment) % interval - place_ms;
  // the step turning back on the increment is the field having run past its top or its bottom
  const bool wrapped = (increment > 0) ? (step_ms < 0) : (step_ms > 0);
  // nothing above the hours to carry into, so a carry past their top wraps in place instead
  const bool room = display_ms + step_ms + interval < MSEC_IN_HR * 100;
  const bool carried = carry && wrapped && room;
  const int64_t carry_ms = carried ? ((increment > 0) ? interval : -interval) : 0;
  const int64_t next_ms = display_ms + step_ms + carry_ms;
  // dialed to nothing: a clean zero rather than the remainder on its own
  if (next_ms <= 0) {
    timer_reset();
  } else {
    prv_set_display_value_ms(next_ms + remainder_ms);
  }
  if (timer_data.target_ms) {
    timer_data.can_vibrate = true;
  }
  return carried;
}

// Tell the timer that the clock has already run this much
// Works in both directions, since it only touches the run
void timer_add_elapsed(int64_t ms) { prv_set_elapsed_ms(prv_elapsed_ms() + ms); }

// Toggle play pause state for timer
// The run carries across the change, in whichever form the anchor then takes
void timer_toggle_play_pause(void) {
  // stopping or starting the clock ends a split
  timer_split_release();
  silenced = false;
  const int64_t elapsed_ms = prv_elapsed_ms();
  timer_data.running = !timer_data.running;
  prv_set_elapsed_ms(elapsed_ms);
  // a start from an edit after the alert runs from the start the timer kept
  if (timer_data.running && origin_ms) {
    timer_data.anchor_ms = origin_ms;
  }
  origin_ms = 0;
}

// Check whether a start now would have somewhere to run to
bool timer_can_start(void) {
  return !origin_ms || origin_ms + timer_data.target_ms > (int64_t)epoch();
}

// Get the start the timer is keeping, zero when there is none
int64_t timer_get_origin_ms(void) { return origin_ms; }

//! Rewind the timer back to its original value
// The run is given back and the clock stops, so this lands where a timer waiting to be started is
void timer_rewind(bool keep_start) {
  // a running anchor is the epoch the run started at
  origin_ms = (keep_start && timer_data.running) ? timer_data.anchor_ms : 0;
  timer_split_release();
  silenced = false;
  timer_data.running = false;
  prv_set_elapsed_ms(0);
  if (timer_data.target_ms) {
    timer_data.can_vibrate = true;
  }
}

// Reset the timer to zero
void timer_reset(void) {
  timer_split_release();
  silenced = false;
  origin_ms = 0;
  timer_data.target_ms = 0;
  timer_data.running = false;
  prv_set_elapsed_ms(0);
  timer_data.can_vibrate = false;
}

// Save the timer to persistent storage
void timer_persist_store(void) {
  // An elapsed timer's alert belongs to this session: has_vibrated and silenced are not stored, so
  // a stored can_vibrate would buzz again on the next launch. A countdown keeps its flag.
  Timer stored = timer_data;
  if (timer_is_chrono()) {
    stored.can_vibrate = false;
  }
  persist_write_data(PERSIST_TIMER_KEY, &stored, sizeof(stored));
  // The version is the commit marker, so it must be written after the blob.
  persist_write_int(TIMER_PERSIST_VERSION_KEY, PERSIST_VERSION);
}

// Read the timer from persistent storage
void timer_persist_read(void) {
  // A blob from another layout version, or a short one, is discarded.
  if (persist_read_int(TIMER_PERSIST_VERSION_KEY) != PERSIST_VERSION ||
      persist_read_data(PERSIST_TIMER_KEY, &timer_data, sizeof(timer_data)) !=
          (int)sizeof(timer_data)) {
    timer_reset();
  }
}
