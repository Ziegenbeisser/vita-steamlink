/*
 * Host-side test of the patched ihslib packet window (third_party/ihslib/src/session/window.c).
 * Build and run with tools/test_window.sh.
 *
 * Simulates a video channel: frames of several packets each, sent in order with packet loss and
 * reordering, and checks that every frame that comes out is complete and in order, and that
 * frames keep coming out after losses (the upstream window stalled forever on a lost packet).
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ihs_buffer.h"
#include "session/window.h"

#define DISCARD_DIFF IHS_SESSION_PACKET_TIMESTAMP_FROM_MILLIS(60)
/* Time between frames in packet timestamp units; 60 frames per second unless a test changes it */
static uint32_t FrameInterval = 65536 / 60;

void IHS_SessionFrameClear(IHS_SessionFrame *frame, bool freeData) {
    IHS_BufferClear(&frame->body, freeData);
}

static uint32_t Random(uint32_t *state) {
    *state = *state * 1664525u + 1013904223u;
    return *state >> 8;
}

/* Timestamp distance between the packets of one frame. The host paces large frames. */
static uint32_t PacketSpacing;

/* Each packet's body is 8 bytes: frame number, fragment index, both little endian u32 */
static void MakePacket(IHS_SessionPacket *packet, uint16_t packetId, uint32_t frameNo, uint32_t fragment,
                       uint32_t fragmentCount) {
    memset(packet, 0, sizeof(*packet));
    packet->header.type = fragment == 0 ? IHS_SessionPacketTypeUnreliable : IHS_SessionPacketTypeUnreliableFrag;
    packet->header.packetId = packetId;
    /* Same convention as the wire: the head carries the number of continuation packets */
    packet->header.fragmentId = fragment == 0 ? (uint16_t) (fragmentCount - 1) : (uint16_t) fragment;
    packet->header.sendTimestamp = frameNo * FrameInterval + fragment * PacketSpacing;
    IHS_BufferInit(&packet->body, 8, 8);
    uint32_t payload[2] = {frameNo, fragment};
    IHS_BufferAppendMem(&packet->body, (const uint8_t *) payload, sizeof(payload));
}

typedef struct Result {
    uint32_t delivered, lastFrame, maxGap;
} Result;

static void Drain(IHS_SessionPacketsWindow *window, const uint32_t *fragmentCounts, Result *result) {
    IHS_SessionFrame frame;
    IHS_BufferInit(&frame.body, 64, 1024 * 1024);
    for (;;) {
        IHS_SessionPacketsWindowDiscard(window, DISCARD_DIFF);
        if (!IHS_SessionPacketsWindowPoll(window, &frame)) break;
        const uint32_t *payload = (const uint32_t *) IHS_BufferPointer(&frame.body);
        const uint32_t frameNo = payload[0];
        /* Complete: exactly the packets of one frame, in fragment order */
        assert(frame.body.size == fragmentCounts[frameNo] * 8);
        for (uint32_t i = 0; i < fragmentCounts[frameNo]; i++) {
            assert(payload[i * 2] == frameNo);
            assert(payload[i * 2 + 1] == i);
        }
        /* In order, never repeated */
        assert(result->delivered == 0 || frameNo > result->lastFrame);
        if (result->delivered > 0 && frameNo - result->lastFrame > result->maxGap) {
            result->maxGap = frameNo - result->lastFrame;
        }
        result->lastFrame = frameNo;
        result->delivered++;
        IHS_SessionPacketsWindowReleaseFrame(&frame);
    }
    IHS_BufferClear(&frame.body, true);
}

