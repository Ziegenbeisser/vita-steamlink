/*
 * H.264 playback through the Vita's hardware decoder (SceAvcdec).
 *
 * The decoder converts to RGBA and scales to whatever output size it is asked
 * for, so frames are decoded straight into screen-sized vita2d textures at
 * their final letterboxed size and drawn 1:1. Three textures are rotated so
 * the one the GPU is sampling is never the one being decoded into. Textures
 * are created once on the main thread; the session thread only creates and
 * destroys the decoder itself.
 *
 * The host restarts its encoder whenever what it captures changes (a game
 * starting, a window resizing), often at another resolution, without telling
 * the client. The hardware decoder can't follow such a change by itself, so
 * every keyframe's sequence parameter set is compared with the previous one
 * and the decoder is rebuilt when it differs.
 *
 * The decoder also has no error concealment: a frame whose reference is
 * missing (after packet loss) is an "invalid stream" error. So after a gap or
 * an error nothing is fed to it until the next keyframe, where it is reset.
 * All of this runs on the session's receive thread, which must not stall, or
 * the socket overflows and causes the very loss being recovered from.
 */
#include "video.h"

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <psp2/gxm.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/videodec.h>
#include <vita2d.h>

#include "log.h"

#define TEXTURE_COUNT 3
#define ES_PADDING 64
#define ALIGN_UP(x, a) (((x) + ((a) - 1)) & ~((a) - 1))
/* Don't flood the host with keyframe requests while the decoder is unhappy */
#define KEYFRAME_REQUEST_INTERVAL_US 500000

/* Reference frames to give the decoder when the stream doesn't ask for more */
#define DEFAULT_REF_FRAMES 5
#define MAX_REF_FRAMES 16
#define NAL_TYPE_SPS 7
#define SPS_COMPARE_SIZE 128

typedef struct StreamFormat {
    int width, height;
    int refFrames;
} StreamFormat;

static vita2d_texture *Textures[TEXTURE_COUNT];

static struct {
    bool libraryInitialized;
    bool decoderCreated;
    SceAvcdecCtrl decoder;
    SceUID frameBlock;
    uint8_t *es;
    size_t esCapacity;
    /* Size the decoder scales its output to */
    int outputWidth, outputHeight;
    uint64_t lastKeyframeRequest;
    /* The sequence parameter set the decoder was last set up for */
    uint8_t sps[SPS_COMPARE_SIZE];
    size_t spsLen;
    StreamFormat format;
    SceAvcdecQueryDecoderInfo query;
    /* Set after a decode error: reset the decoder at the next keyframe */
    bool needReset;
    /* Frames are skipped until one that starts a new sequence arrives */
    bool waitingForKeyframe;
} Decoder = {.frameBlock = -1};

/* Written by the session thread, read by the main thread */
static volatile int FrontTexture = -1;
static volatile int StreamWidth, StreamHeight;
static volatile int OutputWidth, OutputHeight;

static struct {
    uint64_t windowStart;
    int frames;
    size_t bytes;
    volatile int fps;
    volatile int kbps;
    volatile uint32_t decodeErrors;
    volatile uint32_t skipped;
    uint32_t resets;
    uint32_t windows;
} Stats;

static char ErrorMessage[128];

bool VideoInit(void) {
    for (int i = 0; i < TEXTURE_COUNT; i++) {
        Textures[i] = vita2d_create_empty_texture_format(SCREEN_WIDTH, SCREEN_HEIGHT,
                                                         SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR);
        if (Textures[i] == NULL) {
            AppLog("Video: failed to allocate output texture %d", i);
            return false;
        }
    }
    return true;
}

void VideoQuit(void) {
    for (int i = 0; i < TEXTURE_COUNT; i++) {
        if (Textures[i] != NULL) {
            vita2d_free_texture(Textures[i]);
            Textures[i] = NULL;
        }
    }
}

