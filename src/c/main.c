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

// Main constants
#define BUTTON_HOLD_REPEAT_MS 100
#define PEEK_DURATION_MS 1000
// How long the instant start window waits before asking again whether the finger has gone.
// Short enough that the start is not visibly late, and it only ever runs while a finger is
// actually down.
#define INSTANT_DEFER_MS 100
// How long the app will sit with nothing pressed before it takes itself off the screen, where
// the clock is stopped. See the auto-close block below.
#define IDLE_CLOSE_MS (5 * 60 * MSEC_IN_SEC)
#define SYSTEM_ENTRANCE_ANIMATION_MS 400
// Wakeup scheduling
// A wakeup is refused within a minute either side of another app's, so stepping clear of one
// blocked slot can take two steps of a minute. The margin below is for this app to finish closing
// before a wakeup it asked for can land, and is not a rule of the service's: the only times
// wakeup_schedule refuses outright are one in the past and one inside another app's minute.
#define WAKEUP_STEP_S 60
#define WAKEUP_STEPS 2
#define WAKEUP_TEARDOWN_S 5

// Main data structure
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

// Function declarations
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
// Any button does this much, and the press which does it means nothing else. The alert itself
// stands, so the next press means what it usually would -- and select can still hand the set time
// back for as long as the window lasts.
static bool prv_silence_alert(void) {
  if (!timer_is_vibrating()) {
    return false;
  }
  vibes_cancel();
  timer_silence();
  return true;
}

// Check whether the alert is being held rather than turning into a stopwatch
// While it stands, select is the only press which does anything beyond stopping the noise.
static bool prv_alarm_held(void) { return timer_is_alerting() && !settings_overrun_chrono(); }

// Put the timer back to the time it was set to, if it is inside its alert window
// This is select's job at the alert: the timer is ready to run again, held, on the seconds field.
// A held alert keeps the start of the run as well, so a start from the edit finishes on the
// original schedule, and the length has to be taken past the time already gone before it will.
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

// Check whether a peek at the exact time is in progress
bool main_is_peeking(void) { return main_data.peeking; }

// Show the exact time for a moment
// The coarse cadences hold digits back, and this is how to see them without disturbing the timer.
// A moment is all it is: holding it would stop nothing, so it would go stale rather than wait.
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

// Instant start, after the idea in jazzabeanie/pebble-timer-quick: the seconds spent setting a
// timer are seconds the timer is wrong by, so the clock is counted from the moment the app came
// to rest at zero rather than from the moment it was told to go.
//
// The window is two things at once, and both are measured by the same setting. It is how long the
// app waits at zero before starting the stopwatch by itself, and it is the longest pause between
// presses the credit survives. The first press stands the wait down but keeps the credit, which is
// what makes a five second window usable: once anything has been touched nothing starts by itself,
// the length can be dialed at leisure, and the start it is eventually given is still credited.
//
// A consequence worth being explicit about: because the first press ends the wait, the window can
// only ever start a stopwatch by itself. A dialed timer is one select also starts, and that
// start is credited, which is the half of it that matters.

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
// Before any press it is the wait so far, capped at the window, which is what the stopwatch the
// wait starts is given. After one it is all the time since the window opened, for as long as the
// presses come no more than the window apart. A longer pause ends it: the first press keeps the
// credit alive with nothing left to end it, and pressing up and coming back ten minutes later
// would otherwise credit ten minutes.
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
// Nothing special is needed for a credit larger than the length that was dialed: the value
// crosses zero, which already means an elapsed timer, and the alert sounds on the next refresh.
static void prv_instant_spend(void) {
  const int64_t credit_ms = main_instant_credit_ms();
  prv_instant_close();
  if (credit_ms > 0) {
    timer_add_elapsed(credit_ms);
  }
}

