// The progress ring, from the real drawing.c: the arc and its band cover the real values the
// digits stand for, the ring moves only when the digits do, and an animated move starts from the
// exact reading.
#include "utility.h"
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "app.h"

static uint64_t fake_now_ms = 1700000000000ULL;
uint64_t epoch(void) { return fake_now_ms; }

#include "settings.c"
#include "timer.c"
#include "drawing.c"

// what drawing.c asks of main.c
bool main_is_peeking(void) { return false; }
Field main_get_field(void) { return FieldSec; }
int64_t main_instant_credit_ms(void) { return 0; }
// animations land at once, and the last move of the ring is kept to be looked at
static struct { bool started; int16_t from, to; } ring_move;
void animation_rect_start(GRect *target, GRect to, uint32_t duration, AnimationCurve curve) {
  (*target) = to;
}
void animation_int16_start(int16_t *target, int16_t to, uint32_t duration, AnimationCurve curve) {
  if (target == &drawing_data.progress_angle) {
    ring_move.started = true;
    ring_move.from = *target;
    ring_move.to = to;
  }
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

// the ring's angle for a value inside its span, as drawing.c scales one
#define ANGLE(ms, span) ((int16_t)((int64_t)RING_ANGLE_MAX * (ms) / (span)))

typedef struct { int16_t solid, band, exact; bool show; } Ring;
// how the timer is held at a reading: running, paused (being set, or rewound), or split
typedef enum { Running, Paused, Split } Hold;

// Put the real timer at a reading: `value_ms` left of `length_ms`, or past it when `chrono`
static void timer_at(int64_t value_ms, bool chrono, int64_t length_ms, Hold hold) {
  timer_reset();
  if (length_ms) {
    timer_increment(length_ms, false);
  }
  timer_toggle_play_pause();
  fake_now_ms += chrono ? length_ms + value_ms : length_ms - value_ms;
  if (hold == Paused) {
    timer_toggle_play_pause();
  } else if (hold == Split) {
    timer_split_hold();
  }
}
static Ring ring_now(void) {
  prv_progress_ring_update();
  return (Ring){.solid = drawing_data.progress_angle,
                .band = drawing_data.band_angle,
                .exact = drawing_data.exact_angle,
                .show = drawing_data.show_band};
}
static Ring ring_at(int64_t value_ms, bool chrono, int64_t length_ms, Hold hold) {
  timer_at(value_ms, chrono, length_ms, hold);
  return ring_now();
}
// the digits as drawing.c lays them out, the masked ones as their placeholder
static void digits(char *out) {
  char buff[TEXT_FIELD_COUNT][6] = {{'\0'}};
  prv_format_text_fields(buff);
  snprintf(out, 32, "%s%s%s%s%s", buff[0], buff[1], buff[2], buff[3], buff[4]);
}
static void digits_at(int64_t value_ms, bool chrono, int64_t length_ms, char *out) {
  timer_at(value_ms, chrono, length_ms, Running);
  digits(out);
}

static void sweep(const char *label, bool chrono, int64_t length_ms, int64_t from, int64_t to) {
  char prev_digits[32] = "", prev_state[48] = "";
  bool first = true; int moved_alone = 0, digits_alone = 0;
  const int64_t span = chrono ? MSEC_IN_MIN : length_ms;
  // one run, read at every millisecond of it
  timer_at(from, chrono, length_ms, Running);
  const uint64_t at_from_ms = fake_now_ms;
  for (int64_t v = from; v <= to; v++) {
    fake_now_ms = at_from_ms + (chrono ? v - from : from - v);
    Ring r = ring_now();
    // 1. where a band is drawn it must cover the real values the label covers exactly, so its
    // low edge is the instant the label switches. Where none is drawn the arc is the displayed
    // value instead, so a timer's ring is full the moment it starts; that carries the same
    // rounding the digits do, and never reads behind the truth.
    const int64_t truth_ms = chrono ? v % MSEC_IN_MIN : v;
    const int64_t shown_ms = chrono ? timer_get_display_ms() % MSEC_IN_MIN : timer_get_display_ms();
    const int16_t floor = r.show ? r.solid : ANGLE(shown_ms - (chrono ? 0 : MSEC_IN_SEC), span);
    const int16_t truth = ANGLE(truth_ms, span);
    CHECK(truth >= floor && truth <= r.band,
          "%s: true %lldms (angle %d) outside the shown interval [%d,%d] at %lldms", label,
          (long long)truth_ms, truth, floor, r.band, (long long)v);
    CHECK(r.band >= r.solid, "%s: band before solid at %lldms", label, (long long)v);
    // 2. the ring must move exactly when the digits change
    // the whole ring state counts, not just the arc: at a cadence change the arc stays put and
    // the band collapses, which is still the ring changing in step with the digits unmasking
    char d[32]; digits(d);
    char state[48]; snprintf(state, sizeof(state), "%d/%d/%d", r.solid, r.show ? r.band : r.solid,
                             r.show);
    if (!first) {
      bool ring_moved = (strcmp(state, prev_state) != 0), text_changed = (strcmp(d, prev_digits) != 0);
      if (ring_moved && !text_changed) { moved_alone++; }
      if (text_changed && !ring_moved) { digits_alone++; }
    }
    first = false;
    snprintf(prev_digits, sizeof(prev_digits), "%s", d);
    snprintf(prev_state, sizeof(prev_state), "%s", state);
    if (failures) { return; }
  }
  // The requirement is one-directional: the ring must never update on its own schedule. The
  // converse does not hold and should not - at a cadence change the arc holds while the band
  // collapses, and a stopwatch on minute updates is fully banded, so its ring cannot move at all.
  CHECK(moved_alone == 0, "%s: ring moved without the digits %d times", label, moved_alone);
  (void)digits_alone;
  if (!failures) { printf("  ok  %s\n", label); }
}

int main(void) {
  const uint8_t tens[] = {SETTINGS_NEVER, 20, 40, 60, 90, 120};
  const uint8_t mins[] = {SETTINGS_NEVER, 1, 2, 3, 5, 7, 10};
  printf("band contains the truth, and moves only with the digits:\n");
  for (unsigned a = 0; a < sizeof(tens); a++) {
    for (unsigned b = 0; b < sizeof(mins); b++) {
      settings_data.ten_second_above_sec = tens[a];
      settings_data.minute_above_min = mins[b];
      char l1[64], l2[64];
      snprintf(l1, sizeof(l1), "timer 5:00   10s>%-3u min>%-3u", tens[a], mins[b]);
      snprintf(l2, sizeof(l2), "stopwatch    10s>%-3u min>%-3u", tens[a], mins[b]);
      sweep(l1, false, 300000, 1, 300000);
      sweep(l2, true, 0, 0, 180000);
      if (failures) { return 1; }
    }
  }
  printf("\ndegenerate cases:\n");
  settings_data.ten_second_above_sec = 20; settings_data.minute_above_min = 1;
  Ring r = ring_at(90000, true, 0, Running); // stopwatch, 1:30 elapsed, minute updates apply
  CHECK(r.show && r.solid == 0 && r.band == RING_ANGLE_MAX,
        "stopwatch on minute updates should band the whole ring, got [%d,%d] show=%d",
        r.solid, r.band, r.show);
  printf("  stopwatch + minute updates -> whole ring banded: solid=%d band=%d\n", r.solid, r.band);
  settings_data.ten_second_above_sec = SETTINGS_NEVER;
  settings_data.minute_above_min = SETTINGS_NEVER;
  r = ring_at(90000, true, 0, Running);
  CHECK(!r.show, "feature off should show no band");
  printf("  feature off -> no band (show=%d)\n", r.show);
  // a chrono band ending on the minute must be a full circle, not a wrap to zero
  settings_data.ten_second_above_sec = 20; settings_data.minute_above_min = SETTINGS_NEVER;
  r = ring_at(57000, true, 0, Running);
  CHECK(r.band == RING_ANGLE_MAX, "chrono band ending on the minute wrapped to %d", r.band);
  printf("  chrono band ending on the minute -> %d (RING_ANGLE_MAX), no wrap\n", r.band);

  // 5. while the timer is being set or paused the ring is exact and unbanded, and it follows
  // every second as it is dialed in
  // the cutoff must mark where the label will change, not the quantum above it
  printf("\n1 min timer at a 10s cadence, the 0:3_ band:\n");
  settings_data.ten_second_above_sec = 20; settings_data.minute_above_min = SETTINGS_NEVER;
  Ring b = ring_at(35000, false, 60000, Running);
  CHECK(b.solid == ANGLE(29000, 60000) && b.band == ANGLE(39000, 60000),
        "0:3_ should cover (29000,39000], got angles [%d,%d] for [%d,%d]", b.solid, b.band,
        ANGLE(29000, 60000), ANGLE(39000, 60000));
  printf("  covers [%d,%d] -> cutoff at %d/%d = %d degrees, not 180\n", b.solid, b.band, b.solid,
         RING_ANGLE_MAX, b.solid * 360 / RING_ANGLE_MAX);
  char l1a[32], l1b[32];
  digits_at(29001, false, 60000, l1a);
  digits_at(29000, false, 60000, l1b);
  CHECK(strcmp(l1a, "0:3_") == 0 && strcmp(l1b, "0:2_") == 0,
        "the label should switch at 29000: 29001->%s 29000->%s", l1a, l1b);
  printf("  and the label switches there: 29.001 %s -> 29.000 %s\n", l1a, l1b);

  printf("\nediting a 1:05 timer at 10s>20, min>1 (an exact value):\n");
  settings_data.ten_second_above_sec = 20; settings_data.minute_above_min = 1;
  int32_t prev = -1; int held = 0;
  for (int64_t v = 65000; v >= 60000; v -= 1000) {
    Ring e = ring_at(v, false, 65000, Paused);
    CHECK(!e.show, "edit mode showed a band at %llds", (long long)v / 1000);
    CHECK(e.solid == RING_ANGLE_MAX * v / 65000, "edit ring quantized at %llds: %d",
          (long long)v / 1000, e.solid);
    if (e.solid == prev) { held++; }
    prev = e.solid;
  }
  CHECK(held == 0, "edit ring failed to follow %d of the seconds dialed in", held);
  printf("  ok: exact, unbanded, and moves on every second\n");

  // 6. a split holds an exact time too, so the digits show every second of it and the ring stops
  // where they say rather than a coarse interval below
  printf("\nsplitting a stopwatch at 1:34 with minute updates on:\n");
  settings_data.ten_second_above_sec = 20; settings_data.minute_above_min = 1;
  Ring live = ring_at(94000, true, 0, Running);
  char sp[32]; digits(sp);
  Ring split = ring_at(94000, true, 0, Split);
  CHECK(live.show, "the running stopwatch should band the interval it is masking");
  CHECK(!split.show, "a split should not band an interval it is not masking");
  CHECK(split.solid == ANGLE(34000, MSEC_IN_MIN) && split.band == ANGLE(35000, MSEC_IN_MIN),
        "a split at 1:34 should cover [34000,35000), got angles [%d,%d]", split.solid,
        split.band);
  CHECK(split.solid == (int16_t)((int64_t)RING_ANGLE_MAX * 34000 / MSEC_IN_MIN),
        "the split ring sits at %d, not on the second it shows", split.solid);
  printf("  running %s banded [%d,%d], split exact at [%d,%d]\n", sp, live.solid, live.band,
         split.solid, split.band);

  // The moves which are not the counting -- a reset, a rewind -- travel rather than snap, and
  // drawing_update_animated() starts them from the exact reading when the ring is coarse: the
  // move settles what the masked digits stood for, so the shading goes at once and the arc has
  // the animation to itself. This pins where such a move starts and ends.
  printf("\nan animated move starts from the exact reading:\n");
  settings_data.ten_second_above_sec = 20;
  settings_data.minute_above_min = 1;
  // 1. the exact angle is the arc itself while nothing is masked, and inside the interval while
  // something is: so the step onto it is forward into the band, never back out of it
  int coarse = 0;
  for (int64_t v = 1000; v <= 3600000; v += 1000) {
    for (int c = 0; c < 2; c++) {
      Ring r = ring_at(v, c, 3600000, Running);
      if (r.show) {
        CHECK(r.exact >= r.solid && r.exact <= r.band,
              "exact %d outside [%d,%d] at %lldms chrono=%d", r.exact, r.solid, r.band,
              (long long)v, c);
        coarse++;
      } else {
        CHECK(r.exact == r.solid, "exact %d is not the arc %d at %lldms chrono=%d", r.exact,
              r.solid, (long long)v, c);
      }
    }
  }
  printf("  ok: exact sits on the arc unmasked, and inside the interval in %d coarse readings\n",
         coarse);

  // 2. the endpoints of each animated move, from drawing_update_animated() itself: the ring is
  // brought up to date on the state being left, the timer is moved, and the move it starts is
  // read back. `from` is the exact reading where the ring being left was coarse and the arc where
  // it was not; `to` is the arc of the state arrived at, and the two being equal is the case the
  // no-op guard drops.
  struct move {
    const char *what;
    int64_t from_ms, to_ms;      // the value before and after
    bool from_chrono, to_chrono; // whether each is counting up
    int64_t from_len, to_len;    // the timer length at each end
  };
  static const struct move moves[] = {
      {"reset from a coarse countdown", 300000, 0, false, true, 600000, 0},
      {"reset from a coarse stopwatch", 100000, 0, true, true, 0, 0},
      {"rewind from the elapse vibration", 5000, 600000, true, false, 600000, 600000},
      {"rewind of a paused stopwatch", 154000, 0, true, true, 0, 0},
      {"back a field, ring untouched", 300000, 300000, false, false, 600000, 600000},
  };
  for (int m = 0; m < (int)(sizeof(moves) / sizeof(moves[0])); m++) {
    const struct move *mv = &moves[m];
    const Ring before = ring_at(mv->from_ms, mv->from_chrono, mv->from_len, Running);
    // every state a move arrives at is stopped: reset, rewound, or being set
    timer_at(mv->to_ms, mv->to_chrono, mv->to_len, Paused);
    ring_move.started = false;
    drawing_update_animated();
    const Ring after = ring_now();
    const int32_t from = ring_move.started ? ring_move.from : after.solid;
    const int32_t to = ring_move.started ? ring_move.to : after.solid;
    CHECK(!after.show, "%s: the state arrived at should be unmasked", mv->what);
    CHECK(from == (before.show ? before.exact : before.solid),
          "%s: the move starts at %d, not the reading being left (%d)", mv->what, from,
          before.show ? before.exact : before.solid);
    CHECK(to == after.solid, "%s: the move ends at %d, not the arc arrived at (%d)", mv->what, to,
          after.solid);
    if (mv->from_ms == mv->to_ms && mv->from_len == mv->to_len) {
      CHECK(!ring_move.started, "%s: nothing moved, so the guard should drop it (%d to %d)",
            mv->what, from, to);
    } else {
      CHECK(ring_move.started && from != to, "%s: should travel, but starts and ends at %d",
            mv->what, from);
    }
    printf("  %-34s %6d -> %6d%s\n", mv->what, from, to, (from == to) ? "  (snaps)" : "");
  }

  // Which accent is in force, from prv_palette_update() itself: a reset cannot be read off the
  // timer afterwards, its value being zero either way, so the accent latches and holds the
  // direction it was counting in until the ring has run down.
  printf("\nthe accent through a run and its reset:\n");
  typedef enum { AtRest, Setting, CountingDown, Started, CountingUp, RunningOn } TimerState;
  struct step {
    const char *what;
    TimerState state;
    int16_t angle; // drawing_data.progress_angle
    bool expect;   // whether the counting up accent should be in force
  };
  static const struct step runs[][7] = {
    {{"counting down", CountingDown, 216, false},
     {"reset, ring at 193", AtRest, 193, false},
     {"reset, ring at 63", AtRest, 63, false},
     {"reset, ring at 7", AtRest, 7, false},
     {"at rest", AtRest, 0, false},
     {NULL, AtRest, 0, false}},
    {{"stopwatch running", CountingUp, 30, true},
     {"reset, ring at 27", AtRest, 27, true},
     {"reset, ring at 9", AtRest, 9, true},
     {"reset, ring at 1", AtRest, 1, true},
     {"at rest", AtRest, 0, false},
     {NULL, AtRest, 0, false}},
    {{"at rest", AtRest, 0, false},
     {"select starts the stopwatch, 0 ms in", Started, 0, true},
     {"stopwatch past a minute, ring wraps", CountingUp, 0, true},
     {NULL, AtRest, 0, false}},
    {{"setting a timer", Setting, 216, false},
     {"counting down", CountingDown, 216, false},
     {"the timer elapses and runs on", RunningOn, 0, true},
     {NULL, AtRest, 0, false}},
  };
  for (unsigned r = 0; r < sizeof(runs) / sizeof(runs[0]); r++) {
    drawing_data.accent_chrono = false; // as the app starts
    for (const struct step *st = runs[r]; st->what; st++) {
      switch (st->state) {
      case AtRest: timer_reset(); break;
      case Setting: timer_at(300000, false, 300000, Paused); break;
      case CountingDown: timer_at(150000, false, 300000, Running); break;
      case Started: timer_at(0, true, 0, Running); break;
      case CountingUp: timer_at(st->angle ? 30000 : 60000, true, 0, Running); break;
      case RunningOn: timer_at(5000, true, 300000, Running); break;
      }
      drawing_data.progress_angle = st->angle;
      prv_palette_update();
      CHECK(drawing_data.accent_chrono == st->expect, "run %u, %s: accent is %s", r + 1, st->what,
            drawing_data.accent_chrono ? "counting up" : "counting down");
    }
  }
  if (!failures) {
    printf("  ok: the stopwatch's color from the start press, and a reset keeps the accent it was\n"
           "  counting in until the ring reaches zero\n");
  }

  printf(failures ? "\n%d FAILURES\n" : "\nring agrees with the digits everywhere\n", failures);
  return failures != 0;
}
