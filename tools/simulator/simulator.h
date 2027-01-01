#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "ihslib.h"
#include "video.h"

#define SIM_TEXTS 256
struct TextBox { int x0, x1, y0, y1; char text[96]; };

extern struct Simulation {
    uint64_t now;
    /* What the script sets */
    bool wifi, picture, letterbox;
    int touching, touchX, touchY, rearFingers;
    VideoStats stats;
    const char *videoError;
    const char *snapshot; /* save the next frame under this name */
    const char *scene;    /* for messages */
    bool settled;         /* check the layout of this frame */
    bool layered;         /* this screen has text below an overlay */
    /* What the app did */
    bool discovering, requestRunning, pairing;
    IHS_HostInfo requestHost, pairingHost;
    int requests, sessions, disconnects, interrupts, saves, keyDowns, lastKey;
    unsigned padButtons;
    char pin[16], lastLog[512];
    const IHS_StreamInputCallbacks *input;
    /* The texts of the last frame */
    struct TextBox texts[SIM_TEXTS];
    int textCount, problems;
    FILE *configFile;
} Sim;

/** Called once per frame; returns the buttons held. */
uint32_t SimNextFrame(void);

void SimDiscover(const IHS_HostInfo *host);
void SimAnswer(IHS_StreamingResult result);
void SimPaired(IHS_AuthorizationResult result);
void SimSession(bool connected);
