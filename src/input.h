#pragma once

#include <stdbool.h>

#include <psp2/ctrl.h>
#include <psp2/touch.h>

#include "ihslib/session.h"

#include "config.h"

/* A finger on a touch panel, in 0..1 coordinates of that panel's active area */
typedef struct TouchPoint {
    float x, y;
} TouchPoint;

void InputInit(void);

/**
 * Reads the fingers currently on a panel (SCE_TOUCH_PORT_FRONT or SCE_TOUCH_PORT_BACK).
 * @return number of points written to `points`
 */
int InputReadTouches(int port, TouchPoint *points, int maxPoints);

/** Index of the first zone containing the point, or -1. */
int InputFindZone(const TouchZone *zones, float x, float y);

/**
 * Clears held state at the start of a stream, and takes the PS button away from the system
 * if it is bound to something.
 */
void InputStreamBegin(const AppConfig *config);

/** Gives the PS button back to the system. */
void InputStreamEnd(void);

/**
 * Forwards one frame of controls to the host according to the configured
 * bindings: buttons and touch zones as gamepad buttons, keys or mouse buttons,
 * the sticks as sticks, and unbound front touches as an absolute mouse.
 */
void InputStreamUpdate(IHS_Session *session, const AppConfig *config, const SceCtrlData *pad);

/**
 * Follows the quit combination (L + R + START), which has to be held for a second.
 * @param progress Set to how far it has been held, 0..1
 * @return true once it was held long enough
 */
bool InputUpdateQuit(const SceCtrlData *pad, float *progress);
