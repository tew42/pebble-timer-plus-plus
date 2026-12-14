// @file drawing.c
// @brief Main drawing code
//
// @author Eric D. Phillips
// @author Thomas Winkler (tew42)
// @date August 29, 2015

#include "drawing.h"
#include "animation.h"
#include "main.h"
#include "settings.h"
#include "text_render.h"
#include "timer.h"
#include "utility.h"
#include <pebble-scalable/pebble-scalable.h>
#include <pebble.h>

// Drawing constants

// scl_x/scl_y take thousandths of the screen axis, from 144x168 sizes: 63 px wide is scl_x(438)

// Animation durations in frames at the service's design rate; the firmware's constant is internal
#ifdef PBL_PLATFORM_GABBRO
#define ANI_FRAME_MS 28
#else
#define ANI_FRAME_MS 33
#endif
#define ANI_FRAMES(n) ((n) * ANI_FRAME_MS)

// Progress ring
#ifdef PBL_ROUND
// smaller on round displays, to keep some padding
#define CIRCLE_RADIUS scl_y(355)
#else
#define CIRCLE_RADIUS scl_y(375)
#endif
// A full turn of the stored ring angles: a quarter of TRIG_MAX_ANGLE, so it fits an int16_t
#define RING_ANGLE_MAX (TRIG_MAX_ANGLE / 4)
#define RING_ANGLE_TRIG(a) ((int32_t)(a) * (TRIG_MAX_ANGLE / RING_ANGLE_MAX))
_Static_assert(RING_ANGLE_MAX <= INT16_MAX,
               "a full turn must fit the type the angles are stored in");
#define PROGRESS_ANI_DURATION ANI_FRAMES(8)
// The box the digits are sized to fit, twice as wide as tall and centered on the origin; smaller
// while editing, to give the header and footer room
#define MAIN_TEXT_BOUNDS_FOR(r) GRect(-(r), -(r) / 2, (r) * 2, (r))
#define MAIN_TEXT_BOUNDS MAIN_TEXT_BOUNDS_FOR(CIRCLE_RADIUS - scl_y(42))
#define MAIN_TEXT_BOUNDS_EDIT MAIN_TEXT_BOUNDS_FOR(CIRCLE_RADIUS - scl_y(101))
// Main Text
#define TEXT_FIELD_COUNT 5
#define TEXT_FIELD_EDIT_SPACING scl_y(42)
#define TEXT_FIELD_ANI_DURATION ANI_FRAMES(4)
// Focus Layer
#define FOCUS_FIELD_BORDER scl_y(30)
#define FOCUS_FIELD_SHRINK_INSET scl_y(18)
#define FOCUS_FIELD_SHRINK_DURATION ANI_FRAMES(3)
#define FOCUS_FIELD_ANI_DURATION ANI_FRAMES(5)
#define FOCUS_BOUNCE_ANI_HEIGHT scl_y(48)
#define FOCUS_BOUNCE_ANI_DURATION ANI_FRAMES(2)
#define FOCUS_BOUNCE_ANI_SETTLE_DURATION ANI_FRAMES(4)
// The sideways shake for a start which is refused
#define SHAKE_ANI_WIDTH scl_x(40)
#define SHAKE_ANI_LEG_DURATION ANI_FRAMES(2)
// Header Text (different font on Emery and Gabbro)
#if defined(PBL_PLATFORM_APLITE) || defined(PBL_PLATFORM_BASALT) || defined(PBL_PLATFORM_CHALK) || \
    defined(PBL_PLATFORM_DIORITE) || defined(PBL_PLATFORM_FLINT)
#define HEADER_Y_OFFSET scl_y(30)
#define FOOTER_Y_OFFSET scl_y(140)
#else
#define HEADER_Y_OFFSET scl_y(53)
#define FOOTER_Y_OFFSET scl_y(160)
#endif
// Fonts
typedef enum {
  ScalableFontLabel,  //< The header word: Timer, Chrono, Split, Peek, Alarm
  ScalableFontFooter, //< The footer: the time of day, or the projected end while setting a timer
  ScalableFontSplit,  //< The footer while a split is held: its fraction of a second
} ScalableFontIds;

