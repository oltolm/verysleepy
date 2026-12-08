// Fibers, their scopes and the dispatcher. The window procedure hands each message to the newest
// fiber waiting for it; what no fiber wants goes to common(), then to DefWindowProc.
#include "fiber.h"

enum { F_NEW, F_WAITING, F_BUSY, F_DONE };
// The stack each fiber reserves; committed as it is used. The file dialogs run shell code on it.
enum { FIBER_STACK = 1 << 20, MAX_DEFERRED = 256 };

typedef struct Fiber {
    Link link;      // in live, oldest first: a child is always newer than its parent
    Link sibling;   // in its scope's children
    Link scopes;    // the scopes it has open
    Scope *scope;
    int state;
    bool cancelled;
    bool closing;   // waiting in scope_close: only its children finishing wakes it
    Str name;
    void *handle;
    Err (*fn)(void *);
    void *arg;
    Wants wants;
    void *resumer;
    Msg *msg;
} Fiber;

static Arena fiber_arena;
static Pool fiber_pool;
static Link live;
static Fiber *running;
static Scope root;

// Messages wanted by a fiber that is busy; replayed in order once all fibers wait.
static Arena queue_arena;
static DEQUE(Msg) deferred;

static struct { int delivered, cross, deferred, common, fallback, dropped; } stats;
int verbose;
int quit;
volatile LONG g_synthetic;

Err fibers_init(void)
{
    Err e = arena_init(&queue_arena, 1 << 20);
    if (e == OK)
        e = arena_init(&fiber_arena, 1 << 20);
    if (e != OK)
        return e;
    deque_init(&deferred, &queue_arena, 0);
    pool_init(&fiber_pool, &fiber_arena, sizeof(Fiber));
    list_init(&live);
    root = (Scope){ 0 };
    list_init(&root.children);
    list_init(&root.link);
    return OK;
}

Scope *ui_root(void)
{
    return &root;
}

static void say(Str who, Str what, UINT msg)
{
    out_printf("  %.*ls%.*ls0x%x", STR_ARG(who), STR_ARG(what), msg);
}

static bool matches(const Fiber *f, const Msg *m)
{
    for (int i = 0; i < f->wants.n; i++) {
        const Want *w = &f->wants.items[i];
        if ((w->hwnd && w->hwnd != m->hwnd) || m->msg < w->lo || m->msg > w->hi)
            continue;
        if (w->id) {
            UINT_PTR id = m->msg == WM_COMMAND ? LOWORD(m->wp)
                        : m->msg == WM_NOTIFY ? ((NMHDR *)m->lp)->idFrom
                        : m->wp;
            UINT_PTR want = w->id;
            if (m->msg == WM_NOTIFY && (want >> 32)) {
                if ((UINT)(want >> 32) != ((NMHDR *)m->lp)->code)
                    continue;
                want = (UINT)want;
            }
            if (id != want)
                continue;
        }
        return true;
    }
    return false;
}

