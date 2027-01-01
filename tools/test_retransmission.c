/*
 * Stress test for third_party/ihslib/src/session/retransmission.c with the library's real timer
 * and queue code. One thread sends packets, another acknowledges them at about the moment
 * they are due for a resend, which is what a congested Wi-Fi link does.
 * Run through tools/test_retransmission.sh, which adds AddressSanitizer.
 */
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "session/session_pri.h"

/* --- the parts of the library the test stands in for ------------------------------------ */

struct IHS_Mutex { pthread_mutex_t m; };
struct IHS_Thread { pthread_t t; void (*f)(void *); void *c; };

IHS_Mutex *IHS_MutexCreate(void) {
    IHS_Mutex *mutex = calloc(1, sizeof(IHS_Mutex));
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&mutex->m, &attr);
    return mutex;
}
void IHS_MutexDestroy(IHS_Mutex *mutex) { pthread_mutex_destroy(&mutex->m); free(mutex); }
bool IHS_MutexLock(IHS_Mutex *mutex) { return pthread_mutex_lock(&mutex->m) == 0; }
bool IHS_MutexUnlock(IHS_Mutex *mutex) { return pthread_mutex_unlock(&mutex->m) == 0; }
static void *ThreadMain(void *arg) { IHS_Thread *t = arg; t->f(t->c); return NULL; }
IHS_Thread *IHS_ThreadCreate(IHS_ThreadFunction *f, const char *name, void *c) {
    (void) name;
    IHS_Thread *t = calloc(1, sizeof(IHS_Thread));
    t->f = f;
    t->c = c;
    pthread_create(&t->t, NULL, ThreadMain, t);
    return t;
}
void IHS_ThreadJoin(IHS_Thread *t) { pthread_join(t->t, NULL); free(t); }
void IHS_BaseLog(IHS_Base *s, IHS_LogLevel l, const char *t, const char *f, ...) {
    (void) s; (void) l; (void) t;
    /* Format it, so that reading a freed packet for the log line counts as well */
    char line[256];
    va_list args;
    va_start(args, f);
    vsnprintf(line, sizeof(line), f, args);
    va_end(args);
}
void IHS_SessionPacketClear(IHS_SessionPacket *packet, bool freeData) { IHS_BufferClear(&packet->body, freeData); }

/* --- a send queue like session.c's ------------------------------------------------------ */

#define PACKETS 6000
#define RING 65536
static struct { IHS_SessionPacket packet; bool retransmit; } Ring[RING];
static size_t Head, Tail;
static pthread_mutex_t RingLock = PTHREAD_MUTEX_INITIALIZER;
static atomic_int Resent, Cancelled;
static atomic_bool Done;
static IHS_Session *Session;

bool IHS_SessionQueuePacket(IHS_Session *session, IHS_SessionPacket *packet, bool retransmit) {
    (void) session;
    pthread_mutex_lock(&RingLock);
    Ring[Tail % RING].packet.header = packet->header;
    memset(&Ring[Tail % RING].packet.body, 0, sizeof(IHS_Buffer));
    IHS_BufferTransferOwnership(&packet->body, &Ring[Tail % RING].packet.body);
    Ring[Tail % RING].retransmit = retransmit;
    Tail++;
    pthread_mutex_unlock(&RingLock);
    if (packet->header.retransmitCount > 0) {
        Resent++;
    }
    return true;
}

static void *Sender(void *arg) {
    (void) arg;
    while (!Done || Head != Tail) {
        pthread_mutex_lock(&RingLock);
        if (Head == Tail) {
            pthread_mutex_unlock(&RingLock);
            usleep(200);
            continue;
        }
        IHS_SessionPacket packet = Ring[Head % RING].packet;
        bool retransmit = Ring[Head % RING].retransmit;
        Head++;
        pthread_mutex_unlock(&RingLock);
        if (retransmit) {
            IHS_RetransmissionQueue(&Session->retransmission, &packet);
        }
        IHS_BufferClear(&packet.body, true);
    }
    return NULL;
}

static void *Acknowledger(void *arg) {
    uint16_t id = (uint16_t) (uintptr_t) arg;
    for (int n = 0; n < 12 && !IHS_RetransmissionCancel(&Session->retransmission, 1, id, 0); n++) {
        usleep(1000);
    }
    Cancelled++;
    return NULL;
}

int main(void) {
    IHS_TimerInit();
    Session = calloc(1, sizeof(IHS_Session));
    Session->timers = IHS_TimerCreate();
    IHS_RetransmissionInit(&Session->retransmission, Session);
    pthread_t sender, acks[64];
    pthread_create(&sender, NULL, Sender, NULL);
    unsigned int seed = 1;
    for (int n = 0; n < PACKETS; n += 64) {
        for (int i = 0; i < 64; i++) {
            IHS_SessionPacket packet;
            memset(&packet, 0, sizeof(packet));
            packet.header.channelId = 1;
            packet.header.packetId = (uint16_t) (n + i);
            IHS_BufferInit(&packet.body, 64, 2048);
            IHS_BufferAppendMem(&packet.body, (const uint8_t *) "0123456789abcdef0123456789abcdef", 32);
            IHS_BufferOffsetBy(&packet.body, IHS_PACKET_HEADER_SIZE);
            IHS_SessionQueuePacket(Session, &packet, true);
        }
        usleep(3000 + rand_r(&seed) % 9000);    /* resends are due after 10 ms */
        for (int i = 0; i < 64; i++) {
            pthread_create(&acks[i], NULL, Acknowledger, (void *) (uintptr_t) (n + i));
        }
        for (int i = 0; i < 64; i++) {
            pthread_join(acks[i], NULL);
        }
    }
    Done = true;
    pthread_join(sender, NULL);
    usleep(400000);    /* let every remaining resend run out */
    IHS_TimerDestroy(Session->timers);
    IHS_RetransmissionDeinit(&Session->retransmission);
    printf("Retransmission test passed: %d packets, %d resends\n", PACKETS, (int) Resent);
    return 0;
}