static void DecoderDestroy(void) {
    if (Decoder.decoderCreated) {
        sceAvcdecDeleteDecoder(&Decoder.decoder);
        Decoder.decoderCreated = false;
    }
    if (Decoder.frameBlock >= 0) {
        sceKernelFreeMemBlock(Decoder.frameBlock);
        Decoder.frameBlock = -1;
    }
    if (Decoder.libraryInitialized) {
        sceVideodecTermLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC);
        Decoder.libraryInitialized = false;
    }
    if (Decoder.es != NULL) {
        free(Decoder.es);
        Decoder.es = NULL;
        Decoder.esCapacity = 0;
    }
}

/* Creates the library and decoder for the given stream size. Returns 0 or the SCE error. */
static int DecoderCreate(int width, int height, int refFrames, const char **failedCall) {
    SceVideodecQueryInitInfoHwAvcdec init;
    memset(&init, 0, sizeof(init));
    init.size = sizeof(init);
    init.horizontal = ALIGN_UP(width, 16);
    init.vertical = ALIGN_UP(height, 16);
    init.numOfRefFrames = refFrames;
    init.numOfStreams = 1;
    int ret = sceVideodecInitLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC, &init);
    if (ret < 0) {
        *failedCall = "sceVideodecInitLibrary";
        return ret;
    }
    Decoder.libraryInitialized = true;

    SceAvcdecQueryDecoderInfo query;
    memset(&query, 0, sizeof(query));
    query.horizontal = init.horizontal;
    query.vertical = init.vertical;
    query.numOfRefFrames = init.numOfRefFrames;
    SceAvcdecDecoderInfo info;
    memset(&info, 0, sizeof(info));
    ret = sceAvcdecQueryDecoderMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC, &query, &info);
    if (ret < 0) {
        *failedCall = "sceAvcdecQueryDecoderMemSize";
        return ret;
    }

    /* The decoder insists on physically contiguous memory for its frame store */
    memset(&Decoder.decoder, 0, sizeof(Decoder.decoder));
    Decoder.decoder.frameBuf.size = ALIGN_UP(info.frameMemSize, 1024 * 1024);
    Decoder.frameBlock = sceKernelAllocMemBlock("avcdec_frame", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW,
                                                Decoder.decoder.frameBuf.size, NULL);
    if (Decoder.frameBlock < 0) {
        *failedCall = "sceKernelAllocMemBlock";
        return Decoder.frameBlock;
    }
    ret = sceKernelGetMemBlockBase(Decoder.frameBlock, &Decoder.decoder.frameBuf.pBuf);
    if (ret < 0) {
        *failedCall = "sceKernelGetMemBlockBase";
        return ret;
    }

    ret = sceAvcdecCreateDecoder(SCE_VIDEODEC_TYPE_HW_AVCDEC, &Decoder.decoder, &query);
    if (ret < 0) {
        *failedCall = "sceAvcdecCreateDecoder";
        return ret;
    }
    Decoder.query = query;
    Decoder.decoderCreated = true;
    return 0;
}

/*
 * Clears the decoder's state after an error, keeping the library and its frame memory. Much
 * cheaper than Configure, and the picture layout and the frame on screen stay as they are.
 */
static bool DecoderReset(void) {
    if (!Decoder.decoderCreated) return false;
    sceAvcdecDeleteDecoder(&Decoder.decoder);
    Decoder.decoderCreated = false;
    Decoder.decoder.handle = 0;
    int ret = sceAvcdecCreateDecoder(SCE_VIDEODEC_TYPE_HW_AVCDEC, &Decoder.decoder, &Decoder.query);
    if (ret < 0) {
        AppLog("Video: decoder reset failed (0x%08X)", (unsigned) ret);
        return false;
    }
    Decoder.decoderCreated = true;
    Decoder.needReset = false;
    Stats.resets++;
    return true;
}