// Newest fiber, waiting or busy, that wants this message.
static Fiber *target(const Msg *m)
{
    for (Link *it = live.prev; it != &live; it = it->prev) {
        Fiber *f = LIST_ENTRY(it, Fiber, link);
        if ((f->state == F_WAITING || f->state == F_BUSY) && matches(f, m))
            return f;
    }
    return NULL;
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

static bool timer_pending(WPARAM id)
{
    for (int i = 0; i < deferred.count; i++)
        if (deque_at(&deferred, i).msg == WM_TIMER && deque_at(&deferred, i).wp == id)
            return true;
    return false;
}

// A message without a window (a scope's fiber finished) goes to a fiber or nowhere.
static LRESULT dispatch(Msg *m)
{
    Fiber *f = target(m);
    if (f && f->state == F_WAITING) {
        stats.delivered++;
        if (running) {
            stats.cross++;
            if (verbose)
                say(running->name, STR(L" busy, message goes to another fiber: "), m->msg);
        }
        run_fiber(f, m);
        return m->replied ? m->result : m->hwnd ? DefWindowProcW(m->hwnd, m->msg, m->wp, m->lp) : 0;
    }
    if (f && (m->msg == WM_TIMER || m->msg == WM_COMMAND || m->msg >= WM_APP)) {
        if (m->msg == WM_TIMER && timer_pending(m->wp))
            return 0;
        if (deferred.count == MAX_DEFERRED || deque_push_back(&deferred, *m) != OK) {
            stats.dropped++;
            return 0;
        }
        stats.deferred++;
        if (verbose)
            say(f->name, STR(L" busy, message deferred: "), m->msg);
        return 0;
    }
    if (!m->hwnd)
        return 0;
    if (common(m)) {
        stats.common++;
        return m->replied ? m->result : DefWindowProcW(m->hwnd, m->msg, m->wp, m->lp);
    }
    stats.fallback++;
    return DefWindowProcW(m->hwnd, m->msg, m->wp, m->lp);
}

// Fibers spawned meanwhile are appended, so the walk reaches them too. Nothing is unlinked here:
// finished fibers stay until drain_and_reap.
static void start_new(void)
{
    for (Link *it = live.next; it != &live; it = it->next) {
        Fiber *f = LIST_ENTRY(it, Fiber, link);
        if (f->state == F_NEW)
            run_fiber(f, NULL);
    }
}

// Marks s, its fibers and the scopes they have open as cancelled; wake() resumes them.
static void mark(Scope *s)
{
    s->cancelled = true;
    for (Link *c = s->children.next; c != &s->children; c = c->next) {
        Fiber *f = LIST_ENTRY(c, Fiber, sibling);
        f->cancelled = true;
        for (Link *o = f->scopes.next; o != &f->scopes; o = o->next)
            mark(LIST_ENTRY(o, Scope, link));
    }
}

// Resumes the cancelled fibers that wait, newest first, so children end before their parents
// close. A resumed fiber finishes, or waits in scope_close: either way it is not picked again.
// The walk starts over each time, as running a fiber can change the list.
static void wake(void)
{
    for (;;) {
        Fiber *next = NULL;
        for (Link *it = live.prev; it != &live && !next; it = it->prev) {
            Fiber *f = LIST_ENTRY(it, Fiber, link);
            if (f->cancelled && f->state == F_WAITING && !f->closing)
                next = f;
        }
        if (!next)
            return;
        run_fiber(next, NULL);
    }
}

void scope_cancel(Scope *s)
{
    mark(s);
    if (!running)
        wake();   // on a fiber, the dispatcher wakes them once the current message is handled
}

// Only on the main fiber, where every fiber is waiting. Replays the deferred messages, wakes the
// cancelled fibers, and deletes the finished ones, telling each scope's owner, until all is quiet.
static void drain_and_reap(void)
{
    static bool draining;
    if (draining)
        return;
    draining = true;
    for (bool again = true; again;) {
        again = false;
        while (deferred.count && !quit) {
            Msg d = deque_pop_front(&deferred);
            dispatch(&d);
            start_new();
        }
        wake();
        LIST_FOR(it, &live) {
            Fiber *f = LIST_ENTRY(it, Fiber, link);
            if (f->state != F_DONE)
                continue;
            Msg done = { NULL, WM_APP_FIBER_DONE, (WPARAM)(UINT_PTR)f->scope, 0, 0, 0 };
            DeleteFiber(f->handle);
            list_remove(&f->link);
            pool_put(&fiber_pool, f);
            dispatch(&done);   // to the owner, if it waits in scope_close
            start_new();
            again = true;
        }
    }
    draining = false;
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
    return r;
}

void start_pending(void)
{
    start_new();
    if (!running)
        drain_and_reap();
}

static void WINAPI fiber_entry(void *p)
{
    Fiber *f = p;
    Err e = f->fn(f->arg);
    Scope *s = f->scope;
    list_remove(&f->sibling);
    if (e != OK && e != ERR_CANCELLED) {
        out_printf("-- fiber %.*ls failed: error %d", STR_ARG(f->name), e);
        if (s->err == OK)
            s->err = e;
        if (s != &root)
            mark(s);   // its siblings; woken once this message is handled
    }
    f->state = F_DONE;
    if (verbose)
        say(f->name, STR(L" finished "), 0);
    SwitchToFiber(f->resumer);
}

void scope_open(Scope *s)
{
    *s = (Scope){ .owner = running, .cancelled = running->cancelled };
    list_init(&s->children);
    list_push_back(&running->scopes, &s->link);
}

Err scope_spawn(Scope *s, Str name, Err (*fn)(void *), void *arg)
{
    Fiber *f = pool_get(&fiber_pool);
    if (!f)
        return ERR_FULL;
    void *handle = CreateFiberEx(0, FIBER_STACK, 0, fiber_entry, f);
    if (!handle) {
        pool_put(&fiber_pool, f);
        return ERR_WIN32;
    }
    *f = (Fiber){ .scope = s, .state = F_NEW, .cancelled = s->cancelled, .name = name, .handle = handle,
                  .fn = fn, .arg = arg };
    list_init(&f->scopes);
    list_push_back(&live, &f->link);
    list_push_back(&s->children, &f->sibling);
    return OK;
}

// Waits without looking at the cancellation: for scope_close.
static Msg *suspend(Wants wants)
{
    Fiber *f = running;
    f->wants = wants;
    f->state = F_WAITING;
    SwitchToFiber(f->resumer);
    return f->msg;
}

Err scope_close(Scope *s)
{
    const Want wants[] = { { NULL, WM_APP_FIBER_DONE, WM_APP_FIBER_DONE, (UINT_PTR)s } };
    while (!list_empty(&s->children)) {
        running->closing = true;
        (void)suspend(WANTS(wants));
        running->closing = false;
    }
    list_remove(&s->link);
    return s->err;
}

Msg *ui_wait(Wants wants)
{
    if (running->cancelled)
        return NULL;
    Msg *m = suspend(wants);
    return running->cancelled ? NULL : m;
}

void ui_reply(Msg *m, LRESULT r)
{
    m->result = r;
    m->replied = 1;
}

void fibers_shutdown(void)
{
    scope_cancel(&root);
    out_printf("delivered %d (%d while another fiber was busy), deferred %d, common %d, default %d, dropped %d",
               stats.delivered, stats.cross, stats.deferred, stats.common, stats.fallback, stats.dropped);
    // What is left never started, or is stuck in a modal loop.
    LIST_FOR(it, &live)
        DeleteFiber(LIST_ENTRY(it, Fiber, link)->handle);
    list_init(&live);
    arena_release(&fiber_arena);
    arena_release(&queue_arena);
}
