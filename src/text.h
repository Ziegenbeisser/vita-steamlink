#pragma once

#include <stdbool.h>

/*
 * Text in the Vita's built-in fonts, rendered by the system's vector font library.
 *
 * vita2d's own text functions keep one bitmap per character and stretch it to every other size,
 * which looks blurred or broken. Here every size gets its own glyphs, drawn 1:1.
 */
typedef enum TextSize {
    TEXT_S,  /* help, hints, addresses */
    TEXT_M,  /* rows, values, screen titles */
    TEXT_L,  /* the selected name, headings; bold */
    TEXT_XL, /* PIN digits only; bold */
    TEXT_SIZE_COUNT,
} TextSize;

/** Opens the system fonts. Main thread, after vita2d_init. */
bool TextInit(void);

void TextQuit(void);

/** Call once per frame before drawing starts. */
void TextBeginFrame(void);

/** Width in pixels of a UTF-8 string. */
int TextWidth(TextSize size, const char *text);

/** Draws one line of UTF-8 text. `x` is the left edge, `y` the baseline. */
void TextDraw(TextSize size, int x, int y, unsigned int color, const char *text);
