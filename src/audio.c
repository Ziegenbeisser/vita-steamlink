/*
 * Opus playback through SceAudioOut.
 *
 * Opus frames (usually 10 ms = 480 samples) don't line up with the output
 * port's grain, which must be a multiple of 64 samples, so decoded audio goes
 * through a ring buffer that a dedicated thread drains one grain at a time.
 */
#include "audio.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <opus/opus.h>
#include <psp2/audioout.h>
#include <psp2/kernel/processmgr.h>

#include "log.h"

#define GRAIN 256
#define OUTPUT_BUFFERS 4
/* Largest Opus frame: 120 ms at 48 kHz */
#define MAX_FRAME_SAMPLES 5760
#define RING_FRAMES 32768
/* How far the backlog may grow past the target before audio is skipped to catch up */
#define BACKLOG_SLACK_MS 120

/* Start playing once this much is buffered, to ride out network jitter */
static size_t PrimeFrames = GRAIN * 16;
/* Drop audio when the backlog exceeds this, to keep latency bounded */
static size_t MaxBacklogFrames = GRAIN * 16 + 5760;
static int BufferMs = 80;

static struct {
    OpusDecoder *decoder;
    int channels;
    int port;
    pthread_t thread;
    bool threadStarted;
    volatile bool running;

    pthread_mutex_t lock;
    int16_t *ring;
    size_t readPos, fill;
    bool primed;
} Audio = {.port = -1, .lock = PTHREAD_MUTEX_INITIALIZER};

static int16_t DecodeBuffer[MAX_FRAME_SAMPLES * 2];

/* Counters for the periodic log line that tells a starved buffer from a broken stream */
#define STATS_INTERVAL_US 5000000
static struct {
    uint64_t windowStart;
    unsigned packets, decodeErrors, samples, lastFrameSamples, lastPacketSize;
    volatile unsigned underruns;
    unsigned skips;
} Diag;

void AudioSetBufferMs(int bufferMs) {
    BufferMs = bufferMs;
}

static void *OutputThread(void *arg) {
    (void) arg;
    const int channels = Audio.channels;
    /*
     * sceAudioOutOutput hands the buffer to the audio driver, which is still playing from it
     * after the call returns. Refilling that same buffer for the next grain garbles what is
     * being played, so the grains rotate through several buffers.
     */
    static int16_t chunks[OUTPUT_BUFFERS][GRAIN * 2] __attribute__((aligned(64)));
    int next = 0;
    while (Audio.running) {
        int16_t *chunk = chunks[next];
        next = (next + 1) % OUTPUT_BUFFERS;
        pthread_mutex_lock(&Audio.lock);
        if (!Audio.primed && Audio.fill >= PrimeFrames) {
            Audio.primed = true;
        }
        if (Audio.primed && Audio.fill >= GRAIN) {
            for (size_t i = 0; i < GRAIN; i++) {
                size_t pos = (Audio.readPos + i) % RING_FRAMES;
                memcpy(&chunk[i * channels], &Audio.ring[pos * channels], sizeof(int16_t) * channels);
            }
            Audio.readPos = (Audio.readPos + GRAIN) % RING_FRAMES;
            Audio.fill -= GRAIN;
        } else {
            /* Underrun: play silence and rebuild the cushion */
            if (Audio.primed) Diag.underruns++;
            Audio.primed = false;
            memset(chunk, 0, sizeof(chunks[0]));
        }
        pthread_mutex_unlock(&Audio.lock);
        /* Blocks until the grain has been queued, which paces this loop */
        sceAudioOutOutput(Audio.port, chunk);
    }
    return NULL;
}

static void Stop(IHS_Session *session, void *context) {
    (void) session;
    (void) context;
    if (Audio.threadStarted) {
        Audio.running = false;
        pthread_join(Audio.thread, NULL);
        Audio.threadStarted = false;
    }
    if (Audio.port >= 0) {
        sceAudioOutReleasePort(Audio.port);
        Audio.port = -1;
    }
    if (Audio.decoder != NULL) {
        opus_decoder_destroy(Audio.decoder);
        Audio.decoder = NULL;
    }
    if (Audio.ring != NULL) {
        free(Audio.ring);
        Audio.ring = NULL;
    }
}