// Stand the wait down, keeping the credit, because something has been pressed
// A press after a pause longer than the window closes the window instead: from there until the
// next reset the app behaves as it does with instant start off.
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
// The same start select makes from the seconds field, credited, so the digits read the window the
// instant they appear. The ring snaps there as it does for select: the refresh loop's first pass
// draws the credited position, and traveling to it would be an animation nobody is watching.
static void prv_instant_expire(void *data) {
  main_data.instant_timer = NULL;
#if APP_TOUCH_CONTROLS
  // Not while a finger is on the screen. A gesture is only classified when it lifts, so starting
  // a stopwatch underneath one which turns out to be the swipe that leaves would put a run nobody
  // asked for into what gets stored on the way out -- the same defect the buttons had, fixed in
  // 96ae982. Waiting costs nothing: with nothing pressed, the credit main_instant_credit_ms hands
  // out is capped at the window length, so a start held back by a few hundred milliseconds is
  // still credited the same.
  // Note this defers the wait rather than standing it down. A finger which turns out to have been
  // a graze should leave the feature exactly as it found it, and only a gesture which means
  // something calls prv_instant_stand_down().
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
// Two events reach here and they are the same event: launching with nothing to resume, and a
// reset. A reset does not drop the app into ordinary working, it puts it back at the start.
// Dialing down through zero is deliberately not one of them. timer_increment() resets the timer
// itself when the value would reach zero, but that is inside the timer and invisible here, which
// is the wanted answer: dial down to nothing, pause to think, and a stopwatch starting underneath
// would turn the next two presses from edits into a split and a peek.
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

// The auto-close. A watch app left sitting in the foreground costs battery for nothing, and most
// of all on a touch watch, where the digitizer draws power for as long as the window is up (see
// prv_window_appear). Five minutes with nothing pressed and the clock stopped is nobody being
// there, and going costs them nothing: prv_terminate stores the timer on the way out either way,
// so reopening puts back exactly what was left, dialed length and all.
//
// One thing holds the app open, and it is the one thing worth watching: a clock which is still
// moving. Everything else -- sitting at nothing, a length half dialed, a stopwatch paused mid
// run -- is somewhere the app can be picked up again from, so five minutes of nobody there is
// enough to leave. An earlier draft also exempted anything touched in this session, which sounds
// protective and is not: five minutes of no input already says nobody is working on it, and the
// rule it bought made a stored timer close while the same timer dialed by hand never did.
//
// The clock is a timestamp rather than a timer re-armed per press, so that a press does not have
// to know what state it is about to produce. One timer is armed at launch and re-registers itself
// for the life of the app; a press only says when it happened. A call site missed that way can
// delay a close, and cannot cause a wrong one.

// Something was pressed
// Only the stamp: what the app does about it is read in the callback below, from the state the
// press leaves behind rather than the state it found.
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
  // Not out from under a finger, for the reason prv_instant_expire holds off: a gesture is only
  // classified when it lifts, so a window closed underneath one would drop whatever it turned out
  // to mean onto the watchface. This is the only thing watching for that, and it has to be: a
  // finger resting on the ring arms no hold, so no hint fires, and it turns no detents unless it
  // moves a whole 24 degrees -- it produces no callbacks at all for as long as it sits there.
  // Only rotary_kit_in_progress() sees it. The host harness has no touch service, so this branch
  // is the one part of the auto-close controltest.c cannot reach.
  if (left_ms <= 0 && rotary_kit_in_progress()) {
    left_ms = INSTANT_DEFER_MS;
  }
#endif
  if (left_ms > 0) {
    main_data.idle_timer = app_timer_register((uint32_t)left_ms, prv_idle_expire, NULL);
    return;
  }
  // an instant start wait can still be standing, and the pop below is not instantaneous -- the
  // same reason prv_back_retreat closes it before leaving
  prv_instant_close();
  window_stack_pop(false);
}

