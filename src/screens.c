#include "screens.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define PLATE_Y 224
#define PLATE_H 96
#define PLATE_TEXT_X (COLUMN_X + 28)
#define PLATE_RIGHT (COLUMN_X + COLUMN_W - 28)

/* The other computers sit on a circle around the gamepad, along the outermost wave */
#define LIST_RADIUS 280.0f
#define LIST_FIRST_STEP 88.0f
#define LIST_STEP 60.0f

void ScreenHeader(const char *address) {
    const bool moving = UiSetMoving(false);
    UiText(TEXT_M, 32, 46, COLOR_PAPER, ALIGN_LEFT, 0, "Vita Steam Link");
    const unsigned int color = address != NULL ? COLOR_MIST : COLOR_CORAL;
    const int width = UiText(TEXT_S, 928, 44, color, ALIGN_RIGHT, 0, address != NULL ? address : "No Wi-Fi");
    UiSprite(address != NULL ? SPRITE_WIFI : SPRITE_WIFI_OFF, 928 - width - 40, 24,
             address != NULL ? COLOR_SKY : COLOR_CORAL);
    UiSetMoving(moving);
}

/* The plate that always marks the current computer */
static void HostPlate(const char *name, const char *line, const char *status, unsigned int dot) {
    UiPlate(COLUMN_X, PLATE_Y, COLUMN_W, PLATE_H, 20, COLOR_PAPER);
    UiHeading(PLATE_TEXT_X, 266, COLOR_INK, PLATE_RIGHT - PLATE_TEXT_X, name);
    UiText(TEXT_S, PLATE_TEXT_X, 300, COLOR_SLATE, ALIGN_LEFT, status != NULL ? 300 : PLATE_RIGHT - PLATE_TEXT_X, line);
    if (status != NULL) {
        const int width = UiText(TEXT_S, PLATE_RIGHT, 300, COLOR_INK, ALIGN_RIGHT, 0, status);
        UiDisc(PLATE_RIGHT - width - 16, 292, 6, dot);
    }
}

/* "Connecting", "Connecting.", ... */
static void Waiting(char *buf, size_t size, const char *text) {
    snprintf(buf, size, "%s%.*s", text, (int) (1 + UiTime() / 400 % 3), "...");
}

void ScreenHosts(const HostRow *hosts, int count, float position, const char *summary) {
    UiWaves(WAVES_STEADY);
    for (int i = 0; i < count; i++) {
        const float distance = (float) i - position, steps = fabsf(distance);
        if (steps < 0.5f || steps > 2.6f) continue;
        const float shift = steps <= 1.0f ? LIST_FIRST_STEP * steps : LIST_FIRST_STEP + LIST_STEP * (steps - 1.0f);
        const float dy = distance < 0 ? -shift : shift;
        const int y = (int) ((float) WAVE_Y + dy + 0.5f);
        const int x = (int) ((float) WAVE_X + sqrtf(LIST_RADIUS * LIST_RADIUS - dy * dy) + 28.5f);
        const float opacity = steps > 2.0f ? 1.0f - (steps - 2.0f) / 0.6f : 1.0f;
        const char *note = hosts[i].inGame ? "In game" : hosts[i].address;
        const int noteWidth = UiText(TEXT_S, PLATE_RIGHT, y + 9, UiFade(COLOR_MIST, opacity), ALIGN_RIGHT, 0, note);
        UiText(TEXT_M, x, y + 10, UiFade(COLOR_PAPER, opacity), ALIGN_LEFT, PLATE_RIGHT - noteWidth - 24 - x,
               hosts[i].name);
    }
    int current = (int) (position + 0.5f);
    if (current >= count) current = count - 1;
    if (current < 0) current = 0;
    const HostRow *host = &hosts[current];
    HostPlate(host->name, host->address, host->inGame ? "In game" : "Ready", host->inGame ? COLOR_IN_GAME : COLOR_READY);

    const Hint hints[] = {{{BUTTON_CROSS}, 1, "Connect", NULL},
                          {{BUTTON_TRIANGLE}, 1, "Settings", NULL},
                          {{BUTTON_START}, 1, "Exit", NULL}};
    UiFooter(hints, 3, summary);
}

