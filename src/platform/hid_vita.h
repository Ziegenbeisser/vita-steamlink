#pragma once

#include <stdint.h>

#include "ihslib/hid.h"

/* Button bits, in SDL_GameControllerButton order (what the host expects). */
enum {
    VITA_HID_BUTTON_A = 1 << 0,
    VITA_HID_BUTTON_B = 1 << 1,
    VITA_HID_BUTTON_X = 1 << 2,
    VITA_HID_BUTTON_Y = 1 << 3,
    VITA_HID_BUTTON_BACK = 1 << 4,
    VITA_HID_BUTTON_GUIDE = 1 << 5,
    VITA_HID_BUTTON_START = 1 << 6,
    VITA_HID_BUTTON_LSTICK = 1 << 7,
    VITA_HID_BUTTON_RSTICK = 1 << 8,
    VITA_HID_BUTTON_LSHOULDER = 1 << 9,
    VITA_HID_BUTTON_RSHOULDER = 1 << 10,
    VITA_HID_BUTTON_DPAD_UP = 1 << 11,
    VITA_HID_BUTTON_DPAD_DOWN = 1 << 12,
    VITA_HID_BUTTON_DPAD_LEFT = 1 << 13,
    VITA_HID_BUTTON_DPAD_RIGHT = 1 << 14,
};

/* Axis indices, in SDL_GameControllerAxis order. */
enum {
    VITA_HID_AXIS_LX,
    VITA_HID_AXIS_LY,
    VITA_HID_AXIS_RX,
    VITA_HID_AXIS_RY,
    VITA_HID_AXIS_LTRIGGER,
    VITA_HID_AXIS_RTRIGGER,
    VITA_HID_AXIS_COUNT,
};

/**
 * Creates the provider exposing the Vita's built-in controls as one virtual gamepad.
 * Add it to a session with IHS_SessionHIDAddProvider before connecting.
 */
IHS_HIDProvider *VitaHIDProviderCreate(void);

/** Only valid after the owning session has been destroyed. */
void VitaHIDProviderDestroy(IHS_HIDProvider *provider);

/**
 * Publishes the latest pad state. The session's HID poll task (125 Hz) picks it
 * up and sends a delta report when something changed. Safe from any thread.
 */
void VitaHIDSetState(uint16_t buttons, const int16_t axes[VITA_HID_AXIS_COUNT]);
