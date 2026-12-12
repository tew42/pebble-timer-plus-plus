// @file main.c
// @brief Main logic for Timer++
//
// Contains the higher level logic code
//
// @author Eric D. Phillips
// @author BrianEnders (touch controls)
// @author Thomas Winkler (tew42) (refresh loop, wakeup fallback, settings and split)
// @date August 27, 2015
// @bugs No known bugs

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
// How long the app sits with nothing pressed before closing; see the auto-close block below
#define IDLE_CLOSE_MS (5 * 60 * MSEC_IN_SEC)
#define SYSTEM_ENTRANCE_ANIMATION_MS 400
// Wakeup scheduling, see prv_schedule_wakeup. WAKEUP_TEARDOWN_S lets this app finish closing
// before a wakeup it asked for lands.
#define WAKEUP_STEP_S 60
#define WAKEUP_STEPS 2
#define WAKEUP_TEARDOWN_S 5

static struct {
  Window *window;          //< The base window for the application
  Layer *layer;            //< The base layer on which everything will be drawn
  Field field;             //< Which field the buttons are pointed at
  AppTimer *app_timer;     //< The AppTimer to keep the screen refreshing
  AppTimer *peek_timer;    //< The AppTimer which ends a peek at the exact time
  bool peeking;            //< Whether the exact time is being shown at the user's asking
  AppTimer *instant_timer; //< The AppTimer which starts the stopwatch if nothing is pressed
  int64_t instant_ms;      //< The epoch the instant start window opened at, zero when closed
  int64_t instant_seen_ms; //< The epoch of the last press inside the window, zero before any
  AppTimer *idle_timer;    //< The AppTimer which closes the app once it has been left alone
  int64_t input_ms;        //< The epoch of the last press, which the five minutes are measured from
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

// Stop the buzzing if the timer is sounding its alert
// The press which does this means nothing else. The alert itself stands.
static bool prv_silence_alert(void) {
  if (!timer_is_vibrating()) {
    return false;
  }
  vibes_cancel();
  timer_silence();
  return true;
}

// Check whether the alert is being held rather than turning into a stopwatch
static bool prv_alarm_held(void) { return timer_is_alerting() && !settings_overrun_chrono(); }

// Put the timer back to the time it was set to, if it is inside its alert window
// Select's job at the alert: the timer is left paused, on the seconds field. A held alert also
// keeps the run's start, so a start from the edit finishes on the original schedule.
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

// Show the exact time for a moment
// The coarse cadences hold digits back; this shows them without disturbing the timer.
static void prv_peek_start(void) {
  if (!settings_masked_second_digits(timer_get_display_ms())) {
    return; // nothing is being held back, so there is nothing to reveal
  }
  if (main_data.peek_timer) {
    app_timer_cancel(main_data.peek_timer);
  }
  main_data.peeking = true;
  main_data.peek_timer = app_timer_register(PEEK_DURATION_MS, prv_peek_end, NULL);
}

// End a peek and put the masked digits back
static void prv_peek_end(void *data) {
  main_data.peek_timer = NULL;
  main_data.peeking = false;
  drawing_update();
  layer_mark_dirty(main_data.layer);
}

// Instant start, after the idea in jazzabeanie/pebble-timer-quick: the clock is counted from the
// moment the app came to rest at zero rather than from the moment it was told to go.
//
// The window is both how long the app waits at zero before starting the stopwatch by itself and
// the longest pause between presses the credit survives. The first press stands the wait down but
// keeps the credit, so a length can be dialed and the start select gives it is still credited.

// Close the window, forgetting both the wait and the credit
static void prv_instant_close(void) {
  if (main_data.instant_timer) {
    app_timer_cancel(main_data.instant_timer);
    main_data.instant_timer = NULL;
  }
  main_data.instant_ms = 0;
  main_data.instant_seen_ms = 0;
}

// Get the credit a start would be given now
// Before any press it is the wait so far, capped at the window. After one it is all the time since
// the window opened, for as long as the presses come no more than the window apart.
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

// Hand the credit to the clock which has just been started, and close the window behind it
// A credit larger than the dialed length carries the value past zero, so the alert sounds on the
// next refresh.
static void prv_instant_spend(void) {
  const int64_t credit_ms = main_instant_credit_ms();
  prv_instant_close();
  if (credit_ms > 0) {
    timer_add_elapsed(credit_ms);
  }
}

// Stand the wait down, keeping the credit, because something has been pressed
// A press after a pause longer than the window closes the window instead.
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

// Nothing was pressed for the length of the window, so start the stopwatch
// The same start select makes from the seconds field, credited. The ring snaps there, unanimated.
static void prv_instant_expire(void *data) {
  main_data.instant_timer = NULL;
#if APP_TOUCH_CONTROLS
  // Not while a finger is on the screen: a gesture is only classified when it lifts, and the swipe
  // which leaves would store a run nobody asked for. The credit is capped at the window, so the
  // delay costs nothing. Deferred rather than stood down, so a graze changes nothing.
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

// Open the window, if the app has come to rest at zero with the feature switched on
// Called at launch and on a reset. Dialing down to zero deliberately does not arm it: a stopwatch
// starting underneath would turn the next presses from edits into a split and a peek.
static void prv_instant_arm(void) {
  uint32_t window_ms;
  prv_instant_close();
  if (!settings_instant_start_ms(&window_ms)) {
    return;
  }
  if (!timer_is_paused() || timer_get_value_ms() != 0) {
    return; // there is something to resume, and opening the app to look at it must not start it
  }
  main_data.instant_ms = (int64_t)epoch();
  main_data.instant_timer = app_timer_register(window_ms, prv_instant_expire, NULL);
}

// The auto-close: five minutes with nothing pressed closes the app, unless the clock is moving.
// prv_terminate stores the timer, so reopening puts back what was left. One timer, armed at launch,
// re-registers itself for the life of the app; a press only records when it happened.

// Something was pressed
static void prv_idle_seen(void) { main_data.input_ms = (int64_t)epoch(); }

// The five minutes are up, so look at what the app has become
static void prv_idle_expire(void *data) {
  main_data.idle_timer = NULL; //< before anything below registers into it again
  int64_t left_ms = IDLE_CLOSE_MS - ((int64_t)epoch() - main_data.input_ms);
  // a clock which has been put back would otherwise hold the app open for however far it moved
  if (left_ms > IDLE_CLOSE_MS) {
    left_ms = IDLE_CLOSE_MS;
  }
  if (left_ms <= 0 && !timer_is_paused()) {
    left_ms = IDLE_CLOSE_MS; //< a clock still moving is the app at work, so ask again later
  }
#if APP_TOUCH_CONTROLS
  // Not out from under a finger, as in prv_instant_expire. A finger resting on the ring produces
  // no callbacks, so only rotary_kit_in_progress() sees it.
  if (left_ms <= 0 && rotary_kit_in_progress()) {
    left_ms = INSTANT_DEFER_MS;
  }
#endif
  if (left_ms > 0) {
    main_data.idle_timer = app_timer_register((uint32_t)left_ms, prv_idle_expire, NULL);
    return;
  }
  // an instant start wait can still be standing, and the pop below is not instantaneous
  prv_instant_close();
  window_stack_pop(false);
}

Field main_get_field(void) { return main_data.field; }

static void prv_layer_update_proc_handler(Layer *layer, GContext *ctx) {
  drawing_render(layer, ctx);
}

// Retreat one step, shared by the back button and the left swipe
// Back a field while there is a coarser one to go back to, and out of the app from the last of
// them.
static void prv_back_retreat(void) {
  // The pop below is animated, so a wait still standing could fire during it and store a running
  // stopwatch. Unverified: if back's single click dispatches on release, the wait can also fire
  // during the press, and back would need a raw subscribe as select has.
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
  // not animated: back never rewinds the alert
  drawing_update();
  layer_mark_dirty(main_data.layer);
}

// Move the selected field by one step in the given direction
// Shared by the two buttons and the touch screen. The timer makes the carry, so the value never
// passes through zero on the way.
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
  // Only upward steps carry into the place above; downward ones wrap. The buttons stay on their
  // field either way.
  const bool carry = direction > 0 && main_data.field != FieldHr;
  timer_increment((int64_t)direction * place_ms, carry);
  // drop back out of the hours field once the digits no longer show any
  uint16_t hr, min, sec;
  timer_get_time_parts(&hr, &min, &sec);
  if (!hr && main_data.field == FieldHr) {
    main_data.field = FieldMin;
  }
}

// Up and down, which differ only in the direction they step
static void prv_up_down_click(ClickRecognizerRef recognizer, int direction) {
  prv_idle_seen();
  if (prv_silence_alert()) {
    layer_mark_dirty(main_data.layer);
    return;
  }
  if (prv_alarm_held()) {
    return; // the overrun under a held alert is not a stopwatch, so there is nothing to reveal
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
  // refresh, then animate: the bounce is computed from the laid-out rects and the field it is
  // aimed at, so it has to be asked for after the layout has taken the press into account
  drawing_update();
  if (!click_recognizer_is_repeating(recognizer)) {
    drawing_start_bounce_animation(direction > 0);
  }
  layer_mark_dirty(main_data.layer);
}

static void prv_up_click_handler(ClickRecognizerRef recognizer, void *ctx) {
  prv_up_down_click(recognizer, 1);
}

// Advance the select action, shared by the button and the touch screen
// While stopped it steps through the fields and starts the clock from the last of them; while
// counting, in either direction, it pauses, with the option to edit.
static void prv_select_advance(void) {
  prv_instant_stand_down();
  if (timer_is_paused()) {
    // through the fields, and from the last of them the clock starts
    if (main_data.field == FieldHr) {
      main_data.field = FieldMin;
    } else if (main_data.field == FieldMin) {
      main_data.field = FieldSec;
    } else if (timer_can_start()) {
      timer_toggle_play_pause();
      prv_instant_spend();
      prv_refresh_restart();
    } else {
      // after a held alert the length runs from the original start, so it has to reach past now
      drawing_start_shake_animation();
    }
    return;
  }
  // counting, either way: pause, back to the seconds field
  main_data.field = FieldSec;
  timer_toggle_play_pause();
  prv_refresh_stop();
}

// What up and down do while the clock is running
static void prv_reveal_exact_time(void) {
  if (timer_is_chrono()) {
    // counting up, the clock runs on without the display, so the reading can be held: a split
    if (timer_is_split()) {
      timer_split_release();
    } else {
      timer_split_hold();
    }
    return;
  }
  // counting down there is nothing to hold onto, so the exact time shows for a moment: a peek
  prv_peek_start();
}

static void prv_select_click_handler(ClickRecognizerRef recognizer, void *ctx) {
  prv_idle_seen();
  // at the alert, select hands the time back rather than advancing
  if (prv_rewind_alert()) {
    layer_mark_dirty(main_data.layer);
    return;
  }
  prv_select_advance();
  drawing_update();
  layer_mark_dirty(main_data.layer);
}

static void prv_select_raw_click_handler(ClickRecognizerRef recognizer, void *ctx) {
  // The down edge: select carries a long click, so its single click handler only arrives on the
  // release, and the instant start wait could otherwise fire during the press.
  prv_idle_seen();
  prv_instant_stand_down();
  // stop the buzzing on the way down, before the press has decided what it is
  prv_silence_alert();
  drawing_start_reset_animation();
  layer_mark_dirty(main_data.layer);
}

static void prv_select_raw_release_handler(ClickRecognizerRef recognizer, void *ctx) {
  // the shrink hints that the button is held, so it ends when the press does
  drawing_stop_reset_animation();
  layer_mark_dirty(main_data.layer);
}

// Put everything back to zero, shared by the held button and the held touch
static void prv_reset_perform(void) {
  prv_idle_seen();
  main_data.field = FieldMin;
  timer_reset();
  prv_refresh_stop();
  // back at the start, so the window opens again on a fresh budget
  prv_instant_arm();
  // the hold has done what it was hinting at, so the focus layer returns to full size now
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
  // check if timer is complete. A held alert which ran out unanswered closes the app, storing the
  // rewound timer; under a finger the idle close does it later instead.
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
  // schedule next call, landing on the exact instant the shown time changes
  if (!timer_is_paused()) {
    uint32_t duration = settings_next_refresh_ms(timer_get_value_ms(), timer_is_chrono());
    // the buzz is re-enqueued from here, so keep a one second cadence while it lasts
    const uint32_t to_second = MSEC_IN_SEC - (uint32_t)(timer_get_value_ms() % MSEC_IN_SEC);
    if (timer_is_vibrating() && duration > to_second) {
      duration = to_second;
    }
    main_data.app_timer = app_timer_register(duration, prv_app_timer_callback, NULL);
  }
  // refresh, unless the shown time is being held: the loop still runs so timer_check_elapsed
  // keeps the alert on its cadence, but a held display has nothing new to draw
  if (!timer_is_split()) {
    drawing_update();
    layer_mark_dirty(main_data.layer);
  }
}

// Stop the refresh loop
// prv_app_timer_callback clears the handle before it returns, so a fired timer is never canceled
static void prv_refresh_stop(void) {
  if (main_data.app_timer) {
    app_timer_cancel(main_data.app_timer);
    main_data.app_timer = NULL;
  }
}

// Restart the refresh loop from the current timer value
// A pending sleep can be a whole minute long, so it is canceled rather than waited out
static void prv_refresh_restart(void) {
  prv_refresh_stop();
  prv_app_timer_callback(NULL);
}

// New settings received from the phone
static void prv_settings_updated(void) {
  // a window switched off closes at once; a changed length applies as it is, since it is read
  // with the credit
  uint32_t window_ms;
  if (!settings_instant_start_ms(&window_ms)) {
    prv_instant_close();
  }
  // adopt the new cadence immediately rather than after the pending sleep; the callback redraws
  prv_refresh_restart();
}

#if APP_TOUCH_CONTROLS

static void on_click(int direction, int click_num, void *context) {
  // before the returns below: a detent which does nothing is still input
  prv_idle_seen();
  if (prv_silence_alert()) {
    layer_mark_dirty(main_data.layer);
    return;
  }
  if (!timer_is_paused()) {
    // The wheel only sets the time: a split toggled per detent would depend on the detent count.
    return;
  }
  // CW (+1) steps like up, CCW (-1) like down
  prv_step_selected_field(direction);
  // as prv_up_click_handler, and only on the first detent of a gesture
  drawing_update();
  if (click_num == 1) {
    drawing_start_bounce_animation(direction > 0);
  }
  layer_mark_dirty(main_data.layer);
}

// Left is select and right is back, the mapping the system's own touch bridge uses
static void on_swipe(RotarySwipeDirection direction, void *context) {
  // before the returns below, as in on_click
  prv_idle_seen();
  // Checked before the direction, so a swipe in any direction silences the alert, and does
  // nothing else.
  if (prv_silence_alert()) {
    layer_mark_dirty(main_data.layer);
    return;
  }
  if (direction != RotarySwipeDirection_Left && direction != RotarySwipeDirection_Right) {
    return; // up and down are not bound, so they are silent as well as inert
  }
  // A swipe has nothing to feel, so it gets a pulse; after the direction check, so unbound
  // directions do not buzz.
  vibes_short_pulse();
  if (direction == RotarySwipeDirection_Right) {
    prv_back_retreat();
  } else if (prv_rewind_alert()) {
    // as prv_select_click_handler: the rewind animates the ring back, which the drawing_update()
    // below would cut short
    layer_mark_dirty(main_data.layer);
    return;
  } else {
    prv_select_advance();
  }
  drawing_update();
  layer_mark_dirty(main_data.layer);
}

// A finger put down in the middle and kept there is the held select, and resets.
// The hint is the same shrinking focus layer the button shows while it is held.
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

// Register the click wheel on the app's window
static void prv_rotary_register(Window *window) {
  RotaryConfig cfg = rotary_kit_default_config();
  cfg.center_x = PBL_DISPLAY_WIDTH / 2;
  cfg.center_y = PBL_DISPLAY_HEIGHT / 2;
  // Two thirds of the ring, just outside the digits. Much smaller would let a shaking finger fake
  // a detent, since one pixel of sideways noise is 57/r degrees.
  cfg.min_radius = drawing_ring_radius() * 2 / 3;
  // 15 detents a turn; the multiplier doubles twice, so a turn is worth 15, 30 or 60 steps
  cfg.degrees_per_click = 24;
  cfg.on_click = on_click;
  cfg.on_hold = on_hold;
  cfg.on_swipe = on_swipe;
  rotary_kit_set_window_config(window, &cfg);
}

static void prv_window_appear(Window *window) {
  // RotaryKit still no-ops if the hardware reports no touch surface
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
  // point the buttons at the coarsest field the stored time uses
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
    // launch timer immediately for wakeups and quick launches
    prv_app_timer_callback(NULL);
  } else {
    // the system opening animation freezes the app on the first frame, so wait for it before
    // animating elements in
    main_data.app_timer =
        app_timer_register(SYSTEM_ENTRANCE_ANIMATION_MS, prv_app_timer_callback, NULL);
  }
  // instant start, unless this is a wakeup, which is a stored timer elapsing
  if (reason != APP_LAUNCH_WAKEUP) {
    prv_instant_arm();
  }
  // the auto-close, with the launch as the last input
  main_data.input_ms = (int64_t)epoch();
  main_data.idle_timer = app_timer_register(IDLE_CLOSE_MS, prv_idle_expire, NULL);
}

// Schedule the wakeup which reopens the app when the timer elapses
// wakeup_schedule refuses a time in the past or within a minute either side of another app's
// wakeup, reporting it only in its return value, so step away from a blocked slot and ask again.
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
  // an unspent window is not stored
  prv_instant_close();
  if (main_data.idle_timer) {
    app_timer_cancel(main_data.idle_timer);
    main_data.idle_timer = NULL;
  }
  // Leaving inside a held alert stores the paused length, as the hold running out would; stored as
  // it stands, the overrun would come back as a stopwatch.
  if (prv_alarm_held()) {
    timer_rewind(false);
  }
  // schedule wakeup on the second the digits count down to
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
