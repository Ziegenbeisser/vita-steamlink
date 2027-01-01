/*
 * Vita Steam Link - a Steam Remote Play client for PS Vita.
 *
 * The protocol work is done by ihslib; this file is the app around it: host
 * discovery, pairing, starting a stream, and the per-frame loop.
 *
 * ihslib calls back on its own threads. Those callbacks only record what
 * happened in `Events`; every decision and every ihslib call that changes
 * state is made from the main loop.
 */
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/rng.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/power.h>
#include <psp2/sysmodule.h>
#include <vita2d.h>

#include "ihslib.h"

#include "audio.h"
#include "config.h"
#include "input.h"
#include "log.h"
#include "platform/hid_vita.h"
#include "screens.h"
#include "settings.h"
#include "text.h"
#include "ui.h"
#include "video.h"

/* From src/platform/ihs_net_vita.c: traffic since the last call, and the socket's receive buffer */
void IHS_VitaNetStats(unsigned *packets, unsigned *bytes, unsigned *errors, int *receiveBuffer);

/* Internal to ihslib; used only as a last resort when a host stops answering */
void IHS_SessionInterrupt(IHS_Session *session);

unsigned int _newlib_heap_size_user = 48 * 1024 * 1024;
unsigned int sceUserMainThreadStackSize = 1024 * 1024;

#define NET_MEMORY_SIZE (4 * 1024 * 1024)
#define DEVICE_NAME "PS Vita"

#define MAX_HOSTS 8
#define DISCOVERY_INTERVAL_MS 2000
#define HOST_EXPIRY_US (10 * 1000000ull)
#define STOP_TIMEOUT_US (3 * 1000000ull)

#define NETWORK_CHECK_US 500000ull

typedef enum AppState {
    APP_HOSTS,
    APP_REQUESTING,
    APP_PAIRING,
    APP_STREAMING,
    APP_STOPPING,
    APP_MESSAGE,
    APP_SETTINGS,
} AppState;

typedef struct HostEntry {
    IHS_HostInfo info;
    uint64_t lastSeen;
} HostEntry;

/* Everything the ihslib threads report back, guarded by `lock` */
static struct {
    pthread_mutex_t lock;

    HostEntry hosts[MAX_HOSTS];
    int hostCount;

    bool authDone;
    IHS_AuthorizationResult authResult;
    uint64_t authSteamId;

    bool streamDone;
    /* Which host answered: the answer to a canceled request can still come in later */
    uint64_t streamHostId;
    IHS_StreamingResult streamResult;
    IHS_SocketAddress streamAddress;
    uint8_t sessionKey[32];
    size_t sessionKeyLen;

    bool sessionConnected;
    bool sessionDisconnected;
    bool sessionFinalized;

    bool cursorVisible;
    float cursorX, cursorY;
} Events = {.lock = PTHREAD_MUTEX_INITIALIZER};

static AppConfig Config;
static IHS_ClientConfig ClientConfig;
static IHS_Client *Client;
static IHS_Session *Session;
static IHS_HIDProvider *HIDProvider;

static AppState State = APP_HOSTS;
/* The list as it was last shown. The selection follows the computer, not its place in the list. */
static HostEntry Hosts[MAX_HOSTS];
static int HostCount;
static int Selected;
static uint64_t SelectedId;
static float SelectedPosition;
static IHS_HostInfo TargetHost;
/* A streaming or authorization request that ihslib wasn't ready to take yet */
static bool PendingStreamRequest, PendingAuthRequest;
static char Pin[8];
static bool SessionReady;
static uint64_t StopRequestedAt;
static float QuitHold;

typedef enum MessageKind {
    MESSAGE_ERROR, /* the connection failed: try again or go back */
    MESSAGE_ENDED, /* nothing went wrong */
    MESSAGE_FATAL, /* the app cannot go on */
} MessageKind;

static struct {
    MessageKind kind;
    MessageText text;
    char detail[96];
} Message;

static struct {
    bool connected;
    char address[16];
    uint64_t checkedAt;
} Network;

/* Client callbacks (ihslib client thread) */

