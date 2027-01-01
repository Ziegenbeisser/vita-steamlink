#include "config.h"

#include <string.h>

#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/rng.h>

#define CONFIG_PATH APP_DATA_DIR "/config.bin"
#define CONFIG_MAGIC 0x4c535356 /* "VSSL" */
#define CONFIG_VERSION 4
/* Version 3 is version 4 without the fields from psButton on */
#define CONFIG_V3_FILE_SIZE 408

typedef struct ConfigFile {
    uint32_t magic;
    uint32_t version;
    AppConfig config;
} ConfigFile;

/* Version 2 on disk. Its identity is carried over so paired hosts stay paired. */
typedef struct ConfigFileV2 {
    uint32_t magic;
    uint32_t version;
    struct {
        uint64_t deviceId;
        uint8_t secretKey[32];
        uint64_t steamId;
        uint8_t resolution;
        uint8_t bitrate;
        uint8_t framerate;
        uint8_t swapTriggers;
        uint8_t showStats;
    } config;
} ConfigFileV2;

const ConfigResolution ConfigResolutions[CONFIG_RESOLUTION_COUNT] = {
        {960, 544},
        {1280, 720},
};

const int ConfigBitratesKbps[CONFIG_BITRATE_COUNT] = {3000, 5000, 8000, 12000, 15000};

const int ConfigFramerates[CONFIG_FRAMERATE_COUNT] = {60, 30};

const int ConfigAudioBuffersMs[CONFIG_AUDIO_BUFFER_COUNT] = {40, 80, 120, 200, 300};

void ConfigResetControls(AppConfig *config) {
    config->buttons[BIND_CROSS] = ACTION_PAD(0);
    config->buttons[BIND_CIRCLE] = ACTION_PAD(1);
    config->buttons[BIND_SQUARE] = ACTION_PAD(2);
    config->buttons[BIND_TRIANGLE] = ACTION_PAD(3);
    config->buttons[BIND_L] = ACTION_PAD(9);
    config->buttons[BIND_R] = ACTION_PAD(10);
    config->buttons[BIND_UP] = ACTION_PAD(11);
    config->buttons[BIND_DOWN] = ACTION_PAD(12);
    config->buttons[BIND_LEFT] = ACTION_PAD(13);
    config->buttons[BIND_RIGHT] = ACTION_PAD(14);
    config->buttons[BIND_START] = ACTION_PAD(6);
    config->buttons[BIND_SELECT] = ACTION_PAD(4);
    config->psButton = ACTION_COMBO_SHIFT_TAB;

    /* The whole front screen is a mouse; the rear pad's quarters supply the buttons the Vita lacks */
    memset(config->frontZones, 0, sizeof(config->frontZones));
    memset(config->rearZones, 0, sizeof(config->rearZones));
    config->frontMouse = 1;
    const Action rear[4] = {ACTION_TRIGGER_LEFT, ACTION_TRIGGER_RIGHT, ACTION_PAD(7), ACTION_PAD(8)};
    for (int i = 0; i < 4; i++) {
        TouchZone *zone = &config->rearZones[i];
        zone->x = (i % 2) * 0.5f;
        zone->y = (i / 2) * 0.5f;
        zone->w = 0.5f;
        zone->h = 0.5f;
        zone->action = rear[i];
        zone->used = 1;
    }
}

static void ConfigDefaults(AppConfig *config) {
    memset(config, 0, sizeof(AppConfig));
    sceKernelGetRandomNumber(&config->deviceId, sizeof(config->deviceId));
    /* Steam's own client IDs stay within the signed 64-bit range */
    config->deviceId &= 0x7fffffffffffffffull;
    sceKernelGetRandomNumber(config->secretKey, sizeof(config->secretKey));
    config->resolution = 0;
    config->bitrate = 1;
    config->framerate = 0;
    config->audioEnabled = 1;
    config->audioBuffer = 2;
    ConfigResetControls(config);
}

static void ConfigSanitize(AppConfig *config) {
    if (config->resolution >= CONFIG_RESOLUTION_COUNT) config->resolution = 0;
    if (config->bitrate >= CONFIG_BITRATE_COUNT) config->bitrate = 1;
    if (config->framerate >= CONFIG_FRAMERATE_COUNT) config->framerate = 0;
    if (config->audioBuffer >= CONFIG_AUDIO_BUFFER_COUNT) config->audioBuffer = 2;
}

void ConfigLoad(AppConfig *config) {
    /* Large enough for every version of the file */
    union {
        ConfigFile current;
        ConfigFileV2 v2;
    } file;
    memset(&file, 0, sizeof(file));
    SceUID fd = sceIoOpen(CONFIG_PATH, SCE_O_RDONLY, 0);
    if (fd >= 0) {
        int read = sceIoRead(fd, &file, sizeof(file));
        sceIoClose(fd);
        if (read == (int) sizeof(ConfigFile) && file.current.magic == CONFIG_MAGIC &&
            file.current.version == CONFIG_VERSION) {
            *config = file.current.config;
            ConfigSanitize(config);
            return;
        }
        if (read == CONFIG_V3_FILE_SIZE && file.current.magic == CONFIG_MAGIC && file.current.version == 3) {
            /* Same layout up to the new fields, which were zero-filled above */
            *config = file.current.config;
            config->psButton = ACTION_COMBO_SHIFT_TAB;
            ConfigSanitize(config);
            ConfigSave(config);
            return;
        }
        if (read == (int) sizeof(ConfigFileV2) && file.v2.magic == CONFIG_MAGIC && file.v2.version == 2) {
            ConfigFileV2 old = file.v2;
            ConfigDefaults(config);
            config->deviceId = old.config.deviceId;
            memcpy(config->secretKey, old.config.secretKey, sizeof(config->secretKey));
            config->steamId = old.config.steamId;
            config->resolution = old.config.resolution;
            config->bitrate = old.config.bitrate;
            config->framerate = old.config.framerate;
            config->showStats = old.config.showStats;
            ConfigSanitize(config);
            ConfigSave(config);
            return;
        }
    }
    ConfigDefaults(config);
    ConfigSave(config);
}

bool ConfigSave(const AppConfig *config) {
    ConfigFile file;
    memset(&file, 0, sizeof(file));
    file.magic = CONFIG_MAGIC;
    file.version = CONFIG_VERSION;
    file.config = *config;
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir(APP_DATA_DIR, 0777);
    SceUID fd = sceIoOpen(CONFIG_PATH, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (fd < 0) return false;
    int written = sceIoWrite(fd, &file, sizeof(file));
    sceIoClose(fd);
    return written == (int) sizeof(file);
}
