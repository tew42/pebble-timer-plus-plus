// rotary_kit.h: RotaryKit, an iPod-style click wheel gesture library for Pebble
// Forked from BrianEnders/pebble-rotary-kit.

#pragma once
#include <pebble.h>

// ---------------------------------------------------------------------------
// Callback types
// ---------------------------------------------------------------------------

// Fired for each detent of rotation.
//   direction: +1 = clockwise (scroll down), -1 = counter-clockwise (scroll up)
//   click_num: 1-based count of clicks fired in the current drag gesture
typedef void (*RotaryClickCallback)(int direction, int click_num, void *context);

// Stages of a hold: a finger placed in the dead-zone center and kept still.
// Hint waits hold_hint_ms, so a swipe starting near the middle does not flash it. Cancel only
// follows a Hint; Fire is terminal.
typedef enum {
    RotaryHoldEvent_Hint   = 0, // still for hold_hint_ms
    RotaryHoldEvent_Fire   = 1, // still for hold_ms
    RotaryHoldEvent_Cancel = 2, // moved past hold_slop_px, or lifted early
} RotaryHoldEvent;

// Fired as a hold passes through the stages above.
// (optional: pass NULL to skip, and no hold is tracked at all)
typedef void (*RotaryHoldCallback)(RotaryHoldEvent event, void *context);

typedef enum {
    RotarySwipeDirection_Up    = 0,
    RotarySwipeDirection_Down  = 1,
    RotarySwipeDirection_Left  = 2,
    RotarySwipeDirection_Right = 3,
} RotarySwipeDirection;

// Fired on liftoff for a flick of at least 30px along its major axis, within 300ms, whose minor
// axis stayed within half the major and whose path crossed the dead zone, telling it from a turn.
//   direction: from the dominant axis of the displacement to the last position update
// (optional: pass NULL to skip)
typedef void (*RotarySwipeCallback)(RotarySwipeDirection direction, void *context);

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------

typedef struct {
    // --- Geometry ---
    int16_t center_x;           // X pixel of wheel center (default: 130)
    int16_t center_y;           // Y pixel of wheel center (default: 130)
    int16_t min_radius;         // Dead zone radius in px; touches inside do not
                                //   rotate; one kept still there is a hold (default: 40)

    // --- Sensitivity ---
    int16_t degrees_per_click;  // Degrees of arc per rotation detent (default: 30)

    // --- Acceleration ---
    // Level L doubles the detents per degree L times. It is entered at accel_upshift_dps << (L-1)
    // and left below accel_downshift_dps << (L-1). A touchdown resets it; upshift 0 disables it.
    int16_t accel_upshift_dps;    // speed entering the next level, degrees/second (default: 150)
    int16_t accel_downshift_dps;  // speed leaving it again; lower, for hysteresis (default: 120)
    int8_t  accel_max_level;      // doubling cap: multiplier ≤ 2^n (default: 2 = 4×)

    // --- Hold ---
    // A hold must land inside min_radius and stay within hold_slop_px of where it landed.
    uint32_t hold_ms;       // still this long to fire (default: 750, matching a long button press)
    uint32_t hold_hint_ms;  // still this long to report Hint (default: 150)
    int16_t  hold_slop_px;  // movement from the touchdown point which cancels it (default: 10)

    // --- Callbacks ---
    RotaryClickCallback   on_click;    // Required
    RotaryHoldCallback    on_hold;     // Optional, pass NULL
    RotarySwipeCallback   on_swipe;    // Optional, pass NULL

    // --- User data passed back to all callbacks ---
    void *context;
} RotaryConfig;

// ---------------------------------------------------------------------------
// API
// ---------------------------------------------------------------------------

// Returns a RotaryConfig filled with the defaults above.
RotaryConfig rotary_kit_default_config(void);

// Register a gesture config for a window, from its .load handler or before pushing it.
// One window at a time; another is ignored until it is cleared. The first subscribes to touch.
void rotary_kit_set_window_config(Window *window, const RotaryConfig *config);

// Remove a window's gesture config, from its .unload handler; this unsubscribes from touch.
void rotary_kit_clear_window_config(Window *window);

// Returns true while a finger is on the screen, from Touchdown until Liftoff.
// A swipe is only recognized when the finger lifts, so a caller can hold off on this until then.
bool rotary_kit_in_progress(void);
