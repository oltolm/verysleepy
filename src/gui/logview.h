// The Log page: the GUI's own lines and the core's log messages.
#pragma once
#include "fiber.h"

// The queue for the core's lines; before sleepy_set_log.
Err logview_init(void);
// Appends a line. UI thread only.
void log_line(Str s);
// The core's log function, for sleepy_set_log: any thread; the UI thread is woken to append it.
void log_from_core(void *ctx, int level, SleepyStr message);
// WM_APP_LOG: appends the queued lines. Answers synchronously, never waits.
int logview_common(Msg *m);

enum { IDM_LOG_COPY = 320, IDM_LOG_SELECT_ALL, IDM_LOG_CLEAR };
// The Log page's subclass: its context menu.
LRESULT CALLBACK logview_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data);
