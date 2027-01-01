#include "actions.h"

#include <stddef.h>
#include <string.h>

#include <psp2/ctrl.h>

typedef struct ActionEntry {
    Action action;
    const char *name;
    /* Shorter name for where the group is already known; NULL: the name without its first word */
    const char *label;
} ActionEntry;

/* Pad bits follow VITA_HID_BUTTON_* (SDL order); key values are USB HID usages.
 * The entries of each group in Groups below are kept together. */
static const ActionEntry Actions[] = {
        {ACTION_PAD(0), "Pad A", NULL},
        {ACTION_PAD(1), "Pad B", NULL},
        {ACTION_PAD(2), "Pad X", NULL},
        {ACTION_PAD(3), "Pad Y", NULL},
        {ACTION_PAD(9), "Pad LB", NULL},
        {ACTION_PAD(10), "Pad RB", NULL},
        {ACTION_TRIGGER_LEFT, "Pad LT", NULL},
        {ACTION_TRIGGER_RIGHT, "Pad RT", NULL},
        {ACTION_PAD(7), "Pad L3", NULL},
        {ACTION_PAD(8), "Pad R3", NULL},
        {ACTION_PAD(11), "Pad Up", NULL},
        {ACTION_PAD(12), "Pad Down", NULL},
        {ACTION_PAD(13), "Pad Left", NULL},
        {ACTION_PAD(14), "Pad Right", NULL},
        {ACTION_PAD(6), "Pad Start", NULL},
        {ACTION_PAD(4), "Pad Back", NULL},
        {ACTION_PAD(5), "Pad Guide", NULL},

        {ACTION_MOUSE(0), "Mouse left", "Left button"},
        {ACTION_MOUSE(1), "Mouse right", "Right button"},
        {ACTION_MOUSE(2), "Mouse middle", "Middle button"},
        {ACTION_COMBO(0), "Shift+Tab", "Shift+Tab"},
        {ACTION_COMBO(1), "Alt+Tab", "Alt+Tab"},
        {ACTION_COMBO(2), "Alt+Enter", "Alt+Enter"},
        {ACTION_COMBO(3), "Alt+F4", "Alt+F4"},
        {ACTION_KEY(227), "Key Windows", "Windows key"},
        {ACTION_NONE, "None", "Nothing"},

        {ACTION_KEY(4), "Key A", NULL},
        {ACTION_KEY(5), "Key B", NULL},
        {ACTION_KEY(6), "Key C", NULL},
        {ACTION_KEY(7), "Key D", NULL},
        {ACTION_KEY(8), "Key E", NULL},
        {ACTION_KEY(9), "Key F", NULL},
        {ACTION_KEY(10), "Key G", NULL},
        {ACTION_KEY(11), "Key H", NULL},
        {ACTION_KEY(12), "Key I", NULL},
        {ACTION_KEY(13), "Key J", NULL},
        {ACTION_KEY(14), "Key K", NULL},
        {ACTION_KEY(15), "Key L", NULL},
        {ACTION_KEY(16), "Key M", NULL},
        {ACTION_KEY(17), "Key N", NULL},
        {ACTION_KEY(18), "Key O", NULL},
        {ACTION_KEY(19), "Key P", NULL},
        {ACTION_KEY(20), "Key Q", NULL},
        {ACTION_KEY(21), "Key R", NULL},
        {ACTION_KEY(22), "Key S", NULL},
        {ACTION_KEY(23), "Key T", NULL},
        {ACTION_KEY(24), "Key U", NULL},
        {ACTION_KEY(25), "Key V", NULL},
        {ACTION_KEY(26), "Key W", NULL},
        {ACTION_KEY(27), "Key X", NULL},
        {ACTION_KEY(28), "Key Y", NULL},
        {ACTION_KEY(29), "Key Z", NULL},
        {ACTION_KEY(30), "Key 1", NULL},
        {ACTION_KEY(31), "Key 2", NULL},
        {ACTION_KEY(32), "Key 3", NULL},
        {ACTION_KEY(33), "Key 4", NULL},
        {ACTION_KEY(34), "Key 5", NULL},
        {ACTION_KEY(35), "Key 6", NULL},
        {ACTION_KEY(36), "Key 7", NULL},
        {ACTION_KEY(37), "Key 8", NULL},
        {ACTION_KEY(38), "Key 9", NULL},
        {ACTION_KEY(39), "Key 0", NULL},

        {ACTION_KEY(41), "Key Esc", NULL},
        {ACTION_KEY(40), "Key Enter", NULL},
        {ACTION_KEY(44), "Key Space", NULL},
        {ACTION_KEY(43), "Key Tab", NULL},
        {ACTION_KEY(42), "Key Backspace", NULL},
        {ACTION_KEY(225), "Key Shift", NULL},
        {ACTION_KEY(224), "Key Ctrl", NULL},
        {ACTION_KEY(226), "Key Alt", NULL},
        {ACTION_KEY(82), "Key Up", NULL},
        {ACTION_KEY(81), "Key Down", NULL},
        {ACTION_KEY(80), "Key Left", NULL},
        {ACTION_KEY(79), "Key Right", NULL},
        {ACTION_KEY(58), "Key F1", NULL},
        {ACTION_KEY(59), "Key F2", NULL},
        {ACTION_KEY(60), "Key F3", NULL},
        {ACTION_KEY(61), "Key F4", NULL},
        {ACTION_KEY(62), "Key F5", NULL},
        {ACTION_KEY(63), "Key F6", NULL},
        {ACTION_KEY(64), "Key F7", NULL},
        {ACTION_KEY(65), "Key F8", NULL},
        {ACTION_KEY(66), "Key F9", NULL},
        {ACTION_KEY(67), "Key F10", NULL},
        {ACTION_KEY(68), "Key F11", NULL},
        {ACTION_KEY(69), "Key F12", NULL},
};

