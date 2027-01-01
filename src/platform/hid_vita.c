/*
 * ihslib HID provider for PS Vita.
 *
 * Presents the built-in controls as a single virtual gamepad that speaks the
 * report format of Steam Link's SDL gamepads ("sdl://N" devices): the "generic
 * gamepad RAW V2" layout, which the host only decodes when the version byte
 * says so and the report has the length the host asked for.
 */
#include "hid_vita.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "ihs_buffer.h"
#include "ihs_enumeration.h"
#include "hid/device.h"
#include "hid/provider.h"
#include "session/session_pri.h"

#define DEVICE_PATH "sdl://0"
#define DEVICE_NAME "PS Vita Controller"
/* Identify as an Xbox 360 pad so hosts pick a well-known layout. */
#define DEVICE_VENDOR_ID 0x045e
#define DEVICE_PRODUCT_ID 0x028e
#define DEVICE_VERSION 0x0114

/* The host announces the report length when it starts input reports; the format tops out here */
#define REPORT_SIZE_MAX 72
#define REPORT_SIZE_DEFAULT 48
/* Layout: 6 x s16 axes at 0, u32 flags at 12, button bits at 16, format version at 27 */
#define REPORT_OFFSET_BUTTONS 16
#define REPORT_OFFSET_VERSION 27
#define REPORT_VERSION 3

typedef enum WriteCommandType {
    COMMAND_RUMBLE = 0x01,
    COMMAND_SET_LED = 0x05,
    COMMAND_RUMBLE_TRIGGERS = 0x06,
    COMMAND_SET_SENSOR_ENABLED = 0x08,
    COMMAND_SET_REQUESTED_REPORT_VERSION = 0x09,
    COMMAND_SET_PS5_RUMBLE = 0x0a,
    COMMAND_SET_PLAYER_INDEX = 0x0b,
} WriteCommandType;

typedef enum GetFeatureReportCommand {
    GetFeatureReportGetPowerLevel = 0x02,
    GetFeatureReportGetCaps = 0x04,
    GetFeatureReportGetSerial = 0x07,
} GetFeatureReportCommand;

/* Steam's EControllerType */
#define CONTROLLER_TYPE_XBOX360 31
/* SDL_JOYSTICK_POWER_WIRED */
#define POWER_LEVEL_WIRED 4

typedef struct __attribute__((__packed__)) DeviceFeatureReport {
    uint8_t valid;
    uint8_t xinput;
    int32_t controllerType;
    int32_t playerIndex;
    uint8_t hid;
    uint8_t pad[9];
} DeviceFeatureReport;

_Static_assert(sizeof(DeviceFeatureReport) == 20, "");

typedef struct VitaDevice {
    IHS_HIDDevice base;
    int playerIndex;
    /* 0 until the host has started input reports */
    size_t reportLen;
    uint8_t current[REPORT_SIZE_MAX];
    uint8_t previous[REPORT_SIZE_MAX];
} VitaDevice;

typedef struct VitaProvider {
    IHS_HIDProvider base;
} VitaProvider;

static struct {
    pthread_mutex_t lock;
    uint16_t buttons;
    int16_t axes[VITA_HID_AXIS_COUNT];
} SharedState = {.lock = PTHREAD_MUTEX_INITIALIZER};

void VitaHIDSetState(uint16_t buttons, const int16_t axes[VITA_HID_AXIS_COUNT]) {
    pthread_mutex_lock(&SharedState.lock);
    SharedState.buttons = buttons;
    memcpy(SharedState.axes, axes, sizeof(SharedState.axes));
    pthread_mutex_unlock(&SharedState.lock);
}

static void BuildReport(uint8_t report[REPORT_SIZE_MAX]) {
    memset(report, 0, REPORT_SIZE_MAX);
    pthread_mutex_lock(&SharedState.lock);
    memcpy(report, SharedState.axes, sizeof(SharedState.axes));
    report[REPORT_OFFSET_BUTTONS] = (uint8_t) (SharedState.buttons & 0xff);
    report[REPORT_OFFSET_BUTTONS + 1] = (uint8_t) (SharedState.buttons >> 8);
    pthread_mutex_unlock(&SharedState.lock);
    report[REPORT_OFFSET_VERSION] = REPORT_VERSION;
}

/* Device */

