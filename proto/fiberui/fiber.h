// Fibers and the message dispatcher: ui_wait / ui_spawn / ui_reply and the window procedure.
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
// wp of anything else).
typedef struct {
    HWND hwnd;
    UINT lo, hi;
    UINT_PTR id;
} Want;

typedef struct {
    int n;
    const Want *items COUNTED_BY(n);
} Wants;

#define WANTS(a) ((Wants){ COUNTOF(a), a })

extern int verbose;
extern int quit;
extern volatile LONG g_synthetic;

// Defined by the application: messages no fiber waits for.
int common(Msg *m);

LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l);
void start_pending(void);
Err ui_spawn(const char *name, void (*fn)(void *), void *arg);
Msg *ui_wait(Wants wants);
void ui_reply(Msg *m, LRESULT r);
void fibers_shutdown(void);   // prints the statistics, deletes the fibers
