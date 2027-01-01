/*
 * Stands in for the Vita and for the streaming library, so that the app's own code can run on a PC.
 * Draws into a 960x544 buffer. See script.c for what is played through it.
 */
#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <psp2/ctrl.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/rng.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/power.h>
#include <psp2/shellutil.h>
#include <psp2/sysmodule.h>
#include <psp2/touch.h>
#include <vita2d.h>

#include "audio.h"
#include "log.h"
#include "platform/hid_vita.h"
#include "simulator.h"
#include "text.h"
#include "video.h"

struct Simulation Sim = {.wifi = true};

/* Log */
void LogInit(void) {}
void LogFlush(void) {}
void LogQuit(void) {}
void LogIHS(IHS_LogLevel level, const char *tag, const char *message) { (void) level, (void) tag, (void) message; }
void AppLog(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vsnprintf(Sim.lastLog, sizeof(Sim.lastLog), fmt, args);
    va_end(args);
}

/* Screen */
static uint8_t Screen[SCREEN_HEIGHT][SCREEN_WIDTH][3];
static unsigned ClearColor;
typedef struct Picture { int w, h; uint8_t *pixels; } Picture;

static void Blend(int x, int y, unsigned color, float coverage) {
    if (x < 0 || y < 0 || x >= SCREEN_WIDTH || y >= SCREEN_HEIGHT) return;
    const float a = (float) (color >> 24) / 255.0f * coverage;
    for (int i = 0; i < 3; i++) {
        const float c = (float) (color >> (8 * i) & 0xff);
        Screen[y][x][i] = (uint8_t) (c * a + Screen[y][x][i] * (1.0f - a) + 0.5f);
    }
}
int vita2d_init(void) { return 1; }
int vita2d_fini(void) { return 1; }
void vita2d_wait_rendering_done(void) {}
void vita2d_set_clear_color(unsigned color) { ClearColor = color; }
void vita2d_set_vblank_wait(int enable) { (void) enable; }
void vita2d_start_drawing(void) { Sim.textCount = 0; }
void vita2d_end_drawing(void) {}
void vita2d_clear_screen(void) {
    for (int y = 0; y < SCREEN_HEIGHT; y++) for (int x = 0; x < SCREEN_WIDTH; x++) Blend(x, y, ClearColor | 0xff000000u, 1);
}
void vita2d_draw_rectangle(float x, float y, float w, float h, unsigned color) {
    assert(w >= 0 && h >= 0);
    for (int py = (int) lroundf(y); py < (int) lroundf(y + h); py++)
        for (int px = (int) lroundf(x); px < (int) lroundf(x + w); px++) Blend(px, py, color, 1);
}
void vita2d_draw_texture_tint_part(const vita2d_texture *texture, float x, float y, float tx, float ty, float w,
                                   float h, unsigned color) {
    const Picture *t = (const void *) texture;
    assert(x == floorf(x) && y == floorf(y)); /* anything else is blurred on the Vita */
    assert(tx >= 0 && ty >= 0 && tx + w <= (float) t->w && ty + h <= (float) t->h);
    for (int py = 0; py < (int) h; py++) for (int px = 0; px < (int) w; px++) {
        const uint8_t *p = t->pixels + (((int) ty + py) * t->w + (int) tx + px) * 4;
        unsigned mixed = color & 0xff000000u;
        for (int i = 0; i < 3; i++) mixed |= ((color >> (8 * i) & 0xff) * p[i] / 255) << (8 * i);
        Blend((int) x + px, (int) y + py, mixed, (float) p[3] / 255.0f);
    }
}
void vita2d_draw_texture_tint(const vita2d_texture *texture, float x, float y, unsigned color) {
    const Picture *t = (const void *) texture;
    vita2d_draw_texture_tint_part(texture, x, y, 0, 0, (float) t->w, (float) t->h, color);
}
vita2d_texture *vita2d_load_PNG_file(const char *name) {
    /* simulate.py has unpacked the pictures: width, height, RGBA */
    char path[256];
    assert(strncmp(name, "app0:ui/", 8) == 0);
    snprintf(path, sizeof(path), "data/%s.rgba", name + 8);
    FILE *f = fopen(path, "rb");
    if (f == NULL) return NULL;
    Picture *t = calloc(1, sizeof(*t));
    int size[2];
    assert(fread(size, 4, 2, f) == 2);
    t->w = size[0], t->h = size[1];
    t->pixels = malloc((size_t) t->w * (size_t) t->h * 4);
    assert(fread(t->pixels, 4, (size_t) (t->w * t->h), f) == (size_t) (t->w * t->h));
    fclose(f);
    return (vita2d_texture *) t;
}
void vita2d_free_texture(vita2d_texture *texture) { free(((Picture *) (void *) texture)->pixels), free(texture); }
void vita2d_swap_buffers(void) {
    if (Sim.snapshot != NULL) {
        char path[256];
        snprintf(path, sizeof(path), "out/%s.ppm", Sim.snapshot);
        FILE *f = fopen(path, "wb");
        assert(f != NULL);
        fprintf(f, "P6 %d %d 255\n", SCREEN_WIDTH, SCREEN_HEIGHT);
        fwrite(Screen, sizeof(Screen), 1, f);
        fclose(f);
        Sim.snapshot = NULL;
    }
    Sim.now += 16667;
}