static void OnHostDiscovered(IHS_Client *client, const IHS_HostInfo *host, void *context) {
    (void) client;
    (void) context;
    uint64_t now = sceKernelGetProcessTimeWide();
    pthread_mutex_lock(&Events.lock);
    int index = -1;
    for (int i = 0; i < Events.hostCount; i++) {
        if (Events.hosts[i].info.clientId == host->clientId) {
            index = i;
            break;
        }
    }
    if (index < 0 && Events.hostCount < MAX_HOSTS) {
        index = Events.hostCount++;
    }
    if (index >= 0) {
        Events.hosts[index].info = *host;
        Events.hosts[index].lastSeen = now;
    }
    pthread_mutex_unlock(&Events.lock);
}

static void OnAuthorizationSuccess(IHS_Client *client, const IHS_HostInfo *host, uint64_t steamId, void *context) {
    (void) client;
    (void) host;
    (void) context;
    pthread_mutex_lock(&Events.lock);
    Events.authDone = true;
    Events.authResult = IHS_AuthorizationSuccess;
    Events.authSteamId = steamId;
    pthread_mutex_unlock(&Events.lock);
}

static void OnAuthorizationFailed(IHS_Client *client, const IHS_HostInfo *host, IHS_AuthorizationResult result,
                                  void *context) {
    (void) client;
    (void) host;
    (void) context;
    pthread_mutex_lock(&Events.lock);
    Events.authDone = true;
    Events.authResult = result;
    pthread_mutex_unlock(&Events.lock);
}

static void OnStreamingSuccess(IHS_Client *client, const IHS_HostInfo *host, const IHS_SocketAddress *address,
                               const uint8_t *sessionKey, size_t sessionKeyLen, void *context) {
    (void) client;
    (void) context;
    pthread_mutex_lock(&Events.lock);
    Events.streamDone = true;
    Events.streamHostId = host->clientId;
    if (sessionKeyLen > sizeof(Events.sessionKey)) {
        Events.streamResult = IHS_StreamingFailed;
    } else {
        Events.streamResult = IHS_StreamingSuccess;
        Events.streamAddress = *address;
        Events.sessionKeyLen = sessionKeyLen;
        memcpy(Events.sessionKey, sessionKey, sessionKeyLen);
    }
    pthread_mutex_unlock(&Events.lock);
}

static void OnStreamingFailed(IHS_Client *client, const IHS_HostInfo *host, IHS_StreamingResult result,
                              void *context) {
    (void) client;
    (void) context;
    pthread_mutex_lock(&Events.lock);
    Events.streamDone = true;
    Events.streamHostId = host->clientId;
    Events.streamResult = result;
    pthread_mutex_unlock(&Events.lock);
}

static const IHS_ClientDiscoveryCallbacks DiscoveryCallbacks = {
        .discovered = OnHostDiscovered,
};

static const IHS_ClientAuthorizationCallbacks AuthorizationCallbacks = {
        .success = OnAuthorizationSuccess,
        .failed = OnAuthorizationFailed,
};

static const IHS_ClientStreamingCallbacks StreamingCallbacks = {
        .success = OnStreamingSuccess,
        .failed = OnStreamingFailed,
};

/* Session callbacks (ihslib session threads) */

static void OnSessionConfiguring(IHS_Session *session, IHS_SessionConfig *config, void *context) {
    (void) session;
    (void) context;
    const ConfigResolution *resolution = &ConfigResolutions[Config.resolution];
    config->enableAudio = Config.audioEnabled;
    /* The Vita's hardware decoder is H.264 only */
    config->enableHevc = false;
    config->maxWidth = resolution->width;
    config->maxHeight = resolution->height;
    config->maxFramerate = (uint32_t) ConfigFramerates[Config.framerate];
    config->maxBitrateKbps = ConfigBitratesKbps[Config.bitrate];
}

static void OnSessionConnected(IHS_Session *session, void *context) {
    (void) session;
    (void) context;
    pthread_mutex_lock(&Events.lock);
    Events.sessionConnected = true;
    pthread_mutex_unlock(&Events.lock);
}

static void OnSessionDisconnected(IHS_Session *session, void *context) {
    (void) session;
    (void) context;
    pthread_mutex_lock(&Events.lock);
    Events.sessionDisconnected = true;
    pthread_mutex_unlock(&Events.lock);
}

