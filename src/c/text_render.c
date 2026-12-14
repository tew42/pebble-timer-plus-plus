// @file text_render.c
// @brief Text rendering library to draw LECO font
//
// @author Eric D. Phillips
// @author Thomas Winkler (tew42)

#include "text_render.h"
#include "utility.h"
#include <pebble.h>

////////////////////////////////////////////////////////////////////////////////////////////////////
// Font Data
//

static const int8_t LECO_MAX_POINTS = 14; //< Maximum number of points in a single character
static const int8_t LECO_HEIGHT = 20;     //< Font size of raw character data
static const int8_t LECO_KERNING = 4;     //< Spacing between characters
// unscaled centered point data for all LECO font characters
static const int8_t LECO_POINTS_X[] = {
    -7, +7, +7, -7, -7, -3, -3, +3, +3, -3,                 // 0
    -7, +2, +2, +7, +7, -7, -7, -2, -2, -7,                 // 1
    -7, +7, +7, -3, -3, +7, +7, -7, -7, +3, +3, -3, -3, -7, // 2
    -7, +7, +7, -7, -7, +3, +3, -5, -5, +3, +3, -7,         // 3
    -7, -3, -3, +3, +3, +7, +7, +3, +3, -7,                 // 4
    -7, +7, +7, -3, -3, +7, +7, -7, -7, -3, -3, +3, +3, -7, // 5
    +7, -3, -3, +3, +3, -5, -5, +7, +7, -7, -7, +7,         // 6
    -7, +7, +7, +3, +3, -3, -3, -7,                         // 7
    -7, -7, +7, +7, -7, -7, +5, +5, -3, -3, +3, +3, -3, -3, // 8
    -7, +3, +3, -3, -3, +5, +5, -7, -7, +7, +7, -7,         // 9
    -2, +2, +2, -2,                                         // :
    -7, +7, +7, -7,                                         // _
};
static const int8_t LECO_POINTS_Y[] = {
    -10, -10, +10, +10, -10, -10, +6,  +6,  -6,  -6,                    // 0
    -10, -10, +6,  +6,  +10, +10, +6,  +6,  -6,  -6,                    // 1
    -10, -10, +2,  +2,  +6,  +6,  +10, +10, -2,  -2,  -6,  -6,  -4, -4, // 2
    -10, -10, +10, +10, +6,  +6,  +2,  +2,  -2,  -2,  -6,  -6,          // 3
    -10, -10, -2,  -2,  -10, -10, +10, +10, +2,  +2,                    // 4
    -10, -10, -6,  -6,  -2,  -2,  +10, +10, +4,  +4,  +6,  +6,  +2, +2, // 5
    -6,  -6,  +6,  +6,  +2,  +2,  -2,  -2,  +10, +10, -10, -10,         // 6
    -10, -10, +10, +10, -6,  -6,  -4,  -4,                              // 7
    +2,  -10, -10, +10, +10, -2,  -2,  +2,  +2,  +6,  +6,  -6,  -6, +2, // 8
    +6,  +6,  -6,  -6,  -2,  -2,  +2,  +2,  -10, -10, +10, +10,         // 9
    -2,  -2,  +2,  +2,                                                  // :
    +6,  +6,  +10, +10,                                                 // _
};
static const int8_t LECO_COLON_OFFSETS[] = {-4, 8};
// where each character starts in the point data, then the total count
static const uint8_t LECO_OFFSETS[] = {0, 10, 20, 34, 46, 56, 70, 82, 90, 104, 116, 120, 124};
// width of each character; the placeholder keeps a digit's width so masking never reflows
static const int8_t LECO_WIDTHS[] = {14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 4, 14};
static const uint8_t LECO_PLACEHOLDER_INDEX = 11;

////////////////////////////////////////////////////////////////////////////////////////////////////
// Private Functions
//

static uint8_t prv_get_character_index(char character) {
  if (character == TEXT_RENDER_PLACEHOLDER_CHAR) {
    return LECO_PLACEHOLDER_INDEX;
  }
  ASSERT(character >= '0' && character <= ':' && "Invalid character");
  return character - '0';
}

// Draws the path both filled and outlined to obtain a better rasterization
static void prv_gpath_draw_precise(GContext *ctx, GPath *path) {
  gpath_draw_filled(ctx, path);
  gpath_draw_outline(ctx, path);
}

