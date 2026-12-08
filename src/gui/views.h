// The main views over the open capture: function list with its name filter, callers, callees,
// call stacks, thread filter and per-thread samples (each page a pane of ui.h, declared by its own
// fiber), and the Source and Log pages. Selection, history, root, filters and the context menu
// drive them.
#pragma once
#include "ui.h"
#include "dock.h"

// The views' controls, for the tests. The first six are the lists.
enum { VC_FUNCS, VC_CALLERS, VC_CALLEES, VC_STACK, VC_TFILTER, VC_SAMPLES,
       VC_FILTER, VC_FILTER_MODULE, VC_FILTER_FILE, VC_STACK_PREV, VC_STACK_NEXT, VC_STACK_CSV, VC_STACK_LABEL, VC_COUNT };

enum {
    IDM_CTX_COPY = 300, IDM_CTX_COLLAPSE_FUNC, IDM_CTX_COLLAPSE_MOD, IDM_CTX_SET_ROOT, IDM_CTX_FILTER_FUNC,
    IDM_CTX_FILTER_MODULE, IDM_CTX_FILTER_SOURCE, IDM_CTX_HIGHLIGHT, IDM_CTX_UNHIGHLIGHT
};

extern volatile int g_ctx_inject;   // --auto: the command the next context menu returns instead of tracking
extern Buf g_job_name;              // JOB_OS_FUNCTION / JOB_OS_MODULE: the name, and whether to collapse it
extern volatile int g_job_flag;

// The Averages page's dock: Called From, Child Calls, Per Thread Samples.
extern Dock *g_averages;

// The panes into pages[], the Averages page and its dock, and the Source and Log pages; after ui_init.
Err views_create(HINSTANCE inst);
// The font of every page and control.
Err views_set_fonts(HFONT font);
// Starts the fibers.
Err views_start(void);

// A job is about to reload the capture or replace it: the lists let go of its strings first.
void views_detach(void);
// The job ended: a new capture resets the view state, a reload keeps it. ok: the job succeeded.
void views_after_job(int kind, bool ok);

bool views_can_back(void);
bool views_can_forward(void);
bool views_has_focus(void);
bool views_has_root(void);

// Asks the core again and shows every view (tests call it after using the API themselves).
void views_refresh(void);
// The control, for the tests; NULL before its pane's first frame.
HWND views_control(int which);
// A filter box's suggestions (VC_FILTER, VC_FILTER_MODULE, VC_FILTER_FILE), for the tests.
struct Completion *views_completion(int which);
