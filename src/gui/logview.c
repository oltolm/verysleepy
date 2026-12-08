// The Log page. The core logs from any thread: its lines wait in a locked queue whose text lives
// in an arena; the UI thread is woken once per batch, appends them, and resets the arena.
#include "logview.h"
#include "cmdline.h"

enum { QUEUE_ARENA = 4 << 20, SCRATCH_ARENA = 1 << 20 };

typedef struct { int level; Str text; } Entry;

static struct {
    CRITICAL_SECTION lock;
    Arena arena;                // the entries' text; reset when the queue is drained
    DEQUE(Entry) queue;         // in arena
    int dropped;                // lines that did not fit since the last drain
    Arena scratch;              // UI thread: the line being appended
} lg;

Err logview_init(void)
{
    InitializeCriticalSection(&lg.lock);
    Err e = arena_init(&lg.arena, QUEUE_ARENA);
    if (e == OK)
        e = arena_init(&lg.scratch, SCRATCH_ARENA);
    deque_init(&lg.queue, &lg.arena, 0);
    return e;
}

void log_line(Str s)
{
    HWND e = pages[PAGE_LOG].hwnd;
    ARENA_SCOPE(scope, &lg.scratch);
    Buf text;
    if (buf_in_arena(&lg.scratch, s.len + 3, &text) != OK)
        return;
    buf_printf(&text, "%.*ls\r\n", STR_ARG(s));
    int n = GetWindowTextLengthW(e);
    SendMessageW(e, EM_SETSEL, n, n);
    SendMessageW(e, EM_REPLACESEL, FALSE, (LPARAM)buf_cstr(&text));
    if (g_synthetic) {
        Buf echo;
        if (buf_in_arena(&lg.scratch, s.len + 9, &echo) == OK) {
            buf_printf(&echo, "-- log: %.*ls", STR_ARG(s));
            out_buf(&echo);
        }
    } else if ((g_cmdline.run.len || g_cmdline.pid) && !g_cmdline.quiet) {
        out_line(s);   // as wx: a capture started by /r or /a logs to the console
    }
}

void log_from_core(void *ctx, int level, SleepyStr message)
{
    (void)ctx;
    CRITICAL_SECTION *held DEFER(defer_leave) = &lg.lock;
    EnterCriticalSection(held);
    Entry entry = { level, { 0, L"" } };
    if (str_copy(&lg.arena, message, &entry.text) != OK || deque_push_back(&lg.queue, entry) != OK) {
        lg.dropped++;
        return;
    }
    if (lg.queue.count == 1 && g_main)   // the first of a batch wakes the UI thread
        PostMessageW(g_main, WM_APP_LOG, 0, 0);
}

int logview_common(Msg *m)
{
    if (m->msg != WM_APP_LOG)
        return 0;
    static const Str prefix[] = { STR_INIT(L"error: "), STR_INIT(L"warning: "), STR_INIT(L"") };
    CRITICAL_SECTION *held DEFER(defer_leave) = &lg.lock;
    EnterCriticalSection(held);
    while (lg.queue.count) {
        Entry entry = deque_pop_front(&lg.queue);
        ARENA_SCOPE(scope, &lg.scratch);
        Buf line;
        if (buf_in_arena(&lg.scratch, entry.text.len + 16, &line) != OK)
            continue;
        Str pre = prefix[entry.level >= 0 && entry.level < COUNTOF(prefix) ? entry.level : 2];
        buf_printf(&line, "%.*ls%.*ls", STR_ARG(pre), STR_ARG(entry.text));
        log_line(buf_str(&line));
    }
    if (lg.dropped) {
        BUF(line, 64);
        buf_printf(&line, "%d log lines were dropped", lg.dropped);
        log_line(buf_str(&line));
        lg.dropped = 0;
    }
    deque_init(&lg.queue, &lg.arena, 0);
    arena_reset(&lg.arena, 0);
    ui_reply(m, 0);
    return 1;
}
