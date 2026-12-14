// @file main.c
// @brief Main logic for Timer++
//
// @author Eric D. Phillips
// @author BrianEnders
// @author Thomas Winkler (tew42)
// @date August 27, 2015

#include "main.h"
#include "drawing.h"
#include "settings.h"
#include "timer.h"
#include "utility.h"
#include <pebble.h>
#if APP_TOUCH_CONTROLS
#include "rotary_kit.h"
#endif

#define BUTTON_HOLD_REPEAT_MS 100
#define PEEK_DURATION_MS 1000
// How long to put off an action while a finger is on the screen
#define INSTANT_DEFER_MS 100
#define IDLE_CLOSE_MS (5 * 60 * MSEC_IN_SEC)
#define SYSTEM_ENTRANCE_ANIMATION_MS 400
// See prv_schedule_wakeup; WAKEUP_TEARDOWN_S lets the app finish closing before its wakeup lands
#define WAKEUP_STEP_S 60
#define WAKEUP_STEPS 2
#define WAKEUP_TEARDOWN_S 5

static struct {
  Window *window;
  Layer *layer;
  Field field;
  AppTimer *app_timer;  //< Drives the screen refresh
  AppTimer *peek_timer; //< Ends a peek
  bool peeking;
  AppTimer *instant_timer; //< Starts the stopwatch if nothing is pressed
  int64_t instant_ms;      //< Epoch the instant start window opened at, zero when closed
  int64_t instant_seen_ms; //< Epoch of the last press inside the window, zero before any
  AppTimer *idle_timer;    //< Drives the auto-close
  int64_t input_ms;        //< Epoch of the last press, which the auto-close counts from
} main_data;

static void prv_app_timer_callback(void *data);
static void prv_idle_expire(void *data);
static void prv_idle_seen(void);
static void prv_instant_arm(void);
static void prv_instant_close(void);
static void prv_instant_spend(void);
static void prv_instant_stand_down(void);
static void prv_peek_end(void *data);
static void prv_refresh_stop(void);
static void prv_refresh_restart(void);
static void prv_reveal_exact_time(void);

////////////////////////////////////////////////////////////////////////////////////////////////////
// Private Functions
//

// Stop the buzzing without ending the alert
static bool prv_silence_alert(void) {
  if (!timer_is_vibrating()) {
    return false;
  }
  vibes_cancel();
  timer_silence();
  return true;
}

// True while the alert is held, its overrun not becoming a stopwatch
static bool prv_alarm_held(void) { return timer_is_alerting() && !settings_overrun_chrono(); }

