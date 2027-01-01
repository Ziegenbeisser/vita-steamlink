#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "log.h"
#include "video.h"

#define ENTER_FRAMES 10
#define ENTER_SLIDE 32
#define FOCUS_EASE 0.25f

#define FOOTER_LEFT 32
#define FOOTER_RIGHT 928

static vita2d_texture *Sheet, *ConsoleFront, *ConsoleRear;

static struct {
    uint32_t time;
    int enterFrame;
    /* The motion of the screen that is entering, and whether it applies to what is drawn now */
    bool moving;
    int offset;
    float opacity;
} Ui = {.enterFrame = ENTER_FRAMES, .moving = true, .opacity = 1.0f};

bool UiInit(void) {
    Sheet = vita2d_load_PNG_file("app0:ui/ui.png");
    ConsoleFront = vita2d_load_PNG_file("app0:ui/console_front.png");
    ConsoleRear = vita2d_load_PNG_file("app0:ui/console_rear.png");
    if (Sheet != NULL && ConsoleFront != NULL && ConsoleRear != NULL) return true;
    AppLog("UI: failed to load the pictures");
    return false;
}

void UiQuit(void) {
    if (Sheet != NULL) vita2d_free_texture(Sheet);
    if (ConsoleFront != NULL) vita2d_free_texture(ConsoleFront);
    if (ConsoleRear != NULL) vita2d_free_texture(ConsoleRear);
    Sheet = ConsoleFront = ConsoleRear = NULL;
}

void UiBeginFrame(uint64_t nowUs) {
    Ui.time = (uint32_t) (nowUs / 1000);
    if (Ui.enterFrame < ENTER_FRAMES) Ui.enterFrame++;
    const float left = 1.0f - (float) Ui.enterFrame / ENTER_FRAMES;
    const float rest = left * left * left;
    Ui.offset = (int) (rest * ENTER_SLIDE + 0.5f);
    Ui.opacity = 1.0f - rest;
    Ui.moving = true;
}

uint32_t UiTime(void) {
    return Ui.time;
}

void UiEnter(void) {
    Ui.enterFrame = 0;
}

bool UiSetMoving(bool moving) {
    const bool before = Ui.moving;
    Ui.moving = moving;
    return before;
}

void UiEase(float *value, float target) {
    *value += (target - *value) * FOCUS_EASE;
    if (fabsf(target - *value) < 0.01f) *value = target;
}

unsigned int UiFade(unsigned int color, float opacity) {
    if (opacity >= 1.0f) return color;
    if (opacity <= 0.0f) return color & 0x00ffffff;
    const unsigned int alpha = (unsigned int) ((float) (color >> 24) * opacity + 0.5f);
    return (color & 0x00ffffff) | (alpha << 24);
}

static unsigned int Shade(unsigned int color) {
    return Ui.moving ? UiFade(color, Ui.opacity) : color;
}

static int Offset(void) {
    return Ui.moving ? Ui.offset : 0;
}

void UiRect(float x, float y, float w, float h, unsigned int color) {
    vita2d_draw_rectangle(x + (float) Offset(), y, w, h, Shade(color));
}

static Sprite DiscSprite(int radius) {
    switch (radius) {
        case 6:
            return SPRITE_DISC6;
        case 10:
            return SPRITE_DISC10;
        case 11:
            return SPRITE_DISC11;
        case 14:
            return SPRITE_DISC14;
        case 15:
            return SPRITE_DISC15;
        default:
            return SPRITE_DISC20;
    }
}

static void DrawSheet(int sprite, int x, int y, int partX, int partY, int w, int h, unsigned int tint) {
    if (Sheet == NULL) return;
    vita2d_draw_texture_tint_part(Sheet, (float) (x + Offset()), (float) y, (float) (SpriteRects[sprite].x + partX),
                                  (float) (SpriteRects[sprite].y + partY), (float) w, (float) h, Shade(tint));
}

void UiSprite(Sprite sprite, int x, int y, unsigned int tint) {
    DrawSheet(sprite, x + SpriteRects[sprite].dx, y + SpriteRects[sprite].dy, 0, 0, SpriteRects[sprite].w,
              SpriteRects[sprite].h, tint);
}

void UiDisc(int x, int y, int radius, unsigned int color) {
    UiSprite(DiscSprite(radius), x - radius, y - radius, color);
}