/* Text, from glyphs drawn beforehand by simulate.py: left, top, width, height, advance64, pixels */
#define CHARACTERS 256
static struct { int left, top, w, h, advance; uint8_t *pixels; } Letters[TEXT_SIZE_COUNT][CHARACTERS];
bool TextInit(void) {
    FILE *f = fopen("data/font.bin", "rb");
    assert(f != NULL);
    for (int s = 0; s < TEXT_SIZE_COUNT; s++) for (int c = 32; c < CHARACTERS; c++) {
        assert(fread(&Letters[s][c], 4, 5, f) == 5);
        const size_t size = (size_t) (Letters[s][c].w * Letters[s][c].h);
        Letters[s][c].pixels = malloc(size + 1);
        assert(fread(Letters[s][c].pixels, 1, size, f) == size);
    }
    fclose(f);
    return true;
}
void TextQuit(void) { for (int s = 0; s < TEXT_SIZE_COUNT; s++) for (int c = 32; c < CHARACTERS; c++) free(Letters[s][c].pixels); }
void TextBeginFrame(void) {}
static int Text(TextSize size, int x, int y, unsigned color, const char *text, bool draw) {
    int pen = 0;
    for (const uint8_t *s = (const uint8_t *) text; *s; s++) {
        int c = *s;
        if (c >= 0xc0) c = (c & 0x1f) << 6 | (*++s & 0x3f);
        assert(c >= 32 && c < CHARACTERS);
        if (draw) for (int j = 0; j < Letters[size][c].h; j++) for (int i = 0; i < Letters[size][c].w; i++)
            Blend(x + ((pen + 32) >> 6) + Letters[size][c].left + i, y - Letters[size][c].top + j, color,
                  (float) Letters[size][c].pixels[j * Letters[size][c].w + i] / 255.0f);
        pen += Letters[size][c].advance;
    }
    return (pen + 63) >> 6;
}
int TextWidth(TextSize size, const char *text) { return Text(size, 0, 0, 0, text, false); }
void TextDraw(TextSize size, int x, int y, unsigned color, const char *text) {
    const int width = Text(size, x, y, color, text, true);
    /* Nothing may leave the screen or lie on top of other text */
    const int top = y - (size == TEXT_S ? 14 : size == TEXT_M ? 18 : size == TEXT_L ? 23 : 60);
    if (Sim.settled && (x < 0 || x + width > SCREEN_WIDTH)) {
        printf("OFF SCREEN in %s: \"%s\" %d..%d\n", Sim.scene, text, x, x + width), Sim.problems++;
    }
    if (Sim.settled && strstr(text, "...") && !strstr(text, "ing...")) printf("shortened in %s: \"%s\"\n", Sim.scene, text);
    for (int i = 0; i < Sim.textCount && Sim.settled && !Sim.layered; i++) {
        const struct TextBox *b = &Sim.texts[i];
        if (x < b->x1 && b->x0 < x + width && top < b->y1 && b->y0 < y) {
            printf("OVERLAP in %s: \"%s\" and \"%s\"\n", Sim.scene, b->text, text), Sim.problems++;
        }
    }
    if (Sim.textCount < SIM_TEXTS) {
        struct TextBox *b = &Sim.texts[Sim.textCount++];
        b->x0 = x, b->x1 = x + width, b->y0 = top, b->y1 = y;
        snprintf(b->text, sizeof(b->text), "%s", text);
    }
}

