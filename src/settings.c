/*
 * Settings screens: stream options, button bindings, the action picker, and the touch zone editor.
 *
 * The zone editor shows a drawing of the console's front or back. Zones are
 * always drawn with the front touch screen, also for the rear pad, because a
 * finger you can see is far more precise; the rear page shows where fingers
 * currently rest on the rear pad so zones can be placed under them.
 */
#include "settings.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <psp2/touch.h>

#include "input.h"
#include "ui.h"
#include "video.h"

#define DIRECTIONS (SCE_CTRL_UP | SCE_CTRL_DOWN | SCE_CTRL_LEFT | SCE_CTRL_RIGHT)
/* A held direction starts repeating after this many frames, then every few frames */
#define REPEAT_DELAY_FRAMES 24
#define REPEAT_INTERVAL_FRAMES 5
/* Zones smaller than this fraction of the panel are treated as an accidental tap */
#define ZONE_MIN_SIZE 0.05f
#define NOTICE_FRAMES 120

#define ROW_STEP 60
#define ROW_FOCUS_EXTRA 40

typedef enum Page {
    PAGE_MAIN,
    PAGE_BUTTONS,
    PAGE_PICKER,
    PAGE_ZONES,
} Page;

typedef enum RowId {
    ROW_RESOLUTION,
    ROW_BITRATE,
    ROW_FRAMERATE,
    ROW_STATS,
    ROW_AUDIO,
    ROW_AUDIO_BUFFER,
    ROW_BUTTONS,
    ROW_FRONT_ZONES,
    ROW_REAR_ZONES,
    ROW_FRONT_MOUSE,
    ROW_RESET,
} RowId;

/* Rows first..first+count-1 */
static const struct {
    const char *name;
    int first, count;
} Sections[] = {
        {"Picture", ROW_RESOLUTION, 4},
        {"Sound", ROW_AUDIO, 2},
        {"Controls", ROW_BUTTONS, 5},
};
#define SECTION_COUNT 3
#define SECTION_ROWS_MAX 5

typedef struct Rect {
    float x, y, w, h;
} Rect;

/* Where the touch panel sits inside the console drawing, in screen pixels */
#define CONSOLE_Y 56
static const Rect FrontPanel = {233, 94, 494, 285};
static const Rect RearPanel = {233, 157, 494, 202};

/* The bindings page: two columns of buttons */
#define BINDING_ROWS_MAX 7
static const struct {
    int count;
    BindButton buttons[BINDING_ROWS_MAX];
} BindingColumns[2] = {
        {7, {BIND_CROSS, BIND_CIRCLE, BIND_SQUARE, BIND_TRIANGLE, BIND_L, BIND_R, BIND_PS}},
        {6, {BIND_UP, BIND_DOWN, BIND_LEFT, BIND_RIGHT, BIND_START, BIND_SELECT}},
};

static const ButtonSymbol BindSymbols[BIND_BUTTON_COUNT] = {
        [BIND_CROSS] = BUTTON_CROSS,
        [BIND_CIRCLE] = BUTTON_CIRCLE,
        [BIND_SQUARE] = BUTTON_SQUARE,
        [BIND_TRIANGLE] = BUTTON_TRIANGLE,
        [BIND_L] = BUTTON_L,
        [BIND_R] = BUTTON_R,
        [BIND_UP] = BUTTON_UP,
        [BIND_DOWN] = BUTTON_DOWN,
        [BIND_LEFT] = BUTTON_LEFT,
        [BIND_RIGHT] = BUTTON_RIGHT,
        [BIND_START] = BUTTON_START,
        [BIND_SELECT] = BUTTON_SELECT,
        [BIND_PS] = BUTTON_PS,
};

static AppConfig *Config;
static Page CurrentPage;
static int RepeatFrames;

static struct {
    int section, row;
    /* Follow section and row while the focus moves */
    float sectionPosition, rowPosition;
    bool confirmReset;
} Main;

static struct {
    int column, row;
} Bindings;

static struct {
    Page from;
    Action *target;
    /* The button being bound, or -1 for a touch zone */
    int button;
    int group, cell;
} Picker;

static struct {
    int port;
    int selected;
    bool touching;
    bool creating;
    bool moving;
    float anchorX, anchorY;
    const char *notice;
    int noticeFrames;
} Zones;

static void ShowPage(Page page) {
    CurrentPage = page;
    UiEnter();
}

void SettingsOpen(AppConfig *config) {
    Config = config;
    RepeatFrames = 0;
    memset(&Main, 0, sizeof(Main));
    memset(&Bindings, 0, sizeof(Bindings));
    ShowPage(PAGE_MAIN);
}

