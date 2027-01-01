#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * An action is what a Vita button or touch zone does on the host. It is stored
 * in the config as a 16 bit code: the high byte is the kind, the low byte the
 * gamepad button bit, mouse button, or USB HID keyboard usage.
 */
typedef uint16_t Action;

#define ACTION_NONE 0
#define ACTION_KIND(action) ((action) & 0xff00)
#define ACTION_VALUE(action) ((action) & 0x00ff)

#define ACTION_KIND_PAD 0x0100     /* value: bit index into the VITA_HID_BUTTON_* mask */
#define ACTION_KIND_TRIGGER 0x0200 /* value: 0 left, 1 right */
#define ACTION_KIND_MOUSE 0x0300   /* value: 0 left, 1 right, 2 middle */
#define ACTION_KIND_KEY 0x0400     /* value: USB HID keyboard usage */
#define ACTION_KIND_COMBO 0x0500   /* value: index into the key combination table */

#define ACTION_PAD(bit) (ACTION_KIND_PAD | (bit))
#define ACTION_TRIGGER_LEFT (ACTION_KIND_TRIGGER | 0)
#define ACTION_TRIGGER_RIGHT (ACTION_KIND_TRIGGER | 1)
#define ACTION_MOUSE(button) (ACTION_KIND_MOUSE | (button))
#define ACTION_KEY(usage) (ACTION_KIND_KEY | (usage))
#define ACTION_COMBO(index) (ACTION_KIND_COMBO | (index))
/* Steam's overlay shortcut */
#define ACTION_COMBO_SHIFT_TAB ACTION_COMBO(0)

/* Vita buttons that can be bound, in the order they are stored and listed */
typedef enum BindButton {
    BIND_CROSS,
    BIND_CIRCLE,
    BIND_SQUARE,
    BIND_TRIANGLE,
    BIND_L,
    BIND_R,
    BIND_UP,
    BIND_DOWN,
    BIND_LEFT,
    BIND_RIGHT,
    BIND_START,
    BIND_SELECT,
    /* The PS button. Only a short press can be bound, holding it still opens the LiveArea. */
    BIND_PS,
    BIND_BUTTON_COUNT,
} BindButton;

/* The buttons before BIND_PS are plain held buttons read from the pad */
#define BIND_PAD_BUTTON_COUNT BIND_PS

/* A page of the action picker: a run of entries in the selection list */
typedef struct ActionGroup {
    const char *name;
    int columns;
    int first, count;
} ActionGroup;

#define ACTION_GROUP_COUNT 4

extern const ActionGroup ActionGroups[ACTION_GROUP_COUNT];

/** What to write next to the symbol of a bindable Vita button, e.g. "Cross". May be empty. */
const char *BindButtonName(BindButton button);

/** SCE_CTRL_* mask of a bindable Vita button. */
uint32_t BindButtonMask(BindButton button);

/** Number of selectable actions, including "None". */
int ActionCount(void);

/** Action at a position of the selection list. */
Action ActionAt(int index);

/** Position of an action in the selection list; that of ACTION_NONE if it is not in it. */
int ActionIndex(Action action);

/** Display name, e.g. "Pad A", "Key Esc". */
const char *ActionName(Action action);

/** Shorter name for a position of the selection list, for use inside its group, e.g. "A", "Esc". */
const char *ActionLabel(int index);

/**
 * The keys of a key combination action, modifier first.
 * @return false if the action is not a known combination
 */
bool ActionComboKeys(Action action, uint8_t *modifier, uint8_t *key);