/* (Re)creates the decoder for a stream format and lays the picture out on screen. */
static bool Configure(const StreamFormat *format) {
    DecoderDestroy();
    FrontTexture = -1;
    const int width = format->width, height = format->height;
    if (width < 16 || height < 16 || width > VIDEO_MAX_WIDTH || height > VIDEO_MAX_HEIGHT) {
        snprintf(ErrorMessage, sizeof(ErrorMessage), "Host sent an unsupported resolution (%dx%d)", width, height);
        AppLog("Video: %s", ErrorMessage);
        return false;
    }

    /* Most tolerant first; fall back if the decoder refuses that many at this size */
    int wanted = format->refFrames > DEFAULT_REF_FRAMES ? format->refFrames : DEFAULT_REF_FRAMES;
    if (wanted > MAX_REF_FRAMES) wanted = MAX_REF_FRAMES;
    const int attempts[] = {wanted, format->refFrames > 4 ? format->refFrames : 4,
                            format->refFrames > 2 ? format->refFrames : 2};
    int ret = -1;
    int refFrames = 0;
    const char *failedCall = "";
    for (size_t i = 0; i < sizeof(attempts) / sizeof(attempts[0]); i++) {
        if (i > 0 && attempts[i] == attempts[i - 1]) continue;
        ret = DecoderCreate(width, height, attempts[i], &failedCall);
        if (ret == 0) {
            refFrames = attempts[i];
            AppLog("Video: decoder ready for %dx%d with %d reference frames", width, height, attempts[i]);
            break;
        }
        AppLog("Video: %s failed (0x%08X) with %d reference frames", failedCall, (unsigned) ret, attempts[i]);
        DecoderDestroy();
    }
    if (ret != 0) {
        snprintf(ErrorMessage, sizeof(ErrorMessage), "Video decoder: %s failed (0x%08X)", failedCall, (unsigned) ret);
        return false;
    }
    ErrorMessage[0] = '\0';
    Decoder.format = *format;
    /* What the decoder can actually hold, so a stream needing no more than that doesn't rebuild it */
    Decoder.format.refFrames = refFrames;
    Decoder.needReset = false;

    /* Letterbox into the screen, on the 16 pixel grid the decoder scales to */
    float scale = (float) SCREEN_WIDTH / (float) width;
    if ((float) height * scale > (float) SCREEN_HEIGHT) {
        scale = (float) SCREEN_HEIGHT / (float) height;
    }
    int outputWidth = ALIGN_UP((int) ((float) width * scale + 0.5f), 16);
    int outputHeight = ALIGN_UP((int) ((float) height * scale + 0.5f), 16);
    if (outputWidth > SCREEN_WIDTH) outputWidth = SCREEN_WIDTH;
    if (outputHeight > SCREEN_HEIGHT) outputHeight = SCREEN_HEIGHT;
    Decoder.outputWidth = outputWidth;
    Decoder.outputHeight = outputHeight;

    for (int i = 0; i < TEXTURE_COUNT; i++) {
        memset(vita2d_texture_get_datap(Textures[i]), 0,
               (size_t) vita2d_texture_get_stride(Textures[i]) * SCREEN_HEIGHT);
    }
    StreamWidth = width;
    StreamHeight = height;
    OutputWidth = outputWidth;
    OutputHeight = outputHeight;
    return true;
}

/* H.264 bitstream reading, just enough to get the picture size out of a sequence parameter set */

typedef struct BitReader {
    const uint8_t *data;
    size_t size, bit;
    bool overrun;
} BitReader;

static uint32_t ReadBits(BitReader *reader, int count) {
    uint32_t value = 0;
    for (int i = 0; i < count; i++) {
        if (reader->bit >= reader->size * 8) {
            reader->overrun = true;
            return 0;
        }
        value = (value << 1) | ((reader->data[reader->bit / 8] >> (7 - reader->bit % 8)) & 1);
        reader->bit++;
    }
    return value;
}

