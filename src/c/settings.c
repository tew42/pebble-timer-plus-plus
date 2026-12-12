// @file settings.c
// @brief User settings for reduced-frequency display updates
//
// Per-second updating is the baseline. Two coarser modes each switch on at a threshold and apply
// at or above it.
//
// @author Thomas Winkler (tew42)
// @date September 3, 2026
// @bugs No known bugs

#include "settings.h"
#include "timer.h"
#include "utility.h"
#include <pebble.h>

// AppMessage buffers: one tuple in for every setting the configuration page sends, two out to ask
// for them. A dictionary is a byte of header, then seven bytes of header and up to four of payload
// per tuple. An inbound dictionary larger than the inbox is silently dropped whole, so
// SETTINGS_PAGE_TUPLES must grow with the settings in config.json.
#define SETTINGS_PAGE_TUPLES 6
#define SETTINGS_INBOX_SIZE (1 + SETTINGS_PAGE_TUPLES * (7 + 4))
#define SETTINGS_OUTBOX_SIZE 32

// Persistent storage
// Versions from PERSIST_SETTINGS_VERSION_COMPATIBLE on have this same shape, so they are read and
// migrated; any other mismatch discards what is stored
#define PERSIST_SETTINGS_VERSION 6
#define PERSIST_SETTINGS_VERSION_COMPATIBLE 3
#define PERSIST_SETTINGS_VERSION_KEY 91742
#define PERSIST_SETTINGS_KEY 91743

// How often the display refreshes at some timer value, over the half-open range of shown values
// [low_ms, high_ms) that this cadence covers
typedef struct {
  uint32_t step_ms; //< Milliseconds between display refreshes
  int64_t low_ms;   //< Below this shown value the cadence is finer, zero at the finest
  int64_t high_ms;  //< At and above it the cadence is coarser, INT64_MAX at the coarsest
} Cadence;

// Main data structure, cached verbatim in persistent storage
typedef struct {
  uint8_t ten_second_above_sec; //< Update every ten seconds above this many seconds, or NEVER
  uint8_t minute_above_min;     //< Update every minute above this many minutes, or NEVER
  uint8_t instant_start_sec;    //< Instant start window in seconds, or NEVER for off
  uint8_t overrun_chrono;       //< Whether a timer run past zero carries on as a stopwatch
  uint32_t timer_rgb;           //< Accent color while counting down
  uint32_t chrono_rgb;          //< Accent color while counting up
} Settings;
// the overrun toggle is off only for a fresh install; prv_persist_read turns it on for an install
// from before the toggle
static Settings settings_data = {
    .ten_second_above_sec = SETTINGS_NEVER,
    .minute_above_min = SETTINGS_NEVER,
    .instant_start_sec = SETTINGS_NEVER,
    .overrun_chrono = 0,
    .timer_rgb = SETTINGS_TIMER_RGB_DEFAULT,
    .chrono_rgb = SETTINGS_CHRONO_RGB_DEFAULT,
};

// Called when new settings arrive from the phone
static void (*settings_on_change)(void) = NULL;

// Asking the phone for the settings on every launch, and how many tries to give it
// The page's own push on closing is lost if the app is not running then.
#define SETTINGS_REQUEST_RETRIES 3
#define SETTINGS_REQUEST_RETRY_MS 1000
static AppTimer *request_timer = NULL;
static uint8_t requests_left = 0;

// Whether AppMessage is actually open. Opening can fail for want of memory, and then it is the
// open which has to be retried, not the request.
static bool channel_open = false;

