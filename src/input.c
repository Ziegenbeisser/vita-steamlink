#include "input.h"

#include <string.h>

#include <psp2/kernel/processmgr.h>
#include <psp2/shellutil.h>

#include "platform/hid_vita.h"
#include "video.h"

#define STICK_DEADZONE 14
#define QUIT_HOLD_US 1000000

#define COMBO_MODIFIERS (SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER)

/* PS button: released sooner than this is a short press, held longer goes to the system */
#define PS_HOLD_US 500000
/* How long a short press holds its action down on the host */
#define PS_TAP_FRAMES 6
/* After handing a long press to the system, take the button back once this has passed */
#define PS_RELOCK_US 2000000
#define PS_LOCK_TYPES ((SceShellUtilLockType) (SCE_SHELL_UTIL_LOCK_TYPE_PS_BTN | SCE_SHELL_UTIL_LOCK_TYPE_PS_BTN_2))

/* USB HID usages 224..231 are the modifier keys */
#define KEY_IS_MODIFIER(key) ((key) >= 224 && (key) <= 231)

#define MOUSE_BUTTON_COUNT 3
#define KEY_COUNT 256

/* Everything the bindings resolve to for one frame */
typedef struct Outputs {
    uint16_t padButtons;
    bool triggers[2];
    bool mouse[MOUSE_BUTTON_COUNT];
    uint8_t keys[KEY_COUNT / 8];
} Outputs;

static const IHS_StreamInputMouseButton MouseButtons[MOUSE_BUTTON_COUNT] = {
        IHS_MOUSE_BUTTON_LEFT,
        IHS_MOUSE_BUTTON_RIGHT,
        IHS_MOUSE_BUTTON_MIDDLE,
};

static struct {
    /* What the host currently believes is held, to send only changes */
    bool mouse[MOUSE_BUTTON_COUNT];
    uint8_t keys[KEY_COUNT / 8];
    bool pointerActive;
    float pointerX, pointerY;
    uint64_t quitHeldSince;

    /* PS button handling, see UpdatePSButton */
    bool psCapture;
    bool psLocked;
    bool psHeld;
    uint64_t psPressedAt;
    uint64_t psUnlockedAt;
    int psTapFrames;
} State;

static SceTouchPanelInfo PanelInfo[SCE_TOUCH_PORT_MAX_NUM];

void InputInit(void) {
    sceShellUtilInitEvents(0);
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_BACK, SCE_TOUCH_SAMPLING_STATE_START);
    for (int port = 0; port < SCE_TOUCH_PORT_MAX_NUM; port++) {
        if (sceTouchGetPanelInfo(port, &PanelInfo[port]) < 0 || PanelInfo[port].maxAaX <= PanelInfo[port].minAaX ||
            PanelInfo[port].maxAaY <= PanelInfo[port].minAaY) {
            /* Documented ranges: the rear pad's active area is shorter than the front panel's */
            PanelInfo[port].minAaX = 0;
            PanelInfo[port].maxAaX = 1919;
            PanelInfo[port].minAaY = port == SCE_TOUCH_PORT_BACK ? 108 : 0;
            PanelInfo[port].maxAaY = port == SCE_TOUCH_PORT_BACK ? 889 : 1087;
        }
    }
}

static float Clamp01(float value) {
    if (value < 0.0f) return 0.0f;
    if (value > 1.0f) return 1.0f;
    return value;
}

int InputReadTouches(int port, TouchPoint *points, int maxPoints) {
    SceTouchData touch;
    memset(&touch, 0, sizeof(touch));
    if (sceTouchPeek(port, &touch, 1) < 0) return 0;
    const SceTouchPanelInfo *info = &PanelInfo[port];
    int count = 0;
    for (SceUInt32 i = 0; i < touch.reportNum && i < SCE_TOUCH_MAX_REPORT && count < maxPoints; i++) {
        points[count].x = Clamp01((float) (touch.report[i].x - info->minAaX) / (float) (info->maxAaX - info->minAaX));
        points[count].y = Clamp01((float) (touch.report[i].y - info->minAaY) / (float) (info->maxAaY - info->minAaY));
        count++;
    }
    return count;
}

int InputFindZone(const TouchZone *zones, float x, float y) {
    for (int i = 0; i < TOUCH_ZONE_COUNT; i++) {
        const TouchZone *zone = &zones[i];
        if (zone->used && x >= zone->x && x <= zone->x + zone->w && y >= zone->y && y <= zone->y + zone->h) {
            return i;
        }
    }
    return -1;
}