static const Hint IdleHints[] = {{{BUTTON_TRIANGLE}, 1, "Settings", NULL}, {{BUTTON_START}, 1, "Exit", NULL}};

void ScreenSearching(const char *summary) {
    static const char *const Checks[] = {"Steam is running and signed in", "Remote Play is on in Steam",
                                         "it shares this Wi-Fi network"};
    UiWaves(WAVES_SEARCHING);
    UiHeading(COLUMN_X, 166, COLOR_PAPER, COLUMN_W, "Looking for computers");
    UiText(TEXT_S, COLUMN_X, 208, COLOR_MIST, ALIGN_LEFT, COLUMN_W, "A computer appears here when");
    for (int i = 0; i < 3; i++) {
        UiDisc(COLUMN_X + 8, 254 + i * 52, 6, COLOR_SKY);
        UiText(TEXT_M, COLUMN_X + 32, 264 + i * 52, COLOR_PAPER, ALIGN_LEFT, COLUMN_W - 32, Checks[i]);
    }
    UiFooter(IdleHints, 2, summary);
}

void ScreenNoWifi(void) {
    UiWaves(WAVES_OFF);
    UiHeading(COLUMN_X, 196, COLOR_PAPER, COLUMN_W, "No Wi-Fi");
    UiTextLines(TEXT_M, COLUMN_X, 246, 38, COLOR_MIST, COLUMN_W,
                "Press the PS button, connect in the Vita's Settings, then come back. Computers appear here by "
                "themselves.");
    UiFooter(IdleHints, 2, NULL);
}

void ScreenConnecting(const char *host) {
    char buf[32];
    UiWaves(WAVES_CONNECTING);
    Waiting(buf, sizeof(buf), "Connecting");
    HostPlate(host, buf, NULL, 0);
    const Hint hints[] = {{{BUTTON_CIRCLE}, 1, "Cancel", NULL}};
    UiFooter(hints, 1, NULL);
}

void ScreenPairing(const char *host, const char *pin) {
    char buf[128];
    UiWaves(WAVES_SEARCHING);
    UiHeading(COLUMN_X, 128, COLOR_PAPER, COLUMN_W, "Type this PIN in Steam");
    snprintf(buf, sizeof(buf), "Steam is asking for it on %s.", host);
    UiText(TEXT_S, COLUMN_X, 166, COLOR_MIST, ALIGN_LEFT, COLUMN_W, buf);
    for (int i = 0; pin[i] != '\0'; i++) {
        const char digit[2] = {pin[i], '\0'};
        UiPlate(COLUMN_X + i * 142, 196, 126, 152, 20, COLOR_PAPER);
        UiText(TEXT_XL, COLUMN_X + i * 142 + 63, 306, COLOR_INK, ALIGN_CENTER, 0, digit);
    }
    UiText(TEXT_S, COLUMN_X, 394, COLOR_MIST, ALIGN_LEFT, COLUMN_W, "The Vita remembers one computer at a time.");
    UiText(TEXT_S, COLUMN_X, 426, COLOR_MIST, ALIGN_LEFT, COLUMN_W, "Pairing another one replaces it.");
    const Hint hints[] = {{{BUTTON_CIRCLE}, 1, "Cancel", NULL}};
    UiFooter(hints, 1, NULL);
}