static void OnSessionFinalized(IHS_Session *session, void *context) {
    (void) session;
    (void) context;
    pthread_mutex_lock(&Events.lock);
    Events.sessionFinalized = true;
    pthread_mutex_unlock(&Events.lock);
}

static const IHS_StreamSessionCallbacks SessionCallbacks = {
        .configuring = OnSessionConfiguring,
        .connected = OnSessionConnected,
        .disconnected = OnSessionDisconnected,
        .finalized = OnSessionFinalized,
};

/* The host draws no cursor into the video, it tells the client where to put one */

static bool OnSetCursor(IHS_Session *session, uint64_t cursorId, void *context) {
    (void) session;
    (void) cursorId;
    (void) context;
    /* Claim to have every cursor image; a plain marker is drawn instead */
    return true;
}

static void OnShowCursor(IHS_Session *session, float x, float y, void *context) {
    (void) session;
    (void) context;
    pthread_mutex_lock(&Events.lock);
    Events.cursorVisible = true;
    Events.cursorX = x;
    Events.cursorY = y;
    pthread_mutex_unlock(&Events.lock);
}

static void OnHideCursor(IHS_Session *session, void *context) {
    (void) session;
    (void) context;
    pthread_mutex_lock(&Events.lock);
    Events.cursorVisible = false;
    pthread_mutex_unlock(&Events.lock);
}

static const IHS_StreamInputCallbacks InputCallbacks = {
        .setCursor = OnSetCursor,
        .showCursor = OnShowCursor,
        .hideCursor = OnHideCursor,
};

/* App logic (main thread) */

static void SetState(AppState state) {
    /* The plate with the computer's name stays where it is from the list to the first picture */
    if (state != State && state != APP_REQUESTING && state != APP_STREAMING && state != APP_STOPPING) UiEnter();
    State = state;
}

static void ShowMessage(MessageKind kind, MessageText text) {
    Message.kind = kind;
    Message.text = text;
    Message.detail[0] = '\0';
    SetState(APP_MESSAGE);
    AppLog("%s: %s", text.title, text.text);
}

static void ShowFailure(MessageText text, int code) {
    ShowMessage(MESSAGE_ERROR, text);
    snprintf(Message.detail, sizeof(Message.detail), "%s, code %d", TargetHost.hostname, code);
    AppLog("%s", Message.detail);
}

static MessageText StreamingResultText(IHS_StreamingResult result) {
    switch (result) {
        case IHS_StreamingScreenLocked:
            return (MessageText) {"The computer is locked",
                                  "Sign in on the computer so that its desktop is showing, then try again."};
        case IHS_StreamingBusy:
            return (MessageText) {"Another stream is running",
                                  "The computer is already streaming to a different device. End that stream first."};
        case IHS_StreamingDisabled:
            return (MessageText) {"Remote Play is off",
                                  "On the computer, open Steam, Settings, Remote Play and switch it on."};
        case IHS_StreamingBroadcastingActive:
        case IHS_StreamingVRActive:
            return (MessageText) {"The computer is in use",
                                  "It is broadcasting, or VR is running. End that, then try again."};
        case IHS_StreamingPINRequired:
            return (MessageText) {"A security code is set",
                                  "This app cannot send one. Remove the code in Steam under Settings, Remote Play, "
                                  "then try again."};
        case IHS_StreamingTimeout:
            return (MessageText) {"No answer",
                                  "The computer did not reply in time. Check that it is awake and that Steam is "
                                  "running."};
        case IHS_StreamingCanceled:
            return (MessageText) {"The stream did not start", "The computer canceled the request."};
        case IHS_StreamingDriversNotInstalled:
            return (MessageText) {"The stream did not start",
                                  "Steam's streaming drivers are not installed on the computer."};
        case IHS_StreamingTransportUnavailable:
            return (MessageText) {"The stream did not start", "The computer offers no direct connection over UDP."};
        case IHS_StreamingInvisible:
            return (MessageText) {"The stream did not start", "The computer is invisible on the network."};
        case IHS_StreamingGameLaunchFailed:
            return (MessageText) {"The stream did not start", "The computer could not launch the game."};
        default:
            return (MessageText) {"The stream did not start", "The computer refused the request."};
    }
}