// The colors which never change; the ring and its band are set by prv_palette_update
#define FORE_COLOR GColorBlack
#define MID_COLOR GColorWhite
#define BACK_COLOR GColorBlack

// What the layout depends on
typedef struct {
  bool paused;
  Field field;
  uint8_t hr_digits;
  uint8_t min_digits;
} DrawState;

static struct {
  Layer *layer;
  int16_t progress_angle; //< End of the solid arc, where the band starts
  int16_t band_angle;     //< End of the band: the top of the interval the masked digits could mean
  int16_t exact_angle;    //< Where the arc would end with nothing masked
  bool show_band;
  DrawState draw_state; //< What the current layout was made for
  bool laid_out;
  GRect text_fields[TEXT_FIELD_COUNT]; //< hr, separator, min, separator, sec
  GRect focus_field;                   //< The box behind the selected field
  int16_t focus_inset;                 //< Shrinks the focus box while select is held
  bool reset_hint;                     //< Whether that shrink is up, so it is put away once
  int16_t bounce_digits;               //< How far the hopping digits are displaced, zero at rest
  int16_t bounce_box;                  //< The same for the focus box, which trails them by a beat
  int16_t shake;                       //< How far the digits and the box are shaken sideways
  uint8_t bounce_index;                //< Which field the hop belongs to, pinned as it starts
  GColor ring_color;
  GColor band_color;
  bool accent_chrono; //< Whether the accent in force is the counting up one
} drawing_data;

////////////////////////////////////////////////////////////////////////////////////////////////////
// Focus Layer
//

// Animate a laid-out rect to its place, or snap it there; either replaces any move under way
static void prv_place_field(GRect *field, GRect to, uint32_t duration, bool snap) {
  if (snap) {
    animation_stop(field);
    (*field) = to;
    return;
  }
  animation_rect_start(field, to, duration, AnimationCurveEaseOut);
}

// The text_fields index of the selected field; the separators are 1 and 3
static uint8_t prv_selected_field_index(void) {
  switch (main_get_field()) {
  case FieldHr:
    return 0;
  case FieldMin:
    return 2;
  default:
    return 4;
  }
}

static void prv_focus_layer_update_state(GRect bounds, const GRect fields[TEXT_FIELD_COUNT],
                                         bool snap) {
  GRect to;
  if (!timer_is_paused()) {
    // parked off the right edge, half the height of the seconds and centered on them
    to = GRect(bounds.size.w, bounds.size.h / 2 - fields[4].size.h / 4, fields[4].size.w,
               fields[4].size.h / 2);
  } else {
    to = grect_inset(fields[prv_selected_field_index()], GEdgeInsets1(-FOCUS_FIELD_BORDER));
  }
  prv_place_field(&drawing_data.focus_field, to, FOCUS_FIELD_ANI_DURATION, snap);
}

// Fill a rect with the ring's tone, a dither on one bit hardware
static void prv_fill_ring_tone(GContext *ctx, GRect rect) {
#ifdef PBL_BW
  graphics_fill_rect_grey(ctx, rect);
#else
  graphics_context_set_fill_color(ctx, drawing_data.ring_color);
  graphics_fill_rect(ctx, rect, 0, GCornerNone);
#endif
}