#define ACTION_COUNT ((int) (sizeof(Actions) / sizeof(Actions[0])))

const ActionGroup ActionGroups[ACTION_GROUP_COUNT] = {
        {"Gamepad", 6, 0, 17},
        {"Mouse and shortcuts", 3, 17, 9},
        {"Letters and digits", 9, 26, 36},
        {"Other keys", 6, 62, 24},
};

/* Indexed by the value of an ACTION_KIND_COMBO action: modifier usage, key usage */
static const uint8_t Combos[][2] = {
        {225, 43}, /* Shift+Tab */
        {226, 43}, /* Alt+Tab */
        {226, 40}, /* Alt+Enter */
        {226, 61}, /* Alt+F4 */
};

static const struct {
    const char *name;
    uint32_t mask;
} Buttons[BIND_BUTTON_COUNT] = {
        [BIND_CROSS] = {"Cross", SCE_CTRL_CROSS},
        [BIND_CIRCLE] = {"Circle", SCE_CTRL_CIRCLE},
        [BIND_SQUARE] = {"Square", SCE_CTRL_SQUARE},
        [BIND_TRIANGLE] = {"Triangle", SCE_CTRL_TRIANGLE},
        [BIND_L] = {"", SCE_CTRL_LTRIGGER},
        [BIND_R] = {"", SCE_CTRL_RTRIGGER},
        [BIND_UP] = {"D-pad up", SCE_CTRL_UP},
        [BIND_DOWN] = {"D-pad down", SCE_CTRL_DOWN},
        [BIND_LEFT] = {"D-pad left", SCE_CTRL_LEFT},
        [BIND_RIGHT] = {"D-pad right", SCE_CTRL_RIGHT},
        [BIND_START] = {"", SCE_CTRL_START},
        [BIND_SELECT] = {"", SCE_CTRL_SELECT},
        [BIND_PS] = {"short press", SCE_CTRL_PSBUTTON},
};

const char *BindButtonName(BindButton button) {
    return Buttons[button].name;
}

uint32_t BindButtonMask(BindButton button) {
    return Buttons[button].mask;
}

int ActionCount(void) {
    return ACTION_COUNT;
}

Action ActionAt(int index) {
    if (index < 0 || index >= ACTION_COUNT) return ACTION_NONE;
    return Actions[index].action;
}

int ActionIndex(Action action) {
    for (int i = 0; i < ACTION_COUNT; i++) {
        if (Actions[i].action == action) return i;
    }
    return action == ACTION_NONE ? 0 : ActionIndex(ACTION_NONE);
}

const char *ActionName(Action action) {
    return Actions[ActionIndex(action)].name;
}

const char *ActionLabel(int index) {
    if (index < 0 || index >= ACTION_COUNT) return "";
    const ActionEntry *entry = &Actions[index];
    return entry->label != NULL ? entry->label : strchr(entry->name, ' ') + 1;
}

bool ActionComboKeys(Action action, uint8_t *modifier, uint8_t *key) {
    const unsigned index = ACTION_VALUE(action);
    if (ACTION_KIND(action) != ACTION_KIND_COMBO || index >= sizeof(Combos) / sizeof(Combos[0])) return false;
    *modifier = Combos[index][0];
    *key = Combos[index][1];
    return true;
}