static MessageText AuthorizationResultText(IHS_AuthorizationResult result) {
    switch (result) {
        case IHS_AuthorizationDenied:
            return (MessageText) {"The PIN did not match",
                                  "Try again to get a new PIN, and type it exactly as the Vita shows it."};
        case IHS_AuthorizationNotLoggedIn:
        case IHS_AuthorizationOffline:
            return (MessageText) {"Steam is not online",
                                  "Sign in to Steam on the computer and leave offline mode, then try again."};
        case IHS_AuthorizationBusy:
            return (MessageText) {"Pairing did not work", "The computer is busy."};
        case IHS_AuthorizationTimedOut:
            return (MessageText) {"Pairing did not work", "Nobody entered the PIN in time. Try again to get a new one."};
        case IHS_AuthorizationCanceled:
            return (MessageText) {"Pairing did not work", "It was canceled on the computer."};
        default:
            return (MessageText) {"Pairing did not work", "The computer refused the request."};
    }
}

static bool SendStreamingRequest(void) {
    const ConfigResolution *resolution = &ConfigResolutions[Config.resolution];
    IHS_StreamingRequest request;
    memset(&request, 0, sizeof(request));
    request.streamingEnable.video = true;
    request.streamingEnable.audio = Config.audioEnabled;
    request.streamingEnable.input = true;
    request.maxResolution.x = resolution->width;
    request.maxResolution.y = resolution->height;
    request.audioChannelCount = 2;
    request.streamingInterface = IHS_StreamInterfaceDefault;
    return IHS_ClientStreamingRequest(Client, &TargetHost, &request);
}

static void BeginConnect(const IHS_HostInfo *host) {
    TargetHost = *host;
    pthread_mutex_lock(&Events.lock);
    Events.streamDone = false;
    Events.authDone = false;
    pthread_mutex_unlock(&Events.lock);
    PendingAuthRequest = false;
    PendingStreamRequest = !SendStreamingRequest();
    SetState(APP_REQUESTING);
    AppLog("Requesting stream from %s", host->hostname);
}

static void BeginPairing(void) {
    uint32_t random = 0;
    sceKernelGetRandomNumber(&random, sizeof(random));
    snprintf(Pin, sizeof(Pin), "%04u", (unsigned) (random % 10000));
    pthread_mutex_lock(&Events.lock);
    Events.authDone = false;
    pthread_mutex_unlock(&Events.lock);
    PendingAuthRequest = !IHS_ClientAuthorizationRequest(Client, &TargetHost, Pin);
    SetState(APP_PAIRING);
    AppLog("Pairing with %s, PIN %s, device ID %llu", TargetHost.hostname, Pin,
           (unsigned long long) Config.deviceId);
}

static void DestroySession(void) {
    InputStreamEnd();
    if (Session == NULL) return;
    IHS_SessionThreadedJoin(Session);
    IHS_SessionDestroy(Session);
    Session = NULL;
    if (HIDProvider != NULL) {
        VitaHIDProviderDestroy(HIDProvider);
        HIDProvider = NULL;
    }
    SessionReady = false;
}

static bool StartSession(void) {
    IHS_SessionInfo info;
    memset(&info, 0, sizeof(info));
    pthread_mutex_lock(&Events.lock);
    info.address = Events.streamAddress;
    info.sessionKeyLen = Events.sessionKeyLen;
    memcpy(info.sessionKey, Events.sessionKey, Events.sessionKeyLen);
    Events.sessionConnected = false;
    Events.sessionDisconnected = false;
    Events.sessionFinalized = false;
    Events.cursorVisible = false;
    pthread_mutex_unlock(&Events.lock);
    info.steamId = Config.steamId;

    IHS_ClientStopDiscovery(Client);
    InputStreamBegin(&Config);
    VideoClearError();
    QuitHold = 0.0f;
    AudioSetBufferMs(ConfigAudioBuffersMs[Config.audioBuffer]);
    SessionReady = false;

    Session = IHS_SessionCreate(&ClientConfig, &info);
    IHS_SessionSetLogFunction(Session, LogIHS);
    IHS_SessionSetSessionCallbacks(Session, &SessionCallbacks, NULL);
    IHS_SessionSetVideoCallbacks(Session, &VideoCallbacks, NULL);
    IHS_SessionSetAudioCallbacks(Session, &AudioCallbacks, NULL);
    IHS_SessionSetInputCallbacks(Session, &InputCallbacks, NULL);
    HIDProvider = VitaHIDProviderCreate();
    IHS_SessionHIDAddProvider(Session, HIDProvider);
    if (!IHS_SessionConnect(Session)) {
        InputStreamEnd();
        IHS_SessionDestroy(Session);
        Session = NULL;
        VitaHIDProviderDestroy(HIDProvider);
        HIDProvider = NULL;
        return false;
    }
    return true;
}

