//! @file text_render.h
//! @brief Text rendering library to draw LECO font
//!
//! Every character has half the kerning on each side.
//!
//! @author Eric D. Phillips
//! @author Thomas Winkler (tew42)

#pragma once
#include <pebble.h>

//! Character drawn as a digit's bottom bar, at a digit's width, in place of a hidden digit
#define TEXT_RENDER_PLACEHOLDER_CHAR '_'

//! Gets the bounds of a string at a font size
GRect text_render_get_content_bounds(char *buff, int16_t font_size);

//! Gets the largest font size at which a string fits within bounds
int16_t text_render_get_max_font_size(char *buff, GRect size);

//! Renders the LECO font onto a drawing context at a certain font size
//! @param position The left edge and vertical center of the text
void text_render_draw_text(GContext *ctx, char *buff, int16_t font_size, GPoint position);

//! Renders the LECO font centered in bounds, at the largest size that fits
void text_render_draw_scalable_text(GContext *ctx, char *buff, GRect bounds);