void ScreenStarting(const char *host, Action psAction, float hold) {
    char buf[40];
    UiWaves(WAVES_CONNECTING);
    Waiting(buf, sizeof(buf), "Starting the stream");
    HostPlate(host, buf, NULL, 0);
    if (hold > 0.0f) {
        UiHoldBar(hold, "Keep holding to cancel");
        return;
    }
    const Hint combos[] = {
            {{BUTTON_PS}, 1, psAction == ACTION_COMBO_SHIFT_TAB ? "Steam overlay"
                             : psAction == ACTION_NONE          ? "LiveArea"
                                                                : ActionName(psAction), NULL},
            {{BUTTON_L, BUTTON_R, BUTTON_SELECT}, 3, "Steam button", NULL},
            {{BUTTON_L, BUTTON_R, BUTTON_START}, 3, "Hold to quit", NULL},
    };
    for (int i = 0; i < 3; i++) {
        const int y = 362 + i * 42;
        UiButtons(combos[i].buttons, combos[i].count, PLATE_TEXT_X, y, COLOR_RAISE, COLOR_PAPER);
        UiText(TEXT_S, COLUMN_X + 240, y + 8, COLOR_MIST, ALIGN_LEFT, PLATE_RIGHT - COLUMN_X - 240, combos[i].label);
    }
    const Hint hints[] = {{{BUTTON_L, BUTTON_R, BUTTON_START}, 3, "to cancel", "Hold"}};
    UiFooter(hints, 1, NULL);
}

void ScreenDisconnecting(const char *host) {
    char buf[32];
    UiWaves(WAVES_STEADY);
    Waiting(buf, sizeof(buf), "Disconnecting");
    HostPlate(host, buf, NULL, 0);
}

void ScreenMessage(const MessageText *message, const char *detail, bool error, const Hint *hints, int hintCount) {
    UiWaves(error ? WAVES_LOST : WAVES_OFF);
    UiHeading(COLUMN_X, 196, COLOR_PAPER, COLUMN_W, message->title);
    const int y = UiTextLines(TEXT_M, COLUMN_X, 246, 38, COLOR_MIST, COLUMN_W, message->text);
    if (detail[0] != '\0') UiText(TEXT_S, COLUMN_X, y + 14, COLOR_MIST, ALIGN_LEFT, COLUMN_W, detail);
    UiFooter(hints, hintCount, NULL);
}

void ScreenPointer(float x, float y) {
    UiSprite(SPRITE_CURSOR, (int) x - 2, (int) y - 2, RGBA8(0xff, 0xff, 0xff, 0xff));
}

static unsigned Cap(unsigned value) {
    return value > 999 ? 999 : value;
}

void ScreenStats(const VideoStats *stats, int targetFps) {
    /* Every field is as wide as its widest text, so that the numbers do not jump around */
    static const char *const Widest[] = {"1280\xc3\x97" "720", "60 fps", "88.8 Mbit/s", "888 errors", "888 skipped"};
    char text[5][32];
    snprintf(text[0], sizeof(text[0]), "%d\xc3\x97%d", stats->width, stats->height);
    snprintf(text[1], sizeof(text[1]), "%d fps", stats->fps);
    snprintf(text[2], sizeof(text[2]), "%d.%d Mbit/s", stats->kbps / 1000, stats->kbps % 1000 / 100);
    snprintf(text[3], sizeof(text[3]), "%u errors", Cap(stats->decodeErrors));
    snprintf(text[4], sizeof(text[4]), "%u skipped", Cap(stats->skipped));

    int total = 46;
    for (int i = 0; i < 5; i++) total += TextWidth(TEXT_S, Widest[i]) + 22;
    const bool low = stats->fps * 10 < targetFps * 9;
    UiPlate(12, 12, total - 12, 38, 10, UiFade(COLOR_INK, 0.86f));
    UiDisc(30, 31, 6, low ? COLOR_AMBER : COLOR_SKY);
    int x = 46;
    for (int i = 0; i < 5; i++) {
        UiText(TEXT_S, x, 39, low && i == 1 ? COLOR_AMBER : COLOR_PAPER, ALIGN_LEFT, 0, text[i]);
        x += TextWidth(TEXT_S, Widest[i]) + 22;
    }
}
