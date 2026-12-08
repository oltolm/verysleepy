// --auto: the scripted scenario that runs on a second thread, and the heartbeat fiber it checks.
#pragma once
#include "app.h"
#include "fiber.h"

extern HANDLE g_sync;               // set by the UI thread on WM_APP_SYNC
extern volatile int g_synth_mods;   // KM_* modifiers the pump uses instead of the keyboard state
extern volatile int g_auto_failures;
extern int g_source_only;           // --source-only: only the open tests and the Source view tests
extern int g_views_only;           // --views-only: skip the docking, settings, theme and dialog tests
extern int g_profile_only;         // --profile-only: only the capture flow tests
extern Path g_auto_file;           // the capture given on the command line, empty for none

extern DWORD ui_thread;

// The scenario's helpers, shared with the view tests (autoviews.c).
// Prints "[auto] <what>: ok" or ": FAILED", counting failures; what is a printf format.
#define check(ok, fmt, ...) \
    do { PRINTF_CHECK(fmt __VA_OPT__(,) __VA_ARGS__); check_((ok), L"" fmt __VA_OPT__(,) __VA_ARGS__); } while (0)
void check_(bool ok, const wchar_t *fmt, ...);
#define say(fmt, ...) out_printf("[auto] " fmt __VA_OPT__(,) __VA_ARGS__)
void shot(HWND h, Str what, int from_screen);         // <what>-<dark|light>.bmp
void post_mouse(UINT msg, POINT p);
void sync_ui(void);                                   // returns once the UI thread handled what was posted
void post_key(UINT vk, int mods);                     // to the focused window, then synced
void menu_key(UINT vk);
int in_menu_mode(void);
int wait_for(volatile int *counter, int n, int ms);
void text_of(HWND h, Buf *out);      // the window's text, replacing out (len from the call's result)
// Checks that root and every visible window under it have an MSAA name, as a screen reader asks.
void a11y_check(HWND root, const char *what);
void status_of(Buf *out);            // the status bar's text, replacing out
// The view tests: run on the scenario thread, after the open tests.
void views_autotest(void);
void views_theme_test(void);   // after a theme switch
// The capture flow: picker, launch dialog, capture window (autoprofile.c).
void profile_autotest(void);

DWORD WINAPI autopilot(void *arg);
// Fiber: counts a 50 ms timer in g_ticks, so a check can see that fibers keep running.
Err heartbeat_fiber(void *arg);
