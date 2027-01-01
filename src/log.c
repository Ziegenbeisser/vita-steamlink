#include "log.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/clib.h>

#include "config.h"

#define LOG_PATH APP_DATA_DIR "/log.txt"

/*
 * Lines are queued in memory and written by the main thread (LogFlush). Writing to the memory
 * card can take tens of milliseconds, which the network threads calling in here can't afford:
 * a stalled receive thread drops packets.
 */
#define LOG_QUEUE_SIZE (64 * 1024)

static SceUID LogFd = -1;
static pthread_mutex_t LogLock = PTHREAD_MUTEX_INITIALIZER;
static char LogQueue[LOG_QUEUE_SIZE];
static size_t LogQueued;
static unsigned LogDropped;

void LogInit(void) {
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir(APP_DATA_DIR, 0777);
    LogFd = sceIoOpen(LOG_PATH, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
}

static pthread_mutex_t FlushLock = PTHREAD_MUTEX_INITIALIZER;

static void LogFlushLocked(void);

void LogFlush(void) {
    pthread_mutex_lock(&FlushLock);
    LogFlushLocked();
    pthread_mutex_unlock(&FlushLock);
}

/*
 * newlib's assert() lands here. Record what failed, get it onto the memory card, and then
 * crash on purpose: that produces a core dump (ux0:data/psp2core-*), where a plain abort()
 * would just close the app.
 */
void __assert_func(const char *file, int line, const char *function, const char *expression) {
    AppLog("ASSERTION FAILED: %s, in %s at %s:%d", expression, function != NULL ? function : "?", file, line);
    LogFlush();
    *(volatile int *) 0 = line;
    for (;;) {
    }
}

static void LogFlushLocked(void) {
    static char pending[LOG_QUEUE_SIZE];
    pthread_mutex_lock(&LogLock);
    size_t size = LogQueued;
    unsigned dropped = LogDropped;
    memcpy(pending, LogQueue, size);
    LogQueued = 0;
    LogDropped = 0;
    pthread_mutex_unlock(&LogLock);
    if (LogFd < 0) return;
    if (size > 0) {
        sceIoWrite(LogFd, pending, size);
    }
    if (dropped > 0) {
        char line[64];
        int length = snprintf(line, sizeof(line), "[App] (%u log lines dropped)\n", dropped);
        sceIoWrite(LogFd, line, length);
    }
}

void LogQuit(void) {
    LogFlush();
    if (LogFd >= 0) {
        sceIoClose(LogFd);
        LogFd = -1;
    }
}

static void LogWrite(const char *line) {
    const size_t length = strlen(line);
    pthread_mutex_lock(&LogLock);
    if (LogQueued + length <= LOG_QUEUE_SIZE) {
        memcpy(&LogQueue[LogQueued], line, length);
        LogQueued += length;
    } else {
        LogDropped++;
    }
    pthread_mutex_unlock(&LogLock);
}

void AppLog(const char *fmt, ...) {
    char message[512];
    char line[560];
    va_list args;
    va_start(args, fmt);
    vsnprintf(message, sizeof(message), fmt, args);
    va_end(args);
    snprintf(line, sizeof(line), "[App] %s\n", message);
    LogWrite(line);
}

void LogIHS(IHS_LogLevel level, const char *tag, const char *message) {
    /* Debug is kept for the client (discovery, pairing); a session logs far too much at that level */
    if (level > IHS_LogLevelDebug || (level == IHS_LogLevelDebug && strcmp(tag, "Client") != 0)) return;
    char line[640];
    snprintf(line, sizeof(line), "[IHS.%s %s] %.560s\n", tag, IHS_LogLevelName(level), message);
    LogWrite(line);
}
