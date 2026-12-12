//! @file utility.h
//! @brief File containing simple convenience functions.
//!
//! This file contains simple convenience functions that may be used
//! in several different places. An example would be the "assert" function
//! which terminates program execution based on the state of a pointer.
//!
//! @author Eric D. Phillips
//! @author Thomas Winkler (tew42) (single-reading epoch, teardown)
//! @date August 29, 2015
//! @bugs No known bugs

#pragma once
#include <pebble.h>

//! Time span conversions
#define MSEC_IN_HR 3600000
#define MSEC_IN_MIN 60000
#define MSEC_IN_SEC 1000

#ifdef PBL_BW
//! Fill GRect with "gray" on Aplite
void graphics_fill_rect_grey(GContext *ctx, GRect rect);

//! OR a lighter "gray" onto a GRect on Aplite; it leaves graphics_fill_rect_grey's pattern alone
void graphics_fill_rect_grey_light(GContext *ctx, GRect rect);
#endif

//! Standard assertion definition
#ifdef NDEBUG
#define ASSERT(expression) ((void)0)
#else
//! do/while keeps it one statement, so a following `else` is not bound to its `if`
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
//! @return The current epoch time in milliseconds
uint64_t epoch(void);

//! Release anything these functions allocated lazily
void utility_terminate(void);