static IHS_HIDDevice *DeviceAlloc(const IHS_HIDDeviceClass *cls) {
    VitaDevice *device = calloc(1, sizeof(VitaDevice));
    device->base.cls = cls;
    return (IHS_HIDDevice *) device;
}

static void DeviceFree(IHS_HIDDevice *device) {
    free(device);
}

static void DeviceOpened(IHS_HIDDevice *device) {
    VitaDevice *vita = (VitaDevice *) device;
    vita->reportLen = 0;
    memset(vita->current, 0, sizeof(vita->current));
    memset(vita->previous, 0, sizeof(vita->previous));
}

static void DeviceClose(IHS_HIDDevice *device) {
    (void) device;
}

static int DeviceWrite(IHS_HIDDevice *device, const uint8_t *data, size_t dataLen) {
    VitaDevice *vita = (VitaDevice *) device;
    if (dataLen < 1) return -1;
    switch (data[0]) {
        case COMMAND_SET_PLAYER_INDEX:
            if (dataLen < 2) return -1;
            vita->playerIndex = data[1];
            return 0;
        case COMMAND_SET_REQUESTED_REPORT_VERSION:
        case COMMAND_RUMBLE:
        case COMMAND_SET_LED:
        case COMMAND_RUMBLE_TRIGGERS:
        case COMMAND_SET_SENSOR_ENABLED:
        case COMMAND_SET_PS5_RUMBLE:
            /* Nothing on the handheld to drive these. */
            return 0;
        default:
            return -1;
    }
}

static int DeviceRead(IHS_HIDDevice *device, IHS_Buffer *dest, size_t length, uint32_t timeoutMs) {
    (void) device;
    (void) timeoutMs;
    uint8_t *pointer = IHS_BufferPointerForAppend(dest, length);
    memset(pointer, 0, length);
    return (int) length;
}

static int DeviceSendFeatureReport(IHS_HIDDevice *device, const uint8_t *data, size_t dataLen) {
    (void) device;
    (void) data;
    (void) dataLen;
    return -1;
}

static int DeviceGetFeatureReport(IHS_HIDDevice *device, const uint8_t *reportNumber, size_t reportNumberLen,
                                  IHS_Buffer *dest, size_t length) {
    (void) length;
    VitaDevice *vita = (VitaDevice *) device;
    if (reportNumberLen < 1) return -1;
    switch (reportNumber[0]) {
        case GetFeatureReportGetSerial: {
            IHS_BufferWriteMem(dest, 0, reportNumber, 1);
            IHS_BufferFillMem(dest, 1, 0, 1);
            break;
        }
        case GetFeatureReportGetPowerLevel: {
            IHS_BufferWriteMem(dest, 0, reportNumber, 1);
            IHS_BufferFillMem(dest, 1, POWER_LEVEL_WIRED, 1);
            break;
        }
        case GetFeatureReportGetCaps: {
            DeviceFeatureReport report;
            memset(&report, 0, sizeof(report));
            report.valid = 1;
            report.xinput = 0;
            report.controllerType = CONTROLLER_TYPE_XBOX360;
            report.playerIndex = vita->playerIndex;
            report.hid = 0;
            IHS_BufferWriteMem(dest, 0, reportNumber, 1);
            IHS_BufferWriteMem(dest, 1, (const uint8_t *) &report, sizeof(report));
            break;
        }
        default: {
            IHS_BufferFillMem(dest, 1, 0, 1);
            break;
        }
    }
    return 0;
}

static int DeviceEmptyString(IHS_HIDDevice *device, IHS_Buffer *dest) {
    (void) device;
    IHS_BufferWriteMem(dest, 0, (const uint8_t *) "", 1);
    return 0;
}

static int DeviceSendFullReport(IHS_HIDDevice *device) {
    VitaDevice *vita = (VitaDevice *) device;
    IHS_HIDDeviceLock(device);
    if (vita->reportLen == 0) {
        IHS_HIDDeviceUnlock(device);
        return -1;
    }
    BuildReport(vita->current);
    IHS_HIDDeviceReportAddFull(device, vita->current, vita->reportLen);
    memcpy(vita->previous, vita->current, sizeof(vita->previous));
    IHS_HIDDeviceUnlock(device);
    return 0;
}