static uint32_t ReadUE(BitReader *reader) {
    int zeros = 0;
    while (ReadBits(reader, 1) == 0) {
        if (reader->overrun || ++zeros > 31) {
            reader->overrun = true;
            return 0;
        }
    }
    return zeros == 0 ? 0 : ((1u << zeros) - 1 + ReadBits(reader, zeros));
}

static int32_t ReadSE(BitReader *reader) {
    uint32_t value = ReadUE(reader);
    return (value & 1) ? (int32_t) ((value + 1) / 2) : -(int32_t) (value / 2);
}

static void SkipScalingList(BitReader *reader, int size) {
    int last = 8, next = 8;
    for (int i = 0; i < size; i++) {
        if (next != 0) {
            next = (last + ReadSE(reader) + 256) % 256;
        }
        last = next == 0 ? last : next;
    }
}

/* `nal` points at the NAL header byte of a sequence parameter set. */
static bool ParseSPS(const uint8_t *nal, size_t size, StreamFormat *format) {
    /* Drop the emulation prevention bytes (00 00 03 -> 00 00) */
    uint8_t rbsp[256];
    size_t length = 0;
    for (size_t i = 1; i < size && length < sizeof(rbsp); i++) {
        if (i >= 3 && nal[i] == 0x03 && nal[i - 1] == 0x00 && nal[i - 2] == 0x00) continue;
        rbsp[length++] = nal[i];
    }
    BitReader reader = {rbsp, length, 0, false};

    const uint32_t profile = ReadBits(&reader, 8);
    ReadBits(&reader, 16); /* constraint flags, level */
    ReadUE(&reader);       /* seq_parameter_set_id */
    uint32_t chromaFormat = 1;
    if (profile == 100 || profile == 110 || profile == 122 || profile == 244 || profile == 44 || profile == 83 ||
        profile == 86 || profile == 118 || profile == 128 || profile == 138 || profile == 139 || profile == 134 ||
        profile == 135) {
        chromaFormat = ReadUE(&reader);
        if (chromaFormat == 3) ReadBits(&reader, 1);
        ReadUE(&reader); /* bit_depth_luma_minus8 */
        ReadUE(&reader); /* bit_depth_chroma_minus8 */
        ReadBits(&reader, 1);
        if (ReadBits(&reader, 1)) {
            const int lists = chromaFormat != 3 ? 8 : 12;
            for (int i = 0; i < lists; i++) {
                if (ReadBits(&reader, 1)) SkipScalingList(&reader, i < 6 ? 16 : 64);
            }
        }
    }
    ReadUE(&reader); /* log2_max_frame_num_minus4 */
    const uint32_t pocType = ReadUE(&reader);
    if (pocType == 0) {
        ReadUE(&reader);
    } else if (pocType == 1) {
        ReadBits(&reader, 1);
        ReadSE(&reader);
        ReadSE(&reader);
        const uint32_t cycle = ReadUE(&reader);
        for (uint32_t i = 0; i < cycle && i < 256; i++) ReadSE(&reader);
    }
    const uint32_t refFrames = ReadUE(&reader);
    ReadBits(&reader, 1); /* gaps_in_frame_num_value_allowed_flag */
    const uint32_t widthMbs = ReadUE(&reader) + 1;
    const uint32_t heightMapUnits = ReadUE(&reader) + 1;
    const uint32_t frameMbsOnly = ReadBits(&reader, 1);
    if (!frameMbsOnly) ReadBits(&reader, 1);
    ReadBits(&reader, 1); /* direct_8x8_inference_flag */
    uint32_t cropLeft = 0, cropRight = 0, cropTop = 0, cropBottom = 0;
    if (ReadBits(&reader, 1)) {
        cropLeft = ReadUE(&reader);
        cropRight = ReadUE(&reader);
        cropTop = ReadUE(&reader);
        cropBottom = ReadUE(&reader);
    }
    if (reader.overrun || widthMbs > 512 || heightMapUnits > 512 || refFrames > 64) return false;

    const uint32_t cropUnitX = chromaFormat == 0 || chromaFormat == 3 ? 1 : 2;
    const uint32_t cropUnitY = (chromaFormat == 1 ? 2 : 1) * (2 - frameMbsOnly);
    const int width = (int) (widthMbs * 16) - (int) (cropUnitX * (cropLeft + cropRight));
    const int height = (int) ((2 - frameMbsOnly) * heightMapUnits * 16) - (int) (cropUnitY * (cropTop + cropBottom));
    if (width <= 0 || height <= 0) return false;
    format->width = width;
    format->height = height;
    format->refFrames = (int) refFrames;
    return true;
}