static void ReleaseAll(IHS_Session *session) {
    for (int i = 0; i < MOUSE_BUTTON_COUNT; i++) {
        if (State.mouse[i] && session != NULL) IHS_SessionSendMouseUp(session, MouseButtons[i]);
        State.mouse[i] = false;
    }
    for (int key = 0; key < KEY_COUNT; key++) {
        if ((State.keys[key / 8] & (1 << (key % 8))) && session != NULL) IHS_SessionSendKeyUp(session, key);
    }
    memset(State.keys, 0, sizeof(State.keys));
    State.pointerActive = false;
}

static void LockPSButton(bool lock) {
    if (lock == State.psLocked) return;
    if (lock) {
        sceShellUtilLock(PS_LOCK_TYPES);
    } else {
        sceShellUtilUnlock(PS_LOCK_TYPES);
    }
    State.psLocked = lock;
}

void InputStreamBegin(const AppConfig *config) {
    LockPSButton(false);
    memset(&State, 0, sizeof(State));
    int16_t axes[VITA_HID_AXIS_COUNT] = {0};
    VitaHIDSetState(0, axes);
    State.psCapture = config->psButton != ACTION_NONE;
    LockPSButton(State.psCapture);
}

void InputStreamEnd(void) {
    LockPSButton(false);
    State.psCapture = false;
}

/*
 * While the PS button is locked the system ignores it and the app can read it. A short press
 * triggers the bound action for a few frames. A long press is meant for the system: the
 * button is unlocked while still held, so that the system sees it (at worst the user presses
 * it once more), and locked again a little later.
 *
 * @return true while the bound action should be held down
 */
static bool UpdatePSButton(void) {
    if (!State.psCapture) return false;
    SceCtrlData ext;
    memset(&ext, 0, sizeof(ext));
    /* Only the Ext2 variant reports the PS button to applications */
    sceCtrlPeekBufferPositiveExt2(0, &ext, 1);
    const bool pressed = (ext.buttons & SCE_CTRL_PSBUTTON) != 0;
    const uint64_t now = sceKernelGetProcessTimeWide();

    if (pressed && !State.psHeld) {
        State.psPressedAt = now;
    } else if (pressed && State.psLocked && now - State.psPressedAt >= PS_HOLD_US) {
        LockPSButton(false);
        State.psUnlockedAt = now;
    } else if (!pressed && State.psHeld && State.psLocked && now - State.psPressedAt < PS_HOLD_US) {
        State.psTapFrames = PS_TAP_FRAMES;
    }
    if (pressed && !State.psLocked) {
        /* Keep it unlocked for as long as the user is still dealing with the system */
        State.psUnlockedAt = now;
    }
    if (!pressed && !State.psLocked && now - State.psUnlockedAt >= PS_RELOCK_US) {
        LockPSButton(true);
    }
    State.psHeld = pressed;

    if (State.psTapFrames > 0) {
        State.psTapFrames--;
        return true;
    }
    return false;
}

static int16_t StickAxis(uint8_t raw) {
    int value = (int) raw - 128;
    if (value > -STICK_DEADZONE && value < STICK_DEADZONE) return 0;
    value *= 258;
    if (value > 32767) value = 32767;
    if (value < -32768) value = -32768;
    return (int16_t) value;
}

static void Apply(Outputs *out, Action action) {
    const int value = ACTION_VALUE(action);
    switch (ACTION_KIND(action)) {
        case ACTION_KIND_PAD:
            if (value < 16) out->padButtons |= (uint16_t) (1 << value);
            break;
        case ACTION_KIND_TRIGGER:
            if (value < 2) out->triggers[value] = true;
            break;
        case ACTION_KIND_MOUSE:
            if (value < MOUSE_BUTTON_COUNT) out->mouse[value] = true;
            break;
        case ACTION_KIND_KEY:
            out->keys[value / 8] |= (uint8_t) (1 << (value % 8));
            break;
        case ACTION_KIND_COMBO: {
            uint8_t modifier, key;
            if (ActionComboKeys(action, &modifier, &key)) {
                out->keys[modifier / 8] |= (uint8_t) (1 << (modifier % 8));
                out->keys[key / 8] |= (uint8_t) (1 << (key % 8));
            }
            break;
        }
        default:
            break;
    }
}

/* Sends the mouse button and key changes since the last frame */
static void SendChanges(IHS_Session *session, const Outputs *out) {
    for (int i = 0; i < MOUSE_BUTTON_COUNT; i++) {
        if (out->mouse[i] == State.mouse[i]) continue;
        if (out->mouse[i]) {
            IHS_SessionSendMouseDown(session, MouseButtons[i]);
        } else {
            IHS_SessionSendMouseUp(session, MouseButtons[i]);
        }
        State.mouse[i] = out->mouse[i];
    }
    if (memcmp(out->keys, State.keys, sizeof(State.keys)) != 0) {
        /* Shortcuts like Shift+Tab only register if the modifier goes down before the key and
         * comes up after it. Order: other keys up, modifiers down, other keys down, modifiers up. */
        for (int pass = 0; pass < 4; pass++) {
            const bool down = pass == 1 || pass == 2, modifiers = pass == 1 || pass == 3;
            for (int key = 0; key < KEY_COUNT; key++) {
                if (KEY_IS_MODIFIER(key) != modifiers) continue;
                const uint8_t bit = (uint8_t) (1 << (key % 8));
                const bool now = (out->keys[key / 8] & bit) != 0, before = (State.keys[key / 8] & bit) != 0;
                if (now == before || now != down) continue;
                if (now) {
                    IHS_SessionSendKeyDown(session, key);
                } else {
                    IHS_SessionSendKeyUp(session, key);
                }
            }
        }
        memcpy(State.keys, out->keys, sizeof(State.keys));
    }
}

