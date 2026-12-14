// @file animation.c
// @brief Animated values on PropertyAnimation, one animation per value, named by its pointer
//
// @author Eric D. Phillips
// @author Thomas Winkler (tew42)
// @date September 1, 2015

#include "animation.h"
#include <string.h>

// One slot per animated value: five text fields, the focus field, the focus inset, the ring angle,
// the two bounce displacements and the shake. A new animated value must be added here.
#define ANI_SLOT_COUNT 11

typedef struct {
  void *target;    //< The value this slot belongs to, or NULL while the slot is unclaimed
  Animation *anim; //< What is animating it, or NULL if nothing is
} AniSlot;

static AniSlot ani_slots[ANI_SLOT_COUNT]; //< One per animated value, claimed on first use
static Layer *ani_layer = NULL;           //< Marked dirty on every frame of every animation

////////////////////////////////////////////////////////////////////////////////////////////////////
// Private Functions
//

// layer_mark_dirty does not check for NULL, and a setter could run before animation_initialize
static void prv_refresh(void) {
  if (ani_layer) {
    layer_mark_dirty(ani_layer);
  }
}

// Each animation's subject is the value itself; no getters, as prv_set_endpoints sets the ends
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

// Find the value's slot, or a free one for its first animation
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
    // not fatal: the value still arrives, without traveling
    APP_LOG(APP_LOG_LEVEL_ERROR, "out of animation slots; raise ANI_SLOT_COUNT");
  }
  return spare;
}

// A scheduled animation destroys itself when it ends, unscheduling included, so nothing is freed
static void prv_stopped(Animation *animation, bool finished, void *context) {
  AniSlot *slot = (AniSlot *)context;
  if (slot->anim == animation) {
    slot->anim = NULL;
  }
}

// Clear the slot here: prv_stopped does not run for an animation still waiting out its delay.
// Unscheduling a handle which has already ended is a safe no-op.
static void prv_slot_cancel(AniSlot *slot) {
  if (slot->anim) {
    animation_unschedule(slot->anim);
  }
  slot->anim = NULL;
}

// Run a value's new animation in place of its old one
// False when it could not be scheduled, leaving the caller to put the value in place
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
    animation_destroy(animation);
    slot->anim = NULL;
    return false;
  }
  return true;
}

// create() leaves the endpoints 0xff-filled: it fills them only via a getter and a firmware update
// function it recognizes, which an app's trampoline pointer never is. from() and to() copy by size.
static bool prv_set_endpoints(PropertyAnimation *prop, void *from, void *to, size_t size) {
  return property_animation_from(prop, from, size, true) &&
         property_animation_to(prop, to, size, true);
}

// Place a value without animating, when no animation could be made
static void prv_arrive(void *target, const void *to, size_t size) {
  animation_stop(target);
  memcpy(target, to, size);
  prv_refresh();
}

// Build one int16 leg: a whole move, or part of a bounce or shake
// A NULL `from` starts the leg where the value is when it is built.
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

// Build a rect animation from wherever the rect is now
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

void animation_rect_start(GRect *target, GRect to, uint32_t duration, AnimationCurve curve) {
  Animation *animation = prv_rect_leg(target, to, duration, curve);
  if (!animation || !prv_slot_schedule(target, animation)) {
    prv_arrive(target, &to, sizeof(GRect));
  }
}

void animation_int16_start(int16_t *target, int16_t to, uint32_t duration, AnimationCurve curve) {
  Animation *animation = prv_int16_leg(target, NULL, to, duration, curve);
  if (!animation || !prv_slot_schedule(target, animation)) {
    prv_arrive(target, &to, sizeof(int16_t));
  }
}

void animation_int16_bounce(int16_t *target, int16_t peak, uint32_t out_ms, uint32_t back_ms,
                            uint32_t delay_ms) {
  Animation *out = prv_int16_leg(target, NULL, peak, out_ms, AnimationCurveEaseIn);
  Animation *back = prv_int16_leg(target, &peak, 0, back_ms, AnimationCurveEaseOut);
  Animation *bounce = (out && back) ? animation_sequence_create(out, back, NULL) : NULL;
  if (!bounce) {
    // a bounce which cannot run lands where it would end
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

void animation_int16_shake(int16_t *target, int16_t amplitude, uint32_t leg_ms) {
  int16_t left = -amplitude;
  Animation *out = prv_int16_leg(target, NULL, amplitude, leg_ms, AnimationCurveEaseOut);
  Animation *across = prv_int16_leg(target, &amplitude, left, 2 * leg_ms, AnimationCurveEaseInOut);
  Animation *back = prv_int16_leg(target, &left, 0, leg_ms, AnimationCurveEaseIn);
  Animation *shake =
      (out && across && back) ? animation_sequence_create(out, across, back, NULL) : NULL;
  if (!shake || !prv_slot_schedule(target, shake)) {
    // a shake which cannot run lands where it would end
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

void animation_stop(void *target) {
  for (uint8_t ii = 0; ii < ANI_SLOT_COUNT; ii++) {
    if (ani_slots[ii].target == target) {
      prv_slot_cancel(&ani_slots[ii]);
    }
  }
}

// Only this app's own: the system's closing window transition must keep running
void animation_stop_all(void) {
  for (uint8_t ii = 0; ii < ANI_SLOT_COUNT; ii++) {
    prv_slot_cancel(&ani_slots[ii]);
  }
}

void animation_initialize(Layer *layer) { ani_layer = layer; }