/* Finds the sequence parameter set in an Annex B access unit. Returns its NAL header, or NULL. */
static const uint8_t *FindSPS(const uint8_t *data, size_t size, size_t *spsSize) {
    const uint8_t *sps = NULL;
    for (size_t i = 0; i + 3 < size; i++) {
        if (data[i] != 0 || data[i + 1] != 0 || data[i + 2] != 1) continue;
        if (sps != NULL) {
            /* The next start code ends the SPS; a 4 byte start code has one more zero in front */
            const uint8_t *end = &data[i];
            while (end > sps + 1 && end[-1] == 0) end--;
            *spsSize = (size_t) (end - sps);
            return sps;
        }
        if ((data[i + 3] & 0x1f) == NAL_TYPE_SPS) {
            sps = &data[i + 3];
        }
        i += 2;
    }
    if (sps != NULL) {
        *spsSize = (size_t) (data + size - sps);
    }
    return sps;
}

/*
 * Keyframes carry the stream's parameters. When they changed since the decoder was set up,
 * rebuild it for what the stream says now; after a decode error, reset it.
 *
 * @return true if this access unit starts a new sequence (has a sequence parameter set)
 */
static bool FollowStreamFormat(const uint8_t *data, size_t size) {
    size_t spsSize = 0;
    const uint8_t *sps = FindSPS(data, size, &spsSize);
    if (sps == NULL || spsSize < 4) return false;
    const size_t compareLen = spsSize < SPS_COMPARE_SIZE ? spsSize : SPS_COMPARE_SIZE;
    const bool changed = compareLen != Decoder.spsLen || memcmp(sps, Decoder.sps, compareLen) != 0;
    if (!changed) {
        if (Decoder.needReset && !DecoderReset()) {
            Configure(&Decoder.format);
        }
        return true;
    }

    StreamFormat format = Decoder.format;
    if (!ParseSPS(sps, spsSize, &format)) {
        AppLog("Video: could not parse the stream parameters, keeping %dx%d", format.width, format.height);
    }
    const bool sameFormat = format.width == Decoder.format.width && format.height == Decoder.format.height &&
                            format.refFrames <= Decoder.format.refFrames;
    memcpy(Decoder.sps, sps, compareLen);
    Decoder.spsLen = compareLen;
    if (sameFormat && Decoder.decoderCreated) {
        /* Different bytes, same picture: the decoder set up for it can stay */
        if (Decoder.needReset && !DecoderReset()) {
            Configure(&Decoder.format);
        }
        return true;
    }
    char hex[3 * 24 + 1] = "";
    for (size_t i = 0; i < compareLen && i < 24; i++) {
        snprintf(&hex[i * 3], 4, "%02x ", sps[i]);
    }
    AppLog("Video: stream parameters changed, setting up for %dx%d with %d reference frames (SPS %u bytes: %s)",
           format.width, format.height, format.refFrames, (unsigned) spsSize, hex);
    Configure(&format);
    return true;
}

