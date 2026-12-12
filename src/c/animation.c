// @file animation.c
// @brief The app's animations, on the firmware's animation service
//
// PropertyAnimation does the interpolating, the easing and the frame scheduling. An animated
// value is named by its pointer and carries one animation at a time, so starting a move cancels
// whatever the value was doing.
//
// @author Eric D. Phillips
// @author Thomas Winkler (tew42) (moved onto the firmware's animation service)
// @date September 1, 2015
// @bugs No known bugs

#include "animation.h"
#include <string.h>

// One slot per animated value: five text fields, the focus field, the focus inset, the ring angle,
// the two bounce displacements and the shake. A new animated value must be added here.
#define ANI_SLOT_COUNT 11

// What one animated value is running
typedef struct {
  void *target;    //< The value this slot belongs to, or NULL while the slot is unclaimed
  Animation *anim; //< What is animating it, or NULL if nothing is
} AniSlot;

static AniSlot ani_slots[ANI_SLOT_COUNT]; //< One per animated value, claimed on first use
static Layer *ani_layer = NULL;           //< Marked dirty on every frame of every animation

////////////////////////////////////////////////////////////////////////////////////////////////////
// Private Functions
//

// Ask for a repaint. Guarded because layer_mark_dirty does not check for NULL, and a setter could
// run before animation_initialize.
static void prv_refresh(void) {
  if (ani_layer) {
    layer_mark_dirty(ani_layer);
  }
}

// The subject of every animation here is the animated value itself. There are no getters, since
// prv_set_endpoints supplies the endpoints.
static void prv_set_rect(void *subject, GRect value) {
  (*(GRect *)subject) = value;
  prv_refresh();
}

static void prv_set_int16(void *subject, int16_t value) {
  (*(int16_t *)subject) = value;
  prv_refresh();
}

// The update functions are the firmware's own; only the setters are ours
static const PropertyAnimationImplementation ani_rect_impl = {
    .base = {.update = (AnimationUpdateImplementation)property_animation_update_grect},
    .accessors = {.setter = {.grect = prv_set_rect}},
};

static const PropertyAnimationImplementation ani_int16_impl = {
    .base = {.update = (AnimationUpdateImplementation)property_animation_update_int16},
    .accessors = {.setter = {.int16 = prv_set_int16}},
};

// Find the slot a value animates in, claiming a free one if this is its first
static AniSlot *prv_slot_for(void *target) {
  AniSlot *spare = NULL;
  for (uint8_t ii = 0; ii < ANI_SLOT_COUNT; ii++) {
    if (ani_slots[ii].target == target) {
      return &ani_slots[ii];
    }
    if (!spare && !ani_slots[ii].target) {
      spare = &ani_slots[ii];
    }
  }
  if (!spare) {
    // the value still arrives, without traveling; ASSERT would crash the app
    APP_LOG(APP_LOG_LEVEL_ERROR, "out of animation slots; raise ANI_SLOT_COUNT");
  }
  return spare;
}

// Let go of an animation's handle once it has stopped, however it stopped
// A scheduled animation destroys itself when it ends, unscheduling included, so nothing is freed.
static void prv_stopped(Animation *animation, bool finished, void *context) {
  AniSlot *slot = (AniSlot *)context;
  if (slot->anim == animation) {
    slot->anim = NULL;
  }
}

// Cancel whatever a slot is running
// The slot must be cleared here, not left to prv_stopped: the handler does not run for an animation
// still waiting out its delay. Unscheduling a handle which has already ended is a safe no-op.
static void prv_slot_cancel(AniSlot *slot) {
  if (slot->anim) {
    animation_unschedule(slot->anim);
  }
  slot->anim = NULL;
}

// Hand a value its new animation, in place of whatever it was running
// False when it could not be scheduled, leaving the caller to put the value in place directly
static bool prv_slot_schedule(void *target, Animation *animation) {
  AniSlot *slot = prv_slot_for(target);
  if (!slot) {
    animation_destroy(animation);
    return false;
  }
  prv_slot_cancel(slot);
  slot->target = target;
  slot->anim = animation;
  animation_set_handlers(animation, (AnimationHandlers){.stopped = prv_stopped}, slot);
  if (!animation_schedule(animation)) {
    // a refused animation must not stay in the slot
    animation_destroy(animation);
    slot->anim = NULL;
    return false;
  }
  return true;
}

// Settle an animation's endpoints, which create() cannot do for a custom implementation
// create() picks the value type by comparing the update function with the firmware's own, and an
// app's pointer is a trampoline which never matches, so the endpoints stay 0xff-filled.
// property_animation_from() and _to() copy the given size regardless of type.
static bool prv_set_endpoints(PropertyAnimation *prop, void *from, void *to, size_t size) {
  return property_animation_from(prop, from, size, true) &&
         property_animation_to(prop, to, size, true);
}

// Put a value where it belongs without traveling, for when there is nothing to travel with
static void prv_arrive(void *target, const void *to, size_t size) {
  animation_stop(target);
  memcpy(target, to, size);
  prv_refresh();
}

