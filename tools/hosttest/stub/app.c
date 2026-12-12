// Bodies for the rest of the Pebble API that main.c and drawing.c call, built against
// stub/syntax/pebble.h, so those two files can be run on the host rather than only compiled.
// Nothing here models the firmware beyond what a test reads back: app timers run against the
// test's epoch() and fire only when the test asks, the wakeup service refuses what the real one
// refuses, and a window pop and the last text drawn are recorded.
#include <pebble.h>
#include <pebble-scalable/pebble-scalable.h>
#include <stdio.h>
#include "app.h"

uint64_t epoch(void);

// --- app timers, several at once, each with the epoch it falls due at ---
struct AppTimer {
  void (*cb)(void *);
  void *data;
  uint64_t due_ms;
  uint32_t ms;
  bool live;
};
static struct AppTimer s_timers[32];

AppTimer *app_timer_register(uint32_t ms, void (*cb)(void *), void *data) {
  for (unsigned n = 0; n < sizeof(s_timers) / sizeof(s_timers[0]); n++) {
    if (!s_timers[n].live) {
      s_timers[n] = (struct AppTimer){cb, data, epoch() + ms, ms, true};
      return &s_timers[n];
    }
  }
  fprintf(stderr, "stub: out of app timers\n");
  abort();
}
void app_timer_cancel(AppTimer *timer) {
  if (timer) {
    timer->live = false;
  }
}
bool app_timer_reschedule(AppTimer *timer, uint32_t ms) {
  if (!timer || !timer->live) {
    return false;
  }
  timer->due_ms = epoch() + ms;
  timer->ms = ms;
  return true;
}
bool stub_app_timer_fire(AppTimer *timer) {
  if (!timer || !timer->live || timer->due_ms > epoch()) {
    return false;
  }
  timer->live = false;
  timer->cb(timer->data);
  return true;
}
bool stub_app_timer_pending(AppTimer *timer, uint64_t *due_ms, uint32_t *ms) {
  if (!timer || !timer->live) {
    return false;
  }
  if (due_ms) { (*due_ms) = timer->due_ms; }
  if (ms) { (*ms) = timer->ms; }
  return true;
}
void stub_app_timers_clear(void) { memset(s_timers, 0, sizeof(s_timers)); }

// --- windows, layers and clicks: handles to point at, and a record of the pop ---
static char s_window, s_layer;
bool stub_window_popped;
Window *window_create(void) { return (Window *)&s_window; }
void window_destroy(Window *window) {}
Layer *window_get_root_layer(Window *window) { return (Layer *)&s_layer; }
void window_stack_push(Window *window, bool animated) {}
void window_stack_pop(bool animated) { stub_window_popped = true; }
void window_set_click_config_provider(Window *window, void (*provider)(void *)) {}
void window_set_window_handlers(Window *window, WindowHandlers handlers) {}
Layer *layer_create(GRect frame) { return (Layer *)&s_layer; }
void layer_destroy(Layer *layer) {}
GRect layer_get_bounds(Layer *layer) { return GRect(0, 0, 200, 228); }
void layer_set_update_proc(Layer *layer, void (*proc)(Layer *, GContext *)) {}
void layer_add_child(Layer *parent, Layer *child) {}
void layer_mark_dirty(Layer *layer) {}
void window_single_click_subscribe(ButtonId button, ClickHandler handler) {}
void window_single_repeating_click_subscribe(ButtonId button, uint16_t repeat_ms,
                                             ClickHandler handler) {}
void window_long_click_subscribe(ButtonId button, uint16_t delay_ms, ClickHandler down,
                                 ClickHandler up) {}
void window_raw_click_subscribe(ButtonId button, ClickHandler down, ClickHandler up, void *ctx) {}
bool stub_click_repeating;
bool click_recognizer_is_repeating(ClickRecognizerRef recognizer) { return stub_click_repeating; }

// --- services ---
void tick_timer_service_subscribe(TimeUnits units, void (*handler)(struct tm *, TimeUnits)) {}
void tick_timer_service_unsubscribe(void) {}
AppLaunchReason stub_launch_reason = APP_LAUNCH_SYSTEM;
AppLaunchReason launch_reason(void) { return stub_launch_reason; }
void app_event_loop(void) {}
void vibes_cancel(void) {}
void vibes_short_pulse(void) {}
bool clock_is_24h_style(void) { return true; }
void app_log(uint8_t level, const char *src, int line, const char *fmt, ...) {}

// The wakeup service refuses a time at or before now, and any slot strictly inside a minute
// either side of one already taken, and nothing else
int64_t stub_wakeup_taken[8];
int stub_wakeup_takens;
int64_t stub_wakeup_set;
void stub_wakeup_reset(void) {
  stub_wakeup_takens = 0;
  stub_wakeup_set = 0;
}
WakeupId wakeup_schedule(time_t timestamp, int32_t cookie, bool notify_if_missed) {
  const int64_t at = (int64_t)timestamp;
  if (at <= (int64_t)(epoch() / 1000)) {
    return -1;
  }
  for (int i = 0; i < stub_wakeup_takens; i++) {
    const int64_t gap = at - stub_wakeup_taken[i];
    if (gap > -60 && gap < 60) {
      return -1;
    }
  }
  stub_wakeup_set = at;
  return 1;
}
void wakeup_cancel_all(void) {}

// --- drawing: nothing is drawn, but the last text is kept ---
char stub_drawn_text[32];
void graphics_context_set_fill_color(GContext *ctx, GColor color) {}
void graphics_context_set_stroke_color(GContext *ctx, GColor color) {}
void graphics_context_set_text_color(GContext *ctx, GColor color) {}
void graphics_fill_rect(GContext *ctx, GRect rect, uint16_t radius, GCornerMask corners) {}
void graphics_fill_circle(GContext *ctx, GPoint center, uint16_t radius) {}
void graphics_fill_radial(GContext *ctx, GRect rect, GOvalScaleMode scale, uint16_t inset,
                          int32_t angle_start, int32_t angle_end) {}
void graphics_draw_text(GContext *ctx, const char *text, GFont font, GRect box,
                        GTextOverflowMode overflow, GTextAlignment alignment, void *attributes) {
  snprintf(stub_drawn_text, sizeof(stub_drawn_text), "%s", text);
}
void gpath_draw_filled(GContext *ctx, GPath *path) {}
void gpath_draw_outline(GContext *ctx, GPath *path) {}
GFont fonts_get_system_font(const char *key) { return (GFont)key; }
GFont scl_get_font(int which) { return NULL; }
void scl_set_font_set(int which, ScalableFontSet set) {}
int16_t scl_x(int16_t value) { return (int16_t)(value * 200 / 1000); }
int16_t scl_y(int16_t value) { return (int16_t)(value * 228 / 1000); }
GRect grect_inset(GRect r, GEdgeInsets in) {
  return GRect(r.origin.x + in.left, r.origin.y + in.top, r.size.w - in.left - in.right,
               r.size.h - in.top - in.bottom);
}
GPoint grect_center_point(const GRect *r) {
  return GPoint(r->origin.x + r->size.w / 2, r->origin.y + r->size.h / 2);
}
// the ring's radius goes through these; its size is not under test, so any nonzero answer will do
int32_t sin_lookup(int32_t angle) { return TRIG_MAX_RATIO; }
int32_t cos_lookup(int32_t angle) { return TRIG_MAX_RATIO; }
int32_t atan2_lookup(int16_t y, int16_t x) { return TRIG_MAX_ANGLE / 8; }