/* System */
int scePowerSetArmClockFrequency(int f) { return f; }
int scePowerSetBusClockFrequency(int f) { return f; }
int scePowerSetGpuClockFrequency(int f) { return f; }
int sceKernelPowerTick(SceKernelPowerTickType type) { return (int) type; }
SceUInt64 sceKernelGetProcessTimeWide(void) { return Sim.now; }
int sceKernelExitProcess(int result) { return result; }
int sceKernelGetRandomNumber(void *out, SceSize size) { memset(out, 0x35, size); return 0; }
int sceSysmoduleLoadModule(SceSysmoduleModuleId id) { (void) id; return 0; }
int sceNetInit(SceNetInitParam *param) { free(param->memory); return 0; }
int sceNetCtlInit(void) { return 0; }
int sceNetCtlInetGetState(int *state) { *state = Sim.wifi ? SCE_NETCTL_STATE_CONNECTED : 0; return 0; }
int sceNetCtlInetGetInfo(int code, SceNetCtlInfo *info) { (void) code; strcpy(info->ip_address, "192.0.2.77"); return 0; }
int sceShellUtilInitEvents(int unk) { return unk; }
int sceShellUtilLock(SceShellUtilLockType type) { (void) type; return 0; }
int sceShellUtilUnlock(SceShellUtilLockType type) { (void) type; return 0; }
SceUID sceIoOpen(const char *file, int flags, SceMode mode) {
    (void) file, (void) mode;
    Sim.configFile = fopen("out/config.bin", (flags & SCE_O_WRONLY) ? "wb" : "rb");
    return Sim.configFile != NULL ? 3 : -1;
}
int sceIoClose(SceUID fd) { (void) fd; return fclose(Sim.configFile); }
SceSSize sceIoRead(SceUID fd, void *buf, SceSize size) { (void) fd; return (SceSSize) fread(buf, 1, size, Sim.configFile); }
SceSSize sceIoWrite(SceUID fd, const void *buf, SceSize size) { (void) fd; Sim.saves++; return (SceSSize) fwrite(buf, 1, size, Sim.configFile); }
int sceIoMkdir(const char *dir, SceMode mode) { (void) dir, (void) mode; return 0; }

/* Controls */
int sceCtrlSetSamplingMode(SceCtrlPadInputMode mode) { (void) mode; return 0; }
int sceCtrlPeekBufferPositive(int port, SceCtrlData *pad, int count) {
    (void) port;
    memset(pad, 0, sizeof(*pad));
    pad->lx = pad->ly = pad->rx = pad->ry = 128;
    pad->buttons = SimNextFrame();
    return count;
}
int sceCtrlPeekBufferPositiveExt2(int port, SceCtrlData *pad, int count) { (void) port; memset(pad, 0, sizeof(*pad)); return count; }
int sceTouchSetSamplingState(SceUInt32 port, SceTouchSamplingState state) { (void) port, (void) state; return 0; }
int sceTouchGetPanelInfo(SceUInt32 port, SceTouchPanelInfo *info) { (void) port, (void) info; return -1; }
int sceTouchPeek(SceUInt32 port, SceTouchData *data, SceUInt32 count) {
    memset(data, 0, sizeof(*data));
    const bool rear = port == SCE_TOUCH_PORT_BACK;
    data->reportNum = rear ? Sim.rearFingers : Sim.touching;
    for (int i = 0; i < (int) data->reportNum; i++) {
        data->report[i].x = (SceInt16) (rear ? 250 + i * 1400 : Sim.touchX * 2);
        data->report[i].y = (SceInt16) (rear ? 340 + i * 120 : Sim.touchY * 2);
    }
    return (int) count;
}