static int DeviceStartInputReports(IHS_HIDDevice *device, size_t length) {
    VitaDevice *vita = (VitaDevice *) device;
    IHS_HIDDeviceLock(device);
    if (length == 0) length = REPORT_SIZE_DEFAULT;
    vita->reportLen = length < REPORT_SIZE_MAX ? length : REPORT_SIZE_MAX;
    IHS_HIDDeviceUnlock(device);
    IHS_HIDDeviceLog(device, IHS_LogLevelInfo, "HID.Vita", "Input reports started, host length %u, sending %u",
                     (unsigned) length, (unsigned) vita->reportLen);
    return DeviceSendFullReport(device);
}

static int DeviceRequestDisconnect(IHS_HIDDevice *device, int method, const uint8_t *data, size_t dataLen) {
    (void) device;
    (void) method;
    (void) data;
    (void) dataLen;
    return 0;
}

/* Called by the HID manager's poll task with the device lock already held. */
static int DevicePoll(IHS_HIDDevice *device) {
    VitaDevice *vita = (VitaDevice *) device;
    if (vita->reportLen == 0) {
        return 0;
    }
    BuildReport(vita->current);
    if (memcmp(vita->current, vita->previous, vita->reportLen) == 0) {
        return 0;
    }
    IHS_HIDDeviceReportAddDelta(device, vita->previous, vita->current, vita->reportLen);
    memcpy(vita->previous, vita->current, sizeof(vita->previous));
    return 1;
}

static const IHS_HIDDeviceClass DeviceClass = {
        .alloc = DeviceAlloc,
        .free = DeviceFree,
        .opened = DeviceOpened,
        .close = DeviceClose,
        .write = DeviceWrite,
        .read = DeviceRead,
        .sendFeatureReport = DeviceSendFeatureReport,
        .getFeatureReport = DeviceGetFeatureReport,
        .getVendorString = DeviceEmptyString,
        .getProductString = DeviceEmptyString,
        .getSerialNumberString = DeviceEmptyString,
        .startInputReports = DeviceStartInputReports,
        .requestFullReport = DeviceSendFullReport,
        .requestDisconnect = DeviceRequestDisconnect,
        .poll = DevicePoll,
};

/* Provider */

static IHS_HIDProvider *ProviderAlloc(const IHS_HIDProviderClass *cls) {
    VitaProvider *provider = calloc(1, sizeof(VitaProvider));
    provider->base.cls = cls;
    return (IHS_HIDProvider *) provider;
}

static void ProviderFree(IHS_HIDProvider *provider) {
    free(provider);
}

static bool ProviderSupportsDevice(IHS_HIDProvider *provider, const char *path) {
    (void) provider;
    return strcmp(path, DEVICE_PATH) == 0;
}

static IHS_HIDDevice *ProviderOpenDevice(IHS_HIDProvider *provider, const char *path) {
    (void) provider;
    (void) path;
    VitaDevice *device = (VitaDevice *) IHS_HIDDeviceCreate(&DeviceClass);
    device->playerIndex = 0;
    return (IHS_HIDDevice *) device;
}

static bool ProviderHasChange(IHS_HIDProvider *provider) {
    (void) provider;
    return false;
}

static IHS_Enumeration *ProviderEnumerate(IHS_HIDProvider *provider) {
    (void) provider;
    /* Exactly one, always-present device. The item itself carries no data. */
    static int item = 0;
    return IHS_EnumerationArrayCreate(&item, sizeof(item), 1, NULL);
}

static void ProviderDeviceInfo(IHS_HIDProvider *provider, IHS_Enumeration *enumeration, IHS_HIDDeviceInfo *info) {
    (void) provider;
    (void) enumeration;
    info->path = DEVICE_PATH;
    info->product_string = DEVICE_NAME;
    info->serial_number = NULL;
    info->vendor_id = DEVICE_VENDOR_ID;
    info->product_id = DEVICE_PRODUCT_ID;
    info->product_version = DEVICE_VERSION;
}

static const IHS_HIDProviderClass ProviderClass = {
        .alloc = ProviderAlloc,
        .free = ProviderFree,
        .supportsDevice = ProviderSupportsDevice,
        .openDevice = ProviderOpenDevice,
        .hasChange = ProviderHasChange,
        .enumerateDevices = ProviderEnumerate,
        .deviceInfo = ProviderDeviceInfo,
};

IHS_HIDProvider *VitaHIDProviderCreate(void) {
    return IHS_SessionHIDProviderCreate(&ProviderClass);
}

void VitaHIDProviderDestroy(IHS_HIDProvider *provider) {
    IHS_SessionHIDProviderDestroy(provider);
}