bool InputUpdateQuit(const SceCtrlData *pad, float *progress) {
    const uint32_t quit = COMBO_MODIFIERS | SCE_CTRL_START;
    *progress = 0.0f;
    if ((pad->buttons & quit) != quit) {
        State.quitHeldSince = 0;
        return false;
    }
    const uint64_t now = sceKernelGetProcessTimeWide();
    if (State.quitHeldSince == 0) State.quitHeldSince = now;
    const uint64_t held = now - State.quitHeldSince;
    *progress = held >= QUIT_HOLD_US ? 1.0f : (float) (held + 1) / (float) QUIT_HOLD_US;
    return held >= QUIT_HOLD_US;
}

void InputStreamUpdate(IHS_Session *session, const AppConfig *config, const SceCtrlData *pad) {
    const uint32_t held = pad->buttons;
    const bool combo = (held & COMBO_MODIFIERS) == COMBO_MODIFIERS;
    int16_t axes[VITA_HID_AXIS_COUNT] = {0};

    /* L + R + START (held) quits, L + R + SELECT is the Steam/guide button. These are fixed so
     * that no binding can lock the user into a stream. */
    if (combo && (held & (SCE_CTRL_START | SCE_CTRL_SELECT))) {
        /* Swallow the combo so the game doesn't see half of it */
        VitaHIDSetState((held & SCE_CTRL_SELECT) ? VITA_HID_BUTTON_GUIDE : 0, axes);
        ReleaseAll(session);
        return;
    }

    Outputs out;
    memset(&out, 0, sizeof(out));

    for (int i = 0; i < BIND_PAD_BUTTON_COUNT; i++) {
        if (held & BindButtonMask(i)) Apply(&out, config->buttons[i]);
    }
    if (UpdatePSButton()) Apply(&out, config->psButton);

    TouchPoint points[SCE_TOUCH_MAX_REPORT];
    int count = InputReadTouches(SCE_TOUCH_PORT_BACK, points, SCE_TOUCH_MAX_REPORT);
    for (int i = 0; i < count; i++) {
        int zone = InputFindZone(config->rearZones, points[i].x, points[i].y);
        if (zone >= 0) Apply(&out, config->rearZones[zone].action);
    }

    /* Front panel: fingers on a zone press it, the first finger elsewhere is the mouse pointer */
    bool pointer = false;
    float pointerX = 0, pointerY = 0;
    count = InputReadTouches(SCE_TOUCH_PORT_FRONT, points, SCE_TOUCH_MAX_REPORT);
    for (int i = 0; i < count; i++) {
        int zone = InputFindZone(config->frontZones, points[i].x, points[i].y);
        if (zone >= 0) {
            Apply(&out, config->frontZones[zone].action);
        } else if (config->frontMouse && !pointer) {
            VideoRect rect = VideoGetRect();
            pointer = true;
            pointerX = Clamp01((points[i].x * SCREEN_WIDTH - rect.x) / rect.w);
            pointerY = Clamp01((points[i].y * SCREEN_HEIGHT - rect.y) / rect.h);
        }
    }
    if (pointer) {
        if (!State.pointerActive || pointerX != State.pointerX || pointerY != State.pointerY) {
            /* Move before the button goes down, so the click lands where the finger is */
            IHS_SessionSendMousePosition(session, pointerX, pointerY);
            State.pointerX = pointerX;
            State.pointerY = pointerY;
        }
        out.mouse[0] = true;
    }
    State.pointerActive = pointer;

    axes[VITA_HID_AXIS_LX] = StickAxis(pad->lx);
    axes[VITA_HID_AXIS_LY] = StickAxis(pad->ly);
    axes[VITA_HID_AXIS_RX] = StickAxis(pad->rx);
    axes[VITA_HID_AXIS_RY] = StickAxis(pad->ry);
    axes[VITA_HID_AXIS_LTRIGGER] = out.triggers[0] ? 32767 : 0;
    axes[VITA_HID_AXIS_RTRIGGER] = out.triggers[1] ? 32767 : 0;

    VitaHIDSetState(out.padButtons, axes);
    SendChanges(session, &out);
}
