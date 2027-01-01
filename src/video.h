#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ihslib/video.h"

#define SCREEN_WIDTH 960
#define SCREEN_HEIGHT 544

/* Largest stream the hardware decoder is asked to take. */
#define VIDEO_MAX_WIDTH 1920
#define VIDEO_MAX_HEIGHT 1088

typedef struct VideoStats {
    int width, height;
    /* Frames decoded during the last full second */
    int fps;
    /* Stream bitrate over the last full second, kbit/s */
    int kbps;
    uint32_t decodeErrors;
    /* Frames not decoded while waiting for a keyframe */
    uint32_t skipped;
} VideoStats;

typedef struct VideoRect {
    float x, y, w, h;
} VideoRect;

extern const IHS_StreamVideoCallbacks VideoCallbacks;

/** Allocates the output textures. Main thread, after vita2d_init. */
bool VideoInit(void);

void VideoQuit(void);

/** Draws the latest decoded frame letterboxed to the screen. Returns false if there is none yet. */
bool VideoDraw(void);

/** Where the picture sits on screen, for mapping touches and the host cursor. */
VideoRect VideoGetRect(void);

void VideoGetStats(VideoStats *stats);

void VideoClearError(void);

/** Non-empty when the last stream could not be started. */
const char *VideoGetError(void);