/* Gamepad, picture and sound of the stream */
IHS_HIDProvider *VitaHIDProviderCreate(void) { return calloc(1, sizeof(IHS_HIDProvider)); }
void VitaHIDProviderDestroy(IHS_HIDProvider *provider) { free(provider); }
void VitaHIDSetState(uint16_t buttons, const int16_t axes[VITA_HID_AXIS_COUNT]) { Sim.padButtons = buttons; (void) axes; }
const IHS_StreamAudioCallbacks AudioCallbacks;
void AudioSetBufferMs(int ms) { (void) ms; }
const IHS_StreamVideoCallbacks VideoCallbacks;
bool VideoInit(void) { return true; }
void VideoQuit(void) {}
void VideoClearError(void) { Sim.videoError = ""; }
const char *VideoGetError(void) { return Sim.videoError; }
VideoRect VideoGetRect(void) {
    const float h = Sim.letterbox ? 400 : 544;
    return (VideoRect) {0, (544 - h) / 2, 960, h};
}
bool VideoDraw(void) {
    if (!Sim.picture) return false;
    for (int y = 0; y < SCREEN_HEIGHT; y++) for (int x = 0; x < SCREEN_WIDTH; x++)
        Blend(x, y, RGBA8(80 + y / 5, 60 + x / 12, 110, 255), 1);
    return true;
}
void VideoGetStats(VideoStats *stats) { *stats = Sim.stats; }

