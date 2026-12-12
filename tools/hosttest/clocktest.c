// The footer's projected finish time, from the real drawing.c: a paused countdown projects its end
// from now, less any instant start credit standing; a timer edited after a held alert keeps the
// end its original start gives; anything else shows the clock as it is.
#define _POSIX_C_SOURCE 200809L //< setenv and tzset, so the footer is read in UTC
#include "utility.h"
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "app.h"

static uint64_t fake_now_ms = 1700000000000ULL; // 22:13:20 UTC
uint64_t epoch(void) { return fake_now_ms; }

#include "settings.c"
#include "timer.c"
#include "drawing.c"

// what drawing.c asks of main.c
static int64_t credit_ms;
int64_t main_instant_credit_ms(void) { return credit_ms; }
bool main_is_peeking(void) { return false; }
Field main_get_field(void) { return FieldSec; }
// and of animation.c, which nothing here needs to run
void animation_rect_start(GRect *target, GRect to, uint32_t duration, AnimationCurve curve) {
  (*target) = to;
}
void animation_int16_start(int16_t *target, int16_t to, uint32_t duration, AnimationCurve curve) {
  (*target) = to;
}
void animation_int16_bounce(int16_t *target, int16_t peak, uint32_t out_ms, uint32_t back_ms,
                            uint32_t delay_ms) {}
void animation_int16_shake(int16_t *target, int16_t amplitude, uint32_t leg_ms) {}
void animation_stop(void *target) {}
void animation_stop_all(void) {}
void animation_initialize(Layer *layer) {}

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

static const char *footer(void) {
  prv_render_footer_text(NULL, GRect(0, 0, 200, 228));
  return stub_drawn_text;
}
static void timer_of(int64_t length_ms) {
  timer_reset();
  timer_increment(length_ms, false);
}

int main(void) {
  setenv("TZ", "UTC", 1);
  tzset();

  printf("a paused countdown projects its end from now:\n");
  timer_of(5 * MSEC_IN_MIN);
  CHECK(!strcmp(footer(), "22:18"), "5:00 from 22:13:20 should end 22:18, got %s", footer());
  printf("  5:00 at 22:13:20 ends %s\n", footer());

  printf("\nless the instant start credit the start will be given:\n");
  credit_ms = 30000;
  CHECK(!strcmp(footer(), "22:17"), "5:00 credited 0:30 should end 22:17, got %s", footer());
  printf("  credited 0:30 it ends %s\n", footer());
  // a credit beyond the length projects an end already past, which is where the start lands it
  credit_ms = 6 * MSEC_IN_MIN;
  CHECK(!strcmp(footer(), "22:12"), "5:00 credited 6:00 should end 22:12, got %s", footer());
  credit_ms = 0;

  printf("\nanything but a paused countdown shows the clock as it is:\n");
  timer_toggle_play_pause(); // running: the credit has been spent by now
  credit_ms = 30000;
  CHECK(!strcmp(footer(), "22:13"), "a running countdown should show 22:13, got %s", footer());
  credit_ms = 0;
  timer_reset();
  timer_toggle_play_pause();
  fake_now_ms += 100000;
  timer_toggle_play_pause(); // a paused stopwatch run of 1:40
  CHECK(!strcmp(footer(), "22:15"), "a paused stopwatch should show 22:15, got %s", footer());
  fake_now_ms -= 100000;
  printf("  ok\n");

  printf("\nan edit after a held alert ends on the original schedule:\n");
  timer_of(MSEC_IN_MIN);
  timer_toggle_play_pause(); // started at 22:13:20
  fake_now_ms += 3 * MSEC_IN_MIN;
  timer_rewind(true); // select at a held alert, three minutes on
  CHECK(timer_get_origin_ms(), "the rewind should have kept the start");
  CHECK(!strcmp(footer(), "22:14"), "1:00 from 22:13:20 should end 22:14, got %s", footer());
  timer_increment(5 * MSEC_IN_MIN, false);
  CHECK(!strcmp(footer(), "22:19"), "6:00 from 22:13:20 should end 22:19, got %s", footer());
  printf("  ended %s, reckoned from 22:13:20 at 22:16:20\n", footer());
  fake_now_ms -= 3 * MSEC_IN_MIN;

  printf(failures ? "\n%d FAILURES\n" : "\nthe footer projects the finish\n", failures);
  return failures != 0;
}