// The shake, the hop and the hold's shrink go on here, leaving the field to the layout
static void prv_render_focus_layer(GContext *ctx) {
  // The edge in the direction of travel moves and the other stays pinned, so the box stretches;
  // this relies on the displacement never changing sign. The hop goes on before the inset, since
  // grect_inset flattens a rect it would give a negative extent.
  GRect box = drawing_data.focus_field;
  box.origin.x += drawing_data.shake;
  const int16_t hop = drawing_data.bounce_box;
  if (hop < 0) {
    box.origin.y += hop;
  }
  box.size.h += (hop < 0) ? -hop : hop;
  prv_fill_ring_tone(ctx, grect_inset(box, GEdgeInsets1(drawing_data.focus_inset)));
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Sub Texts
//

static void prv_render_header_text(GContext *ctx, GRect bounds) {
  bounds.origin = grect_center_point(&bounds);
  bounds.origin.x -= CIRCLE_RADIUS;
  bounds.origin.y -= (CIRCLE_RADIUS - HEADER_Y_OFFSET);
  bounds.size.w = CIRCLE_RADIUS * 2;
  bounds.size.h = CIRCLE_RADIUS / 2;
  // the alert first: while it stands, select hands back the set time
  char *buff;
  if (timer_is_alerting()) {
    buff = "Alarm";
  } else if (timer_is_split()) {
    buff = "Split";
  } else if (main_is_peeking()) {
    buff = "Peek";
  } else if (timer_is_chrono()) {
    buff = "Chrono";
  } else {
    buff = "Timer";
  }
  graphics_draw_text(ctx, buff, scl_get_font(ScalableFontLabel), bounds, GTextOverflowModeFill,
                     GTextAlignmentCenter, NULL);
}

static void prv_render_footer_text(GContext *ctx, GRect bounds) {
  bounds.origin = grect_center_point(&bounds);
  bounds.origin.x -= CIRCLE_RADIUS;
  bounds.origin.y += FOOTER_Y_OFFSET;
  bounds.size.w = CIRCLE_RADIUS * 2;
  bounds.size.h = CIRCLE_RADIUS - FOOTER_Y_OFFSET;
  char buff[10];
  // a held split shows its milliseconds in place of the end time
  uint16_t fraction_ms;
  GFont font = scl_get_font(ScalableFontFooter);
  if (timer_get_held_fraction_ms(&fraction_ms)) {
    snprintf(buff, sizeof(buff), ".%03d", fraction_ms);
    font = scl_get_font(ScalableFontSplit);
  } else {
    time_t end_time = epoch() / MSEC_IN_SEC;
    if (timer_get_origin_ms()) {
      // edited after a held alert: the end is reckoned from the kept start
      end_time = (timer_get_origin_ms() + timer_get_length_ms()) / MSEC_IN_SEC;
    } else if (timer_is_paused() && !timer_is_chrono()) {
      // a length dialed inside an open instant start window will begin credited, so ends sooner
      end_time += (timer_get_display_ms() - main_instant_credit_ms()) / MSEC_IN_SEC;
    }
    struct tm end_tm = *localtime(&end_time);
    strftime(buff, sizeof(buff), clock_is_24h_style() ? "%H:%M" : "%I:%M", &end_tm);
    if (buff[0] == '0') { // Strip leading zero; the move includes the terminator
      memmove(buff, buff + 1, strlen(buff));
    }
  }
  graphics_draw_text(ctx, buff, font, bounds, GTextOverflowModeFill, GTextAlignmentCenter, NULL);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Main Text
//

// Trailing seconds digits masked now; editing, a split and a peek all show the exact time
static uint8_t prv_masked_second_digits(void) {
  if (timer_is_paused() || timer_is_split() || main_is_peeking()) {
    return 0;
  }
  return settings_masked_second_digits(timer_get_display_ms());
}

// `buff` must be zeroed by the caller; the hours are left empty when there are none
static void prv_format_text_fields(char buff[TEXT_FIELD_COUNT][6]) {
  const bool edit_mode = timer_is_paused();
  uint16_t hr, min, sec;
  timer_get_time_parts(&hr, &min, &sec);
  if (hr) {
    snprintf(buff[0], sizeof(buff[0]), edit_mode ? "%02d" : "%d", hr);
  }
  snprintf(buff[1], sizeof(buff[1]), "%s", hr && !edit_mode ? ":" : "\0");
  snprintf(buff[2], sizeof(buff[2]), (hr || edit_mode) ? "%02d" : "%d", min);
  snprintf(buff[3], sizeof(buff[3]), "%s", edit_mode ? "\0" : ":");
  snprintf(buff[4], sizeof(buff[4]), "%02d", sec);
  const uint8_t masked = prv_masked_second_digits();
  for (uint8_t ii = 0; ii < masked; ii++) {
    buff[4][1 - ii] = TEXT_RENDER_PLACEHOLDER_CHAR;
  }
}

static void prv_main_text_update_state(Layer *layer, bool snap) {
  GRect bounds = layer_get_bounds(layer);
  bool edit_mode = timer_is_paused();
  char buff[TEXT_FIELD_COUNT][6] = {{'\0'}};
  prv_format_text_fields(buff);
  char tot_buff[26];
  snprintf(tot_buff, sizeof(tot_buff), "%s%s%s%s%s", buff[0], buff[1], buff[2], buff[3], buff[4]);
  int16_t font_size =
      text_render_get_max_font_size(tot_buff, edit_mode ? MAIN_TEXT_BOUNDS_EDIT : MAIN_TEXT_BOUNDS);
  GRect total_bounds = GRectZero;
  GRect field_bounds[TEXT_FIELD_COUNT];
  for (uint8_t ii = 0; ii < TEXT_FIELD_COUNT; ii++) {
    field_bounds[ii] = text_render_get_content_bounds(buff[ii], font_size);
    // editing, the empty separators become gaps, but not a leading empty hours field
    if (edit_mode && total_bounds.size.w && field_bounds[ii].size.w == 0) {
      field_bounds[ii].size.w = TEXT_FIELD_EDIT_SPACING;
    }
    total_bounds.size.w += field_bounds[ii].size.w;
  }
  total_bounds.size.h = field_bounds[TEXT_FIELD_COUNT - 1].size.h;
  total_bounds.origin.x = (bounds.size.w - total_bounds.size.w) / 2;
  total_bounds.origin.y = (bounds.size.h - total_bounds.size.h) / 2;
  field_bounds[0].origin = total_bounds.origin;
  for (uint8_t ii = 0; ii < TEXT_FIELD_COUNT - 1; ii++) {
    field_bounds[ii + 1].origin.x = field_bounds[ii].origin.x + field_bounds[ii].size.w;
    field_bounds[ii + 1].origin.y = total_bounds.origin.y;
  }
  for (uint8_t ii = 0; ii < TEXT_FIELD_COUNT; ii++) {
    prv_place_field(&drawing_data.text_fields[ii], field_bounds[ii], TEXT_FIELD_ANI_DURATION, snap);
  }

  prv_focus_layer_update_state(bounds, field_bounds, snap);
}

static void prv_render_main_text(GContext *ctx) {
  char buff[TEXT_FIELD_COUNT][6] = {{'\0'}};
  prv_format_text_fields(buff);
  for (uint8_t ii = 0; ii < TEXT_FIELD_COUNT; ii++) {
    GRect field = drawing_data.text_fields[ii];
    field.origin.x += drawing_data.shake;
    if (ii == drawing_data.bounce_index) {
      // only the origin moves, so the digits keep their settled size
      field.origin.y += drawing_data.bounce_digits;
    }
    text_render_draw_scalable_text(ctx, buff[ii], field);
  }
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Progress Ring
//

// Adopt the accent and band colors for the counting direction, the timer's when at rest at zero
// One bit hardware draws the ring and band as dithers instead.
static void prv_palette_update(void) {
#ifndef PBL_BW
  // a reset gets ahead of the ring, so the accent waits until the arc has run down
  if (timer_get_value_ms() > 0 || drawing_data.progress_angle == 0) {
    drawing_data.accent_chrono =
        timer_is_chrono() && (timer_get_value_ms() > 0 || !timer_is_paused());
  }
  drawing_data.ring_color = GColorFromHEX(settings_accent_rgb(drawing_data.accent_chrono));
  drawing_data.band_color = GColorFromHEX(settings_band_rgb(drawing_data.accent_chrono));
#endif
}

static void prv_render_progress_ring(GContext *ctx, GRect bounds) {
  const int16_t PADDING = 1;
  int32_t gr_angle = atan2_lookup(bounds.size.h, bounds.size.w);
  int32_t radius = (int32_t)bounds.size.h * TRIG_MAX_RATIO / sin_lookup(gr_angle) / 2 + PADDING;
#ifdef PBL_BW
  // the screen, before bounds becomes the ring's square
  const GRect screen = bounds;
#endif
  bounds.origin.x += bounds.size.w / 2 - radius;
  bounds.origin.y += bounds.size.h / 2 - radius;
  bounds.size.w = bounds.size.h = radius * 2;
  // the screen is already filled with the ring, so the ring is drawn by covering what is past it
  const int16_t solid_angle = drawing_data.progress_angle;
  const int16_t band_angle = drawing_data.show_band ? drawing_data.band_angle : solid_angle;
  graphics_context_set_fill_color(ctx, BACK_COLOR);
#ifdef PBL_BW
  // Cover from the solid arc, lay a lighter dither over everything (a no-op on the arc, whose
  // pattern contains it) and cover again past the band, leaving the band a quarter tone between
  // the ring and the background
  graphics_fill_radial(ctx, bounds, GOvalScaleModeFillCircle, radius, RING_ANGLE_TRIG(solid_angle),
                       TRIG_MAX_ANGLE);
  if (band_angle != solid_angle) {
    graphics_fill_rect_grey_light(ctx, screen);
    graphics_fill_radial(ctx, bounds, GOvalScaleModeFillCircle, radius, RING_ANGLE_TRIG(band_angle),
                         TRIG_MAX_ANGLE);
  }
#else
  if (band_angle != solid_angle) {
    graphics_context_set_fill_color(ctx, drawing_data.band_color);
    graphics_fill_radial(ctx, bounds, GOvalScaleModeFillCircle, radius,
                         RING_ANGLE_TRIG(solid_angle), RING_ANGLE_TRIG(band_angle));
    graphics_context_set_fill_color(ctx, BACK_COLOR);
  }
  graphics_fill_radial(ctx, bounds, GOvalScaleModeFillCircle, radius, RING_ANGLE_TRIG(band_angle),
                       TRIG_MAX_ANGLE);
#endif
}

// The ring follows the shown value: the solid arc ends where the interval the masked digits could
// mean begins, and the band spans that interval.
static void prv_progress_ring_update(void) {
  // two clock readings can disagree for one frame as the timer elapses; the next refresh fixes it
  const int64_t display_ms = timer_get_display_ms();
  const bool chrono = timer_is_chrono();
  // a zero length is always chrono, so the timer branch never divides by a zero span
  const int64_t span_ms = chrono ? MSEC_IN_MIN : timer_get_length_ms();
  int64_t offset_ms = chrono ? display_ms % MSEC_IN_MIN : display_ms;
  if (offset_ms > span_ms) {
    offset_ms = span_ms; // rounding up can pass the total when the timer was paused mid second
  }
  // unmasked digits are exact, and the ring must be too
  const uint8_t masked = prv_masked_second_digits();
  const uint32_t step_ms = masked ? settings_refresh_step_ms(display_ms) : MSEC_IN_SEC;
  // the band spans the values the label covers; high is left unwrapped, so an interval ending on
  // the minute fills the ring
  int64_t low_ms = offset_ms / step_ms * step_ms;
  if (!chrono && step_ms > MSEC_IN_SEC) {
    // counting down rounds up, so the label changes a second below the quantum and that is where
    // the interval it covers begins; counting up the quantum is already the bottom of it
    low_ms -= MSEC_IN_SEC;
  }
  const int64_t high_ms = (low_ms + step_ms < span_ms) ? low_ms + step_ms : span_ms;
  if (low_ms < 0) {
    low_ms = 0; // the last interval of a countdown reaches below zero, the ring does not
  }
  drawing_data.show_band = masked > 0;
  drawing_data.band_angle = (int16_t)(RING_ANGLE_MAX * high_ms / span_ms);
  // where the arc would end if the digits were exact, and where an animated move starts from
  drawing_data.exact_angle = (int16_t)(RING_ANGLE_MAX * offset_ms / span_ms);
  // a scheduled refresh never animates; see drawing_update_animated()
  animation_stop(&drawing_data.progress_angle);
  drawing_data.progress_angle = (int16_t)(RING_ANGLE_MAX * low_ms / span_ms);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Drawing State Changes
//

// True if two DrawStates need the same layout
static bool prv_draw_state_equal(DrawState a, DrawState b) {
  if (a.paused != b.paused) {
    return false;
  }
  if (!a.paused) {
    // counting sizes every field to its own digits, so each place matters
    return a.hr_digits == b.hr_digits && a.min_digits == b.min_digits;
  }
  // editing pads every field to a fixed width, so only whether the hours are there matters, and
  // which field the focus layer is on
  return a.field == b.field && (a.hr_digits != 0) == (b.hr_digits != 0);
}

static DrawState prv_draw_state_create(void) {
  uint16_t hr, min, sec;
  timer_get_time_parts(&hr, &min, &sec);
  return (DrawState){
      .paused = timer_is_paused(),
      .field = main_get_field(),
      .hr_digits = (uint8_t)(hr > 0) + (uint8_t)(hr > 9) + (uint8_t)(hr > 99),
      .min_digits = (uint8_t)(min > 0) + (uint8_t)(min > 9),
  };
}

static void prv_update_draw_state(Layer *layer) {
  const DrawState cur_draw_state = prv_draw_state_create();
  if (drawing_data.laid_out && prv_draw_state_equal(cur_draw_state, drawing_data.draw_state)) {
    return;
  }
  // the hours coming or going changes which fields there are, and a first layout has nothing to
  // move from: both snap
  const bool snap = !drawing_data.laid_out ||
                    (cur_draw_state.hr_digits != 0) != (drawing_data.draw_state.hr_digits != 0);
  drawing_data.laid_out = true;
  drawing_data.draw_state = cur_draw_state;
  // A new layout sends any hop home, with the durations and easing prv_main_text_update_state and
  // prv_focus_layer_update_state give the rects; a change to those must be made here too.
  // Unconditional: a displacement at zero may be the box's leg still waiting out its delay.
  if (snap) {
    animation_stop(&drawing_data.bounce_digits);
    animation_stop(&drawing_data.bounce_box);
    drawing_data.bounce_digits = 0;
    drawing_data.bounce_box = 0;
  } else {
    animation_int16_start(&drawing_data.bounce_digits, 0, TEXT_FIELD_ANI_DURATION,
                          AnimationCurveEaseOut);
    animation_int16_start(&drawing_data.bounce_box, 0, FOCUS_FIELD_ANI_DURATION,
                          AnimationCurveEaseOut);
  }
  prv_main_text_update_state(layer, snap);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// API Implementation
//

void drawing_start_bounce_animation(bool upward) {
  const uint8_t index = prv_selected_field_index();
  if (index != drawing_data.bounce_index) {
    // one displacement serves every field, so a hop on a new field starts from zero
    animation_stop(&drawing_data.bounce_digits);
    drawing_data.bounce_digits = 0;
    drawing_data.bounce_index = index;
  }
  // y grows downwards, so a hop upwards is negative; the box takes the same one a beat later
  const int16_t peak = (int16_t)((upward ? -1 : 1) * FOCUS_BOUNCE_ANI_HEIGHT);
  animation_int16_bounce(&drawing_data.bounce_digits, peak, FOCUS_BOUNCE_ANI_DURATION,
                         FOCUS_BOUNCE_ANI_SETTLE_DURATION, 0);
  animation_int16_bounce(&drawing_data.bounce_box, peak, FOCUS_BOUNCE_ANI_DURATION,
                         FOCUS_BOUNCE_ANI_SETTLE_DURATION, FOCUS_BOUNCE_ANI_DURATION);
}

void drawing_start_shake_animation(void) {
  animation_int16_shake(&drawing_data.shake, SHAKE_ANI_WIDTH, SHAKE_ANI_LEG_DURATION);
}

void drawing_start_reset_animation(void) {
  drawing_data.reset_hint = true;
  animation_int16_start(&drawing_data.focus_inset, FOCUS_FIELD_SHRINK_INSET,
                        FOCUS_FIELD_SHRINK_DURATION, AnimationCurveLinear);
}

void drawing_stop_reset_animation(void) {
  // A hold which resets puts the hint away and the release asks again. The inset cannot tell
  // whether the hint is up: it is still zero as the shrink starts.
  if (!drawing_data.reset_hint) {
    return;
  }
  drawing_data.reset_hint = false;
  animation_int16_start(&drawing_data.focus_inset, 0, FOCUS_FIELD_SHRINK_DURATION,
                        AnimationCurveLinear);
}

int16_t drawing_ring_radius(void) {
  return CIRCLE_RADIUS;
}

void drawing_render(Layer *layer, GContext *ctx) {
  GRect bounds = layer_get_bounds(layer);
  // per frame: the accent can change as the ring's animation runs down
  prv_palette_update();
  // the ring, which prv_render_progress_ring then covers past its end
  prv_fill_ring_tone(ctx, bounds);
  prv_render_progress_ring(ctx, bounds);
  graphics_context_set_fill_color(ctx, MID_COLOR);
  graphics_fill_circle(ctx, grect_center_point(&bounds), CIRCLE_RADIUS);
  prv_render_focus_layer(ctx);
  // the digits are filled and stroked paths
  graphics_context_set_stroke_color(ctx, FORE_COLOR);
  graphics_context_set_fill_color(ctx, FORE_COLOR);
  prv_render_main_text(ctx);
  graphics_context_set_text_color(ctx, FORE_COLOR);
  prv_render_header_text(ctx, bounds);
  prv_render_footer_text(ctx, bounds);
}

void drawing_update(void) {
  prv_update_draw_state(drawing_data.layer);
  prv_progress_ring_update();
}

// A ring showing a band travels from the exact reading
void drawing_update_animated(void) {
  const int16_t from_angle =
      drawing_data.show_band ? drawing_data.exact_angle : drawing_data.progress_angle;
  drawing_update();
  const int16_t to_angle = drawing_data.progress_angle;
  if (from_angle == to_angle) {
    return; // an animation which moves nothing still costs its frames
  }
  // drawing_update() has already snapped the ring, so wind it back and travel there instead
  drawing_data.progress_angle = from_angle;
  animation_int16_start(&drawing_data.progress_angle, to_angle, PROGRESS_ANI_DURATION,
                        AnimationCurveEaseOut);
}

void drawing_initialize(Layer *layer) {
  GRect bounds = layer_get_bounds(layer);
  drawing_data.layer = layer;
  animation_initialize(layer);
  drawing_data.progress_angle = 0;
  drawing_data.band_angle = 0;
  drawing_data.exact_angle = 0;
  drawing_data.show_band = false;
  for (uint8_t ii = 0; ii < TEXT_FIELD_COUNT; ii++) {
    drawing_data.text_fields[ii].origin = grect_center_point(&bounds);
    drawing_data.text_fields[ii].size = GSizeZero;
  }
  drawing_data.focus_inset = 0;
  drawing_data.reset_hint = false;
  drawing_data.bounce_digits = 0;
  drawing_data.bounce_box = 0;
  drawing_data.bounce_index = 0;
  drawing_data.shake = 0;
  drawing_data.focus_field.origin = grect_center_point(&bounds);
  if (!timer_is_paused()) {
    drawing_data.focus_field.origin.x = bounds.size.w;
  }
  drawing_data.focus_field.size = GSizeZero;
  drawing_data.laid_out = false;
  GFont font_gothic_24_bold = fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD);
  GFont font_gothic_28_bold = fonts_get_system_font(FONT_KEY_GOTHIC_28_BOLD);
  // The footer is a size up on the two large screens, to keep its share of the height. Bitham 34
  // has only [0-9:.,-]; a letter would come out in the firmware's small fallback.
  GFont font_bitham_34_numbers = fonts_get_system_font(FONT_KEY_BITHAM_34_MEDIUM_NUMBERS);
  // A held split's fraction is drawn in LECO, like the digits; 32 Bold runs past the circle on the
  // small screens.
  GFont font_leco_26_bold = fonts_get_system_font(FONT_KEY_LECO_26_BOLD_NUMBERS_AM_PM);
  GFont font_leco_32_bold = fonts_get_system_font(FONT_KEY_LECO_32_BOLD_NUMBERS);
  // clang-format off
  scl_set_fonts(ScalableFontLabel, {
    .o = font_gothic_24_bold, // Everything else
    .e = font_gothic_28_bold, // Emery (Pebble Time 2*)
    .g = font_gothic_28_bold, // Gabbro (Pebble Round 2)
  });
  scl_set_fonts(ScalableFontFooter, {
    .o = font_gothic_28_bold, // Everything else
    .e = font_bitham_34_numbers, // Emery (Pebble Time 2*)
    .g = font_bitham_34_numbers, // Gabbro (Pebble Round 2)
  });
  scl_set_fonts(ScalableFontSplit, {
    .o = font_leco_26_bold, // Everything else
    .e = font_leco_32_bold, // Emery (Pebble Time 2*)
    .g = font_leco_32_bold, // Gabbro (Pebble Round 2)
  });
  // clang-format on
  drawing_data.ring_color = GColorWhite;
  drawing_data.band_color = GColorWhite;
  prv_palette_update();
}

void drawing_terminate(void) {
  animation_stop_all();
  // every font is a system font, which the app does not own
}
