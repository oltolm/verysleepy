// Fibers and the message dispatcher, with structured concurrency.
//
// Every fiber runs in a Scope: one that the fiber starting it has open, or the root, for the
// application's own fibers. A scope closes only once all its fibers have finished, so no fiber
// outlives the code that started it, and what it was handed (arg) stays valid while it runs:
//
//     Scope s;
//     scope_open(&s);                                   // on this fiber's stack
//     Reader r = { ... };
//     if (scope_spawn(&s, STR(L"reader"), reader, &r) != OK)
//         ...;
//     ...                                               (this fiber goes on: ui_wait as usual)
//     Err e = scope_close(&s);                          // waits for the children
//
// Cancelling a scope cancels its fibers and the scopes they have open, all the way down. A
// cancelled fiber's ui_wait returns NULL: the fiber returns, through its own cleanups (DEFER).
// A fiber that returns an error cancels its siblings, and scope_close returns that error; under
// the root it is only reported. Results go back through arg. Shutdown cancels the root and
// lets every fiber unwind.
//
// Each fiber has its own stack, made when it starts and freed once it finished: microseconds.
//
// Which messages reach a fiber. A fiber runs only at the top of a message loop, never inside a
// SendMessage, so nothing it does re-enters a window procedure that is half way through:
//   - posted ones: to the newest fiber waiting for one, while the message is dispatched; queued
//     while a fiber is busy (in a modal loop). A hook tells posted from sent (fiber.c).
//   - sent WM_COMMAND, WM_CLOSE, WM_CAPTURECHANGED: by value and with nothing to answer. They are
//     answered 0 at once and queued.
//   - other sent ones (notifications, painting, sizing, WM_DPICHANGED, ...): never. common()
//     answers them from state, and posts a message of its own when a fiber has to act on one.
// A message a fiber takes is answered 0, without the default processing.
// When several fibers want a message, the newest (the last spawned) gets it.
// While a fiber is in a modal loop (a file dialog, a context menu) no other fiber runs, and none
// starts: the queue goes to the fibers in order once the loop ends; what no fiber wants by then
// goes to common(). Fibers never answer a message: ui_reply is for common().
#pragma once
#include "app.h"

typedef struct {
    HWND hwnd;
    UINT msg;
    WPARAM wp;
    LPARAM lp;
    LRESULT result;
    int replied;
} Msg;

// What a waiting fiber accepts: a message range, optionally only from one
// window and with one id (LOWORD(wp) of WM_COMMAND, idFrom of WM_NOTIFY,
// wp of anything else). For WM_NOTIFY, NOTIFY(id, code) narrows it to one notification code, so
// the fibers never see the synchronous ones (LVN_GETDISPINFO, NM_CUSTOMDRAW).
typedef struct {
    HWND hwnd;
    UINT lo, hi;
    UINT_PTR id;
} Want;

#define NOTIFY(id, code) (((UINT_PTR)(UINT)(code) << 32) | (UINT)(id))

typedef struct {
    int n;
    const Want *items COUNTED_BY(n);
} Wants;

#define WANTS(a) ((Wants){ COUNTOF(a), a })

// Opaque: only the functions below touch it.
typedef struct Scope {
    Link children;          // its fibers that have not finished
    Link link;              // in the owner's open scopes
    struct Fiber *owner;    // NULL for the root
    bool cancelled;
    Err err;                // the first error a fiber in it returned
} Scope;

extern int verbose;
extern int quit;
extern volatile LONG g_synthetic;

// Defined by the application: messages no fiber waits for.
int common(Msg *m);

Err fibers_init(void);   // before the first message
LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l);
void start_pending(void);   // starts the fibers spawned from outside a message
void fibers_shutdown(void); // cancels the root, lets the fibers unwind, prints the statistics
bool fibers_pending(void);  // queued messages or new fibers wait for the dispatcher's next turn

Scope *ui_root(void);
void scope_open(Scope *s);   // on a fiber; s stays where it is until scope_close
// s is open on this fiber (or is the root, outside any fiber). The fiber starts once the current
// message has been handled; a fiber spawned into a cancelled scope starts cancelled.
[[nodiscard]] Err scope_spawn(Scope *s, Str name, Err (*fn)(void *arg), void *arg);
void scope_cancel(Scope *s);
[[nodiscard]] Err scope_close(Scope *s);   // waits for its fibers, even when cancelled itself

// NULL once this fiber is cancelled: return then. The wants must stay valid while waiting.
Msg *ui_wait(Wants wants);
void ui_reply(Msg *m, LRESULT r);