static float Clamp(float value, float low, float high) {
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

static int Wrap(int value, int count) {
    value %= count;
    return value < 0 ? value + count : value;
}

/* Adds repeats of a held d-pad direction to the buttons pressed this frame */
static uint32_t WithRepeat(const SceCtrlData *pad, uint32_t pressed) {
    const uint32_t held = pad->buttons & DIRECTIONS;
    if (held == 0 || (held & (held - 1)) != 0 || (pressed & held)) {
        RepeatFrames = 0;
        return pressed;
    }
    RepeatFrames++;
    if (RepeatFrames >= REPEAT_DELAY_FRAMES && (RepeatFrames - REPEAT_DELAY_FRAMES) % REPEAT_INTERVAL_FRAMES == 0) {
        pressed |= held;
    }
    return pressed;
}

static int Horizontal(uint32_t pressed) {
    return ((pressed & SCE_CTRL_RIGHT) ? 1 : 0) - ((pressed & SCE_CTRL_LEFT) ? 1 : 0);
}

static int Vertical(uint32_t pressed) {
    return ((pressed & SCE_CTRL_DOWN) ? 1 : 0) - ((pressed & SCE_CTRL_UP) ? 1 : 0);
}

/* Action picker */

static void OpenPicker(Action *target, int button) {
    const int index = ActionIndex(*target);
    Picker.from = CurrentPage;
    Picker.target = target;
    Picker.button = button;
    Picker.group = 0;
    Picker.cell = 0;
    for (int i = 0; i < ACTION_GROUP_COUNT && *target != ACTION_NONE; i++) {
        if (index >= ActionGroups[i].first && index < ActionGroups[i].first + ActionGroups[i].count) {
            Picker.group = i;
            Picker.cell = index - ActionGroups[i].first;
        }
    }
    ShowPage(PAGE_PICKER);
}

static void UpdatePicker(uint32_t pressed) {
    const ActionGroup *group = &ActionGroups[Picker.group];
    if (pressed & (SCE_CTRL_CROSS | SCE_CTRL_SQUARE | SCE_CTRL_CIRCLE)) {
        if (pressed & SCE_CTRL_CROSS) {
            *Picker.target = ActionAt(group->first + Picker.cell);
        } else if (pressed & SCE_CTRL_SQUARE) {
            *Picker.target = ACTION_NONE;
        }
        ShowPage(Picker.from);
        return;
    }
    if (pressed & (SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER)) {
        Picker.group = Wrap(Picker.group + ((pressed & SCE_CTRL_RTRIGGER) ? 1 : -1), ACTION_GROUP_COUNT);
        Picker.cell = 0;
        return;
    }
    const int next = Picker.cell + Horizontal(pressed) + Vertical(pressed) * group->columns;
    if (next >= 0 && next < group->count) Picker.cell = next;
}

static const char *PickerNote(Action action) {
    switch (action) {
        case ACTION_COMBO_SHIFT_TAB:
            return "Shift+Tab opens the Steam overlay.";
        case ACTION_COMBO(2):
            return "Alt+Enter switches many games to full screen.";
        case ACTION_COMBO(3):
            return "Alt+F4 closes the window on the computer.";
        case ACTION_PAD(5):
            return "Guide is the Steam button on a gamepad.";
        case ACTION_NONE:
            return "Does nothing in a stream.";
        default:
            return "The bar marks the current choice.";
    }
}

static void DrawPicker(void) {
    static const ButtonSymbol Left = BUTTON_L, Right = BUTTON_R;
    int x = 32 + UiText(TEXT_M, 32, 46, COLOR_PAPER, ALIGN_LEFT, 0,
                        Picker.button >= 0 ? "This button sends" : "Touching the zone sends");
    if (Picker.button >= 0) UiButtons(&BindSymbols[Picker.button], 1, x + 14, 37, COLOR_RAISE, COLOR_PAPER);

    /* The group names share the width that is left between L and R */
    int names = 0;
    for (int i = 0; i < ACTION_GROUP_COUNT; i++) names += TextWidth(TEXT_S, ActionGroups[i].name);
    int gap = (896 - 2 * 30 - names) / (ACTION_GROUP_COUNT + 1);
    if (gap > 34) gap = 34;
    x = 32 + UiButtons(&Left, 1, 32, 100, COLOR_RAISE, COLOR_PAPER) + gap - 4;
    for (int i = 0; i < ACTION_GROUP_COUNT; i++) {
        const bool selected = i == Picker.group;
        const int width = TextWidth(TEXT_S, ActionGroups[i].name);
        if (selected) UiPlate(x - 14, 80, width + 28, 40, 20, COLOR_SKY);
        UiText(TEXT_S, x, 108, selected ? COLOR_INK : COLOR_MIST, ALIGN_LEFT, 0, ActionGroups[i].name);
        x += width + gap;
    }
    UiButtons(&Right, 1, x - 4, 100, COLOR_RAISE, COLOR_PAPER);

    const ActionGroup *group = &ActionGroups[Picker.group];
    const int width = (896 - 8 * (group->columns - 1)) / group->columns;
    for (int i = 0; i < group->count; i++) {
        const int cellX = 32 + i % group->columns * (width + 8), cellY = 144 + i / group->columns * 72;
        const bool selected = i == Picker.cell;
        UiPlate(cellX, cellY, width, 64, 14, selected ? COLOR_PAPER : UiFade(COLOR_RAISE, 0.62f));
        UiText(TEXT_M, cellX + width / 2, cellY + 42, selected ? COLOR_INK : COLOR_PAPER, ALIGN_CENTER, width - 12,
               ActionLabel(group->first + i));
        if (ActionAt(group->first + i) == *Picker.target) {
            UiRect((float) (cellX + width / 2 - 16), (float) (cellY + 53), 32, 5, selected ? COLOR_INK : COLOR_SKY);
        }
    }
    UiText(TEXT_S, 32, 466, COLOR_MIST, ALIGN_LEFT, 896, PickerNote(ActionAt(group->first + Picker.cell)));

    const Hint hints[] = {{{BUTTON_CROSS}, 1, "Choose", NULL},
                          {{BUTTON_L, BUTTON_R}, 2, "Group", NULL},
                          {{BUTTON_SQUARE}, 1, "Nothing", NULL},
                          {{BUTTON_CIRCLE}, 1, "Cancel", NULL}};
    UiFooter(hints, 4, NULL);
}

/* Main page */

static void OpenZones(int port) {
    memset(&Zones, 0, sizeof(Zones));
    Zones.port = port;
    Zones.selected = -1;
    /* Don't treat the finger that may still be on the screen as a new gesture */
    Zones.touching = true;
    ShowPage(PAGE_ZONES);
}

static uint8_t Cycle(uint8_t value, int step, int count) {
    return (uint8_t) Wrap((int) value + step, count);
}

static void ChangeRow(RowId row, int step) {
    switch (row) {
        case ROW_RESOLUTION:
            Config->resolution = Cycle(Config->resolution, step, CONFIG_RESOLUTION_COUNT);
            break;
        case ROW_BITRATE:
            Config->bitrate = Cycle(Config->bitrate, step, CONFIG_BITRATE_COUNT);
            break;
        case ROW_FRAMERATE:
            Config->framerate = Cycle(Config->framerate, step, CONFIG_FRAMERATE_COUNT);
            break;
        case ROW_STATS:
            Config->showStats = !Config->showStats;
            break;
        case ROW_AUDIO:
            Config->audioEnabled = !Config->audioEnabled;
            break;
        case ROW_AUDIO_BUFFER:
            Config->audioBuffer = Cycle(Config->audioBuffer, step, CONFIG_AUDIO_BUFFER_COUNT);
            break;
        case ROW_FRONT_MOUSE:
            Config->frontMouse = !Config->frontMouse;
            break;
        default:
            break;
    }
}

/* Whether a row leads somewhere instead of having a value to step through */
static bool RowOpens(RowId row) {
    return row == ROW_BUTTONS || row == ROW_FRONT_ZONES || row == ROW_REAR_ZONES || row == ROW_RESET;
}

static void OpenRow(RowId row) {
    switch (row) {
        case ROW_BUTTONS:
            ShowPage(PAGE_BUTTONS);
            break;
        case ROW_FRONT_ZONES:
            OpenZones(SCE_TOUCH_PORT_FRONT);
            break;
        case ROW_REAR_ZONES:
            OpenZones(SCE_TOUCH_PORT_BACK);
            break;
        case ROW_RESET:
            Main.confirmReset = true;
            break;
        default:
            break;
    }
}

static bool UpdateMain(uint32_t pressed) {
    if (Main.confirmReset) {
        if (pressed & SCE_CTRL_CIRCLE) {
            Main.confirmReset = false;
        } else if (pressed & SCE_CTRL_CROSS) {
            ConfigResetControls(Config);
            Main.confirmReset = false;
        }
        return true;
    }
    if (pressed & SCE_CTRL_CIRCLE) {
        ConfigSave(Config);
        return false;
    }
    if (pressed & (SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER)) {
        Main.section = Wrap(Main.section + ((pressed & SCE_CTRL_RTRIGGER) ? 1 : -1), SECTION_COUNT);
        Main.row = 0;
        Main.rowPosition = 0.0f;
        UiEnter();
        return true;
    }
    const int row = Main.row + Vertical(pressed);
    if (row >= 0 && row < Sections[Main.section].count) Main.row = row;

    const RowId id = (RowId) (Sections[Main.section].first + Main.row);
    const int step = Horizontal(pressed);
    if (RowOpens(id)) {
        if (pressed & SCE_CTRL_CROSS) OpenRow(id);
    } else if (step != 0 || (pressed & SCE_CTRL_CROSS)) {
        /* Cross acts like "next value" on value rows */
        ChangeRow(id, step != 0 ? step : 1);
    }
    return true;
}

static void ZoneCountText(const TouchZone *zones, char *value, size_t size) {
    int count = 0;
    for (int i = 0; i < TOUCH_ZONE_COUNT; i++) {
        if (zones[i].used) count++;
    }
    if (count == 0) {
        snprintf(value, size, "None");
    } else {
        snprintf(value, size, "%d %s", count, count == 1 ? "zone" : "zones");
    }
}

static void RowText(RowId row, const char **label, const char **help, char *value, size_t size) {
    value[0] = '\0';
    switch (row) {
        case ROW_RESOLUTION:
            *label = "Resolution";
            *help = Config->resolution == 0 ? "The Vita's own screen size." : "Scaled down to fit. Needs stronger Wi-Fi.";
            snprintf(value, size, "%d\xc3\x97%d", ConfigResolutions[Config->resolution].width,
                     ConfigResolutions[Config->resolution].height);
            break;
        case ROW_BITRATE:
            *label = "Bitrate";
            *help = "Lower it if the picture stutters.";
            snprintf(value, size, "%d Mbit/s", ConfigBitratesKbps[Config->bitrate] / 1000);
            break;
        case ROW_FRAMERATE:
            *label = "Frame rate";
            *help = "Try 30 if 60 does not hold steady.";
            snprintf(value, size, "%d fps", ConfigFramerates[Config->framerate]);
            break;
        case ROW_STATS:
            *label = "Statistics overlay";
            *help = "Shows frame rate, bitrate and errors.";
            snprintf(value, size, "%s", Config->showStats ? "On" : "Off");
            break;
        case ROW_AUDIO:
            *label = "Audio";
            *help = "Streams the computer's sound to the Vita.";
            snprintf(value, size, "%s", Config->audioEnabled ? "On" : "Off");
            break;
        case ROW_AUDIO_BUFFER:
            *label = "Audio buffer";
            *help = "More survives weak Wi-Fi but delays sound.";
            snprintf(value, size, "%d ms", ConfigAudioBuffersMs[Config->audioBuffer]);
            break;
        case ROW_BUTTONS:
            *label = "Button bindings";
            *help = "What each Vita button does in a stream.";
            break;
        case ROW_FRONT_ZONES:
            *label = "Front touch zones";
            *help = "Draw up to 8 buttons on the front screen.";
            ZoneCountText(Config->frontZones, value, size);
            break;
        case ROW_REAR_ZONES:
            *label = "Rear touch zones";
            *help = "Draw up to 8 buttons on the rear pad.";
            ZoneCountText(Config->rearZones, value, size);
            break;
        case ROW_FRONT_MOUSE:
            *label = "Outside front zones";
            *help = "What touching the rest of the screen does.";
            snprintf(value, size, "%s", Config->frontMouse ? "Mouse" : "Nothing");
            break;
        case ROW_RESET:
            *label = "Reset controls";
            *help = "Buttons and zones go back to default.";
            break;
    }
}

static void DrawSections(void) {
    const bool moving = UiSetMoving(false);
    UiText(TEXT_M, 32, 46, COLOR_PAPER, ALIGN_LEFT, 0, "Settings");
    UiSprite(SPRITE_DIAL, -120, WAVE_Y, COLOR_RAISE);
    UiDisc(320, WAVE_Y, 10, COLOR_SKY);
    for (int i = 0; i < SECTION_COUNT; i++) {
        const float distance = (float) i - Main.sectionPosition;
        const bool selected = fabsf(distance) < 0.5f;
        const int y = WAVE_Y + (int) lroundf(72.0f * distance);
        UiText(selected ? TEXT_L : TEXT_M, 32, y + (selected ? 13 : 10), selected ? COLOR_PAPER : COLOR_MIST, ALIGN_LEFT,
               260, Sections[i].name);
    }
    UiSetMoving(moving);
}

static void DrawResetDialog(void) {
    static const ButtonSymbol Cross = BUTTON_CROSS, Circle = BUTTON_CIRCLE;
    UiRect(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, UiFade(COLOR_INK, 0.78f));
    UiPlate(200, 152, 560, 240, 20, COLOR_PAPER);
    UiHeading(236, 214, COLOR_INK, 488, "Reset all controls?");
    UiTextLines(TEXT_S, 236, 250, 29, COLOR_SLATE, 488,
                "Every button binding and touch zone goes back to its default. Picture and sound stay as they are.");
    int x = 236 + UiButtons(&Cross, 1, 236, 358, COLOR_INK, COLOR_PAPER) + 10;
    x += UiText(TEXT_S, x, 366, COLOR_INK, ALIGN_LEFT, 0, "Reset") + 32;
    x += UiButtons(&Circle, 1, x, 358, COLOR_INK, COLOR_PAPER) + 10;
    UiText(TEXT_S, x, 366, COLOR_INK, ALIGN_LEFT, 0, "Keep mine");
}

static void DrawMain(void) {
    UiEase(&Main.sectionPosition, (float) Main.section);
    UiEase(&Main.rowPosition, (float) Main.row);
    DrawSections();

    const int first = Sections[Main.section].first, count = Sections[Main.section].count;
    const int top = WAVE_Y - (count * ROW_STEP + ROW_FOCUS_EXTRA) / 2;
    float y = (float) top, rows[SECTION_ROWS_MAX + 1];
    for (int i = 0; i < count; i++) {
        rows[i] = y;
        y += ROW_STEP + ROW_FOCUS_EXTRA * Clamp(1.0f - fabsf((float) i - Main.rowPosition), 0.0f, 1.0f);
    }
    rows[count] = y;
    const int above = (int) Main.rowPosition;
    const float plate = rows[above] + (rows[above + 1] - rows[above]) * (Main.rowPosition - (float) above);
    UiPlate(COLUMN_X, (int) (plate + 0.5f), COLUMN_W, 96, 20, COLOR_PAPER);

    const int focus = (int) (Main.rowPosition + 0.5f);
    for (int i = 0; i < count; i++) {
        const RowId row = (RowId) (first + i);
        const bool focused = i == focus;
        const char *label = "", *help = "";
        char value[32];
        RowText(row, &label, &help, value, sizeof(value));
        const int baseline = (int) (rows[i] + 0.5f) + 40;
        const unsigned int ink = focused ? COLOR_INK : COLOR_PAPER;
        int right = 900;
        if (RowOpens(row) ? row != ROW_RESET : focused) {
            UiSprite(SPRITE_ARROW_RIGHT, 888, baseline - 19, focused ? COLOR_INK : COLOR_MIST);
            right = 874;
        }
        const int width = UiText(TEXT_M, right, baseline, focused ? COLOR_INK : COLOR_SKY, ALIGN_RIGHT, 0, value);
        if (focused && !RowOpens(row)) UiSprite(SPRITE_ARROW_LEFT, right - width - 26, baseline - 19, COLOR_INK);
        UiText(TEXT_M, COLUMN_X + 28, baseline, ink, ALIGN_LEFT, right - width - 36 - COLUMN_X - 28, label);
        if (focused) UiText(TEXT_S, COLUMN_X + 28, baseline + 36, COLOR_SLATE, ALIGN_LEFT, COLUMN_W - 56, help);
    }

    const RowId current = (RowId) (first + Main.row);
    const Hint hints[] = {{{RowOpens(current) ? BUTTON_CROSS : BUTTON_SIDEWAYS}, 1,
                           current == ROW_RESET ? "Reset" : RowOpens(current) ? "Open" : "Change", NULL},
                          {{BUTTON_L, BUTTON_R}, 2, "Section", NULL},
                          {{BUTTON_CIRCLE}, 1, "Save and back", NULL}};
    UiFooter(hints, 3, NULL);
    if (Main.confirmReset) DrawResetDialog();
}

/* Button bindings page */

static Action *Binding(int button) {
    return button == BIND_PS ? &Config->psButton : &Config->buttons[button];
}

static void UpdateButtons(uint32_t pressed) {
    if (pressed & SCE_CTRL_CIRCLE) {
        ShowPage(PAGE_MAIN);
        return;
    }
    const int column = Bindings.column + Horizontal(pressed);
    if (column >= 0 && column < 2) Bindings.column = column;
    const int count = BindingColumns[Bindings.column].count;
    const int row = Bindings.row + Vertical(pressed);
    if (row >= 0 && row < count) Bindings.row = row;
    if (Bindings.row >= count) Bindings.row = count - 1;

    const int button = BindingColumns[Bindings.column].buttons[Bindings.row];
    if (pressed & SCE_CTRL_SQUARE) {
        *Binding(button) = ACTION_NONE;
    } else if (pressed & SCE_CTRL_CROSS) {
        OpenPicker(Binding(button), button);
    }
}

static void DrawButtons(void) {
    const int title = UiText(TEXT_M, 32, 46, COLOR_PAPER, ALIGN_LEFT, 0, "Button bindings");
    UiText(TEXT_S, 928, 44, COLOR_MIST, ALIGN_RIGHT, 896 - title - 30, "Sticks stay sticks. Hold PS for the LiveArea");
    for (int column = 0; column < 2; column++) {
        for (int row = 0; row < BindingColumns[column].count; row++) {
            const BindButton button = BindingColumns[column].buttons[row];
            const Action action = *Binding(button);
            const int x = 32 + column * 456, y = 76 + row * 58;
            const bool selected = column == Bindings.column && row == Bindings.row;
            if (selected) {
                UiPlate(x, y, 440, 52, 14, COLOR_PAPER);
            } else {
                UiRect((float) (x + 16), (float) (y + 54), 408, 2, COLOR_RAISE);
            }
            const int symbol = UiButtons(&BindSymbols[button], 1, x + 16, y + 26, selected ? COLOR_INK : COLOR_RAISE,
                                         COLOR_PAPER);
            const int value = UiText(TEXT_M, x + 424, y + 36,
                                     selected                ? COLOR_INK
                                     : action == ACTION_NONE ? COLOR_MIST
                                                             : COLOR_PAPER,
                                     ALIGN_RIGHT, 0, ActionName(action));
            UiText(TEXT_S, x + 30 + symbol, y + 34, selected ? COLOR_SLATE : COLOR_MIST, ALIGN_LEFT,
                   380 - symbol - value, BindButtonName(button));
        }
    }
    const Hint combos[] = {{{BUTTON_L, BUTTON_R, BUTTON_START}, 3, "quits the stream", NULL},
                           {{BUTTON_L, BUTTON_R, BUTTON_SELECT}, 3, "is the Steam button", NULL}};
    /* Both explanations start behind the wider combination */
    int widest = 0;
    for (int i = 0; i < 2; i++) {
        const int width = UiButtons(combos[i].buttons, 3, 504, 440 + i * 35, COLOR_RAISE, COLOR_PAPER);
        if (width > widest) widest = width;
    }
    for (int i = 0; i < 2; i++) {
        UiText(TEXT_S, 504 + widest + 14, 448 + i * 35, COLOR_MIST, ALIGN_LEFT, 928 - 518 - widest, combos[i].label);
    }
    const Hint hints[] = {{{BUTTON_CROSS}, 1, "Change", NULL},
                          {{BUTTON_SQUARE}, 1, "Clear", NULL},
                          {{BUTTON_CIRCLE}, 1, "Back", NULL}};
    UiFooter(hints, 3, NULL);
}

/* Touch zone editor */

static TouchZone *ZoneList(void) {
    return Zones.port == SCE_TOUCH_PORT_FRONT ? Config->frontZones : Config->rearZones;
}

static const Rect *ZonePanel(void) {
    return Zones.port == SCE_TOUCH_PORT_FRONT ? &FrontPanel : &RearPanel;
}

static void ZoneNotice(const char *text) {
    Zones.notice = text;
    Zones.noticeFrames = NOTICE_FRAMES;
}

static void ZoneTouchBegin(float x, float y) {
    TouchZone *zones = ZoneList();
    if (x < 0.0f || x > 1.0f || y < 0.0f || y > 1.0f) {
        return;
    }
    /* Overlapping zones: keep hold of the selected one if it is under the finger */
    int hit = -1;
    if (Zones.selected >= 0) {
        const TouchZone *zone = &zones[Zones.selected];
        if (zone->used && x >= zone->x && x <= zone->x + zone->w && y >= zone->y && y <= zone->y + zone->h) {
            hit = Zones.selected;
        }
    }
    if (hit < 0) hit = InputFindZone(zones, x, y);
    if (hit >= 0) {
        Zones.selected = hit;
        Zones.moving = true;
        Zones.anchorX = x - zones[hit].x;
        Zones.anchorY = y - zones[hit].y;
        return;
    }
    for (int i = 0; i < TOUCH_ZONE_COUNT; i++) {
        if (zones[i].used) continue;
        memset(&zones[i], 0, sizeof(TouchZone));
        zones[i].used = 1;
        zones[i].x = x;
        zones[i].y = y;
        zones[i].action = ACTION_NONE;
        Zones.selected = i;
        Zones.creating = true;
        Zones.anchorX = x;
        Zones.anchorY = y;
        return;
    }
    ZoneNotice("All 8 zones are used. Delete one first.");
}

static void ZoneTouchMove(float x, float y) {
    if (Zones.selected < 0) return;
    TouchZone *zone = &ZoneList()[Zones.selected];
    if (Zones.creating) {
        x = Clamp(x, 0.0f, 1.0f);
        y = Clamp(y, 0.0f, 1.0f);
        zone->x = x < Zones.anchorX ? x : Zones.anchorX;
        zone->y = y < Zones.anchorY ? y : Zones.anchorY;
        zone->w = x < Zones.anchorX ? Zones.anchorX - x : x - Zones.anchorX;
        zone->h = y < Zones.anchorY ? Zones.anchorY - y : y - Zones.anchorY;
    } else if (Zones.moving) {
        zone->x = Clamp(x - Zones.anchorX, 0.0f, 1.0f - zone->w);
        zone->y = Clamp(y - Zones.anchorY, 0.0f, 1.0f - zone->h);
    }
}

static void ZoneTouchEnd(void) {
    if (Zones.creating && Zones.selected >= 0) {
        TouchZone *zone = &ZoneList()[Zones.selected];
        if (zone->w < ZONE_MIN_SIZE || zone->h < ZONE_MIN_SIZE) {
            zone->used = 0;
            Zones.selected = -1;
        } else {
            ZoneNotice("Zone created. Press Cross to choose what it sends.");
        }
    }
    Zones.creating = false;
    Zones.moving = false;
}

static void UpdateZones(uint32_t pressed) {
    TouchZone *zones = ZoneList();
    const Rect *panel = ZonePanel();
    if (Zones.noticeFrames > 0) Zones.noticeFrames--;

    TouchPoint point;
    const bool touching = InputReadTouches(SCE_TOUCH_PORT_FRONT, &point, 1) > 0;
    if (touching) {
        const float x = (point.x * SCREEN_WIDTH - panel->x) / panel->w;
        const float y = (point.y * SCREEN_HEIGHT - panel->y) / panel->h;
        if (!Zones.touching) {
            ZoneTouchBegin(x, y);
        } else {
            ZoneTouchMove(x, y);
        }
    } else if (Zones.touching) {
        ZoneTouchEnd();
    }
    Zones.touching = touching;
    if (Zones.creating || Zones.moving) {
        return;
    }

    if (pressed & SCE_CTRL_CIRCLE) {
        ShowPage(PAGE_MAIN);
        return;
    }
    if (pressed & SCE_CTRL_TRIANGLE) {
        /* Select the next zone, for zones too small or too covered to tap */
        for (int i = 1; i <= TOUCH_ZONE_COUNT; i++) {
            int index = Wrap(Zones.selected + i, TOUCH_ZONE_COUNT);
            if (zones[index].used) {
                Zones.selected = index;
                break;
            }
        }
    }
    if (Zones.selected < 0 || !zones[Zones.selected].used) return;
    TouchZone *zone = &zones[Zones.selected];
    if (pressed & SCE_CTRL_SQUARE) {
        zone->used = 0;
        Zones.selected = -1;
    } else if (pressed & SCE_CTRL_CROSS) {
        /* A finger that is down when the picker closes must not start a zone */
        Zones.touching = true;
        Zones.noticeFrames = 0;
        OpenPicker(&zone->action, -1);
    } else if (Horizontal(pressed) != 0) {
        zone->action = ActionAt(Wrap(ActionIndex(zone->action) + Horizontal(pressed), ActionCount()));
    }
}

static void DrawZone(const TouchZone *zone, bool selected) {
    const Rect *panel = ZonePanel();
    const int x = (int) (panel->x + zone->x * panel->w), y = (int) (panel->y + zone->y * panel->h);
    const int w = (int) (zone->w * panel->w), h = (int) (zone->h * panel->h);
    if (w <= 4 || h <= 4) return;
    UiRect((float) (x + 2), (float) (y + 2), (float) (w - 4), (float) (h - 4),
           selected ? COLOR_AMBER : UiFade(COLOR_SKY, 0.38f));
    if (w <= 56 || h <= 34) return;
    const char *name = ActionName(zone->action);
    const TextSize size = h > 44 && TextWidth(TEXT_M, name) < w - 24 ? TEXT_M : TEXT_S;
    UiText(size, x + w / 2, y + h / 2 + 9, selected ? COLOR_INK : COLOR_PAPER, ALIGN_CENTER, w - 8, name);
}

static void DrawZones(void) {
    const TouchZone *zones = ZoneList();
    const Rect *panel = ZonePanel();
    const bool front = Zones.port == SCE_TOUCH_PORT_FRONT;
    const bool selected = Zones.selected >= 0 && zones[Zones.selected].used;
    char buf[96];
    int count = 0, number = 0;
    for (int i = 0; i < TOUCH_ZONE_COUNT; i++) {
        if (!zones[i].used) continue;
        count++;
        if (i == Zones.selected) number = count;
    }

    const int title = UiText(TEXT_M, 32, 42, COLOR_PAPER, ALIGN_LEFT, 0, front ? "Front touch zones" : "Rear touch zones");
    snprintf(buf, sizeof(buf), "%d of %d used", count, TOUCH_ZONE_COUNT);
    UiText(TEXT_S, 928, 40, COLOR_MIST, ALIGN_RIGHT, 896 - title - 30,
           front ? buf : "Seen from the front: left is your left hand");
    UiConsole(!front, 0, CONSOLE_Y);

    /* The selected zone last, so that it is never covered */
    for (int i = 0; i < TOUCH_ZONE_COUNT; i++) {
        if (zones[i].used && i != Zones.selected) DrawZone(&zones[i], false);
    }
    if (selected) DrawZone(&zones[Zones.selected], true);

    if (!front) {
        /* Live fingers on the rear pad, to see where they naturally rest */
        TouchPoint points[SCE_TOUCH_MAX_REPORT];
        const int fingers = InputReadTouches(SCE_TOUCH_PORT_BACK, points, SCE_TOUCH_MAX_REPORT);
        for (int i = 0; i < fingers; i++) {
            const int x = (int) (panel->x + points[i].x * panel->w), y = (int) (panel->y + points[i].y * panel->h);
            UiDisc(x, y, 15, COLOR_INK);
            UiDisc(x, y, 11, COLOR_CORAL);
        }
    }

    const char *message;
    if (Zones.noticeFrames > 0) {
        message = Zones.notice;
    } else if (selected) {
        snprintf(buf, sizeof(buf), "Zone %d of %d sends %s", number, count, ActionName(zones[Zones.selected].action));
        message = buf;
    } else if (count >= TOUCH_ZONE_COUNT) {
        message = "All 8 zones are used. Delete one to draw another.";
    } else if (front) {
        message = "Drag on the picture to draw a zone, tap one to select it.";
    } else {
        message = "Draw on this picture. The dots are your fingers on the rear pad.";
    }
    UiText(TEXT_S, 32, 474, selected ? COLOR_AMBER : COLOR_PAPER, ALIGN_LEFT, 896, message);

    if (selected) {
        const Hint hints[] = {{{BUTTON_CROSS}, 1, "Choose", NULL},
                              {{BUTTON_SIDEWAYS}, 1, "Step", NULL},
                              {{BUTTON_TRIANGLE}, 1, "Next", NULL},
                              {{BUTTON_SQUARE}, 1, "Delete", NULL},
                              {{BUTTON_CIRCLE}, 1, "Back", NULL}};
        UiFooter(hints, 5, NULL);
    } else {
        const Hint hints[] = {{{BUTTON_TRIANGLE}, 1, "Select", NULL}, {{BUTTON_CIRCLE}, 1, "Back", NULL}};
        UiFooter(count > 0 ? hints : hints + 1, count > 0 ? 2 : 1, NULL);
    }
}

bool SettingsUpdate(const SceCtrlData *pad, uint32_t pressed) {
    pressed = WithRepeat(pad, pressed);
    switch (CurrentPage) {
        case PAGE_MAIN:
            return UpdateMain(pressed);
        case PAGE_BUTTONS:
            UpdateButtons(pressed);
            return true;
        case PAGE_PICKER:
            UpdatePicker(pressed);
            return true;
        case PAGE_ZONES:
            UpdateZones(pressed);
            return true;
    }
    return true;
}

void SettingsDraw(void) {
    switch (CurrentPage) {
        case PAGE_MAIN:
            DrawMain();
            break;
        case PAGE_BUTTONS:
            DrawButtons();
            break;
        case PAGE_PICKER:
            DrawPicker();
            break;
        case PAGE_ZONES:
            DrawZones();
            break;
    }
}
