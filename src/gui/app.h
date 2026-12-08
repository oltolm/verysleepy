// Application state every module uses, and the ids and messages of the whole GUI.
#pragma once
#include "base.h"
#include "resource.h"

enum {
    IDC_PAGE = 100,             // page i has id IDC_PAGE + i
    IDC_TABS = 120,             // + group slot, in a dock's host
    IDC_STATUS = 130,
    IDC_PROGRESS,
    IDC_POPUP_TEXT = 140,
    IDC_POPUP_ICON,
    IDC_POPUP_TITLE,
    IDC_DIALOG_PANE = 150,
    IDC_DIALOG_REFRESH,         // WM_COMMAND to a dialog: F5
    TIMER_TICK = 1,             // --auto: the heartbeat fiber
    WM_APP_TABPRESS = WM_APP + 1, // to a dock's host: wp: the group and tab pressed, lp: where (dock.c)
    WM_APP_SYNC = WM_APP + 2,     // --auto: sets g_sync once everything posted before it is handled
    WM_APP_DOCKKEY = WM_APP + 3,  // wp: F6 or an arrow key, lp: KM_* modifiers; posted by the message pump
    WM_APP_RELAYOUT = WM_APP + 4, // --auto: the docking state was changed from outside; rebuild tabs and layout
    WM_APP_FOCUS = WM_APP + 5,    // --auto: wp: the window to give the keyboard focus
    WM_APP_LOG = WM_APP + 6,      // from the core's log function: lines are queued (logview.c)
    WM_APP_SAVE_SETTINGS = WM_APP + 7,   // --auto: write the settings now
    WM_APP_CALL = WM_APP + 8,            // --auto: runs the function lp points to (LRESULT (*)(void *)) with wp, on the UI thread
    WM_APP_SOURCE = WM_APP + 9,          // from the source reader: lp: the job with the file's text
    WM_APP_UI = WM_APP + 10,             // to a pane: its fiber declares the next frame (ui.c)
    WM_APP_FIBER_DONE = WM_APP + 11,     // no window: wp: the Scope one of whose fibers finished (fiber.c)
    WM_APP_FIBER_KICK = WM_APP + 12,     // to fiber.c's window: run the queue and the new fibers
    WM_APP_POPUP_DPI = WM_APP + 13,      // to the popup: wp: its WM_DPICHANGED's wp (dialogs.c)
    WM_APP_PICKER = WM_APP + 14,         // shows the process picker (profile.c); at start without a file, --auto
    WM_APP_OPENED = WM_APP + 15,         // a capture was opened (open.c): the picker closes
    WM_APP_SESSION = WM_APP + 16,        // to the capture window: the session's state changed (profile.c)
    WM_APP_WORK_PROGRESS = WM_APP + 17,  // to the picker: its worker's progress (profile.c)
    WM_APP_WORK_DONE = WM_APP + 18,      // to the picker: its worker finished
    WM_APP_COLUMNS = WM_APP + 19,        // to a pane: wp: a list's control id; the user changed its columns (ui.c)
    WM_APP_JOB_REQ = WM_APP + 20,       // wp: a JobKind; the path is in g_job_path
    WM_APP_JOB_PROGRESS = WM_APP + 21,   // from the worker; the text and counts are in the job
    WM_APP_JOB_DONE = WM_APP + 22,       // from the worker; lp: the job
    WM_APP_JOB_CANCEL = WM_APP + 23,     // Esc while a job runs
    KM_SHIFT = 1, KM_CTRL = 2, KM_ALT = 4,
    MK_AUTOPILOT = 0x10000        // --auto: marks the autopilot's mouse messages
};

enum { PAGE_FUNCTIONS, PAGE_AVERAGES, PAGE_CALLSTACKS, PAGE_FILTERS, PAGE_SOURCE, PAGE_LOG, PAGE_CALLERS, PAGE_CALLEES,
       PAGE_SAMPLES, NPAGES };
enum { PK_LIST, PK_TEXT, PK_PANE, PK_SOURCE };   // a list view, a read-only multi-line edit, a window holding controls (views.c), or Scintilla (source.c)
typedef struct { Str title; HWND hwnd; int kind; } Page;
extern Page pages[NPAGES];

extern int g_dark;
extern int g_mode_forced;          // --light / --dark given or a fixed Appearance setting: the system is ignored
extern int g_mode_cmdline;         // --light / --dark given: the Appearance setting does not apply
extern volatile int g_force_mode;  // --auto only: mode the next setting change applies, -1 for none
extern HWND g_main, g_status, g_overlay;
extern HWND volatile g_dialog;
extern HFONT g_font;
extern int g_ticks;                // --auto: counted by the heartbeat fiber
extern int g_ready;
extern int dpi;
extern SleepyCapture *g_capture;   // the open capture, NULL for none
extern int g_exit_code;            // the program's, when it ends: 1 after a command line's capture failed
#define S(x) MulDiv((x), dpi, 96)

// Opens the URL in the browser; under --auto only logs it.
void open_url(Str url);
// The window title: "Very Sleepy - path"; an empty path gives just "Very Sleepy".
void set_title(Str path);
// Title and status bar from the open capture (its path and duration), or "Ready" without one.
void show_capture(void);