// Get the field the buttons are pointed at
// This file knows where the buttons are pointed and the timer knows whether the clock is moving.
// They used to be handed out as one ControlMode, which meant every caller asking "is it counting"
// went through this file to have it ask the timer, and the two questions could only be asked
// together. They are separate questions with separate owners, so they are asked separately now.
Field main_get_field(void) { return main_data.field; }

// Background layer update procedure
static void prv_layer_update_proc_handler(Layer *layer, GContext *ctx) {
  // render the timer's visuals
  drawing_render(layer, ctx);
}

// Retreat one step, shared by the back button and the left swipe
// Back a field while there is a coarser one to go back to, and out of the app from the last of
// them. Written once for the same reason prv_select_advance is: the two inputs mean the same
// thing, and a second copy of this is a second place for the next rule to be forgotten -- as the
// instant start stand-down below already had to be written twice.
static void prv_back_retreat(void) {
  // as for every other press, and here it matters most: back is the press which leaves, and the
  // pop below is animated, so the event loop runs on for the length of it. A wait still standing
  // could fire behind the closing door and leave a stopwatch running in what gets stored.
  //
  // Open question, wanting a watch or an emulator to settle: back has no long click, so whether
  // window_single_click_subscribe dispatches it on the press or on the release cannot be read off
  // the source. On the release, this stand-down is as late as select's was before it was moved to
  // the raw handler, and the same gap is open across the press -- with a worse ending, since back
  // is the press which leaves and timer_persist_store would write the run. If it turns out to
  // dispatch on the release, back wants the raw subscribe select now has.
  prv_instant_stand_down();
  // get time parts
  uint16_t hr, min, sec;
  timer_get_time_parts(&hr, &min, &sec);
  // change control mode
  if (timer_is_paused() && ((hr && main_data.field == FieldMin) || main_data.field == FieldSec)) {
    main_data.field--;
  } else {
    window_stack_pop(true);
  }
}

// Back click handler
static void prv_back_click_handler(ClickRecognizerRef recognizer, void *ctx) {
  prv_idle_seen();
  // the press which stops the buzzing does nothing else
  if (prv_silence_alert()) {
    layer_mark_dirty(main_data.layer);
    return;
  }
  prv_back_retreat();
  // the ring does not move for this: the alert's rewind is select's now
  drawing_update();
  layer_mark_dirty(main_data.layer);
}

// Move the selected field by one step in the given direction
// Shared by the two buttons and the touch screen, which differ only in how they animate. The
// carry into the next place is the timer's to make so that the value never passes through zero on
// the way: a stopwatch run dialed from 59 minutes up to an hour stays a run.
static void prv_step_selected_field(int direction) {
  // the first press ends the wait for the app to start something by itself, and keeps the credit
  prv_instant_stand_down();
  int64_t place_ms;
  if (main_data.field == FieldHr) {
    place_ms = MSEC_IN_HR;
  } else if (main_data.field == FieldMin) {
    place_ms = MSEC_IN_MIN;
  } else {
    place_ms = MSEC_IN_SEC;
  }
  // A field runs over into the place above it, and only upwards: dialing down has always wrapped
  // inside the place rather than borrowing from it, which is the friendlier way round -- carrying
  // both ways would make a single press able to change two fields in either direction.
  // The buttons stay where they were pointed either way. Following the carry up to the new field
  // would leave the next press stepping hours when the one before it stepped minutes.
  const bool carry = direction > 0 && main_data.field != FieldHr;
  timer_increment((int64_t)direction * place_ms, carry);
  // drop back out of the hours field once the digits no longer show any
  uint16_t hr, min, sec;
  timer_get_time_parts(&hr, &min, &sec);
  if (!hr && main_data.field == FieldHr) {
    main_data.field = FieldMin;
  }
}