static int Start(IHS_Session *session, const IHS_StreamAudioConfig *config, void *context) {
    Stop(session, context);
    AppLog("Audio: start codec=%d channels=%u frequency=%u buffer=%d ms", (int) config->codec,
           (unsigned) config->channels, (unsigned) config->frequency, BufferMs);
    /* Anything we can't play is ignored rather than failing the whole session */
    if (config->codec != IHS_StreamAudioCodecOpus || config->channels < 1 || config->channels > 2) {
        AppLog("Audio: unsupported format, audio disabled");
        return 0;
    }
    int error = 0;
    Audio.decoder = opus_decoder_create((opus_int32) config->frequency, (int) config->channels, &error);
    if (Audio.decoder == NULL) {
        AppLog("Audio: opus_decoder_create failed (%d), audio disabled", error);
        return 0;
    }
    Audio.channels = (int) config->channels;
    /* Whole grains, and never less than two so one late packet doesn't underrun */
    PrimeFrames = (size_t) BufferMs * config->frequency / 1000 / GRAIN * GRAIN;
    if (PrimeFrames < GRAIN * 2) PrimeFrames = GRAIN * 2;
    MaxBacklogFrames = PrimeFrames + (size_t) BACKLOG_SLACK_MS * config->frequency / 1000;
    if (MaxBacklogFrames > RING_FRAMES - MAX_FRAME_SAMPLES) MaxBacklogFrames = RING_FRAMES - MAX_FRAME_SAMPLES;
    /* The main port only does 48 kHz; BGM takes the other rates */
    SceAudioOutPortType type = config->frequency == 48000 ? SCE_AUDIO_OUT_PORT_TYPE_MAIN : SCE_AUDIO_OUT_PORT_TYPE_BGM;
    Audio.port = sceAudioOutOpenPort(type, GRAIN, (int) config->frequency,
                                     Audio.channels == 2 ? SCE_AUDIO_OUT_MODE_STEREO : SCE_AUDIO_OUT_MODE_MONO);
    if (Audio.port < 0) {
        AppLog("Audio: sceAudioOutOpenPort failed (0x%08X), audio disabled", (unsigned) Audio.port);
        Audio.port = -1;
        opus_decoder_destroy(Audio.decoder);
        Audio.decoder = NULL;
        return 0;
    }
    Audio.ring = calloc(RING_FRAMES * Audio.channels, sizeof(int16_t));
    Audio.readPos = 0;
    Audio.fill = 0;
    Audio.primed = false;
    Audio.running = true;
    memset(&Diag, 0, sizeof(Diag));
    Diag.windowStart = sceKernelGetProcessTimeWide();
    if (Audio.ring == NULL || pthread_create(&Audio.thread, NULL, OutputThread, NULL) != 0) {
        AppLog("Audio: failed to start output thread, audio disabled");
        Audio.running = false;
        Stop(session, context);
        return 0;
    }
    Audio.threadStarted = true;
    return 0;
}

static int Submit(IHS_Session *session, IHS_Buffer *data, void *context) {
    (void) session;
    (void) context;
    if (Audio.decoder == NULL || !Audio.threadStarted) return 0;
    int samples = opus_decode(Audio.decoder, IHS_BufferPointer(data), (opus_int32) data->size, DecodeBuffer,
                              MAX_FRAME_SAMPLES, 0);
    Diag.packets++;
    Diag.lastPacketSize = (unsigned) data->size;
    if (samples <= 0) {
        Diag.decodeErrors++;
    } else {
        Diag.samples += (unsigned) samples;
        Diag.lastFrameSamples = (unsigned) samples;
    }
    uint64_t now = sceKernelGetProcessTimeWide();
    if (now - Diag.windowStart >= STATS_INTERVAL_US) {
        AppLog("Audio: %u packets, %u samples (%u per packet, %u bytes), %u decode errors, %u underruns, %u skips, "
               "%u buffered", Diag.packets, Diag.samples, Diag.lastFrameSamples, Diag.lastPacketSize,
               Diag.decodeErrors, (unsigned) Diag.underruns, Diag.skips, (unsigned) Audio.fill);
        memset(&Diag, 0, sizeof(Diag));
        Diag.windowStart = now;
    }
    if (samples <= 0) return 0;

    const int channels = Audio.channels;
    pthread_mutex_lock(&Audio.lock);
    if (Audio.fill + (size_t) samples > MaxBacklogFrames) {
        /* Fell behind (e.g. after a stall): skip ahead instead of lagging forever */
        size_t drop = Audio.fill > PrimeFrames ? Audio.fill - PrimeFrames : 0;
        Diag.skips++;
        Audio.readPos = (Audio.readPos + drop) % RING_FRAMES;
        Audio.fill -= drop;
    }
    size_t writePos = (Audio.readPos + Audio.fill) % RING_FRAMES;
    for (int i = 0; i < samples; i++) {
        memcpy(&Audio.ring[((writePos + i) % RING_FRAMES) * channels], &DecodeBuffer[i * channels],
               sizeof(int16_t) * channels);
    }
    Audio.fill += (size_t) samples;
    pthread_mutex_unlock(&Audio.lock);
    return 0;
}

const IHS_StreamAudioCallbacks AudioCallbacks = {
        .start = Start,
        .submit = Submit,
        .stop = Stop,
};
