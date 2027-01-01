/*
 * Plays a whole visit through the app: every screen, every way a connection can go, the settings.
 * Saves pictures of all screens and checks what the app does. Includes main.c to see its state.
 */
#define main AppMain
#include "../../src/main.c"
#undef main

#include <math.h>
#include <semaphore.h>

#include "simulator.h"

static sem_t AppTurn, ScriptTurn;
static uint32_t Buttons;
static int Checks;

uint32_t SimNextFrame(void) {
    sem_post(&ScriptTurn);
    sem_wait(&AppTurn);
    return Buttons;
}

static void Announce(int first, int last);
static bool Online; /* all computers keep announcing themselves */

/* Runs frames with these buttons held */
static void Hold(uint32_t buttons, int frames) {
    while (frames-- > 0) {
        if (Online) Announce(0, 4);
        Buttons = buttons;
        sem_post(&AppTurn);
        sem_wait(&ScriptTurn);
    }
    Sim.settled = false;
}

static void Press(uint32_t button) {
    Hold(button, 1);
    Hold(0, 1);
}

static void Times(uint32_t button, int count) {
    while (count-- > 0) Press(button);
}

#define CHECK(condition) do { Checks++; if (!(condition)) { Sim.problems++; \
    printf("FAILED after %s, line %d: %s (log: %s)\n", Sim.scene, __LINE__, #condition, Sim.lastLog); } } while (0)

static bool Shown(const char *text) {
    for (int i = 0; i < Sim.textCount; i++) if (strstr(Sim.texts[i].text, text)) return true;
    return false;
}

/* Lets animations finish, then saves and checks one frame */
static void ShotHolding(const char *name, uint32_t buttons, int frames) {
    Sim.scene = name;
    Hold(buttons, frames);
    Sim.settled = true;
    Sim.snapshot = name;
    Hold(buttons, 1);
}
static void Shot(const char *name) { ShotHolding(name, 0, 40); }

static IHS_HostInfo Computers[] = {
        {.clientId = 11, .hostname = "LIVING-ROOM-PC"}, {.clientId = 12, .hostname = "STUDIO-TOWER"},
        {.clientId = 13, .hostname = "ATTIC-DESKTOP", .gamesRunning = true}, {.clientId = 14, .hostname = "KITCHEN-LAPTOP"},
        {.clientId = 15, .hostname = "A-COMPUTER-WITH-A-REALLY-LONG-NAME-THAT-GOES-ON-AND-ON-1234567"},
};
static void Announce(int first, int last) {
    for (int i = first; i <= last; i++) {
        Computers[i].address.ip.v4.data[0] = 192, Computers[i].address.ip.v4.data[1] = 168;
        Computers[i].address.ip.v4.data[2] = 178, Computers[i].address.ip.v4.data[3] = (uint8_t) (101 + i * 30);
        SimDiscover(&Computers[i]);
    }
}
static void Later(int seconds) { Sim.now += (uint64_t) seconds * 1000000; }

static void TestList(void) {
    Sim.wifi = false, Later(1);
    Shot("01_no_wifi");
    CHECK(Shown("No Wi-Fi"));
    Press(SCE_CTRL_CROSS);
    CHECK(State == APP_HOSTS && Sim.requests == 0);
    Sim.wifi = true, Later(1);
    Shot("02_searching");
    Announce(0, 0);
    Shot("03_one_computer");
    Announce(1, 4);
    Press(SCE_CTRL_DOWN), Press(SCE_CTRL_DOWN);
    Shot("04_computers");
    CHECK(SelectedId == 13);
    Times(SCE_CTRL_DOWN, 5);
    Shot("05_long_name");
    CHECK(SelectedId == 15);
    Times(SCE_CTRL_UP, 2), Hold(0, 40);
    /* The ones above drop out: the selection stays on the same computer */
    Later(6), Announce(2, 4), Later(6);
    Hold(0, 2);
    CHECK(HostCount == 3 && SelectedId == 13 && Selected == 0 && SelectedPosition == 0.0f);
    /* The selected one drops out as well */
    Announce(3, 4), Later(6);
    Hold(0, 2);
    CHECK(HostCount == 2 && SelectedId == 14);
    /* And the last ones: back to searching, and nothing to connect to */
    Later(11), Hold(0, 2);
    CHECK(HostCount == 0 && Shown("Looking for computers"));
    Press(SCE_CTRL_CROSS);
    CHECK(State == APP_HOSTS);
    Online = true;
    Hold(0, 2);
    Times(SCE_CTRL_UP, 5);
}

static void TestConnect(void) {
    CHECK(SelectedId == 11);
    Press(SCE_CTRL_CROSS);
    Shot("06_connecting");
    CHECK(State == APP_REQUESTING && Sim.requests == 1);
    /* Cancel, then the late answer must not do anything */
    Press(SCE_CTRL_CIRCLE);
    CHECK(State == APP_HOSTS);
    SimAnswer(IHS_StreamingSuccess), Hold(0, 3);
    CHECK(State == APP_HOSTS && Sim.sessions == 0);

    /* Cancel one computer and pick another while the first request is still running: the first
     * one's answer is not taken for the second's */
    Press(SCE_CTRL_CROSS), Press(SCE_CTRL_CIRCLE), Press(SCE_CTRL_DOWN), Press(SCE_CTRL_CROSS);
    CHECK(State == APP_REQUESTING && TargetHost.clientId == 12 && Sim.requests == 2);
    SimAnswer(IHS_StreamingSuccess), Hold(0, 3);
    CHECK(State == APP_REQUESTING && Sim.sessions == 0 && Sim.requests == 3 && Sim.requestHost.clientId == 12);
    SimAnswer(IHS_StreamingScreenLocked);
    Shot("07_error_locked");
    CHECK(State == APP_MESSAGE && Shown("The computer is locked") && Shown("STUDIO-TOWER, code 2"));
    /* Cross tries the same computer again, Circle goes back */
    Press(SCE_CTRL_CROSS);
    CHECK(State == APP_REQUESTING && Sim.requestHost.clientId == 12 && Sim.requests == 4);

    /* Every other answer */
    static const IHS_StreamingResult Results[] = {
            IHS_StreamingFailed, IHS_StreamingBusy, IHS_StreamingCanceled, IHS_StreamingDriversNotInstalled,
            IHS_StreamingDisabled, IHS_StreamingBroadcastingActive, IHS_StreamingVRActive, IHS_StreamingPINRequired,
            IHS_StreamingTransportUnavailable, IHS_StreamingInvisible, IHS_StreamingGameLaunchFailed, IHS_StreamingTimeout,
    };
    for (size_t i = 0; i < sizeof(Results) / sizeof(Results[0]); i++) {
        char name[32];
        snprintf(name, sizeof(name), "08_answer_%02d", (int) Results[i] & 0xff);
        SimAnswer(Results[i]);
        Shot(name);
        CHECK(State == APP_MESSAGE);
        Press(SCE_CTRL_CROSS);
        CHECK(State == APP_REQUESTING);
    }
    SimAnswer(IHS_StreamingUnauthorized);
    Shot("09_pairing");
    CHECK(State == APP_PAIRING && Sim.pairing && Shown("STUDIO-TOWER"));
    Press(SCE_CTRL_CIRCLE);
    CHECK(State == APP_HOSTS && !Sim.pairing);
    Press(SCE_CTRL_CROSS);
    SimAnswer(IHS_StreamingUnauthorized), Hold(0, 2);
    SimPaired(IHS_AuthorizationDenied);
    Shot("10_wrong_pin");
    CHECK(Shown("The PIN did not match"));
    Press(SCE_CTRL_CROSS);
    SimAnswer(IHS_StreamingUnauthorized), Hold(0, 2);
    const int saves = Sim.saves;
    SimPaired(IHS_AuthorizationSuccess), Hold(0, 2);
    CHECK(State == APP_REQUESTING && Sim.saves == saves + 1 && Config.steamId == 42);
}

#define QUIT (SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER | SCE_CTRL_START)

static void EndSession(void) { SimSession(false); Hold(0, 2); }

static void TestStream(void) {
    SimAnswer(IHS_StreamingSuccess), Hold(0, 2);
    CHECK(State == APP_STREAMING && Sim.sessions == 1 && !Sim.discovering);
    Shot("11_starting");
    CHECK(Shown("Steam overlay"));
    /* A short press of the combination does not cancel, holding it does */
    ShotHolding("12_starting_cancel", QUIT, 30);
    CHECK(Shown("Keep holding to cancel"));
    Hold(0, 2);
    CHECK(State == APP_STREAMING && QuitHold == 0.0f);
    Hold(QUIT, 62);
    CHECK(State == APP_STOPPING && Sim.disconnects == 1);
    Hold(0, 1);
    Shot("13_disconnecting");
    Later(4), Hold(0, 2);
    CHECK(Sim.interrupts == 1);
    EndSession();
    CHECK(State == APP_HOSTS && Sim.sessions == 0 && Sim.discovering);
    /* The list is still there, with the same computer selected */
    CHECK(HostCount == 5 && SelectedId == 12);

    Press(SCE_CTRL_CROSS), SimAnswer(IHS_StreamingSuccess), Hold(0, 2);
    SimSession(true);
    Sim.picture = true;
    Sim.input->showCursor(NULL, 0.42f, 0.5f, NULL);
    Config.showStats = 1;
    Sim.stats = (VideoStats) {.width = 960, .height = 544, .fps = 60, .kbps = 4812, .skipped = 2};
    Shot("14_stream");
    Hold(SCE_CTRL_CROSS, 2);
    CHECK(Sim.padButtons == VITA_HID_BUTTON_A);
    Sim.stats = (VideoStats) {.width = 1280, .height = 720, .fps = 41, .kbps = 14800, .decodeErrors = 2345, .skipped = 120};
    Sim.letterbox = true;
    Shot("15_stream_trouble");
    CHECK(Shown("999 errors"));
    Sim.letterbox = false, Sim.layered = true;
    ShotHolding("16_quitting", QUIT, 36);
    Sim.layered = false;
    CHECK(Sim.padButtons == 0);
    Hold(SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER | SCE_CTRL_SELECT, 2);
    CHECK(Sim.padButtons == VITA_HID_BUTTON_GUIDE && QuitHold == 0.0f);
    Hold(0, 2);
    Sim.picture = false;
    EndSession();
    Shot("17_ended");
    CHECK(Shown("The stream ended") && Shown("Connect again"));
    Press(SCE_CTRL_CROSS), SimAnswer(IHS_StreamingSuccess), Hold(0, 2);
    Sim.videoError = "Video decoder: sceAvcdecCreateDecoder failed (0x80620801)";
    EndSession();
    Shot("18_video_error");
    Press(SCE_CTRL_CIRCLE);
    CHECK(State == APP_HOSTS);
}

static void TestSettings(void) {
    Press(SCE_CTRL_TRIANGLE);
    Press(SCE_CTRL_DOWN);
    Shot("20_settings_picture");
    const int bitrate = Config.bitrate;
    Press(SCE_CTRL_RIGHT);
    CHECK(Config.bitrate == bitrate + 1);
    Press(SCE_CTRL_LEFT);
    /* Holding a direction repeats */
    Hold(SCE_CTRL_RIGHT, 30), Hold(0, 1);
    CHECK(Config.bitrate != bitrate + 1 && Config.bitrate != bitrate);
    Config.bitrate = (uint8_t) bitrate;
    for (int i = 0; i < 4; i++) {
        static const char *const Names[] = {"21_row", "21_row_bitrate", "21_row_framerate", "21_row_stats"};
        Times(SCE_CTRL_UP, 5), Times(SCE_CTRL_DOWN, i);
        Press(SCE_CTRL_CROSS);
        Shot(Names[i]);
        Press(SCE_CTRL_CROSS);
    }
    Press(SCE_CTRL_RTRIGGER);
    Shot("22_settings_sound");
    Press(SCE_CTRL_DOWN);
    Shot("23_settings_buffer");
    Press(SCE_CTRL_RTRIGGER);
    Shot("24_settings_controls");
    Times(SCE_CTRL_DOWN, 1);
    Shot("25_front_row");
    Times(SCE_CTRL_DOWN, 1);
    Shot("26_rear_row");
    Times(SCE_CTRL_DOWN, 1);
    Shot("27_mouse_row");

    /* Reset asks first */
    Times(SCE_CTRL_DOWN, 3);
    Config.buttons[BIND_CROSS] = ACTION_KEY(4);
    Press(SCE_CTRL_CROSS);
    Sim.layered = true;
    Shot("28_reset");
    Sim.layered = false;
    Press(SCE_CTRL_CIRCLE);
    CHECK(Config.buttons[BIND_CROSS] == ACTION_KEY(4) && State == APP_SETTINGS);
    Press(SCE_CTRL_CROSS), Press(SCE_CTRL_CROSS);
    CHECK(Config.buttons[BIND_CROSS] == ACTION_PAD(0));

    /* Bindings: every button can be reached and changed */
    Times(SCE_CTRL_UP, 5), Press(SCE_CTRL_CROSS);
    Shot("30_bindings");
    Times(SCE_CTRL_DOWN, 8);
    Press(SCE_CTRL_CROSS);
    Shot("31_picker_shortcuts");
    CHECK(Shown("Shift+Tab opens"));
    Times(SCE_CTRL_RIGHT, 1);
    Press(SCE_CTRL_CROSS);
    CHECK(Config.psButton == ACTION_COMBO(1));
    Press(SCE_CTRL_RIGHT); /* the right column is one shorter */
    Shot("32_bindings_select");
    Press(SCE_CTRL_CROSS);
    Shot("33_picker_gamepad");
    Press(SCE_CTRL_LTRIGGER);
    Shot("34_picker_keys");
    Press(SCE_CTRL_LTRIGGER);
    Shot("35_picker_letters");
    Times(SCE_CTRL_DOWN, 9);
    Press(SCE_CTRL_CROSS);
    CHECK(Config.buttons[BIND_SELECT] == ACTION_KEY(31)); /* the fourth row starts with the digit 2 */
    Press(SCE_CTRL_SQUARE);
    CHECK(Config.buttons[BIND_SELECT] == ACTION_NONE);
    Press(SCE_CTRL_CROSS), Press(SCE_CTRL_CIRCLE);
    CHECK(Config.buttons[BIND_SELECT] == ACTION_NONE);
    Press(SCE_CTRL_CIRCLE);

    /* Every action is in exactly one place of the picker and keeps its code */
    int seen = 0;
    for (int g = 0; g < ACTION_GROUP_COUNT; g++) {
        CHECK(ActionGroups[g].first == seen);
        for (int i = 0; i < ActionGroups[g].count; i++, seen++) {
            CHECK(ActionIndex(ActionAt(seen)) == seen && ActionLabel(seen)[0] != '\0');
        }
    }
    CHECK(seen == ActionCount() && seen == 86);
    CHECK(!strcmp(ActionName(0x04ff), "None"));
}

static void Drag(int x0, int y0, int x1, int y1) {
    Sim.touching = 1, Sim.touchX = x0, Sim.touchY = y0;
    Hold(0, 2);
    Sim.touchX = x1, Sim.touchY = y1;
    Hold(0, 2);
    Sim.touching = 0;
    Hold(0, 2);
}

/* Positions and sizes on the front panel as drawn, in screen pixels */
#define ON_PANEL(zone, left, top, width, height) \
    (fabsf((zone)->x - ((left) - 233) / 494.0f) < 0.01f && fabsf((zone)->y - ((top) - 94) / 285.0f) < 0.01f && \
     fabsf((zone)->w - (width) / 494.0f) < 0.01f && fabsf((zone)->h - (height) / 285.0f) < 0.01f)

static void TestZones(void) {
    Press(SCE_CTRL_DOWN), Press(SCE_CTRL_CROSS);
    Shot("40_front_empty");
    Drag(250, 110, 370, 200);
    CHECK(Config.frontZones[0].used && Shown("Press Cross"));
    const TouchZone *zone = &Config.frontZones[0];
    CHECK(ON_PANEL(zone, 250, 110, 120, 90));
    Press(SCE_CTRL_CROSS);
    Shot("41_zone_picker");
    Press(SCE_CTRL_CROSS);
    CHECK(zone->action == ACTION_PAD(0));
    Drag(570, 280, 710, 365);
    Press(SCE_CTRL_CROSS), Times(SCE_CTRL_RTRIGGER, 1), Press(SCE_CTRL_CROSS);
    Drag(300, 340, 310, 345); /* a tap by accident makes no zone */
    CHECK(!Config.frontZones[2].used);
    Press(SCE_CTRL_TRIANGLE);
    Times(SCE_CTRL_TRIANGLE, 1);
    Hold(0, 130);
    Shot("42_front_zones");
    /* Moving keeps it inside the panel */
    Drag(270, 130, 20, 20);
    CHECK(Config.frontZones[0].x == 0.0f && Config.frontZones[0].y == 0.0f);
    Press(SCE_CTRL_SQUARE);
    CHECK(!Config.frontZones[0].used && Config.frontZones[1].used);
    for (int i = 0; i < 7; i++) Drag(238 + i * 69, 100, 238 + i * 69 + 62, 170);
    Drag(250, 220, 400, 360);
    CHECK(Shown("All 8 zones are used"));
    Press(SCE_CTRL_CIRCLE);
    Hold(0, 15);
    CHECK(Shown("8 zones"));
    Press(SCE_CTRL_DOWN), Press(SCE_CTRL_CROSS);
    Sim.rearFingers = 2;
    Shot("43_rear_zones");
    Press(SCE_CTRL_TRIANGLE);
    Shot("44_rear_selected");
    const Action before = Config.rearZones[0].action;
    Press(SCE_CTRL_RIGHT);
    CHECK(Config.rearZones[0].action != before);
    Press(SCE_CTRL_LEFT);
    CHECK(Config.rearZones[0].action == before);
    Press(SCE_CTRL_CIRCLE);
    const int saves = Sim.saves;
    Press(SCE_CTRL_CIRCLE);
    CHECK(State == APP_HOSTS && Sim.saves == saves + 1);
    AppConfig stored;
    ConfigLoad(&stored);
    CHECK(memcmp(&stored, &Config, sizeof(stored)) == 0);
}

static void *RunApp(void *unused) {
    (void) unused;
    AppMain();
    Buttons = 0xffffffff; /* tells the script that the app has closed */
    sem_post(&ScriptTurn);
    return NULL;
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    sem_init(&AppTurn, 0, 0);
    sem_init(&ScriptTurn, 0, 0);
    Sim.now = 1000000;
    Sim.scene = "start";
    Sim.videoError = "";
    pthread_t app;
    pthread_create(&app, NULL, RunApp, NULL);
    sem_wait(&ScriptTurn);
    TestList();
    TestConnect();
    TestStream();
    TestSettings();
    TestZones();
    /* Start closes the app from the list */
    Buttons = SCE_CTRL_START;
    sem_post(&AppTurn);
    sem_wait(&ScriptTurn);
    CHECK(Buttons == 0xffffffff);
    printf("%d checks, %d problems\n", Checks, Sim.problems);
    return Sim.problems != 0;
}
