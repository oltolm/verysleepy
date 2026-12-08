// Fibers, their scopes and the dispatcher. The window procedure hands each message a fiber may
// take to the newest fiber waiting for it; the rest goes to common(), then to DefWindowProc.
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

// Messages for a fiber that is busy or that may not run yet; replayed in order once all fibers
// wait. The kick, posted to a window of our own, gets the dispatcher back to the queue, the new
// fibers and the cancelled ones from the top of a message loop.
static Arena queue_arena;
static DEQUE(Msg) deferred;
static HWND kicker;
static bool kicked;

// Windows does not say whether a message was sent or posted. A WH_GETMESSAGE hook notes each
// message a loop (ours, a dialog's, a menu's) takes from the queue; the window procedure that then
// gets exactly that message, first, has a posted one, and anything else was sent. A hook of this
// kind leaves SendMessage on user32's fast path (uitest's test_send_hook measures it).
static HHOOK getmsg_hook;
static MSG taken;
static bool taken_fresh;

static struct { int delivered, deferred, common, fallback, dropped; } stats;
int verbose;
int quit;
volatile LONG g_synthetic;

static LRESULT CALLBACK kick_proc(HWND h, UINT m, WPARAM w, LPARAM l);

static LRESULT CALLBACK on_getmsg(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION && wp == PM_REMOVE) {
        taken = *(MSG *)lp;
        taken_fresh = true;
    }
    return CallNextHookEx(NULL, code, wp, lp);
}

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
    WNDCLASSW wc = { .lpfnWndProc = kick_proc, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"VerySleepyFibers" };
    if (!RegisterClassW(&wc))
        return ERR_WIN32;
    kicker = CreateWindowExW(0, wc.lpszClassName, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, wc.hInstance, NULL);
    if (!kicker)
        return ERR_WIN32;
    getmsg_hook = SetWindowsHookExW(WH_GETMESSAGE, on_getmsg, NULL, GetCurrentThreadId());
    return getmsg_hook ? OK : ERR_WIN32;
}

bool fibers_pending(void)
{
    return kicked;
}

static void kick(void)
{
    if (!kicked)
        kicked = PostMessageW(kicker, WM_APP_FIBER_KICK, 0, 0);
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

// Sent, but by value and with nothing to answer: answered 0, without the default processing,
// and queued.
static bool queued_kind(UINT msg)
{
    return msg == WM_COMMAND || msg == WM_CLOSE || msg == WM_CAPTURECHANGED;
}

// posted: a message loop dispatched m, so this is the top of a loop. A message a fiber takes is
// answered 0, without the default processing.
static LRESULT dispatch(Msg *m, bool posted)
{
    Fiber *f = posted || queued_kind(m->msg) ? target(m) : NULL;
    // A fiber that is running here is in a modal loop (a dialog, a menu): the others wait for it.
    if (f && posted && f->state == F_WAITING && !running) {
        stats.delivered++;
        run_fiber(f, m);
        return 0;
    }
    if (f && !(m->msg == WM_TIMER && timer_pending(m->wp))) {   // a timer once is enough
        if (deferred.count == MAX_DEFERRED || deque_push_back(&deferred, *m) != OK) {
            stats.dropped++;
            out_printf("-- dropped 0x%x for fiber %.*ls: the queue is full", m->msg, STR_ARG(f->name));
        } else {
            stats.deferred++;
            if (verbose)
                say(f->name, STR(L" queued: "), m->msg);
        }
    }
    if (f) {
        kick();
        return 0;
    }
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
    kick();
}

// Only on the main fiber, at the top of a message loop, where every fiber is waiting. Replays the
// queue, wakes the cancelled fibers, and deletes the finished ones, telling each scope's owner,
// until all is quiet. A queued message no fiber wants any more goes to common().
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
            Fiber *f = target(&d);
            if (f) {
                stats.delivered++;
                run_fiber(f, &d);
            } else if (IsWindow(d.hwnd) && !common(&d)) {
                DefWindowProcW(d.hwnd, d.msg, d.wp, d.lp);
            }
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
            Fiber *owner = target(&done);   // if it waits in scope_close
            if (owner)
                run_fiber(owner, &done);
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
    bool posted = taken_fresh && taken.hwnd == h && taken.message == m && taken.wParam == w && taken.lParam == l;
    if (posted)
        taken_fresh = false;
    Msg msg = { h, m, w, l, 0, 0 };
    LRESULT r = dispatch(&msg, posted);
    if (posted)
        start_pending();
    return r;
}

static LRESULT CALLBACK kick_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m != WM_APP_FIBER_KICK)
        return DefWindowProcW(h, m, w, l);
    kicked = false;
    start_pending();
    return 0;
}

void start_pending(void)
{
    if (running)
        return;   // in a fiber's modal loop
    start_new();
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
    kick();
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
    mark(&root);
    drain_and_reap();
    out_printf("delivered %d, deferred %d, common %d, default %d, dropped %d",
               stats.delivered, stats.deferred, stats.common, stats.fallback, stats.dropped);
    // What is left never started, or is stuck in a modal loop.
    LIST_FOR(it, &live)
        DeleteFiber(LIST_ENTRY(it, Fiber, link)->handle);
    list_init(&live);
    DestroyWindow(kicker);
    UnhookWindowsHookEx(getmsg_hook);
    arena_release(&fiber_arena);
    arena_release(&queue_arena);
}
