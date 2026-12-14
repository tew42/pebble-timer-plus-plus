//! @file utility.h
//! @brief Simple convenience functions
//!
//! @author Eric D. Phillips
//! @author Thomas Winkler (tew42)
//! @date August 29, 2015

#pragma once
#include <pebble.h>

#define MSEC_IN_HR 3600000
#define MSEC_IN_MIN 60000
#define MSEC_IN_SEC 1000

#ifdef PBL_BW
//! Fill a GRect with a dithered gray
void graphics_fill_rect_grey(GContext *ctx, GRect rect);

//! OR a lighter dithered gray onto a GRect, leaving graphics_fill_rect_grey's pattern intact
void graphics_fill_rect_grey_light(GContext *ctx, GRect rect);
#endif

#ifdef NDEBUG
#define ASSERT(expression) ((void)0)
#else
#define ASSERT(expression)                                                                         \
  do {                                                                                             \
    if (!(expression)) {                                                                           \
      APP_LOG(APP_LOG_LEVEL_ERROR, "Assertion failed: %s (%s:%d)", #expression, __FILE__,          \
              __LINE__);                                                                           \
      ((void (*)(void))NULL)();                                                                    \
    }                                                                                              \
  } while (0)
#endif

//! Get current epoch in milliseconds
uint64_t epoch(void);

//! Release anything these functions allocated lazily
void utility_terminate(void);