/* Streaming library: remembers what the app asked for and lets the script answer */
static const IHS_ClientDiscoveryCallbacks *Discovery;
static const IHS_ClientAuthorizationCallbacks *Authorization;
static const IHS_ClientStreamingCallbacks *Streaming;
static const IHS_StreamSessionCallbacks *SessionEvents;
#define CLIENT ((IHS_Client *) 1)
#define SESSION ((IHS_Session *) 2)
void IHS_Init(void) {}
void IHS_Quit(void) {}
IHS_Client *IHS_ClientCreate(const IHS_ClientConfig *config) { (void) config; return CLIENT; }
void IHS_ClientSetLogFunction(IHS_Client *c, IHS_LogFunction *f) { (void) c, (void) f; }
void IHS_ClientSetDiscoveryCallbacks(IHS_Client *c, const IHS_ClientDiscoveryCallbacks *f, void *u) { (void) c, (void) u; Discovery = f; }
void IHS_ClientSetAuthorizationCallbacks(IHS_Client *c, const IHS_ClientAuthorizationCallbacks *f, void *u) { (void) c, (void) u; Authorization = f; }
void IHS_ClientSetStreamingCallbacks(IHS_Client *c, const IHS_ClientStreamingCallbacks *f, void *u) { (void) c, (void) u; Streaming = f; }
bool IHS_ClientStartDiscovery(IHS_Client *c, uint32_t interval) { (void) c, (void) interval; Sim.discovering = true; return true; }
bool IHS_ClientStopDiscovery(IHS_Client *c) { (void) c; Sim.discovering = false; return true; }
void IHS_ClientStop(IHS_Client *c) { (void) c; }
void IHS_ClientThreadedJoin(IHS_Client *c) { (void) c; }
void IHS_ClientDestroy(IHS_Client *c) { (void) c; }
void IHS_ClientGetSecretKey(IHS_Client *c, uint8_t *key) { (void) c; memset(key, 7, 32); }
bool IHS_ClientStreamingRequest(IHS_Client *c, const IHS_HostInfo *host, const IHS_StreamingRequest *request) {
    (void) c, (void) request;
    if (Sim.requestRunning) return false;
    Sim.requestRunning = true;
    Sim.requestHost = *host;
    Sim.requests++;
    return true;
}
bool IHS_ClientAuthorizationRequest(IHS_Client *c, const IHS_HostInfo *host, const char *pin) {
    (void) c;
    Sim.pairing = true;
    Sim.pairingHost = *host;
    snprintf(Sim.pin, sizeof(Sim.pin), "%s", pin);
    return true;
}
bool IHS_ClientAuthorizationCancel(IHS_Client *c) { (void) c; Sim.pairing = false; return true; }
IHS_Session *IHS_SessionCreate(const IHS_ClientConfig *config, const IHS_SessionInfo *info) { (void) config, (void) info; Sim.sessions++; return SESSION; }
void IHS_SessionSetLogFunction(IHS_Session *s, IHS_LogFunction *f) { (void) s, (void) f; }
void IHS_SessionSetSessionCallbacks(IHS_Session *s, const IHS_StreamSessionCallbacks *f, void *u) { (void) s, (void) u; SessionEvents = f; }
void IHS_SessionSetVideoCallbacks(IHS_Session *s, const IHS_StreamVideoCallbacks *f, void *u) { (void) s, (void) f, (void) u; }
void IHS_SessionSetAudioCallbacks(IHS_Session *s, const IHS_StreamAudioCallbacks *f, void *u) { (void) s, (void) f, (void) u; }
void IHS_SessionSetInputCallbacks(IHS_Session *s, const IHS_StreamInputCallbacks *f, void *u) { (void) s, (void) u; Sim.input = f; }
void IHS_SessionHIDAddProvider(IHS_Session *s, IHS_HIDProvider *p) { (void) s, (void) p; }
bool IHS_SessionHIDNotifyDeviceChange(IHS_Session *s) { (void) s; return true; }
bool IHS_SessionConnect(IHS_Session *s) { (void) s; return true; }
void IHS_SessionDisconnect(IHS_Session *s) { (void) s; Sim.disconnects++; }
void IHS_SessionInterrupt(IHS_Session *s) { (void) s; Sim.interrupts++; }
void IHS_SessionThreadedJoin(IHS_Session *s) { (void) s; }
void IHS_SessionDestroy(IHS_Session *s) { (void) s; Sim.sessions--; }
bool IHS_SessionSendMousePosition(IHS_Session *s, float x, float y) { (void) s, (void) x, (void) y; return true; }
bool IHS_SessionSendMouseDown(IHS_Session *s, IHS_StreamInputMouseButton b) { (void) s, (void) b; return true; }
bool IHS_SessionSendMouseUp(IHS_Session *s, IHS_StreamInputMouseButton b) { (void) s, (void) b; return true; }
bool IHS_SessionSendKeyDown(IHS_Session *s, uint32_t key) { (void) s; Sim.keyDowns++; Sim.lastKey = (int) key; return true; }
bool IHS_SessionSendKeyUp(IHS_Session *s, uint32_t key) { (void) s, (void) key; return true; }
void IHS_VitaNetStats(unsigned *packets, unsigned *bytes, unsigned *errors, int *buffer) { *packets = *bytes = *errors = 0; *buffer = 0; }

void SimDiscover(const IHS_HostInfo *host) { if (Sim.discovering) Discovery->discovered(CLIENT, host, NULL); }
void SimAnswer(IHS_StreamingResult result) {
    assert(Sim.requestRunning);
    const IHS_HostInfo host = Sim.requestHost;
    const uint8_t key[32] = {1};
    if (result == IHS_StreamingSuccess) Streaming->success(CLIENT, &host, &host.address, key, sizeof(key), NULL);
    else Streaming->failed(CLIENT, &host, result, NULL);
    Sim.requestRunning = false;
}
void SimPaired(IHS_AuthorizationResult result) {
    assert(Sim.pairing);
    Sim.pairing = false;
    if (result == IHS_AuthorizationSuccess) Authorization->success(CLIENT, &Sim.pairingHost, 42, NULL);
    else Authorization->failed(CLIENT, &Sim.pairingHost, result, NULL);
}
void SimSession(bool connected) {
    if (connected) SessionEvents->connected(SESSION, NULL);
    else SessionEvents->disconnected(SESSION, NULL), SessionEvents->finalized(SESSION, NULL);
}