static void ReturnToHosts(void) {
    /* Discovery was off during the stream. Give the known computers time to show up again. */
    const uint64_t now = sceKernelGetProcessTimeWide();
    pthread_mutex_lock(&Events.lock);
    for (int i = 0; i < Events.hostCount; i++) Events.hosts[i].lastSeen = now;
    pthread_mutex_unlock(&Events.lock);
    IHS_ClientStartDiscovery(Client, DISCOVERY_INTERVAL_MS);
}

/* Takes over what discovery found, and keeps the selection on the same computer */
static void RefreshHosts(void) {
    uint64_t now = sceKernelGetProcessTimeWide();
    pthread_mutex_lock(&Events.lock);
    for (int i = 0; i < Events.hostCount;) {
        if (now > Events.hosts[i].lastSeen + HOST_EXPIRY_US) {
            memmove(&Events.hosts[i], &Events.hosts[i + 1], sizeof(HostEntry) * (Events.hostCount - i - 1));
            Events.hostCount--;
        } else {
            i++;
        }
    }
    HostCount = Events.hostCount;
    memcpy(Hosts, Events.hosts, sizeof(HostEntry) * HostCount);
    pthread_mutex_unlock(&Events.lock);

    for (int i = 0; i < HostCount; i++) {
        if (Hosts[i].info.clientId != SelectedId) continue;
        /* Its place may have changed, which is not a move the user made */
        SelectedPosition += (float) (i - Selected);
        Selected = i;
        return;
    }
    if (Selected >= HostCount) Selected = HostCount > 0 ? HostCount - 1 : 0;
    SelectedPosition = (float) Selected;
    SelectedId = HostCount > 0 ? Hosts[Selected].info.clientId : 0;
}

static void UpdateHosts(uint32_t pressed) {
    RefreshHosts();
    if (pressed & SCE_CTRL_TRIANGLE) {
        SettingsOpen(&Config);
        SetState(APP_SETTINGS);
        return;
    }
    if (HostCount == 0 || !Network.connected) return;
    if ((pressed & SCE_CTRL_UP) && Selected > 0) Selected--;
    if ((pressed & SCE_CTRL_DOWN) && Selected < HostCount - 1) Selected++;
    SelectedId = Hosts[Selected].info.clientId;
    if (pressed & SCE_CTRL_CROSS) BeginConnect(&Hosts[Selected].info);
}

static void UpdateRequesting(uint32_t pressed) {
    if (pressed & SCE_CTRL_CIRCLE) {
        /* ihslib cannot take a request back. Its answer is ignored when it comes. */
        AppLog("Request canceled by the user");
        PendingStreamRequest = false;
        SetState(APP_HOSTS);
        return;
    }
    pthread_mutex_lock(&Events.lock);
    bool done = Events.streamDone && Events.streamHostId == TargetHost.clientId;
    IHS_StreamingResult result = Events.streamResult;
    Events.streamDone = false;
    pthread_mutex_unlock(&Events.lock);
    if (!done) {
        /* An earlier, canceled request may still be running */
        if (PendingStreamRequest) PendingStreamRequest = !SendStreamingRequest();
        return;
    }
    PendingStreamRequest = false;

    if (result == IHS_StreamingSuccess) {
        if (StartSession()) {
            SetState(APP_STREAMING);
        } else {
            ShowMessage(MESSAGE_ERROR, (MessageText) {"The stream did not start",
                                                      "The connection to the computer could not be set up."});
            ReturnToHosts();
        }
    } else if (result == IHS_StreamingUnauthorized) {
        BeginPairing();
    } else {
        ShowFailure(StreamingResultText(result), (int) result);
    }
}

