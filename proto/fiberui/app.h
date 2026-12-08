// Shared basics (Str, Err, ids) and the application state every module uses.
#pragma once
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdbool.h>

#define COUNTED_BY(n) __attribute__((counted_by(n)))
#define COUNTOF(a) ((int)(sizeof(a) / sizeof *(a)))

// Stand-in for C2y defer: runs fn(&variable) at scope exit, in reverse declaration order.
// Fibers must return normally to release: DeleteFiber on a suspended fiber skips the cleanups.
#define DEFER(fn) __attribute__((cleanup(fn)))

typedef struct { HDC dc; HGDIOBJ old; } Selected;   // an object selected into dc; old is put back
typedef struct { HWND hwnd; PAINTSTRUCT ps; } Paint; // hwnd is NULL until BeginPaint ran

static inline void defer_delete_dc(HDC *p) { if (*p) DeleteDC(*p); }
static inline void defer_release_screen_dc(HDC *p) { if (*p) ReleaseDC(NULL, *p); }
static inline void defer_delete_bitmap(HBITMAP *p) { if (*p) DeleteObject(*p); }
static inline void defer_delete_font(HFONT *p) { if (*p) DeleteObject(*p); }
static inline void defer_deselect(Selected *p) { if (p->old) SelectObject(p->dc, p->old); }
static inline void defer_end_paint(Paint *p) { if (p->hwnd) EndPaint(p->hwnd, &p->ps); }
static inline void defer_close_handle(HANDLE *p) { if (*p != INVALID_HANDLE_VALUE) CloseHandle(*p); }
static inline void defer_free(void *p) { free(*(void **)p); }

// Counted string; not NUL-terminated as far as the code is concerned.
typedef struct {
    int len;
    const wchar_t *chars COUNTED_BY(len);
} Str;

#define STR(lit) ((Str){ COUNTOF(lit) - 1, lit })
#define STR_INIT(lit) { COUNTOF(lit) - 1, lit }

// Returned by functions that can fail; results go through out parameters.
typedef enum [[nodiscard]] {
    OK = 0,
    ERR_NO_FIBER,   // all fiber slots in use
    ERR_WIN32,      // a Win32 call failed; GetLastError() right after says why
    ERR_IO,         // a file could not be opened or written
    ERR_FORMAT,     // a layout string is malformed or does not fit
    ERR_LEXER,      // Lexilla has no lexer of that name
} Err;

enum {
    IDC_FUNCS = 100, IDC_CALLERS, IDC_LOG, IDC_START, IDC_ABOUT, IDC_TABS,
    IDC_SOURCE = 110,
    TIMER_SAMPLE = 1,
    WM_APP_TABPRESS = WM_APP + 1,
    WM_APP_SYNC = WM_APP + 2,     // --auto: sets g_sync once everything posted before it is handled
    WM_APP_DOCKKEY = WM_APP + 3,  // wp: F6 or an arrow key, lp: KM_* modifiers; posted by the message pump
    WM_APP_RELAYOUT = WM_APP + 4, // --auto: the docking state was changed from outside; rebuild tabs and layout
    WM_APP_GOTO = WM_APP + 5,     // --auto: wp: 1-based source line to show centred; the UI thread owns the view
    WM_APP_FOCUS = WM_APP + 6,    // --auto: wp: the window to give the keyboard focus
    KM_SHIFT = 1, KM_CTRL = 2, KM_ALT = 4,
    MK_AUTOPILOT = 0x10000        // --auto: marks the autopilot's mouse messages
};

extern int g_dark;
extern int g_mode_forced;          // --light / --dark given: the system setting is ignored
extern volatile int g_force_mode;  // --auto only: mode the next setting change applies, -1 for none
extern HWND g_main, g_start, g_about, g_overlay;
extern HWND volatile g_dialog;
extern HWND g_tabs[2];
extern HFONT g_font;
extern int g_rows;
extern int g_ready;
extern int dpi;
#define S(x) MulDiv((x), dpi, 96)

enum { NPAGES = 4, PAGE_SOURCE = 3 };
typedef struct { Str title; HWND hwnd; } Page;
extern Page pages[NPAGES];

void log_line(Str s);