void UiPlate(int x, int y, int w, int h, int radius, unsigned int color) {
    const int r = radius;
    const Sprite disc = DiscSprite(r);
    /* The parts must not overlap, or see-through plates would show the seams */
    UiRect((float) (x + r), (float) y, (float) (w - 2 * r), (float) h, color);
    if (h > 2 * r) {
        UiRect((float) x, (float) (y + r), (float) r, (float) (h - 2 * r), color);
        UiRect((float) (x + w - r), (float) (y + r), (float) r, (float) (h - 2 * r), color);
    }
    DrawSheet(disc, x, y, 0, 0, r, r, color);
    DrawSheet(disc, x + w - r, y, r, 0, r, r, color);
    DrawSheet(disc, x, y + h - r, 0, r, r, r, color);
    DrawSheet(disc, x + w - r, y + h - r, r, r, r, r, color);
}

void UiConsole(bool rear, int x, int y) {
    const vita2d_texture *texture = rear ? ConsoleRear : ConsoleFront;
    if (texture == NULL) return;
    vita2d_draw_texture_tint(texture, (float) (x + Offset()), (float) y, Shade(RGBA8(0xff, 0xff, 0xff, 0xff)));
}

int UiText(TextSize size, int x, int y, unsigned int color, TextAlign align, int max, const char *text) {
    char buf[256];
    int width = TextWidth(size, text);
    if (max > 0 && width > max) {
        size_t length = strlen(text);
        if (length > sizeof(buf) - 4) length = sizeof(buf) - 4;
        memcpy(buf, text, length);
        do {
            /* Drop a whole UTF-8 character, then any space before it */
            while (length > 0 && ((unsigned char) buf[--length] & 0xc0) == 0x80) {}
            while (length > 0 && buf[length - 1] == ' ') length--;
            strcpy(buf + length, "...");
            width = TextWidth(size, buf);
        } while (length > 0 && width > max);
        text = buf;
    }
    if (align == ALIGN_RIGHT) x -= width;
    if (align == ALIGN_CENTER) x -= width / 2;
    TextDraw(size, x + Offset(), y, Shade(color), text);
    return width;
}

void UiHeading(int x, int y, unsigned int color, int max, const char *text) {
    UiText(TextWidth(TEXT_L, text) <= max ? TEXT_L : TEXT_M, x, y, color, ALIGN_LEFT, max, text);
}

int UiTextLines(TextSize size, int x, int y, int lineHeight, unsigned int color, int max, const char *text) {
    char line[256];
    while (*text != '\0') {
        size_t fits = 0;
        for (size_t i = 0;; i++) {
            if (text[i] != ' ' && text[i] != '\0') continue;
            if (i >= sizeof(line)) break;
            memcpy(line, text, i);
            line[i] = '\0';
            if (fits > 0 && TextWidth(size, line) > max) break;
            fits = i;
            if (text[i] == '\0') break;
        }
        if (fits == 0) fits = strnlen(text, sizeof(line) - 1);
        memcpy(line, text, fits);
        line[fits] = '\0';
        UiText(size, x, y, color, ALIGN_LEFT, max, line);
        y += lineHeight;
        text += fits;
        while (*text == ' ') text++;
    }
    return y;
}

static const char *ButtonText(ButtonSymbol button) {
    switch (button) {
        case BUTTON_L:
            return "L";
        case BUTTON_R:
            return "R";
        case BUTTON_START:
            return "START";
        case BUTTON_SELECT:
            return "SELECT";
        case BUTTON_PS:
            return "PS";
        default:
            return NULL;
    }
}

static int ButtonWidth(ButtonSymbol button) {
    const char *text = ButtonText(button);
    if (text == NULL) return 28;
    const int width = TextWidth(TEXT_S, text) + 16;
    return width < 30 ? 30 : width;
}

static void DrawButton(ButtonSymbol button, int x, int y, unsigned int ground, unsigned int symbol) {
    const char *text = ButtonText(button);
    if (text != NULL) {
        const int width = ButtonWidth(button);
        UiPlate(x, y - 15, width, 30, 10, ground);
        UiText(TEXT_S, x + width / 2, y + 8, symbol, ALIGN_CENTER, 0, text);
    } else if (button <= BUTTON_TRIANGLE) {
        UiDisc(x + 14, y, 14, ground);
        UiSprite((Sprite) (SPRITE_SYM_CROSS + (button - BUTTON_CROSS)), x, y - 14, symbol);
    } else {
        UiSprite(SPRITE_DPAD, x - 2, y - 16, ground);
        if (button == BUTTON_SIDEWAYS) {
            UiSprite(SPRITE_DPAD_LEFT, x - 2, y - 16, symbol);
            UiSprite(SPRITE_DPAD_RIGHT, x - 2, y - 16, symbol);
        } else {
            UiSprite((Sprite) (SPRITE_DPAD_UP + (button - BUTTON_UP)), x - 2, y - 16, symbol);
        }
    }
}