static void UpdatePairing(uint32_t pressed) {
    if (PendingAuthRequest) {
        PendingAuthRequest = !IHS_ClientAuthorizationRequest(Client, &TargetHost, Pin);
    }
    if (pressed & SCE_CTRL_CIRCLE) {
        IHS_ClientAuthorizationCancel(Client);
        SetState(APP_HOSTS);
        return;
    }
    pthread_mutex_lock(&Events.lock);
    bool done = Events.authDone;
    IHS_AuthorizationResult result = Events.authResult;
    uint64_t steamId = Events.authSteamId;
    Events.authDone = false;
    pthread_mutex_unlock(&Events.lock);
    if (!done) return;

    if (result == IHS_AuthorizationSuccess) {
        Config.steamId = steamId;
        /* Pairing negotiates the secret key with the host, so it has to be kept for later
         * sessions. ClientConfig points at this copy, which is what new sessions are given. */
        IHS_ClientGetSecretKey(Client, Config.secretKey);
        ConfigSave(&Config);
        AppLog("Paired with %s", TargetHost.hostname);
        pthread_mutex_lock(&Events.lock);
        Events.streamDone = false;
        pthread_mutex_unlock(&Events.lock);
        PendingStreamRequest = !SendStreamingRequest();
        SetState(APP_REQUESTING);
    } else {
        ShowFailure(AuthorizationResultText(result), (int) result);
    }
}

static void UpdateStreaming(const SceCtrlData *pad) {
    pthread_mutex_lock(&Events.lock);
    bool connected = Events.sessionConnected;
    bool finalized = Events.sessionFinalized;
    Events.sessionConnected = false;
    pthread_mutex_unlock(&Events.lock);

    if (finalized) {
        const char *videoError = VideoGetError();
        bool stopping = State == APP_STOPPING;
        DestroySession();
        if (videoError[0] != '\0') {
            ShowMessage(MESSAGE_ERROR, (MessageText) {"The picture cannot be shown", videoError});
        } else if (!stopping) {
            ShowMessage(MESSAGE_ENDED, (MessageText) {"The stream ended",
                                                      "Steam closed the connection, or the computer went to sleep."});
        } else {
            SetState(APP_HOSTS);
        }
        ReturnToHosts();
        return;
    }

    if (State == APP_STOPPING) {
        /* A host that vanished never acknowledges the disconnect */
        if (StopRequestedAt != 0 && sceKernelGetProcessTimeWide() - StopRequestedAt > STOP_TIMEOUT_US) {
            AppLog("Host did not acknowledge disconnect, interrupting session");
            IHS_SessionInterrupt(Session);
            StopRequestedAt = 0;
        }
        return;
    }

    static uint64_t lastNetLog;
    uint64_t now = sceKernelGetProcessTimeWide();
    if (now - lastNetLog >= 5000000) {
        unsigned packets, bytes, errors;
        int receiveBuffer;
        IHS_VitaNetStats(&packets, &bytes, &errors, &receiveBuffer);
        if (lastNetLog != 0) {
            AppLog("Net: %u packets, %u kbit/s received, %u socket errors, receive buffer %d bytes", packets / 5,
                   bytes / 625, errors, receiveBuffer);
        }
        lastNetLog = now;
    }
    if (connected) {
        /* Announce the virtual gamepad now that the control channel is up */
        IHS_SessionHIDNotifyDeviceChange(Session);
        SessionReady = true;
    }
    const bool quit = InputUpdateQuit(pad, &QuitHold);
    if (SessionReady) InputStreamUpdate(Session, &Config, pad);
    if (quit) {
        AppLog("Stopping stream on user request");
        IHS_SessionDisconnect(Session);
        StopRequestedAt = sceKernelGetProcessTimeWide();
        SetState(APP_STOPPING);
    }
}