// Up click handler
static void prv_up_click_handler(ClickRecognizerRef recognizer, void *ctx) {
  prv_idle_seen();
  // the press which stops the buzzing does nothing else
  if (prv_silence_alert()) {
    layer_mark_dirty(main_data.layer);
    return;
  }
  if (prv_alarm_held()) {
    return; // the overrun under a held alert is not a stopwatch, so there is nothing to reveal
  }
  if (!timer_is_paused()) {
    prv_reveal_exact_time();
    drawing_update();
    layer_mark_dirty(main_data.layer);
    return;
  }
  prv_step_selected_field(1);
  // refresh, then animate: the bounce is computed from the laid-out rects and the field it is
  // aimed at, so it has to be asked for after the layout has taken the press into account
  drawing_update();
  if (!click_recognizer_is_repeating(recognizer)) {
    drawing_start_bounce_animation(true);
  }
  layer_mark_dirty(main_data.layer);
}

// Advance the select action, shared by the button and the touch screen
// While stopped it steps through the fields and starts the clock from the last of them; while
// counting, in either direction, it pauses, with the option to edit.
static void prv_select_advance(void) {
  // as for up and down: the press ends the wait, and the start it leads to is still credited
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
// Neither of them sets anything then, so both ask the same question in the direction the clock is
// going: show me exactly where you are.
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

// Select click handler
static void prv_select_click_handler(ClickRecognizerRef recognizer, void *ctx) {
  prv_idle_seen();
  // at the alert, select hands the time back rather than advancing
  if (prv_rewind_alert()) {
    layer_mark_dirty(main_data.layer);
    return;
  }
  prv_select_advance();
  // refresh
  drawing_update();
  layer_mark_dirty(main_data.layer);
}

// Select raw click handler
static void prv_select_raw_click_handler(ClickRecognizerRef recognizer, void *ctx) {
  // Stamped here rather than in prv_select_click_handler alone, because this is the down edge.
  // Select carries a long click, so its single click handler only arrives on the release, and a
  // press which is still being held is already somebody being here.
  prv_idle_seen();
  // The press-down edge, and the only early edge select gets: it carries a long click, so the
  // system cannot dispatch prv_select_click_handler until the release, and prv_instant_stand_down
  // lives inside prv_select_advance which only runs from there. That left the whole duration of
  // the press open for the wait to fire underneath it, start the stopwatch, and have the release
  // read !timer_is_paused() and pause a run the user never saw begin. Up and down have never had
  // the problem: window_single_repeating_click_subscribe hands them their own down edge.
  prv_instant_stand_down();
  // stop the buzzing on the way down, before the press has decided what it is
  prv_silence_alert();
  // animate and refresh
  drawing_start_reset_animation();
  layer_mark_dirty(main_data.layer);
}

// Select raw release handler
static void prv_select_raw_release_handler(ClickRecognizerRef recognizer, void *ctx) {
  // the shrink hints that the button is held, so it ends when the press does
  drawing_stop_reset_animation();
  layer_mark_dirty(main_data.layer);
}

// Put everything back to zero, shared by the held button and the held touch
// Written once for the reason prv_select_advance and prv_back_retreat are: the two inputs mean the
// same thing, and re-arming the instant start window is exactly the sort of rule which gets
// remembered in one copy and forgotten in the other.
static void prv_reset_perform(void) {
  prv_idle_seen();
  main_data.field = FieldMin;
  timer_reset();
  prv_refresh_stop();
  // back at the start, so the window opens again on a fresh budget
  prv_instant_arm();
  // the hold has done what it was hinting at, so the focus layer returns to full size now
  drawing_stop_reset_animation();
  // animate and refresh
  drawing_update_animated();
  layer_mark_dirty(main_data.layer);
}

// Select long click handler
static void prv_select_long_click_handler(ClickRecognizerRef recognizer, void *ctx) {
  prv_reset_perform();
}

// Down click handler
static void prv_down_click_handler(ClickRecognizerRef recognizer, void *ctx) {
  prv_idle_seen();
  // the press which stops the buzzing does nothing else
  if (prv_silence_alert()) {
    layer_mark_dirty(main_data.layer);
    return;
  }
  if (prv_alarm_held()) {
    return; // the overrun under a held alert is not a stopwatch, so there is nothing to reveal
  }
  if (!timer_is_paused()) {
    prv_reveal_exact_time();
    drawing_update();
    layer_mark_dirty(main_data.layer);
    return;
  }
  prv_step_selected_field(-1);
  // as prv_up_click_handler: the layout first, then the bounce over the top of it
  drawing_update();
  if (!click_recognizer_is_repeating(recognizer)) {
    drawing_start_bounce_animation(false);
  }
  layer_mark_dirty(main_data.layer);
}

// Click configuration provider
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

// AppTimer callback
static void prv_app_timer_callback(void *data) {
  main_data.app_timer = NULL;
  // check if timer is complete. A held alert which ran out with nobody answering it closes the
  // app, as five minutes left alone would anywhere else, storing the timer it has rewound. Not
  // from under a finger, for prv_idle_expire's reason: the idle close, which waits one out, is
  // left to do it then, and the rewound timer is drawn meanwhile.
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
    // the buzz is re-enqueued from here, so it keeps a one second cadence while it lasts whatever
    // the coarse update modes ask for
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
// A sleep left over from an earlier run can be a whole minute long at the coarsest cadence, so it
// has to be canceled rather than waited out
static void prv_refresh_restart(void) {
  prv_refresh_stop();
  prv_app_timer_callback(NULL);
}

// New settings received from the phone
static void prv_settings_updated(void) {
  // a window which has been switched off closes at once, credit and all. A window whose length
  // changed is left alone: re-opening it would throw away the credit already standing, and the
  // length is read whenever the credit is, so the new one applies straight away.
  uint32_t window_ms;
  if (!settings_instant_start_ms(&window_ms)) {
    prv_instant_close();
  }
  // adopt the new cadence immediately rather than after the pending sleep; the callback redraws
  prv_refresh_restart();
}

#if APP_TOUCH_CONTROLS

static void on_click(int direction, int click_num, void *context) {
  // before the returns below: a detent which turns out to do nothing is still somebody turning it
  prv_idle_seen();
  // the detent which stops the buzzing does nothing else
  if (prv_silence_alert()) {
    layer_mark_dirty(main_data.layer);
    return;
  }
  if (!timer_is_paused()) {
    // The wheel sets the time and nothing else. Up and down ask to see the exact time while the
    // clock runs, and that reading is a toggle counting up -- a split is held, then let go -- so
    // firing it per detent made a single flick toggle it many times and left the outcome to the
    // parity of the detent count. A gesture whose result depends on how far the thumb happened to
    // travel is worse than one that does nothing, so this one does nothing.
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

// Left is select and right is back, which is the mapping the system's own touch bridge uses. It
// reads as a drag rather than as a pointer: the finger goes left and the selection advances right
// through the fields, the way pulling a strip along under a fixed cursor would.
static void on_swipe(RotarySwipeDirection direction, void *context) {
  // before the returns below, as in on_click: the two unbound directions are inert, not unheard
  prv_idle_seen();
  // The swipe which stops the buzzing does nothing else and does not pulse for it -- and it is
  // checked before the direction, so all four directions can call off an alert even though only
  // two of them are bound to anything. Nothing else on this screen answers to a bare touch, so
  // the noise should at least answer to a gesture in any direction.
  if (prv_silence_alert()) {
    layer_mark_dirty(main_data.layer);
    return;
  }
  if (direction != RotarySwipeDirection_Left && direction != RotarySwipeDirection_Right) {
    return; // up and down are not bound, so they are silent as well as inert
  }
  // A swipe has no travel or click to feel, so it gets the one pulse the buttons do not need: the
  // system's own short pulse, which is felt where a custom 40 ms one was not. Fired from here
  // rather than by RotaryKit's swipe_vibe_ms, which cannot know that this app acts on two
  // directions out of the four and would buzz for the two it ignores.
  vibes_short_pulse();
  if (direction == RotarySwipeDirection_Right) {
    prv_back_retreat();
  } else if (prv_rewind_alert()) {
    // as prv_select_click_handler: at the alert, select hands the time back rather than advancing,
    // and it returns having refreshed already -- with the ring animated back rather than snapped
    // there. The drawing_update() below would stop that arc and put the ring where it was going
    // before a frame of it had been drawn, so the button path returns here and so does this one.
    layer_mark_dirty(main_data.layer);
    return;
  } else {
    prv_select_advance();
  }
  drawing_update();
  layer_mark_dirty(main_data.layer);
}

// A finger put down in the middle and kept there is the held select, and resets.
// The hint is the same shrinking focus layer the button draws while it is held, so the gesture
// announces itself the same way and can be called off the same way -- by going somewhere else
// before it fires.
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
  // Two thirds of the ring. The dead zone was a fixed 40px, which is 40% of emery's width and 31%
  // of gabbro's and lines up with nothing that is drawn; sized off the ring it scales with the
  // display and lands just outside the digits, so the rule reads as turn the ring, and the middle
  // is something else. Its job is now steadiness rather than aim: one pixel of sideways noise is
  // 57/r degrees, so a smaller circle would let a shaking finger fake a detent.
  cfg.min_radius = drawing_ring_radius() * 2 / 3;
  // 24° a detent is 15 of them in a full turn, and the multiplier doubles twice, so a turn of the
  // wheel is worth 15 seconds taken slowly, 30 faster and 60 flat out. A minute of seconds is one
  // turn at the top of the range, which is the number worth having on a clock.
  cfg.degrees_per_click = 24;
  cfg.click_vibe_ms = 0; //< detents are silent; a spin would otherwise buzz continuously
  cfg.swipe_vibe_ms = 0; //< on_swipe pulses for itself, for the one direction it acts on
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

// TickTimerService callback
static void prv_tick_timer_service_callback(struct tm *tick_time, TimeUnits units_changed) {
  // refresh
  layer_mark_dirty(main_data.layer);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Loading and Unloading
//

// Initialize the program
static void prv_initialize(void) {
  // cancel any existing wakeup events
  wakeup_cancel_all();
  // load timer and settings
  timer_persist_read();
  settings_initialize(prv_settings_updated);
  // point the buttons at the coarsest field the stored time uses; whether that shows at all is
  // the timer's business, and whoever draws it asks timer_is_paused()
  uint16_t hr, min, sec;
  timer_get_time_parts(&hr, &min, &sec);
  main_data.field = hr ? FieldHr : FieldMin;

  // initialize window
  main_data.window = window_create();
  ASSERT(main_data.window);
  window_set_click_config_provider(main_data.window, prv_click_config_provider);
  Layer *window_root = window_get_root_layer(main_data.window);
  GRect window_bounds = layer_get_bounds(window_root);
#if APP_TOUCH_CONTROLS
  // The digitizer draws power for as long as it is subscribed, and RotaryKit subscribes with the
  // first window registered and unsubscribes with the last one cleared. Registering on appear and
  // clearing on disappear therefore hands it the window's lifetime rather than the app's, which
  // is what the SDK asks for. Set before the push, so the first appear is not missed.
  window_set_window_handlers(main_data.window, (WindowHandlers){
                                                   .appear = prv_window_appear,
                                                   .disappear = prv_window_disappear,
                                               });
#endif
  window_stack_push(main_data.window, true);
  // initialize main layer
  main_data.layer = layer_create(window_bounds);
  ASSERT(main_data.layer);
  layer_set_update_proc(main_data.layer, prv_layer_update_proc_handler);
  layer_add_child(window_root, main_data.layer);

  // initialize drawing singleton
  drawing_initialize(main_data.layer);
  // subscribe to tick timer service
  tick_timer_service_subscribe(MINUTE_UNIT, prv_tick_timer_service_callback);
  // start refreshing
  AppLaunchReason reason = launch_reason();
  if (reason == APP_LAUNCH_QUICK_LAUNCH || reason == APP_LAUNCH_WAKEUP) {
    // launch timer immediately for wakeups and quick launches
    prv_app_timer_callback(NULL);
  } else {
    // the system opening animation freezes the app on the first frame, wait until that is done
    // before animating elements in (ideally there would be a better way to detect/get when the
    // system animation finished)
    main_data.app_timer =
        app_timer_register(SYSTEM_ENTRANCE_ANIMATION_MS, prv_app_timer_callback, NULL);
  }
  // instant start, if the app has opened onto nothing to resume. A wakeup never has: it is the
  // timer it stored coming back to say it has elapsed.
  if (reason != APP_LAUNCH_WAKEUP) {
    prv_instant_arm();
  }
  // the auto-close, which runs for the life of the app and re-registers itself. Armed with the
  // launch as the last input, so an app opened onto stored state nobody touches closes on time.
  main_data.input_ms = (int64_t)epoch();
  main_data.idle_timer = app_timer_register(IDLE_CLOSE_MS, prv_idle_expire, NULL);
}

// Schedule the wakeup which reopens the app when the timer elapses
// wakeup_schedule refuses a slot within a minute either side of another app's wakeup, and reports
// that in its return value rather than by failing loudly, so an unchecked call can leave a timer
// with no wakeup at all. Step away from a blocked slot and ask again.
// Earlier is tried before later: waking early means the app is already running when the timer
// elapses, so the alert is still on time, where a later wakeup delays the alert itself.
// Nothing is ruled out before asking, because the service is the only thing which knows what it
// will take. An earlier version filtered every candidate against a minimum lead of its own, on the
// belief that a wakeup could not be scheduled within thirty seconds of now. No such rule exists --
// sys_wakeup_schedule refuses a time in the past and a slot inside another app's minute, and
// nothing else -- so the filter did no good and real harm: a timer with less than that left had
// every candidate skipped unasked and was sent to a slot after its own elapse, which is how a
// twenty second timer came to alert thirty-five seconds later.
static void prv_schedule_wakeup(time_t elapse_time) {
  for (uint8_t step = 0; step <= WAKEUP_STEPS; step++) {
    if (wakeup_schedule(elapse_time - step * WAKEUP_STEP_S, 0, true) >= 0) {
      return;
    }
  }
  // Everything at or before the elapse is taken or already past. A moment from now is still
  // sooner than anything beyond the elapse, and waking early costs nothing -- the app is simply
  // already running when the timer finishes -- so it is worth one ask before settling for a late
  // alert.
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

// Terminate the program
static void prv_terminate(void) {
  // unsubscribe from timer and settings services
  tick_timer_service_unsubscribe();
  settings_terminate();
  // an unspent window goes no further than the app: nothing about it is stored, and the wakeup
  // below is only ever scheduled for a running countdown, which is a window already spent
  prv_instant_close();
  if (main_data.idle_timer) {
    app_timer_cancel(main_data.idle_timer);
    main_data.idle_timer = NULL;
  }
  // Leaving inside a held alert stores what its five minutes running out would: the length,
  // paused. Stored as it stands, the overrun would come back as the stopwatch the setting turned
  // off, since a stored run past zero carries no alert and never reaches the rewind.
  if (prv_alarm_held()) {
    timer_rewind(false);
  }
  // schedule wakeup on the second the digits count down to, rather than truncating to just
  // before it
  if (!timer_is_chrono() && !timer_is_paused()) {
    prv_schedule_wakeup((epoch() + timer_get_display_ms()) / MSEC_IN_SEC);
  }
  // destroy
  timer_persist_store();
  drawing_terminate();
  utility_terminate();
  layer_destroy(main_data.layer);
  window_destroy(main_data.window);
}

// Entry point
int main(void) {
  prv_initialize();
  app_event_loop();
  prv_terminate();
}