/* Returns the number of frames delivered. */
static Result Run(const char *name, uint16_t capacity, uint32_t frames, uint32_t maxFragments, unsigned lossPercent,
                  unsigned reorderPercent, uint16_t firstPacketId, uint32_t seed) {
    IHS_SessionPacketsWindow *window = IHS_SessionPacketsWindowCreate(capacity);
    uint32_t *fragmentCounts = calloc(frames, sizeof(uint32_t));
    uint32_t state = seed;
    uint16_t packetId = firstPacketId;
    Result result = {0, 0, 0};
    uint32_t lostPackets = 0, intactFrames = 0;
    IHS_SessionPacket held;
    bool holding = false;

    for (uint32_t frameNo = 0; frameNo < frames; frameNo++) {
        const uint32_t count = 1 + Random(&state) % maxFragments;
        fragmentCounts[frameNo] = count;
        bool intact = true;
        for (uint32_t fragment = 0; fragment < count; fragment++) {
            IHS_SessionPacket packet;
            MakePacket(&packet, packetId++, frameNo, fragment, count);
            if (Random(&state) % 100 < lossPercent) {
                IHS_BufferClear(&packet.body, true);
                lostPackets++;
                intact = false;
                continue;
            }
            if (!holding && Random(&state) % 100 < reorderPercent) {
                /* Deliver this one after the next packet */
                held = packet;
                holding = true;
                continue;
            }
            if (!IHS_SessionPacketsWindowAdd(window, &packet)) {
                /* What the data channel does on overflow */
                IHS_SessionPacketsWindowDiscard(window, 0);
            }
            IHS_BufferClear(&packet.body, true);
            if (holding) {
                if (!IHS_SessionPacketsWindowAdd(window, &held)) {
                    IHS_SessionPacketsWindowDiscard(window, 0);
                }
                IHS_BufferClear(&held.body, true);
                holding = false;
            }
        }
        if (intact) intactFrames++;
        Drain(window, fragmentCounts, &result);
    }
    if (holding) IHS_BufferClear(&held.body, true);

    printf("%-34s frames %u, intact %u, delivered %u, lost packets %u, longest gap %u frames, last delivered %u\n",
           name, frames, intactFrames, result.delivered, lostPackets, result.maxGap, result.lastFrame);
    IHS_SessionPacketsWindowDestroy(window);
    free(fragmentCounts);
    return result;
}

int main(void) {
    Result r;

    r = Run("clean, in order", 2048, 5000, 30, 0, 0, 0, 1);
    assert(r.delivered == 5000);

    r = Run("clean, reordered", 2048, 5000, 30, 0, 20, 100, 2);
    assert(r.delivered == 5000);

    r = Run("clean, packet ID wraps", 2048, 20000, 30, 0, 5, 65000, 3);
    assert(r.delivered == 20000);

    r = Run("clean, capacity not a power of 2", 100, 20000, 20, 0, 5, 65500, 4);
    assert(r.delivered == 20000);

    /* With loss, incomplete frames are dropped but the stream must keep flowing to the end */
    r = Run("1% loss", 2048, 20000, 30, 1, 5, 0, 5);
    assert(r.delivered > 10000 && r.lastFrame >= 20000 - 10 && r.maxGap < 30);

    r = Run("5% loss, ID wraps", 2048, 20000, 30, 5, 5, 64000, 6);
    assert(r.delivered > 4000 && r.lastFrame >= 20000 - 10 && r.maxGap < 60);

    r = Run("20% loss, small window", 256, 20000, 10, 20, 10, 0, 7);
    assert(r.delivered > 2000 && r.lastFrame >= 20000 - 20);

    r = Run("single packet frames, 10% loss", 256, 20000, 1, 10, 10, 0, 8);
    assert(r.delivered > 15000 && r.lastFrame >= 20000 - 10);

    /* Frames of up to 300 packets sent 1 ms apart take far longer to arrive than the loss
     * timeout. Nothing is lost here, so nothing may be given up on. */
    PacketSpacing = 65536 / 1000;
    r = Run("paced large frames, no loss", 2048, 3000, 300, 0, 5, 0, 9);
    assert(r.delivered == 3000);

    r = Run("paced large frames again", 2048, 5000, 300, 0, 5, 0, 10);
    assert(r.delivered == 5000);
    PacketSpacing = 65536 / 2000;
    r = Run("paced frames, 1% loss", 2048, 20000, 40, 1, 5, 0, 11);
    assert(r.delivered > 10000 && r.lastFrame >= 20000 - 10 && r.maxGap < 30);
    PacketSpacing = 0;

    /* A mostly idle screen: one frame a second. A frame that lost a packet must not hold the
     * next one back until even more traffic arrives. */
    FrameInterval = 65536;
    r = Run("one frame per second, 2% loss", 2048, 3000, 20, 2, 0, 0, 12);
    assert(r.delivered > 1500 && r.lastFrame >= 3000 - 3 && r.maxGap < 12);
    FrameInterval = 65536 / 60;

    printf("all window tests passed\n");
    return 0;
}
