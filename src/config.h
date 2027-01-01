#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "actions.h"

#define APP_DATA_DIR "ux0:data/vitasteamlink"

#define TOUCH_ZONE_COUNT 8

/* A rectangle on a touch panel, in 0..1 coordinates of that panel, bound to an action */
typedef struct TouchZone {
    float x, y, w, h;
    Action action;
    uint8_t used;
    uint8_t reserved;
} TouchZone;

typedef struct AppConfig {
    /* Identity presented to Steam hosts, generated once. */
    uint64_t deviceId;
    /* Random until the first pairing, then the key negotiated with the paired host. Only one
     * host's key is kept: pairing with another computer replaces it. */
    uint8_t secretKey[32];
    /* Steam account that last authorized this device. */
    uint64_t steamId;

    uint8_t resolution; /* index into ConfigResolutions */
    uint8_t bitrate;    /* index into ConfigBitratesKbps */
    uint8_t framerate;  /* index into ConfigFramerates */
    uint8_t showStats;

    uint8_t audioEnabled;
    uint8_t audioBuffer; /* index into ConfigAudioBuffersMs */
    /* Front touches outside every zone move the host's mouse */
    uint8_t frontMouse;

    Action buttons[BIND_PAD_BUTTON_COUNT];
    TouchZone frontZones[TOUCH_ZONE_COUNT];
    TouchZone rearZones[TOUCH_ZONE_COUNT];

    /* What a short press of the PS button does in a stream. ACTION_NONE leaves the button to
     * the system. */
    Action psButton;
} AppConfig;

typedef struct ConfigResolution {
    int width, height;
} ConfigResolution;

#define CONFIG_RESOLUTION_COUNT 2
#define CONFIG_BITRATE_COUNT 5
#define CONFIG_FRAMERATE_COUNT 2
#define CONFIG_AUDIO_BUFFER_COUNT 5

extern const ConfigResolution ConfigResolutions[CONFIG_RESOLUTION_COUNT];
extern const int ConfigBitratesKbps[CONFIG_BITRATE_COUNT];
extern const int ConfigFramerates[CONFIG_FRAMERATE_COUNT];
extern const int ConfigAudioBuffersMs[CONFIG_AUDIO_BUFFER_COUNT];

/** Loads the config, creating a fresh identity on first run. */
void ConfigLoad(AppConfig *config);

bool ConfigSave(const AppConfig *config);

/** Restores the default button bindings and touch zones, leaving everything else alone. */
void ConfigResetControls(AppConfig *config);
