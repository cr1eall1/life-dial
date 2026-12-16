/**
 * haptic.h — short buzzes from the vibration motor (Waveshare knob's
 * DRV2605). No-ops on boards without one (BOARD_HAS_HAPTIC 0), and if the
 * chip doesn't answer at boot.
 */

#pragma once

#include <stdint.h>

/* Effect numbers from the DRV2605's built-in ERM library. */
typedef enum : uint8_t {
    HAPTIC_CLICK = 1,          /* Strong Click 100% */
    HAPTIC_DOUBLE_CLICK = 10,  /* Double Click 100% */
    HAPTIC_BUZZ = 14,          /* Strong Buzz 100% */
    HAPTIC_ALERT = 16,         /* 1000 ms Alert 100% */
} haptic_effect_t;

/* Call once from setup(), after display_driver_init() (which opens the
 * I2C bus the driver shares with touch). */
void haptic_init();
bool haptic_available();
void haptic_play(haptic_effect_t effect);
/* Two effects back to back, e.g. a click for "turn passed" then a buzz
 * for "triggers fired". */
void haptic_play2(haptic_effect_t first, haptic_effect_t second);