static void prv_open_channel(void) {
  channel_open = (app_message_open(SETTINGS_INBOX_SIZE, SETTINGS_OUTBOX_SIZE) == APP_MSG_OK);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Private Functions
//

static void prv_request_settings(void);

// Retry a request the phone was not there for
static void prv_retry_request(void *data) {
  request_timer = NULL;
  if (!channel_open) {
    prv_open_channel();
  }
  prv_request_settings();
}

// Give the request another try, if there is one left; after that the stored settings stay
// Called both from the outbox-failed handler and where AppMessage refuses a message outright,
// which it reports only in a return value.
static void prv_schedule_retry(void) {
  if (request_timer || requests_left == 0) {
    return;
  }
  requests_left--;
  request_timer = app_timer_register(SETTINGS_REQUEST_RETRY_MS, prv_retry_request, NULL);
}

static void prv_outbox_failed_handler(DictionaryIterator *iter, AppMessageResult reason,
                                      void *context) {
  prv_schedule_retry();
}

// Ask the phone to send the settings it has
// The request carries the overrun choice, for the phone to keep where the page has saved none
static void prv_request_settings(void) {
  DictionaryIterator *iter;
  if (!channel_open) {
    prv_schedule_retry();
    return;
  }
  if (app_message_outbox_begin(&iter) != APP_MSG_OK) {
    prv_schedule_retry();
    return;
  }
  dict_write_uint8(iter, MESSAGE_KEY_settingsRequest, 1);
  dict_write_uint8(iter, MESSAGE_KEY_overrunChrono, settings_data.overrun_chrono);
  if (app_message_outbox_send() != APP_MSG_OK) {
    prv_schedule_retry();
  }
}

// Convert a threshold into milliseconds, SETTINGS_NEVER becoming a value nothing can exceed
static int64_t prv_threshold_ms(uint8_t threshold, int64_t unit_ms) {
  return (threshold == SETTINGS_NEVER) ? INT64_MAX : (int64_t)threshold * unit_ms;
}

// Get the refresh cadence at a certain shown value, coarsest mode first
// A threshold applies at its own value, so the cadence changes on a shown boundary either way.
static Cadence prv_cadence(int64_t value_ms) {
  const int64_t minute_at_ms = prv_threshold_ms(settings_data.minute_above_min, MSEC_IN_MIN);
  if (value_ms >= minute_at_ms) {
    return (Cadence){.step_ms = MSEC_IN_MIN, .low_ms = minute_at_ms, .high_ms = INT64_MAX};
  }
  const int64_t ten_second_at_ms =
      prv_threshold_ms(settings_data.ten_second_above_sec, MSEC_IN_SEC);
  if (value_ms >= ten_second_at_ms) {
    return (Cadence){
        .step_ms = 10 * MSEC_IN_SEC, .low_ms = ten_second_at_ms, .high_ms = minute_at_ms};
  }
  // the coarser mode wins where the two thresholds overlap
  const int64_t finest_high_ms =
      (ten_second_at_ms < minute_at_ms) ? ten_second_at_ms : minute_at_ms;
  return (Cadence){.step_ms = MSEC_IN_SEC, .low_ms = 0, .high_ms = finest_high_ms};
}

// Whether two settings hold the same values
// Field by field, since memcmp would also compare any padding in Settings
static bool prv_settings_equal(const Settings *a, const Settings *b) {
  return a->ten_second_above_sec == b->ten_second_above_sec &&
         a->minute_above_min == b->minute_above_min &&
         a->instant_start_sec == b->instant_start_sec &&
         a->overrun_chrono == b->overrun_chrono && a->timer_rgb == b->timer_rgb &&
         a->chrono_rgb == b->chrono_rgb;
}

// Accept a switch if it is off or on, otherwise keep the existing one
static uint8_t prv_validate_switch(int32_t value, uint8_t current) {
  return (value == 0 || value == 1) ? (uint8_t)value : current;
}

// Accept a threshold if it is in range or SETTINGS_NEVER, otherwise keep the existing one
static uint8_t prv_validate(int32_t value, uint8_t min, uint8_t max, uint8_t current) {
  if (value == SETTINGS_NEVER || (value >= min && value <= max)) {
    return (uint8_t)value;
  }
  return current;
}

// Save the settings to persistent storage
static void prv_persist_store(void) {
  persist_write_data(PERSIST_SETTINGS_KEY, &settings_data, sizeof(settings_data));
  persist_write_int(PERSIST_SETTINGS_VERSION_KEY, PERSIST_SETTINGS_VERSION);
}

// Read the settings from persistent storage, keeping the defaults if none were stored
static void prv_persist_read(void) {
  const int32_t version = persist_read_int(PERSIST_SETTINGS_VERSION_KEY);
  const bool migrating =
      (version >= PERSIST_SETTINGS_VERSION_COMPATIBLE && version < PERSIST_SETTINGS_VERSION);
  if (version != PERSIST_SETTINGS_VERSION && !migrating) {
    // Nothing readable is stored. Older settings or a stored timer mean an install from before the
    // overrun toggle, which keeps the stopwatch. Stored at once: this launch's own stored timer
    // would make a fresh install look old on the next launch.
    if (persist_exists(PERSIST_SETTINGS_VERSION_KEY) || persist_exists(TIMER_PERSIST_VERSION_KEY)) {
      settings_data.overrun_chrono = 1;
    }
    prv_persist_store();
    return;
  }
  Settings stored = settings_data;
  persist_read_data(PERSIST_SETTINGS_KEY, &stored, sizeof(stored));
  // an older version's fourth byte was never the toggle; those installs keep the stopwatch
  if (migrating) {
    stored.overrun_chrono = 1;
  }
  // validate on the way out as well as the way in, so no stored value can put a coarse update
  // mode below its floor
  settings_data.ten_second_above_sec =
      prv_validate(stored.ten_second_above_sec, SETTINGS_TEN_SECOND_MIN_SEC,
                   SETTINGS_TEN_SECOND_MAX_SEC, settings_data.ten_second_above_sec);
  settings_data.minute_above_min =
      prv_validate(stored.minute_above_min, SETTINGS_MINUTE_MIN_MIN, SETTINGS_MINUTE_MAX_MIN,
                   settings_data.minute_above_min);
  settings_data.instant_start_sec =
      prv_validate(stored.instant_start_sec, SETTINGS_INSTANT_START_MIN_SEC,
                   SETTINGS_INSTANT_START_MAX_SEC, settings_data.instant_start_sec);
  settings_data.overrun_chrono =
      prv_validate_switch(stored.overrun_chrono, settings_data.overrun_chrono);
  // any 24 bit value names a color; GColorFromHEX quantizes whatever it is handed
  settings_data.timer_rgb = stored.timer_rgb & 0xFFFFFF;
  settings_data.chrono_rgb = stored.chrono_rgb & 0xFFFFFF;
  // stored under this version at once, so the update is read this way only once
  if (migrating) {
    prv_persist_store();
  }
}

// Read a tuple as an integer, whichever way the configuration page serialized it
// Clay sends select values as strings unless the item sets "serializeValueAs": "integer".
// An integer is packed into the narrowest field that holds it, so its width comes from the length,
// which is only meaningful once the type is known to be an integer.
// @param value Where to put the integer, written only when this returns true
// @return True if the tuple holds something which can be read as an integer
static bool prv_tuple_int(const Tuple *tuple, int32_t *value) {
  if (tuple->type == TUPLE_CSTRING) {
    if (tuple->length == 0) {
      return false; // no bytes at all, so not even a terminator to stop atoi
    }
    (*value) = atoi(tuple->value->cstring);
    return true;
  }
  if (tuple->type != TUPLE_INT && tuple->type != TUPLE_UINT) {
    return false;
  }
  const bool is_signed = (tuple->type == TUPLE_INT);
  switch (tuple->length) {
  case 1:
    (*value) = is_signed ? tuple->value->int8 : tuple->value->uint8;
    return true;
  case 2:
    (*value) = is_signed ? tuple->value->int16 : tuple->value->uint16;
    return true;
  case 4:
    (*value) = is_signed ? tuple->value->int32 : (int32_t)tuple->value->uint32;
    return true;
  default:
    return false; // an integer is one, two or four bytes wide; anything else is not one
  }
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Callbacks
//

// New settings received from the phone
static void prv_inbox_received_handler(DictionaryIterator *iter, void *context) {
  const Settings previous = settings_data;
  int32_t value;
  Tuple *tuple = dict_find(iter, MESSAGE_KEY_tenSecondUpdatesAbove);
  if (tuple && prv_tuple_int(tuple, &value)) {
    settings_data.ten_second_above_sec =
        prv_validate(value, SETTINGS_TEN_SECOND_MIN_SEC, SETTINGS_TEN_SECOND_MAX_SEC,
                     settings_data.ten_second_above_sec);
  }
  tuple = dict_find(iter, MESSAGE_KEY_minuteUpdatesAbove);
  if (tuple && prv_tuple_int(tuple, &value)) {
    settings_data.minute_above_min =
        prv_validate(value, SETTINGS_MINUTE_MIN_MIN, SETTINGS_MINUTE_MAX_MIN,
                     settings_data.minute_above_min);
  }
  tuple = dict_find(iter, MESSAGE_KEY_instantStart);
  if (tuple && prv_tuple_int(tuple, &value)) {
    settings_data.instant_start_sec =
        prv_validate(value, SETTINGS_INSTANT_START_MIN_SEC, SETTINGS_INSTANT_START_MAX_SEC,
                     settings_data.instant_start_sec);
  }
  tuple = dict_find(iter, MESSAGE_KEY_overrunChrono);
  if (tuple && prv_tuple_int(tuple, &value)) {
    settings_data.overrun_chrono = prv_validate_switch(value, settings_data.overrun_chrono);
  }
  // the color settings are only offered on color hardware, so a watch which cannot use them never
  // sends them and keeps whatever is stored
  tuple = dict_find(iter, MESSAGE_KEY_timerColor);
  if (tuple && prv_tuple_int(tuple, &value)) {
    settings_data.timer_rgb = (uint32_t)value & 0xFFFFFF;
  }
  tuple = dict_find(iter, MESSAGE_KEY_chronoColor);
  if (tuple && prv_tuple_int(tuple, &value)) {
    settings_data.chrono_rgb = (uint32_t)value & 0xFFFFFF;
  }
  // the configuration page resends every key on each save, so only act on a genuine change
  if (!prv_settings_equal(&previous, &settings_data)) {
    prv_persist_store();
    if (settings_on_change) {
      settings_on_change();
    }
  }
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// API Implementation
//

// Get the number of trailing seconds digits which should be replaced by the placeholder glyph
uint8_t settings_masked_second_digits(int64_t value_ms) {
  const uint32_t step_ms = prv_cadence(value_ms).step_ms;
  if (step_ms >= MSEC_IN_MIN) {
    return 2;
  }
  return (step_ms > MSEC_IN_SEC) ? 1 : 0;
}

// Get the instant start window, which is also the largest credit a start will be given
bool settings_instant_start_ms(uint32_t *window_ms) {
  if (settings_data.instant_start_sec == SETTINGS_NEVER) {
    return false;
  }
  (*window_ms) = (uint32_t)settings_data.instant_start_sec * MSEC_IN_SEC;
  return true;
}

// The coarse accents and the band each is drawn with, as 0xRRGGBB
// Each band was picked by hand for its accent. The order settles ties in
// tools/hosttest/gen_palette.js.
static const uint32_t COARSE_PAIRS[][2] = {
    {0x00AAAA, 0x005555}, {0x00FF00, 0x005500}, {0x5555FF, 0x0000FF}, {0xAA5555, 0xAA0000},
    {0x55AA55, 0x005500}, {0xAA55AA, 0x550055}, {0xAAAA00, 0x555500}, {0xFF5500, 0xAA0000},
    {0xFF00FF, 0x550055}, {0xFF5555, 0xFF0000}, {0x5555AA, 0x0000AA}, {0x00AAFF, 0x005555},
    {0xAA55FF, 0x5500AA}, {0x00AA00, 0x005500}, {0xFF00AA, 0x550055}, {0x55AAAA, 0x005555},
    {0xFF55AA, 0xAA0055}, {0xFFAA00, 0x555500}, {0xAA00AA, 0x550055}, {0x55FF00, 0x005500},
    {0x55AAFF, 0x0055AA}, {0xAA00FF, 0x5500AA}, {0xFF55FF, 0x550055}, {0xFFAA55, 0xAA5500},
};

// Which of COARSE_PAIRS each of the 64 colors becomes in coarse mode, indexed by the color's
// two-bit channels as rrggbb
// The nearest accent by hue first and lightness second, black and white taking the default
// green. Generated by tools/hosttest/gen_palette.js; must match COARSE_MOVES in src/pkjs/index.js.
static const uint8_t COARSE_MOVES[64] = {
    1, 10, 10, 2, 13, 0, 10, 2, 13, 4, 0, 11, 1, 1, 1, 15,      // red 00
    3, 18, 10, 2, 4, 10, 10, 2, 13, 4, 15, 20, 19, 19, 1, 15,   // red 55
    3, 3, 18, 21, 3, 3, 5, 12, 6, 6, 15, 20, 19, 19, 19, 15,    // red aa
    9, 9, 14, 8, 7, 9, 16, 22, 17, 23, 9, 22, 6, 6, 17, 1,      // red ff
};

// Get whether a timer run past zero carries on as a stopwatch
bool settings_overrun_chrono(void) { return settings_data.overrun_chrono; }

// Get the stored accent for one of the two counting directions as the watch draws it
// Channels are Pebble's two-bit levels, taken from the top of each byte as GColorFromHEX does
static uint8_t prv_accent_index(bool chrono) {
  const uint32_t rgb = chrono ? settings_data.chrono_rgb : settings_data.timer_rgb;
  return (uint8_t)(((rgb >> 18) & 0x30) | ((rgb >> 12) & 0x0C) | ((rgb >> 6) & 0x03));
}

// Get whether either coarse update mode is switched on
bool settings_coarse(void) {
  return settings_data.ten_second_above_sec != SETTINGS_NEVER ||
         settings_data.minute_above_min != SETTINGS_NEVER;
}

// Get the accent color for one of the two counting directions, moved into the palette in force
// Must match accentFor in src/pkjs/index.js.
uint32_t settings_accent_rgb(bool chrono) {
  const uint8_t index = prv_accent_index(chrono);
  if (settings_coarse()) {
    return COARSE_PAIRS[COARSE_MOVES[index]][0];
  }
  if (index == 0x00 || index == 0x3F) {
    return SETTINGS_TIMER_RGB_DEFAULT;
  }
  return (uint32_t)((index >> 4) & 3) * 0x550000 + (uint32_t)((index >> 2) & 3) * 0x5500 +
         (uint32_t)(index & 3) * 0x55;
}

// Get the band color for one of the two counting directions in coarse mode
uint32_t settings_band_rgb(bool chrono) {
  return COARSE_PAIRS[COARSE_MOVES[prv_accent_index(chrono)]][1];
}

// Get how long the display holds each frame at a certain timer value
uint32_t settings_refresh_step_ms(int64_t value_ms) { return prv_cadence(value_ms).step_ms; }

// Get how long until the display next needs refreshing
// Works on the value as the digits show it, so the wake lands on the instant the shown time changes
uint32_t settings_next_refresh_ms(int64_t value_ms, bool counting_up) {
  const int64_t display_ms = timer_display_of_ms(counting_up ? -value_ms : value_ms);
  const Cadence cadence = prv_cadence(display_ms);
  const int64_t quantum_ms = display_ms / cadence.step_ms * cadence.step_ms;
  int64_t to_change_ms, to_cadence_ms;
  if (counting_up) {
    // the shown time changes when it reaches the next quantum
    to_change_ms = quantum_ms + cadence.step_ms - value_ms;
    // the shown value floors, so it reaches the next cadence exactly at that cadence's low end,
    // where one more digit is masked; that shows too
    to_cadence_ms = (cadence.high_ms == INT64_MAX) ? INT64_MAX : cadence.high_ms - value_ms;
  } else {
    // counting down the value is rounded up, so the shown time changes a second below the quantum
    to_change_ms = value_ms - (quantum_ms - MSEC_IN_SEC);
    // and it drops out of this cadence a second below its low end, unmasking a digit
    to_cadence_ms = value_ms - (cadence.low_ms - MSEC_IN_SEC);
  }
  // never sleep past the value at which the cadence changes
  if (to_cadence_ms > 0 && to_cadence_ms < to_change_ms) {
    return (uint32_t)to_cadence_ms;
  }
  return (uint32_t)to_change_ms;
}

// Load the settings and open AppMessage to receive updates from the phone
void settings_initialize(void (*on_change)(void)) {
  settings_on_change = on_change;
  prv_persist_read();
  app_message_register_inbox_received(prv_inbox_received_handler);
  app_message_register_outbox_failed(prv_outbox_failed_handler);
  prv_open_channel();
  requests_left = SETTINGS_REQUEST_RETRIES;
  prv_request_settings();
}

// Stop receiving settings updates
void settings_terminate(void) {
  // a retry left running would call back into a module which has stopped listening
  if (request_timer) {
    app_timer_cancel(request_timer);
    request_timer = NULL;
  }
  app_message_deregister_callbacks();
  channel_open = false;
}