static void prv_draw_character(GContext *ctx, GPath *path, char character, int16_t font_size) {
  uint8_t char_idx = prv_get_character_index(character);
  uint8_t start_offset = LECO_OFFSETS[char_idx];
  uint8_t end_offset = LECO_OFFSETS[char_idx + 1];
  // the widest glyph fills the caller's LECO_MAX_POINTS array exactly, so clamp
  path->num_points = end_offset - start_offset;
  if (path->num_points > (uint32_t)LECO_MAX_POINTS) {
    path->num_points = (uint32_t)LECO_MAX_POINTS;
  }
  for (uint8_t ii = 0, idx = start_offset; ii < path->num_points; ii++, idx++) {
    path->points[ii].x = LECO_POINTS_X[idx] * font_size / LECO_HEIGHT;
    path->points[ii].y = LECO_POINTS_Y[idx] * font_size / LECO_HEIGHT;
  }
  int16_t next_x = path->offset.x + LECO_WIDTHS[char_idx] * font_size / LECO_HEIGHT;
  // the points are centered, so draw from the middle of the character
  path->offset.x = (path->offset.x + next_x) / 2;
  if (character != ':') {
    prv_gpath_draw_precise(ctx, path);
  } else {
    // a colon is its one dot drawn twice
    int16_t old_y = path->offset.y;
    path->offset.y = old_y + LECO_COLON_OFFSETS[0] * font_size / LECO_HEIGHT;
    prv_gpath_draw_precise(ctx, path);
    path->offset.y = old_y + LECO_COLON_OFFSETS[1] * font_size / LECO_HEIGHT;
    prv_gpath_draw_precise(ctx, path);
    path->offset.y = old_y;
  }
  path->offset.x = next_x;
}

static void prv_draw_text(GContext *ctx, char *buff, int16_t font_size, GPoint position) {
  const int16_t kerning = LECO_KERNING * font_size / LECO_HEIGHT;
  position.x += (kerning + 1) / 2; // Round up to offset truncation
  GPoint point_data[LECO_MAX_POINTS];
  GPath path = (GPath){
      .points = point_data,
      .offset = position,
  };
  for (uint8_t ii = 0; buff[ii] != '\0'; ii++) {
    prv_draw_character(ctx, &path, buff[ii], font_size);
    path.offset.x += kerning;
  }
}

static int16_t prv_unscaled_text_width(char *buff) {
  int16_t total_width = 0;
  for (uint8_t ii = 0; buff[ii] != '\0'; ii++) {
    uint8_t char_idx = prv_get_character_index(buff[ii]);
    total_width += LECO_WIDTHS[char_idx] + LECO_KERNING; // trailing kerning included
  }
  return total_width;
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// API Functions
//

GRect text_render_get_content_bounds(char *buff, int16_t font_size) {
  if (buff == NULL || buff[0] == '\0' || font_size == 0) {
    return GRectZero;
  }
  int16_t total_width = prv_unscaled_text_width(buff);
  return GRect(0, 0, total_width * font_size / LECO_HEIGHT, font_size);
}

int16_t text_render_get_max_font_size(char *buff, GRect bounds) {
  if (buff == NULL || buff[0] == '\0' || bounds.size.w <= 0 || bounds.size.h <= 0) {
    return 0;
  }
  int16_t total_width = prv_unscaled_text_width(buff);
  int16_t font_size_w = LECO_HEIGHT * bounds.size.w / total_width;
  int16_t font_size_h = bounds.size.h;
  return (font_size_h < font_size_w) ? font_size_h : font_size_w;
}

void text_render_draw_text(GContext *ctx, char *buff, int16_t font_size, GPoint position) {
  if (buff == NULL || buff[0] == '\0' || font_size == 0) {
    return;
  }
  prv_draw_text(ctx, buff, font_size, position);
}

void text_render_draw_scalable_text(GContext *ctx, char *buff, GRect bounds) {
  if (buff == NULL || buff[0] == '\0' || bounds.size.w <= 0 || bounds.size.h <= 0) {
    return;
  }
  const int16_t font_size = text_render_get_max_font_size(buff, bounds);
  const int16_t total_width = prv_unscaled_text_width(buff);
  GPoint position;
  position.x = bounds.origin.x + (bounds.size.w - total_width * font_size / LECO_HEIGHT) / 2;
  position.y = bounds.origin.y + bounds.size.h / 2;
  prv_draw_text(ctx, buff, font_size, position);
}
