#pragma once

#include "ihslib/common.h"

/** Opens ux0:data/vitasteamlink/log.txt, replacing the previous run's log. */
void LogInit(void);

/** Writes the queued lines to the file. Call regularly from the main thread only. */
void LogFlush(void);

void LogQuit(void);

void AppLog(const char *fmt, ...) __attribute__ ((format (printf, 1, 2)));

/** IHS_LogFunction for clients and sessions. Verbose is dropped, and Debug is kept only for the client. */
void LogIHS(IHS_LogLevel level, const char *tag, const char *message);