static int ButtonsWidth(const ButtonSymbol *buttons, int count) {
    int width = (count - 1) * 6;
    for (int i = 0; i < count; i++) width += ButtonWidth(buttons[i]);
    return width;
}

int UiButtons(const ButtonSymbol *buttons, int count, int x, int y, unsigned int ground, unsigned int symbol) {
    for (int i = 0; i < count; i++) {
        DrawButton(buttons[i], x, y, ground, symbol);
        x += ButtonWidth(buttons[i]) + 6;
    }
    return ButtonsWidth(buttons, count);
}

void UiFooter(const Hint *hints, int count, const char *note) {
    const bool moving = UiSetMoving(false);
    int width = 0;
    for (int i = 0; i < count; i++) {
        width += ButtonsWidth(hints[i].buttons, hints[i].count) + 10 + TextWidth(TEXT_S, hints[i].label);
        if (hints[i].before != NULL) width += TextWidth(TEXT_S, hints[i].before) + 10;
    }
    /* Move the hints closer together when there are many */
    int gap = 30;
    if (count > 1 && width + gap * (count - 1) > FOOTER_RIGHT - FOOTER_LEFT) {
        gap = (FOOTER_RIGHT - FOOTER_LEFT - width) / (count - 1);
        if (gap < 12) gap = 12;
    }
    int x = FOOTER_LEFT;
    for (int i = 0; i < count; i++) {
        if (hints[i].before != NULL) x += UiText(TEXT_S, x, 519, COLOR_PAPER, ALIGN_LEFT, 0, hints[i].before) + 10;
        x += UiButtons(hints[i].buttons, hints[i].count, x, 511, COLOR_RAISE, COLOR_PAPER) + 10;
        x += UiText(TEXT_S, x, 519, COLOR_PAPER, ALIGN_LEFT, 0, hints[i].label) + gap;
    }
    if (note != NULL && TextWidth(TEXT_S, note) <= FOOTER_RIGHT - x) {
        UiText(TEXT_S, FOOTER_RIGHT, 519, COLOR_MIST, ALIGN_RIGHT, 0, note);
    }
    UiSetMoving(moving);
}

void UiWaves(WaveMode mode) {
    const bool moving = UiSetMoving(false);
    for (int i = 0; i < 3; i++) {
        const Sprite sprite = (Sprite) (SPRITE_WAVE1 + i);
        unsigned int color = COLOR_SKY;
        if (mode == WAVES_OFF || (mode == WAVES_LOST && i > 0)) {
            color = COLOR_RAISE;
        } else if (mode == WAVES_LOST) {
            color = COLOR_CORAL;
        } else if (mode != WAVES_STEADY) {
            /* Pulses that travel outwards, each wave a fifth of a period after the one before */
            const uint32_t period = mode == WAVES_CONNECTING ? 800 : 1600;
            const float phase = (float) (Ui.time % period) / (float) period - (float) i * 0.2f;
            UiSprite(sprite, WAVE_X, WAVE_Y, COLOR_RAISE);
            color = UiFade(color, 0.64f + 0.36f * cosf(2.0f * (float) M_PI * phase));
        }
        UiSprite(sprite, WAVE_X, WAVE_Y, color);
    }
    UiSprite(SPRITE_PAD, WAVE_X - 80, WAVE_Y - 37, RGBA8(0xff, 0xff, 0xff, 0xff));
    UiSetMoving(moving);
}

void UiHoldBar(float progress, const char *text) {
    UiPlate(320, 428, 320, 84, 20, UiFade(COLOR_INK, 0.92f));
    UiText(TEXT_S, SCREEN_WIDTH / 2, 464, COLOR_PAPER, ALIGN_CENTER, 300, text);
    UiPlate(344, 480, 272, 12, 6, COLOR_RAISE);
    int width = (int) (272.0f * progress);
    if (width < 12) width = 12;
    if (width > 272) width = 272;
    UiPlate(344, 480, width, 12, 6, COLOR_SKY);
}
