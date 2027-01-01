#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <vita2d.h>

#include "text.h"
#include "ui_sprites.h"

/* Building blocks shared by all screens. Positions are pixels on the 960x544 screen, text
 * positions are baselines. */

#define COLOR_GROUND RGBA8(0x21, 0x31, 0x4a, 0xff) /* every background, same as the icon */
#define COLOR_INK RGBA8(0x19, 0x29, 0x3a, 0xff)    /* text on paper, overlays */
#define COLOR_RAISE RGBA8(0x34, 0x49, 0x6b, 0xff)  /* button symbols, idle waves */
#define COLOR_MIST RGBA8(0xae, 0xbf, 0xd9, 0xff)   /* second-level text on ground */
#define COLOR_PAPER RGBA8(0xef, 0xf7, 0xf7, 0xff)  /* text, and the plate that marks the focus */
#define COLOR_SLATE RGBA8(0x43, 0x56, 0x6f, 0xff)  /* second-level text on paper */
#define COLOR_SKY RGBA8(0x63, 0xbd, 0xf7, 0xff)    /* waves, values, active group */
#define COLOR_CORAL RGBA8(0xff, 0x9b, 0x86, 0xff)  /* errors, rear fingers */
#define COLOR_AMBER RGBA8(0xff, 0xc9, 0x4d, 0xff)  /* selected zone, low frame rate */
#define COLOR_READY RGBA8(0x16, 0x77, 0xb8, 0xff)
#define COLOR_IN_GAME RGBA8(0xc9, 0x83, 0x00, 0xff)

/* The right column, where most content sits, and the point the waves start from */
#define COLUMN_X 376
#define COLUMN_W 552
#define WAVE_X 96
#define WAVE_Y 272

typedef enum TextAlign {
    ALIGN_LEFT,
    ALIGN_CENTER,
    ALIGN_RIGHT,
} TextAlign;

typedef enum ButtonSymbol {
    BUTTON_CROSS,
    BUTTON_CIRCLE,
    BUTTON_SQUARE,
    BUTTON_TRIANGLE,
    BUTTON_UP,
    BUTTON_RIGHT,
    BUTTON_DOWN,
    BUTTON_LEFT,
    BUTTON_SIDEWAYS, /* d-pad with left and right marked */
    BUTTON_L,
    BUTTON_R,
    BUTTON_START,
    BUTTON_SELECT,
    BUTTON_PS,
} ButtonSymbol;

/* One entry of the footer: [before] symbols label */
typedef struct Hint {
    ButtonSymbol buttons[3];
    int count;
    const char *label;
    const char *before;
} Hint;

typedef enum WaveMode {
    WAVES_OFF,
    WAVES_SEARCHING,
    WAVES_CONNECTING,
    WAVES_STEADY,
    WAVES_LOST,
} WaveMode;

/** Loads the pictures. Main thread, after vita2d_init and TextInit. */
bool UiInit(void);

void UiQuit(void);

/** Advances the animations. Call once per frame, before drawing. */
void UiBeginFrame(uint64_t nowUs);

/** Milliseconds for animations that run in a loop. */
uint32_t UiTime(void);

/** Lets the content of a new screen slide and fade in. */
void UiEnter(void);

/** Turns the entering motion off for parts that stay in place, and on again. Returns the old state. */
bool UiSetMoving(bool moving);

/** Moves `value` a step towards `target`; called once per frame it takes about 250 ms. */
void UiEase(float *value, float target);

/** The colour with its opacity multiplied by 0..1. */
unsigned int UiFade(unsigned int color, float opacity);

void UiRect(float x, float y, float w, float h, unsigned int color);

/** A rectangle with rounded corners. Radius and disc radius: 6, 10, 11, 14, 15 or 20. */
void UiPlate(int x, int y, int w, int h, int radius, unsigned int color);

void UiDisc(int x, int y, int radius, unsigned int color);

void UiSprite(Sprite sprite, int x, int y, unsigned int tint);

/** The console in the touch zone editor. */
void UiConsole(bool rear, int x, int y);

/**
 * Draws one line of text.
 * @param max Width to shorten the text to, 0 for no limit
 * @return width of what was drawn
 */
int UiText(TextSize size, int x, int y, unsigned int color, TextAlign align, int max, const char *text);

/** Draws a heading or name as large as it fits into `max`, and shortens it if it still does not. */
void UiHeading(int x, int y, unsigned int color, int max, const char *text);

/** Draws text broken into lines at spaces. Returns the baseline for the line after the last. */
int UiTextLines(TextSize size, int x, int y, int lineHeight, unsigned int color, int max, const char *text);

/** Draws button symbols in a row, centred on y. Returns the width. */
int UiButtons(const ButtonSymbol *buttons, int count, int x, int y, unsigned int ground, unsigned int symbol);

/** Button hints along the bottom, and optionally a note at the right if there is room. */
void UiFooter(const Hint *hints, int count, const char *note);

/** The gamepad and its waves on the left, which also show what the app is doing. */
void UiWaves(WaveMode mode);

/** The bar that fills while the quit combination is held. */
void UiHoldBar(float progress, const char *text);