// At the alert, put the timer back to its set length, paused on the seconds field
// A held alert keeps the run's start, so a start from the edit finishes on the original schedule.
static bool prv_rewind_alert(void) {
  if (!timer_is_alerting()) {
    return false;
  }
  prv_silence_alert();
  main_data.field = FieldSec;
  timer_rewind(!settings_overrun_chrono());
  prv_refresh_stop();
  drawing_update_animated();
  return true;
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Callbacks
//

bool main_is_peeking(void) { return main_data.peeking; }

// Briefly show the seconds digits the coarse cadences mask
static void prv_peek_start(void) {
  if (!settings_masked_second_digits(timer_get_display_ms())) {
    return;
  }
  if (main_data.peek_timer) {
    app_timer_cancel(main_data.peek_timer);
  }
  main_data.peeking = true;
  main_data.peek_timer = app_timer_register(PEEK_DURATION_MS, prv_peek_end, NULL);
}

static void prv_peek_end(void *data) {
  main_data.peek_timer = NULL;
  main_data.peeking = false;
  drawing_update();
  layer_mark_dirty(main_data.layer);
}

// Instant start (idea from jazzabeanie/pebble-timer-quick): a start is credited with the time
// since the app came to rest at zero. The window is both the wait before the stopwatch starts by
// itself and the longest gap between presses the credit survives.

// Close the window, forgetting both the wait and the credit
static void prv_instant_close(void) {
  if (main_data.instant_timer) {
    app_timer_cancel(main_data.instant_timer);
    main_data.instant_timer = NULL;
  }
  main_data.instant_ms = 0;
  main_data.instant_seen_ms = 0;
}

// Before any press: the wait so far, capped at the window. After one: all the time since the
// window opened, while presses come no more than the window apart.
int64_t main_instant_credit_ms(void) {
  uint32_t window_ms;
  if (!main_data.instant_ms || !settings_instant_start_ms(&window_ms)) {
    return 0;
  }
  const int64_t now_ms = (int64_t)epoch();
  int64_t credit_ms = now_ms - main_data.instant_ms;
  if (!main_data.instant_seen_ms) {
    credit_ms = (credit_ms < (int64_t)window_ms) ? credit_ms : (int64_t)window_ms;
  } else if (now_ms - main_data.instant_seen_ms > (int64_t)window_ms) {
    return 0;
  }
  return (credit_ms > 0) ? credit_ms : 0;
}

// Credit the clock just started and close the window
// A credit past the dialed length carries the countdown past zero; it alerts on the next refresh.
static void prv_instant_spend(void) {
  const int64_t credit_ms = main_instant_credit_ms();
  prv_instant_close();
  if (credit_ms > 0) {
    timer_add_elapsed(credit_ms);
  }
}

// On a press, end the wait but keep the credit
// A press more than the window after the last one closes the window instead.
static void prv_instant_stand_down(void) {
  if (main_data.instant_timer) {
    app_timer_cancel(main_data.instant_timer);
    main_data.instant_timer = NULL;
  }
  uint32_t window_ms;
  if (!main_data.instant_ms || !settings_instant_start_ms(&window_ms)) {
    return;
  }
  const int64_t now_ms = (int64_t)epoch();
  if (main_data.instant_seen_ms && now_ms - main_data.instant_seen_ms > (int64_t)window_ms) {
    prv_instant_close();
    return;
  }
  main_data.instant_seen_ms = now_ms;
}

// The window passed with nothing pressed: start the stopwatch as select would, credited
static void prv_instant_expire(void *data) {
  main_data.instant_timer = NULL;
#if APP_TOUCH_CONTROLS
  // Not under a finger: a gesture is classified only on lift, and a swipe out of the app would
  // store a run nobody asked for. Retried, so a graze changes nothing.
  if (rotary_kit_in_progress()) {
    main_data.instant_timer = app_timer_register(INSTANT_DEFER_MS, prv_instant_expire, NULL);
    return;
  }
#endif
  main_data.field = FieldSec;
  timer_toggle_play_pause();
  prv_instant_spend();
  prv_refresh_restart();
  drawing_update();
  layer_mark_dirty(main_data.layer);
}

// Open the window if the app is at rest at zero and the feature is on
// Not armed by dialing to zero: a stopwatch starting underneath would turn edits into splits.
static void prv_instant_arm(void) {
  uint32_t window_ms;
  prv_instant_close();
  if (!settings_instant_start_ms(&window_ms)) {
    return;
  }
  if (!timer_is_paused() || timer_get_value_ms() != 0) {
    return;
  }
  main_data.instant_ms = (int64_t)epoch();
  main_data.instant_timer = app_timer_register(window_ms, prv_instant_expire, NULL);
}

// Auto-close: IDLE_CLOSE_MS with nothing pressed closes the app, unless the clock is moving.
// One timer, armed at launch, re-registers itself; a press only records when it happened.

static void prv_idle_seen(void) { main_data.input_ms = (int64_t)epoch(); }

// Close the app if it has been idle long enough, else check again when it could be
static void prv_idle_expire(void *data) {
  main_data.idle_timer = NULL;
  int64_t left_ms = IDLE_CLOSE_MS - ((int64_t)epoch() - main_data.input_ms);
  // a wall clock set back would otherwise hold the app open by however far it moved
  if (left_ms > IDLE_CLOSE_MS) {
    left_ms = IDLE_CLOSE_MS;
  }
  if (left_ms <= 0 && !timer_is_paused()) {
    left_ms = IDLE_CLOSE_MS; //< a running clock keeps the app open
  }
#if APP_TOUCH_CONTROLS
  // Not under a finger, as in prv_instant_expire: a resting finger fires no input callbacks.
  if (left_ms <= 0 && rotary_kit_in_progress()) {
    left_ms = INSTANT_DEFER_MS;
  }
#endif
  if (left_ms > 0) {
    main_data.idle_timer = app_timer_register((uint32_t)left_ms, prv_idle_expire, NULL);
    return;
  }
  // an instant start wait may still be pending, and the pop is not instantaneous
  prv_instant_close();
  window_stack_pop(false);
}

Field main_get_field(void) { return main_data.field; }

static void prv_layer_update_proc_handler(Layer *layer, GContext *ctx) {
  drawing_render(layer, ctx);
}

// Back one field while editing and a coarser one shows, else leave the app
// Shared by the back button and the right swipe.
static void prv_back_retreat(void) {
  // the pop is animated, and an instant start firing during it would store a running stopwatch
  prv_instant_stand_down();
  uint16_t hr, min, sec;
  timer_get_time_parts(&hr, &min, &sec);
  if (timer_is_paused() && ((hr && main_data.field == FieldMin) || main_data.field == FieldSec)) {
    main_data.field--;
  } else {
    window_stack_pop(true);
  }
}

static void prv_back_click_handler(ClickRecognizerRef recognizer, void *ctx) {
  prv_idle_seen();
  if (prv_silence_alert()) {
    layer_mark_dirty(main_data.layer);
    return;
  }
  prv_back_retreat();
  drawing_update();
  layer_mark_dirty(main_data.layer);
}

// Step the selected field by one; shared by up, down and the wheel
static void prv_step_selected_field(int direction) {
  prv_instant_stand_down();
  int64_t place_ms;
  if (main_data.field == FieldHr) {
    place_ms = MSEC_IN_HR;
  } else if (main_data.field == FieldMin) {
    place_ms = MSEC_IN_MIN;
  } else {
    place_ms = MSEC_IN_SEC;
  }
  // only upward steps carry into the place above; downward ones wrap
  const bool carry = direction > 0 && main_data.field != FieldHr;
  timer_increment((int64_t)direction * place_ms, carry);
  // leave the hours field once there are no hours to show
  uint16_t hr, min, sec;
  timer_get_time_parts(&hr, &min, &sec);
  if (!hr && main_data.field == FieldHr) {
    main_data.field = FieldMin;
  }
}

// Up and down: step the field while stopped; while running, a split or a peek
static void prv_up_down_click(ClickRecognizerRef recognizer, int direction) {
  prv_idle_seen();
  if (prv_silence_alert()) {
    layer_mark_dirty(main_data.layer);
    return;
  }
  if (prv_alarm_held()) {
    return; // a held alert's overrun is not a stopwatch, so there is nothing to split
  }
  if (!timer_is_paused()) {
    // a held button repeats, and a split is toggled by the press alone
    if (timer_is_chrono() && click_recognizer_is_repeating(recognizer)) {
      return;
    }
    prv_reveal_exact_time();
    drawing_update();
    layer_mark_dirty(main_data.layer);
    return;
  }
  prv_step_selected_field(direction);
  // bounce after the update, whose layout change would otherwise send the hop home
  drawing_update();
  if (!click_recognizer_is_repeating(recognizer)) {
    drawing_start_bounce_animation(direction > 0);
  }
  layer_mark_dirty(main_data.layer);
}

static void prv_up_click_handler(ClickRecognizerRef recognizer, void *ctx) {
  prv_up_down_click(recognizer, 1);
}

// Select, shared with the left swipe: step through the fields and start from the last; while
// running, pause on the seconds field.
static void prv_select_advance(void) {
  prv_instant_stand_down();
  if (timer_is_paused()) {
    if (main_data.field == FieldHr) {
      main_data.field = FieldMin;
    } else if (main_data.field == FieldMin) {
      main_data.field = FieldSec;
    } else if (timer_can_start()) {
      timer_toggle_play_pause();
      prv_instant_spend();
      prv_refresh_restart();
    } else {
      // after a held alert the run keeps its original start, so its end must still be ahead
      drawing_start_shake_animation();
    }
    return;
  }
  main_data.field = FieldSec;
  timer_toggle_play_pause();
  prv_refresh_stop();
}

// Up and down while running: a split counting up, a peek counting down
static void prv_reveal_exact_time(void) {
  if (timer_is_chrono()) {
    if (timer_is_split()) {
      timer_split_release();
    } else {
      timer_split_hold();
    }
    return;
  }
  prv_peek_start();
}

static void prv_select_click_handler(ClickRecognizerRef recognizer, void *ctx) {
  prv_idle_seen();
  if (prv_rewind_alert()) {
    layer_mark_dirty(main_data.layer);
    return;
  }
  prv_select_advance();
  drawing_update();
  layer_mark_dirty(main_data.layer);
}

static void prv_select_raw_click_handler(ClickRecognizerRef recognizer, void *ctx) {
  // The down edge: select has a long click, so its single click only fires on release, and the
  // instant start wait could otherwise fire during the press.
  prv_idle_seen();
  prv_instant_stand_down();
  // silence on the way down, before the press is known to be a click or a hold
  prv_silence_alert();
  drawing_start_reset_animation();
  layer_mark_dirty(main_data.layer);
}

static void prv_select_raw_release_handler(ClickRecognizerRef recognizer, void *ctx) {
  drawing_stop_reset_animation();
  layer_mark_dirty(main_data.layer);
}

// Reset to zero; shared by the held select and the held touch
static void prv_reset_perform(void) {
  prv_idle_seen();
  main_data.field = FieldMin;
  timer_reset();
  prv_refresh_stop();
  prv_instant_arm();
  drawing_stop_reset_animation();
  drawing_update_animated();
  layer_mark_dirty(main_data.layer);
}

static void prv_select_long_click_handler(ClickRecognizerRef recognizer, void *ctx) {
  prv_reset_perform();
}

static void prv_down_click_handler(ClickRecognizerRef recognizer, void *ctx) {
  prv_up_down_click(recognizer, -1);
}

static void prv_click_config_provider(void *ctx) {
  window_single_click_subscribe(BUTTON_ID_BACK, prv_back_click_handler);
  window_single_repeating_click_subscribe(BUTTON_ID_UP, BUTTON_HOLD_REPEAT_MS,
                                          prv_up_click_handler);
  window_single_click_subscribe(BUTTON_ID_SELECT, prv_select_click_handler);
  window_raw_click_subscribe(BUTTON_ID_SELECT, prv_select_raw_click_handler,
                             prv_select_raw_release_handler, NULL);
  window_long_click_subscribe(BUTTON_ID_SELECT, BUTTON_HOLD_RESET_MS, prv_select_long_click_handler,
                              NULL);
  window_single_repeating_click_subscribe(BUTTON_ID_DOWN, BUTTON_HOLD_REPEAT_MS,
                                          prv_down_click_handler);
}

static void prv_app_timer_callback(void *data) {
  main_data.app_timer = NULL;
  // A held alert which ran out unanswered closes the app, storing the rewound timer; under a
  // finger the idle close does it later instead.
  const bool was_running = !timer_is_paused();
  bool close = timer_check_elapsed(!settings_overrun_chrono());
#if APP_TOUCH_CONTROLS
  close = close && !rotary_kit_in_progress();
#endif
  if (close) {
    prv_instant_close();
    window_stack_pop(false);
    return;
  }
  // a hold found already over at launch is rewound without closing, and lands where select would
  if (was_running && timer_is_paused()) {
    main_data.field = FieldSec;
  }
  // the next call lands on the instant the shown time changes
  if (!timer_is_paused()) {
    uint32_t duration = settings_next_refresh_ms(timer_get_value_ms(), timer_is_chrono());
    // the buzz is re-enqueued from here, so keep a one second cadence while it lasts
    const uint32_t to_second = MSEC_IN_SEC - (uint32_t)(timer_get_value_ms() % MSEC_IN_SEC);
    if (timer_is_vibrating() && duration > to_second) {
      duration = to_second;
    }
    main_data.app_timer = app_timer_register(duration, prv_app_timer_callback, NULL);
  }
  // a held split has nothing new to draw, but the loop runs on to keep the alert on its cadence
  if (!timer_is_split()) {
    drawing_update();
    layer_mark_dirty(main_data.layer);
  }
}

// prv_app_timer_callback clears the handle on entry, so a fired timer is never canceled
static void prv_refresh_stop(void) {
  if (main_data.app_timer) {
    app_timer_cancel(main_data.app_timer);
    main_data.app_timer = NULL;
  }
}

// Refresh now and reschedule; the pending refresh can be a minute away
static void prv_refresh_restart(void) {
  prv_refresh_stop();
  prv_app_timer_callback(NULL);
}

static void prv_settings_updated(void) {
  // a window switched off closes at once; a pending wait keeps its old length
  uint32_t window_ms;
  if (!settings_instant_start_ms(&window_ms)) {
    prv_instant_close();
  }
  // adopt the new cadence now; the callback redraws
  prv_refresh_restart();
}

#if APP_TOUCH_CONTROLS

static void on_click(int direction, int click_num, void *context) {
  // a detent which does nothing is still input
  prv_idle_seen();
  if (prv_silence_alert()) {
    layer_mark_dirty(main_data.layer);
    return;
  }
  if (!timer_is_paused()) {
    // the wheel only sets the time; a split per detent would depend on the detent count
    return;
  }
  // CW (+1) steps like up, CCW (-1) like down
  prv_step_selected_field(direction);
  // as prv_up_down_click, but bouncing only on a gesture's first detent
  drawing_update();
  if (click_num == 1) {
    drawing_start_bounce_animation(direction > 0);
  }
  layer_mark_dirty(main_data.layer);
}

// Left is select and right is back, the mapping the system's own touch bridge uses
static void on_swipe(RotarySwipeDirection direction, void *context) {
  prv_idle_seen();
  // any direction silences the alert
  if (prv_silence_alert()) {
    layer_mark_dirty(main_data.layer);
    return;
  }
  if (direction != RotarySwipeDirection_Left && direction != RotarySwipeDirection_Right) {
    return;
  }
  // a swipe has nothing to feel, so a bound one gets a pulse
  vibes_short_pulse();
  if (direction == RotarySwipeDirection_Right) {
    prv_back_retreat();
  } else if (prv_rewind_alert()) {
    // the drawing_update() below would cut the rewind's ring animation short
    layer_mark_dirty(main_data.layer);
    return;
  } else {
    prv_select_advance();
  }
  drawing_update();
  layer_mark_dirty(main_data.layer);
}

// A finger held in the middle is the held select: the same shrinking hint, then a reset
static void on_hold(RotaryHoldEvent event, void *context) {
  switch (event) {
  case RotaryHoldEvent_Hint:
    drawing_start_reset_animation();
    break;
  case RotaryHoldEvent_Cancel:
    drawing_stop_reset_animation();
    break;
  case RotaryHoldEvent_Fire:
    prv_reset_perform();
    return; //< prv_reset_perform marks the layer dirty itself
  }
  layer_mark_dirty(main_data.layer);
}

static void prv_rotary_register(Window *window) {
  RotaryConfig cfg = rotary_kit_default_config();
  cfg.center_x = PBL_DISPLAY_WIDTH / 2;
  cfg.center_y = PBL_DISPLAY_HEIGHT / 2;
  // Two thirds of the ring; much smaller would let a shaking finger fake a detent, since one pixel
  // of sideways noise is 57/r degrees.
  cfg.min_radius = drawing_ring_radius() * 2 / 3;
  // 15 detents a turn, doubling twice with speed: 15, 30 or 60 steps a turn
  cfg.degrees_per_click = 24;
  cfg.on_click = on_click;
  cfg.on_hold = on_hold;
  cfg.on_swipe = on_swipe;
  rotary_kit_set_window_config(window, &cfg);
}

static void prv_window_appear(Window *window) {
  // RotaryKit only logs a warning where the touch service is unavailable
  prv_rotary_register(window);
}

static void prv_window_disappear(Window *window) {
  rotary_kit_clear_window_config(window);
}

#endif // APP_TOUCH_CONTROLS

static void prv_tick_timer_service_callback(struct tm *tick_time, TimeUnits units_changed) {
  layer_mark_dirty(main_data.layer);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Loading and Unloading
//

static void prv_initialize(void) {
  wakeup_cancel_all();
  timer_persist_read();
  settings_initialize(prv_settings_updated);
  uint16_t hr, min, sec;
  timer_get_time_parts(&hr, &min, &sec);
  main_data.field = hr ? FieldHr : FieldMin;

  main_data.window = window_create();
  ASSERT(main_data.window);
  window_set_click_config_provider(main_data.window, prv_click_config_provider);
  Layer *window_root = window_get_root_layer(main_data.window);
  GRect window_bounds = layer_get_bounds(window_root);
#if APP_TOUCH_CONTROLS
  // The digitizer draws power while subscribed, so RotaryKit is registered only while the window
  // is visible. Set before the push, so the first appear is not missed.
  window_set_window_handlers(main_data.window, (WindowHandlers){
                                                   .appear = prv_window_appear,
                                                   .disappear = prv_window_disappear,
                                               });
#endif
  window_stack_push(main_data.window, true);
  main_data.layer = layer_create(window_bounds);
  ASSERT(main_data.layer);
  layer_set_update_proc(main_data.layer, prv_layer_update_proc_handler);
  layer_add_child(window_root, main_data.layer);

  drawing_initialize(main_data.layer);
  tick_timer_service_subscribe(MINUTE_UNIT, prv_tick_timer_service_callback);
  AppLaunchReason reason = launch_reason();
  if (reason == APP_LAUNCH_QUICK_LAUNCH || reason == APP_LAUNCH_WAKEUP) {
    prv_app_timer_callback(NULL);
  } else {
    // the system's opening animation freezes the app's first frame, so animate in after it
    main_data.app_timer =
        app_timer_register(SYSTEM_ENTRANCE_ANIMATION_MS, prv_app_timer_callback, NULL);
  }
  // no instant start on a wakeup, which is a stored timer elapsing
  if (reason != APP_LAUNCH_WAKEUP) {
    prv_instant_arm();
  }
  // the auto-close, counting from the launch
  main_data.input_ms = (int64_t)epoch();
  main_data.idle_timer = app_timer_register(IDLE_CLOSE_MS, prv_idle_expire, NULL);
}

// Schedule the wakeup which reopens the app when the timer elapses
// wakeup_schedule refuses a time in the past or within a minute of another of this app's wakeups,
// reporting it only in its return value, so step away from a blocked slot and ask again.
// Earlier is tried before later, since an early wakeup still alerts on time.
static void prv_schedule_wakeup(time_t elapse_time) {
  for (uint8_t step = 0; step <= WAKEUP_STEPS; step++) {
    if (wakeup_schedule(elapse_time - step * WAKEUP_STEP_S, 0, true) >= 0) {
      return;
    }
  }
  // everything at or before the elapse is taken or past, so try a moment from now
  const time_t soon = (time_t)(epoch() / MSEC_IN_SEC) + WAKEUP_TEARDOWN_S;
  if (soon < elapse_time && wakeup_schedule(soon, 0, true) >= 0) {
    return;
  }
  // every earlier slot is taken or past, so a late alert is all that is left
  for (uint8_t step = 1; step <= WAKEUP_STEPS; step++) {
    if (wakeup_schedule(elapse_time + step * WAKEUP_STEP_S, 0, true) >= 0) {
      return;
    }
  }
}

static void prv_terminate(void) {
  tick_timer_service_unsubscribe();
  settings_terminate();
  prv_instant_close();
  if (main_data.idle_timer) {
    app_timer_cancel(main_data.idle_timer);
    main_data.idle_timer = NULL;
  }
  // Leaving a held alert stores the paused length, as the hold running out would; stored as it
  // stands, the overrun would come back as a stopwatch.
  if (prv_alarm_held()) {
    timer_rewind(false);
  }
  // wake on the second the digits reach zero
  if (!timer_is_chrono() && !timer_is_paused()) {
    prv_schedule_wakeup((epoch() + timer_get_display_ms()) / MSEC_IN_SEC);
  }
  timer_persist_store();
  drawing_terminate();
  utility_terminate();
  layer_destroy(main_data.layer);
  window_destroy(main_data.window);
}

int main(void) {
  prv_initialize();
  app_event_loop();
  prv_terminate();
}
