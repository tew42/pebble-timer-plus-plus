// No frame flickers: counting down under every cadence the configuration page offers, the refresh
// settings_next_refresh_ms() schedules holds each frame for at least a second. The one exception
// is the first, whose length is wherever the timer happened to be started off a whole second.
#include "settings.c"
// settings.c rounds as timer.c does, by calling it; timer.c reads a clock which nothing here needs
uint64_t epoch(void) { return 0; }
#include "timer.c"
#include "configopts.h"

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

// Walk a countdown frame by frame, from `start` to zero
static void scan(int64_t start) {
  int64_t v = start; int frames = 0;
  while (v > 0 && frames < 100000) {
    const uint32_t dur = settings_next_refresh_ms(v, false);
    const uint32_t floor_ms = frames ? MSEC_IN_SEC : (uint32_t)((start - 1) % MSEC_IN_SEC + 1);
    CHECK(dur >= floor_ms, "10s>%u min>%u from %lldms: %ums at %lldms, frame %d",
          settings_data.ten_second_above_sec, settings_data.minute_above_min, (long long)start,
          (unsigned)dur, (long long)v, frames);
    v -= dur; frames++;
  }
  CHECK(v <= 0, "from %lldms the countdown never reached zero", (long long)start);
}

int main(void) {
  printf("every cadence the page offers, counted down from 5:00 and 15:00, on and off the second:\n");
  const int64_t starts[] = {5 * 60 * 1000, 5 * 60 * 1000 + 137, 15 * 60 * 1000,
                            15 * 60 * 1000 + 137};
  int runs = 0;
  for (unsigned t = 0; t < sizeof(TEN_OPTS) / sizeof(*TEN_OPTS); t++) {
    for (unsigned m = 0; m < sizeof(MIN_OPTS) / sizeof(*MIN_OPTS); m++) {
      settings_data.ten_second_above_sec = (uint8_t)TEN_OPTS[t];
      settings_data.minute_above_min = (uint8_t)MIN_OPTS[m];
      for (unsigned s = 0; s < sizeof(starts) / sizeof(*starts); s++) {
        scan(starts[s]);
        runs++;
      }
    }
  }
  printf(failures ? "\n%d FAILURES\n" : "  ok: %d countdowns, no frame after the first under a second\n",
         failures ? failures : runs);
  return failures != 0;
}
