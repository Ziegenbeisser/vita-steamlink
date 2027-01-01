/*
 * Host-side test for the gamepad report queue (third_party/ihslib/src/hid/report.c).
 * Many reports pile up before one send, as happens when the network thread is held up by a
 * game switch; the resulting message must still be intact and decode to the final state.
 * Run through tools/test_hid_report.sh, which adds AddressSanitizer.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "hid/report.h"

#define LEN 48

static int Decode(const IHS_HIDDeviceReportMessage *message, uint8_t *state) {
    for (size_t i = 0; i < message->n_reports; i++) {
        const CHIDDeviceInputReport *r = message->reports[i];
        if (r->has_full_report) {
            memcpy(state, r->full_report.data, r->full_report.len);
            continue;
        }
        size_t at = (LEN + 7) / 8;
        for (size_t b = 0; b < LEN; b++) {
            if (r->delta_report.data[b >> 3] & (1 << (b % 8))) {
                state[b] = r->delta_report.data[at++];
            }
        }
        if (at != r->delta_report.len) {
            return 0;
        }
    }
    return 1;
}

static void Run(size_t count, int changedBytes) {
    IHS_HIDReportHolder holder;
    IHS_HIDReportHolderInit(&holder, 1);
    IHS_HIDReportHolderSetReportLength(&holder, LEN);
    uint8_t previous[LEN] = {0}, current[LEN] = {0}, host[LEN] = {0};

    IHS_HIDReportHolderAddFull(&holder, current, LEN);
    for (size_t n = 1; n <= count; n++) {
        for (int b = 0; b < changedBytes; b++) {
            current[(n + b) % LEN] = (uint8_t) (n * 7 + b + 1);
        }
        IHS_HIDReportHolderAddDelta(&holder, previous, current, LEN);
        memcpy(previous, current, LEN);
    }
    IHS_HIDDeviceReportMessage *message = IHS_HIDReportHolderGetMessage(&holder);
    assert(message != NULL);
    int intact = Decode(message, host) && memcmp(host, current, LEN) == 0;
    printf("%5zu reports, %2d bytes changing: %zu in message, %s\n", count, changedBytes, message->n_reports,
           intact ? "ok" : "WRONG STATE");
    assert(intact);
    IHS_HIDReportHolderResetMessage(&holder);

    /* Press and release between two sends: the release must not get lost */
    memset(host, 0, LEN);
    memcpy(host, current, LEN);
    current[3] ^= 1;
    IHS_HIDReportHolderAddDelta(&holder, previous, current, LEN);
    memcpy(previous, current, LEN);
    current[3] ^= 1;
    IHS_HIDReportHolderAddDelta(&holder, previous, current, LEN);
    message = IHS_HIDReportHolderGetMessage(&holder);
    assert(message != NULL && Decode(message, host) && memcmp(host, current, LEN) == 0);
    IHS_HIDReportHolderDeinit(&holder);
}

int main(void) {
    Run(1, 2);
    Run(1, LEN);
    Run(14, 4);
    Run(40, 4);
    Run(100, 12);
    Run(2000, 12);    /* half a minute without a send */
    puts("All gamepad report tests passed");
    return 0;
}