// Build one leg of an int16 animation, which is the whole of a plain move and half of a bounce
// A NULL `from` starts the leg wherever the value is at the moment it is built
static Animation *prv_int16_leg(int16_t *target, int16_t *from, int16_t to, uint32_t duration,
                                AnimationCurve curve) {
  PropertyAnimation *prop = property_animation_create(&ani_int16_impl, target, NULL, NULL);
  if (!prop) {
    return NULL;
  }
  int16_t start = from ? (*from) : (*target);
  Animation *animation = property_animation_get_animation(prop);
  if (!prv_set_endpoints(prop, &start, &to, sizeof(int16_t))) {
    animation_destroy(animation);
    return NULL;
  }
  animation_set_duration(animation, duration);
  animation_set_curve(animation, curve);
  return animation;
}

// Build a rect animation, which always travels from wherever the rect happens to be
static Animation *prv_rect_leg(GRect *target, GRect to, uint32_t duration, AnimationCurve curve) {
  PropertyAnimation *prop = property_animation_create(&ani_rect_impl, target, NULL, NULL);
  if (!prop) {
    return NULL;
  }
  GRect start = (*target);
  Animation *animation = property_animation_get_animation(prop);
  if (!prv_set_endpoints(prop, &start, &to, sizeof(GRect))) {
    animation_destroy(animation);
    return NULL;
  }
  animation_set_duration(animation, duration);
  animation_set_curve(animation, curve);
  return animation;
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// API Functions
//

// Move a GRect to where it belongs, replacing whatever was moving it
void animation_rect_start(GRect *target, GRect to, uint32_t duration, AnimationCurve curve) {
  Animation *animation = prv_rect_leg(target, to, duration, curve);
  if (!animation || !prv_slot_schedule(target, animation)) {
    prv_arrive(target, &to, sizeof(GRect));
  }
}

// Move an integer to a new value, replacing whatever was moving it
void animation_int16_start(int16_t *target, int16_t to, uint32_t duration, AnimationCurve curve) {
  Animation *animation = prv_int16_leg(target, NULL, to, duration, curve);
  if (!animation || !prv_slot_schedule(target, animation)) {
    prv_arrive(target, &to, sizeof(int16_t));
  }
}

// Send an integer out to a value and back to zero, as a single animation
void animation_int16_bounce(int16_t *target, int16_t peak, uint32_t out_ms, uint32_t back_ms,
                            uint32_t delay_ms) {
  Animation *out = prv_int16_leg(target, NULL, peak, out_ms, AnimationCurveEaseIn);
  Animation *back = prv_int16_leg(target, &peak, 0, back_ms, AnimationCurveEaseOut);
  Animation *bounce = (out && back) ? animation_sequence_create(out, back, NULL) : NULL;
  if (!bounce) {
    // a bounce ends where it started, so one which cannot run has simply already finished
    if (out) {
      animation_destroy(out);
    }
    if (back) {
      animation_destroy(back);
    }
    const int16_t home = 0;
    prv_arrive(target, &home, sizeof(int16_t));
    return;
  }
  animation_set_delay(bounce, delay_ms);
  if (!prv_slot_schedule(target, bounce)) {
    const int16_t home = 0;
    prv_arrive(target, &home, sizeof(int16_t));
  }
}

// Swing an integer to either side of zero and back, as a single animation
void animation_int16_shake(int16_t *target, int16_t amplitude, uint32_t leg_ms) {
  int16_t left = -amplitude;
  Animation *out = prv_int16_leg(target, NULL, amplitude, leg_ms, AnimationCurveEaseOut);
  Animation *across = prv_int16_leg(target, &amplitude, left, 2 * leg_ms, AnimationCurveEaseInOut);
  Animation *back = prv_int16_leg(target, &left, 0, leg_ms, AnimationCurveEaseIn);
  Animation *shake =
      (out && across && back) ? animation_sequence_create(out, across, back, NULL) : NULL;
  if (!shake || !prv_slot_schedule(target, shake)) {
    // a shake ends where it started, so one which cannot run has already finished
    if (!shake) {
      if (out) {
        animation_destroy(out);
      }
      if (across) {
        animation_destroy(across);
      }
      if (back) {
        animation_destroy(back);
      }
    }
    const int16_t home = 0;
    prv_arrive(target, &home, sizeof(int16_t));
  }
}

// Cancel whatever is animating a value, by its pointer
void animation_stop(void *target) {
  for (uint8_t ii = 0; ii < ANI_SLOT_COUNT; ii++) {
    if (ani_slots[ii].target == target) {
      prv_slot_cancel(&ani_slots[ii]);
    }
  }
}

// Cancel every animation this app started
// Not animation_unschedule_all(), which would also cancel the system's window transition as the
// app closes
void animation_stop_all(void) {
  for (uint8_t ii = 0; ii < ANI_SLOT_COUNT; ii++) {
    prv_slot_cancel(&ani_slots[ii]);
  }
}

// Point the animations at the layer they refresh as they run
void animation_initialize(Layer *layer) { ani_layer = layer; }
