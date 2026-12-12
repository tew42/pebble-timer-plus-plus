// What a test can see of stub/app.c, the host bodies behind stub/syntax/pebble.h
#pragma once
#include <pebble.h>

// app timers: fire one if it has fallen due by epoch(), and say when one falls due
bool stub_app_timer_fire(AppTimer *timer);
bool stub_app_timer_pending(AppTimer *timer, uint64_t *due_ms, uint32_t *ms);
void stub_app_timers_clear(void); //< every timer gone, as at a fresh launch
// what click_recognizer_is_repeating answers: a held button's repeats
extern bool stub_click_repeating;
// set by window_stack_pop, for a test to clear
extern bool stub_window_popped;
extern AppLaunchReason stub_launch_reason;
// the wakeup service: slots another app holds, and the slot this one was given (zero for none)
extern int64_t stub_wakeup_taken[8];
extern int stub_wakeup_takens;
extern int64_t stub_wakeup_set;
void stub_wakeup_reset(void);
// the last string handed to graphics_draw_text
extern char stub_drawn_text[32];
