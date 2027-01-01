#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "actions.h"
#include "ui.h"
#include "video.h"

/* Everything the app shows outside the settings. These functions only draw; what happens is
 * decided in main.c. */

typedef struct HostRow {
    const char *name;
    char address[16];
    bool inGame;
} HostRow;

typedef struct MessageText {
    const char *title;
    const char *text;
} MessageText;

/** Wi-Fi state at the top right. NULL when there is no connection. */
void ScreenHeader(const char *address);

/**
 * The computers found.
 * @param position Index of the selected one; fractions while the selection moves
 * @param summary The stream settings in short
 */
void ScreenHosts(const HostRow *hosts, int count, float position, const char *summary);

void ScreenSearching(const char *summary);

void ScreenNoWifi(void);

void ScreenConnecting(const char *host);

void ScreenPairing(const char *host, const char *pin);

/**
 * Between the host's answer and the first picture.
 * @param psAction What the PS button is bound to
 * @param hold How far the quit combination has been held, 0..1
 */
void ScreenStarting(const char *host, Action psAction, float hold);

void ScreenDisconnecting(const char *host);

/**
 * @param detail Small line below the text, may be empty
 * @param error Whether something went wrong
 * @param hints Footer
 */
void ScreenMessage(const MessageText *message, const char *detail, bool error, const Hint *hints, int hintCount);

/** The host's mouse pointer with its tip at this point of the screen. */
void ScreenPointer(float x, float y);

void ScreenStats(const VideoStats *stats, int targetFps);