static int DecodeUnit(const uint8_t *data, size_t size, bool *gotPicture) {
    if (size + ES_PADDING > Decoder.esCapacity) {
        size_t capacity = ALIGN_UP(size + ES_PADDING, 64 * 1024);
        uint8_t *es = memalign(64, capacity);
        if (es == NULL) return -1;
        free(Decoder.es);
        Decoder.es = es;
        Decoder.esCapacity = capacity;
    }
    memcpy(Decoder.es, data, size);
    memset(Decoder.es + size, 0, ES_PADDING);

    int target = (FrontTexture + 1) % TEXTURE_COUNT;

    SceAvcdecAu au;
    memset(&au, 0, sizeof(au));
    au.es.pBuf = Decoder.es;
    au.es.size = size;
    au.pts.upper = au.pts.lower = 0xFFFFFFFF;
    au.dts.upper = au.dts.lower = 0xFFFFFFFF;

    SceAvcdecPicture picture;
    memset(&picture, 0, sizeof(picture));
    picture.size = sizeof(picture);
    picture.frame.pixelType = SCE_AVCDEC_PIXELFORMAT_RGBA8888;
    picture.frame.framePitch = vita2d_texture_get_stride(Textures[target]) / 4;
    picture.frame.frameWidth = Decoder.outputWidth;
    picture.frame.frameHeight = Decoder.outputHeight;
    picture.frame.pPicture[0] = vita2d_texture_get_datap(Textures[target]);

    SceAvcdecPicture *pictures[1] = {&picture};
    SceAvcdecArrayPicture array;
    memset(&array, 0, sizeof(array));
    array.numOfElm = 1;
    array.pPicture = pictures;

    int ret = sceAvcdecDecode(&Decoder.decoder, &au, &array);
    if (ret < 0) return ret;
    if (array.numOfOutput > 0) {
        FrontTexture = target;
        if (gotPicture != NULL) *gotPicture = true;
    }
    return 0;
}

static int Start(IHS_Session *session, const IHS_StreamVideoConfig *config, void *context) {
    (void) session;
    (void) context;
    ErrorMessage[0] = '\0';
    memset(&Stats, 0, sizeof(Stats));
    Decoder.spsLen = 0;
    Decoder.lastKeyframeRequest = 0;
    /* The first frames usually arrive mid-sequence; decoding only starts at a keyframe */
    Decoder.waitingForKeyframe = true;

    AppLog("Video: start %ux%u codec=%d codecData=%u", (unsigned) config->width, (unsigned) config->height,
           (int) config->codec, (unsigned) config->codecDataLen);

    if (config->codec != IHS_StreamVideoCodecH264) {
        DecoderDestroy();
        snprintf(ErrorMessage, sizeof(ErrorMessage), "Host sent an unsupported video codec (%d)", (int) config->codec);
        return -1;
    }
    /* The size announced here is only a starting point: the first keyframe's own parameters win */
    const StreamFormat format = {(int) config->width, (int) config->height, 0};
    if (!Configure(&format)) {
        return -1;
    }
    if (config->codecData != NULL && config->codecDataLen > 0) {
        /* Out-of-band SPS/PPS. Failure isn't fatal, they're repeated in-band on keyframes. */
        DecodeUnit(config->codecData, config->codecDataLen, NULL);
    }
    Stats.windowStart = sceKernelGetProcessTimeWide();
    return 0;
}

