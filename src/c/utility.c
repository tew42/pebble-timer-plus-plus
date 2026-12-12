// @file utility.c
// @brief File containing simple convenience functions.
//
// This file contains simple convenience functions that may be used
// in several different places. An example would be the "assert" function
// which terminates program execution based on the state of a pointer.
//
// @author Eric D. Phillips
// @author Thomas Winkler (tew42) (single-reading epoch, teardown)
// @date August 29, 2015
// @bugs No known bugs

#include "utility.h"

#ifdef PBL_BW
// The 2x2 dither pattern behind both grays, built on the first call which needs it
// If allocation fails nothing is drawn, and it is tried again on the next call.
// @param slot Where the bitmap is kept between calls
// @param both True for the two pixel pattern, false for the one pixel half of it
// @return The bitmap, or NULL if there was no room for it
static GBitmap *prv_dither(GBitmap **slot, bool both) {
  if (!(*slot)) {
    (*slot) = gbitmap_create_blank(GSize(2, 2), GBitmapFormat1Bit);
    if (!(*slot)) {
      return NULL;
    }
    uint8_t *data = gbitmap_get_data(*slot);
    data[0] = 0b00000001;
    if (both) {
      data[4] = 0b00000010; //< 1 bit rows are padded to four bytes
    }
  }
  return (*slot);
}

// Fill GRect with "gray" on Aplite
static GBitmap *grey_bmp = NULL;
void graphics_fill_rect_grey(GContext *ctx, GRect rect) {
  GBitmap *bmp = prv_dither(&grey_bmp, true);
  if (bmp) {
    graphics_draw_bitmap_in_rect(ctx, bmp, rect);
  }
}

// OR a lighter "gray" onto a GRect on Aplite
static GBitmap *grey_light_bmp = NULL;
void graphics_fill_rect_grey_light(GContext *ctx, GRect rect) {
  GBitmap *bmp = prv_dither(&grey_light_bmp, false);
  if (!bmp) {
    return;
  }
  // OR so the pattern only adds pixels, leaving anything already gray untouched
  graphics_context_set_compositing_mode(ctx, GCompOpOr);
  graphics_draw_bitmap_in_rect(ctx, bmp, rect);
  graphics_context_set_compositing_mode(ctx, GCompOpAssign);
}
#endif

////////////////////////////////////////////////////////////////////////////////////////////////////
// Convenience Functions
//

// Release anything allocated lazily above
void utility_terminate(void) {
#ifdef PBL_BW
  if (grey_bmp) {
    gbitmap_destroy(grey_bmp);
    grey_bmp = NULL;
  }
  if (grey_light_bmp) {
    gbitmap_destroy(grey_light_bmp);
    grey_light_bmp = NULL;
  }
#endif
}

// Get current epoch in milliseconds
// One reading, so seconds and milliseconds cannot straddle a second boundary
uint64_t epoch(void) {
  time_t sec;
  const uint16_t ms = time_ms(&sec, NULL);
  return (uint64_t)sec * 1000 + ms;
}
