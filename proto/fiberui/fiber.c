// Fibers and the dispatcher. The window procedure hands each message to the
// newest fiber waiting for it; what no fiber wants goes to common(), then to
// DefWindowProc.
#include "fiber.h"

enum { F_FREE, F_NEW, F_WAITING, F_BUSY, F_DONE };

typedef struct {
    int state;
    unsigned seq;
    const char *name;
    void *handle;
    void (*fn)(void *);
    void *arg;
    Wants wants;
    void *resumer;
    Msg *msg;
} Fiber;

static Fiber fibers[16];
static Fiber *running;
static unsigned next_seq;

// Messages wanted by a fiber that is busy; replayed once all fibers wait.
static Msg deferred[256];
static int ndeferred;

static struct { int delivered, cross, deferred, common, fallback, dropped; } stats;
int verbose;
int quit;
volatile LONG g_synthetic;

static int matches(const Fiber *f, const Msg *m)
{
    for (int i = 0; i < f->wants.n; i++) {
        const Want *w = &f->wants.items[i];
        if ((w->hwnd && w->hwnd != m->hwnd) || m->msg < w->lo || m->msg > w->hi)
            continue;
        if (w->id) {
            UINT_PTR id = m->msg == WM_COMMAND ? LOWORD(m->wp)
                        : m->msg == WM_NOTIFY ? ((NMHDR *)m->lp)->idFrom
                        : m->wp;
            if (id != w->id)
                continue;
        }
        return 1;
    }
    return 0;
}

// Newest fiber, waiting or busy, that wants this message.
static Fiber *target(const Msg *m)
{
    Fiber *best = NULL;
    for (int i = 0; i < (int)(sizeof fibers / sizeof *fibers); i++) {
        Fiber *f = &fibers[i];
        if ((f->state == F_WAITING || f->state == F_BUSY) && matches(f, m) && (!best || f->seq > best->seq))
            best = f;
    }
    return best;
}

static void run_fiber(Fiber *f, Msg *m)
{
    Fiber *prev = running;
    f->msg = m;
    f->state = F_BUSY;
    f->resumer = GetCurrentFiber();
    running = f;
    SwitchToFiber(f->handle);
    running = prev;
}

static LRESULT dispatch(Msg *m)
{
    Fiber *f = target(m);
    if (f && f->state == F_WAITING) {
        stats.delivered++;
        if (running) {
            stats.cross++;
            if (verbose)
                printf("  %s busy, message 0x%04X goes to %s\n", running->name, m->msg, f->name);
        }
        run_fiber(f, m);
        return m->replied ? m->result : DefWindowProcW(m->hwnd, m->msg, m->wp, m->lp);
    }
    if (f && (m->msg == WM_TIMER || m->msg == WM_COMMAND || m->msg >= WM_APP)) {
        for (int i = 0; i < ndeferred; i++)
            if (m->msg == WM_TIMER && deferred[i].msg == WM_TIMER && deferred[i].wp == m->wp)
                return 0;
        if (ndeferred == (int)(sizeof deferred / sizeof *deferred)) {
            stats.dropped++;
            return 0;
        }
        deferred[ndeferred++] = *m;
        stats.deferred++;
        if (verbose)
            printf("  %s busy, message 0x%04X deferred\n", f->name, m->msg);
        return 0;
    }
    if (common(m)) {
        stats.common++;
        return m->replied ? m->result : DefWindowProcW(m->hwnd, m->msg, m->wp, m->lp);
    }
    stats.fallback++;
    return DefWindowProcW(m->hwnd, m->msg, m->wp, m->lp);
}

void start_pending(void)
{
    for (int i = 0; i < (int)(sizeof fibers / sizeof *fibers); i++)
        if (fibers[i].state == F_NEW)
            run_fiber(&fibers[i], NULL);
}

// Only on the main fiber, where every fiber is waiting.
static void drain_and_reap(void)
{
    static int draining;
    if (draining)
        return;
    draining = 1;
    while (ndeferred && !quit) {
        Msg d = deferred[0];
        memmove(deferred, deferred + 1, --ndeferred * sizeof *deferred);
        dispatch(&d);
        start_pending();
    }
    for (int i = 0; i < (int)(sizeof fibers / sizeof *fibers); i++)
        if (fibers[i].state == F_DONE) {
            DeleteFiber(fibers[i].handle);
            fibers[i].state = F_FREE;
        }
    draining = 0;
}

LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    // Under --auto, real mouse input would race the autopilot's; drop it.
    if (g_synthetic && (m == WM_PARENTNOTIFY ||
                        (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST && !(w & MK_AUTOPILOT))))
        return DefWindowProcW(h, m, w, l);
    Msg msg = { h, m, w, l, 0, 0 };
    LRESULT r = dispatch(&msg);
    start_pending();
    if (!running)
        drain_and_reap();
    return r;
}

static void WINAPI fiber_entry(void *p)
{
    Fiber *f = p;
    f->fn(f->arg);
    f->state = F_DONE;
    if (verbose)
        printf("  fiber %s finished\n", f->name);
    SwitchToFiber(f->resumer);
}

// The new fiber starts once the current message has been handled.
Err ui_spawn(const char *name, void (*fn)(void *), void *arg)
{
    for (int i = 0; i < (int)(sizeof fibers / sizeof *fibers); i++)
        if (fibers[i].state == F_FREE) {
            void *handle = CreateFiber(0, fiber_entry, &fibers[i]);
            if (!handle)
                return ERR_WIN32;
            fibers[i] = (Fiber){ .state = F_NEW, .seq = ++next_seq, .name = name, .handle = handle,
                                 .fn = fn, .arg = arg };
            return OK;
        }
    return ERR_NO_FIBER;
}

// The wants must stay valid while waiting; the fiber's own stack is fine.
Msg *ui_wait(Wants wants)
{
    Fiber *f = running;
    f->wants = wants;
    f->state = F_WAITING;
    SwitchToFiber(f->resumer);
    return f->msg;
}

void ui_reply(Msg *m, LRESULT r)
{
    m->result = r;
    m->replied = 1;
}

void fibers_shutdown(void)
{
    printf("delivered %d (%d while another fiber was busy), deferred %d, common %d, default %d, dropped %d\n",
           stats.delivered, stats.cross, stats.deferred, stats.common, stats.fallback, stats.dropped);
    for (int i = 0; i < (int)(sizeof fibers / sizeof *fibers); i++)
        if (fibers[i].state != F_FREE)
            DeleteFiber(fibers[i].handle);
}
