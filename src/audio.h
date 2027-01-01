#pragma once

#include "ihslib/audio.h"

extern const IHS_StreamAudioCallbacks AudioCallbacks;

/**
 * How much audio to hold back before playing. More rides out Wi-Fi jitter without
 * stuttering, at the cost of that much extra delay. Applies from the next stream.
 */
void AudioSetBufferMs(int bufferMs);