static IHS_StreamVideoSubmitResult Submit(IHS_Session *session, IHS_Buffer *data, IHS_StreamVideoFrameFlag flags,
                                          void *context) {
    (void) session;
    (void) context;
    if (data->size == 0) {
        return IHS_StreamVideoSubmitOK;
    }
    const bool keyframe = FollowStreamFormat(IHS_BufferPointer(data), data->size);
    if (!Decoder.decoderCreated) {
        return IHS_StreamVideoSubmitOK;
    }
    uint64_t now = sceKernelGetProcessTimeWide();
    if (Decoder.waitingForKeyframe) {
        if (!keyframe) {
            /* Undecodable without its references. Keep asking until the keyframe shows up. */
            Stats.skipped++;
            if (now - Decoder.lastKeyframeRequest < KEYFRAME_REQUEST_INTERVAL_US) {
                return IHS_StreamVideoSubmitOK;
            }
            Decoder.lastKeyframeRequest = now;
            return IHS_StreamVideoSubmitReportLost;
        }
        Decoder.waitingForKeyframe = false;
    }
    bool gotPicture = false;
    int ret = DecodeUnit(IHS_BufferPointer(data), data->size, &gotPicture);

    Stats.bytes += data->size;
    if (gotPicture) Stats.frames++;
    if (now - Stats.windowStart >= 1000000) {
        Stats.fps = Stats.frames;
        Stats.kbps = (int) (Stats.bytes * 8 / 1000);
        Stats.frames = 0;
        Stats.bytes = 0;
        Stats.windowStart = now;
        /* A line every few seconds, so the log shows whether the picture kept running */
        if (++Stats.windows % 5 == 0) {
            AppLog("Video: %dx%d, %d fps, %d kbit/s, %u decode errors, %u frames skipped, %u resets",
                   (int) StreamWidth, (int) StreamHeight, (int) Stats.fps, (int) Stats.kbps,
                   (unsigned) Stats.decodeErrors, (unsigned) Stats.skipped, (unsigned) Stats.resets);
        }
    }

    if (ret < 0) {
        Stats.decodeErrors++;
        /* The decoder doesn't recover by itself: reset it when the requested keyframe arrives */
        Decoder.needReset = true;
        Decoder.waitingForKeyframe = true;
        if (now - Decoder.lastKeyframeRequest < KEYFRAME_REQUEST_INTERVAL_US) {
            return IHS_StreamVideoSubmitOK;
        }
        Decoder.lastKeyframeRequest = now;
        const uint8_t *bytes = IHS_BufferPointer(data);
        size_t spsSize = 0;
        AppLog("Video: decode failed (0x%08X) on a %u byte frame (%02x %02x %02x %02x %02x %02x, key=%d, sps=%d), "
               "requesting keyframe", (unsigned) ret, (unsigned) data->size, bytes[0], data->size > 1 ? bytes[1] : 0,
               data->size > 2 ? bytes[2] : 0, data->size > 3 ? bytes[3] : 0, data->size > 4 ? bytes[4] : 0,
               data->size > 5 ? bytes[5] : 0, (int) (flags & IHS_StreamVideoFrameKeyFrame),
               FindSPS(bytes, data->size, &spsSize) != NULL);
        return IHS_StreamVideoSubmitReportLost;
    }
    return IHS_StreamVideoSubmitOK;
}

static void Stop(IHS_Session *session, void *context) {
    (void) session;
    (void) context;
    AppLog("Video: stop");
    FrontTexture = -1;
    DecoderDestroy();
}

const IHS_StreamVideoCallbacks VideoCallbacks = {
        .start = Start,
        .submit = Submit,
        .stop = Stop,
};

VideoRect VideoGetRect(void) {
    int width = OutputWidth, height = OutputHeight;
    VideoRect rect = {0, 0, SCREEN_WIDTH, SCREEN_HEIGHT};
    if (width <= 0 || height <= 0) return rect;
    rect.w = (float) width;
    rect.h = (float) height;
    rect.x = (float) ((SCREEN_WIDTH - width) / 2);
    rect.y = (float) ((SCREEN_HEIGHT - height) / 2);
    return rect;
}

bool VideoDraw(void) {
    int front = FrontTexture;
    if (front < 0 || OutputWidth <= 0 || OutputHeight <= 0) return false;
    VideoRect rect = VideoGetRect();
    vita2d_draw_texture_part(Textures[front], rect.x, rect.y, 0, 0, rect.w, rect.h);
    return true;
}

void VideoGetStats(VideoStats *stats) {
    stats->width = StreamWidth;
    stats->height = StreamHeight;
    stats->fps = Stats.fps;
    stats->kbps = Stats.kbps;
    stats->decodeErrors = Stats.decodeErrors;
    stats->skipped = Stats.skipped;
}

void VideoClearError(void) {
    ErrorMessage[0] = '\0';
}

const char *VideoGetError(void) {
    return ErrorMessage;
}