static void CheckNetwork(void) {
    const uint64_t now = sceKernelGetProcessTimeWide();
    if (Network.checkedAt != 0 && now - Network.checkedAt < NETWORK_CHECK_US) return;
    Network.checkedAt = now;
    SceNetCtlInfo info;
    int state = 0;
    Network.connected = sceNetCtlInetGetState(&state) >= 0 && state == SCE_NETCTL_STATE_CONNECTED &&
                        sceNetCtlInetGetInfo(SCE_NETCTL_INFO_GET_IP_ADDRESS, &info) >= 0;
    if (Network.connected) snprintf(Network.address, sizeof(Network.address), "%s", info.ip_address);
}

/* Drawing */

static void DrawHosts(void) {
    char summary[48];
    if (!Network.connected) {
        ScreenNoWifi();
        return;
    }
    const ConfigResolution *resolution = &ConfigResolutions[Config.resolution];
    snprintf(summary, sizeof(summary), "%d\xc3\x97%d  %d fps  %d Mbit/s", resolution->width, resolution->height,
             ConfigFramerates[Config.framerate], ConfigBitratesKbps[Config.bitrate] / 1000);
    if (HostCount == 0) {
        ScreenSearching(summary);
        return;
    }
    HostRow rows[MAX_HOSTS];
    for (int i = 0; i < HostCount; i++) {
        const uint8_t *ip = Hosts[i].info.address.ip.v4.data;
        rows[i].name = Hosts[i].info.hostname;
        rows[i].inGame = Hosts[i].info.gamesRunning;
        snprintf(rows[i].address, sizeof(rows[i].address), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    }
    UiEase(&SelectedPosition, (float) Selected);
    ScreenHosts(rows, HostCount, SelectedPosition, summary);
}

/* Black around a picture that does not fill the screen */
static void DrawBars(VideoRect rect) {
    const unsigned int black = RGBA8(0, 0, 0, 0xff);
    if (rect.y > 0) {
        UiRect(0, 0, SCREEN_WIDTH, rect.y, black);
        UiRect(0, rect.y + rect.h, SCREEN_WIDTH, SCREEN_HEIGHT - rect.y - rect.h, black);
    }
    if (rect.x > 0) {
        UiRect(0, rect.y, rect.x, rect.h, black);
        UiRect(rect.x + rect.w, rect.y, SCREEN_WIDTH - rect.x - rect.w, rect.h, black);
    }
}

static void DrawStreaming(void) {
    if (!VideoDraw()) {
        ScreenHeader(Network.connected ? Network.address : NULL);
        ScreenStarting(TargetHost.hostname, Config.psButton, QuitHold);
        return;
    }
    UiSetMoving(false);
    const VideoRect rect = VideoGetRect();
    DrawBars(rect);
    pthread_mutex_lock(&Events.lock);
    bool cursorVisible = Events.cursorVisible;
    float cursorX = Events.cursorX, cursorY = Events.cursorY;
    pthread_mutex_unlock(&Events.lock);
    if (cursorVisible) ScreenPointer(rect.x + cursorX * rect.w, rect.y + cursorY * rect.h);
    if (Config.showStats) {
        VideoStats stats;
        VideoGetStats(&stats);
        ScreenStats(&stats, ConfigFramerates[Config.framerate]);
    }
    if (QuitHold > 0.0f) UiHoldBar(QuitHold, "Keep holding to quit");
}

static void DrawMessage(void) {
    static const Hint Fatal[] = {{{BUTTON_CROSS}, 1, "Close the app", NULL}};
    const Hint hints[] = {{{BUTTON_CROSS}, 1, Message.kind == MESSAGE_ENDED ? "Connect again" : "Try again", NULL},
                          {{BUTTON_CIRCLE}, 1, "Computers", NULL}};
    const bool fatal = Message.kind == MESSAGE_FATAL;
    ScreenMessage(&Message.text, Message.detail, Message.kind != MESSAGE_ENDED, fatal ? Fatal : hints, fatal ? 1 : 2);
}

static void Draw(void) {
    TextBeginFrame();
    UiBeginFrame(sceKernelGetProcessTimeWide());
    vita2d_start_drawing();
    vita2d_clear_screen();
    if (State != APP_STREAMING && State != APP_SETTINGS) ScreenHeader(Network.connected ? Network.address : NULL);
    switch (State) {
        case APP_HOSTS:
            DrawHosts();
            break;
        case APP_REQUESTING:
            ScreenConnecting(TargetHost.hostname);
            break;
        case APP_PAIRING:
            ScreenPairing(TargetHost.hostname, Pin);
            break;
        case APP_STREAMING:
            DrawStreaming();
            break;
        case APP_STOPPING:
            ScreenDisconnecting(TargetHost.hostname);
            break;
        case APP_MESSAGE:
            DrawMessage();
            break;
        case APP_SETTINGS:
            SettingsDraw();
            break;
    }
    vita2d_end_drawing();
    vita2d_swap_buffers();
}

/* Startup and shutdown */

static bool NetInit(void) {
    sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
    SceNetInitParam param;
    memset(&param, 0, sizeof(param));
    param.memory = malloc(NET_MEMORY_SIZE);
    param.size = NET_MEMORY_SIZE;
    if (param.memory == NULL) return false;
    int ret = sceNetInit(&param);
    if (ret < 0 && ret != (int) SCE_NET_ERROR_EBUSY) {
        AppLog("sceNetInit failed (0x%08X)", (unsigned) ret);
        return false;
    }
    sceNetCtlInit();
    return true;
}

int main(void) {
    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);

    LogInit();
    ConfigLoad(&Config);

    vita2d_init();
    vita2d_set_clear_color(COLOR_GROUND);
    vita2d_set_vblank_wait(1);
    TextInit();
    UiInit();
    InputInit();

    bool ready = NetInit();
    if (ready && !VideoInit()) {
        ready = false;
    }

    if (ready) {
        ClientConfig.deviceId = Config.deviceId;
        ClientConfig.secretKey = Config.secretKey;
        ClientConfig.deviceName = DEVICE_NAME;
        IHS_Init();
        Client = IHS_ClientCreate(&ClientConfig);
        IHS_ClientSetLogFunction(Client, LogIHS);
        IHS_ClientSetDiscoveryCallbacks(Client, &DiscoveryCallbacks, NULL);
        IHS_ClientSetAuthorizationCallbacks(Client, &AuthorizationCallbacks, NULL);
        IHS_ClientSetStreamingCallbacks(Client, &StreamingCallbacks, NULL);
        IHS_ClientStartDiscovery(Client, DISCOVERY_INTERVAL_MS);
    } else {
        ShowMessage(MESSAGE_FATAL, (MessageText) {"The app could not start",
                                                  "Details are in ux0:data/vitasteamlink/log.txt. Close the app and "
                                                  "open it again."});
    }

    uint32_t previousButtons = 0;
    bool running = true;
    while (running) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);
        SceCtrlData pad;
        memset(&pad, 0, sizeof(pad));
        sceCtrlPeekBufferPositive(0, &pad, 1);
        uint32_t pressed = pad.buttons & ~previousButtons;
        previousButtons = pad.buttons;
        CheckNetwork();

        switch (State) {
            case APP_HOSTS:
                if (pressed & SCE_CTRL_START) {
                    running = false;
                } else {
                    UpdateHosts(pressed);
                }
                break;
            case APP_REQUESTING:
                UpdateRequesting(pressed);
                break;
            case APP_PAIRING:
                UpdatePairing(pressed);
                break;
            case APP_STREAMING:
            case APP_STOPPING:
                UpdateStreaming(&pad);
                break;
            case APP_MESSAGE:
                if (Message.kind == MESSAGE_FATAL) {
                    if (pressed & SCE_CTRL_CROSS) running = false;
                } else if (pressed & SCE_CTRL_CROSS) {
                    const IHS_HostInfo host = TargetHost;
                    BeginConnect(&host);
                } else if (pressed & SCE_CTRL_CIRCLE) {
                    SetState(APP_HOSTS);
                }
                break;
            case APP_SETTINGS:
                if (!SettingsUpdate(&pad, pressed)) {
                    SetState(APP_HOSTS);
                }
                break;
        }
        Draw();
        LogFlush();
    }

    if (Client != NULL) {
        IHS_ClientStop(Client);
        IHS_ClientThreadedJoin(Client);
        IHS_ClientDestroy(Client);
        IHS_Quit();
    }
    vita2d_wait_rendering_done();
    VideoQuit();
    UiQuit();
    TextQuit();
    vita2d_fini();
    LogQuit();
    sceKernelExitProcess(0);
    return 0;
}
