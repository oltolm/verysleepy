// The Log page. The core logs from any thread: it copies each line into the filling batch, and the
// first line of a batch wakes the UI thread. The UI thread takes that batch, leaving the other one
// filling, appends its lines and empties it. The lock is held only to copy a line in and to swap.
#include "logview.h"
#include "cmdline.h"
#include "views.h"

enum { QUEUE_ARENA = 4 << 20, SCRATCH_ARENA = 1 << 20 };

typedef struct { int level; Str text; } Entry;

typedef struct {
    Arena arena;                // the entries' text
    DEQUE(Entry) queue;         // in arena
    int dropped;                // lines that did not fit
} Batch;

static struct {
    CRITICAL_SECTION lock;      // filling, and the filling batch
    Batch batches[2];
    int filling;
    Arena scratch;              // UI thread: the line being appended
    bool mid_line;              // UI thread: the page ends in a core fragment without its newline
} lg;

Err logview_init(void)
{
    InitializeCriticalSection(&lg.lock);
    Err e = arena_init(&lg.batches[0].arena, QUEUE_ARENA);
    if (e == OK)
        e = arena_init(&lg.batches[1].arena, QUEUE_ARENA);
    if (e == OK)
        e = arena_init(&lg.scratch, SCRATCH_ARENA);
    deque_init(&lg.batches[0].queue, &lg.batches[0].arena, 0);
    deque_init(&lg.batches[1].queue, &lg.batches[1].arena, 0);
    return e;
}

void log_line(Str s)
{
    HWND e = pages[PAGE_LOG].hwnd;
    ARENA_SCOPE(scope, &lg.scratch);
    Buf text;
    if (buf_in_arena(&lg.scratch, s.len + 5, &text) != OK)
        return;
    buf_printf(&text, "%ls%.*ls\r\n", lg.mid_line ? L"\r\n" : L"", STR_ARG(s));
    lg.mid_line = false;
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
    Batch *b = &lg.batches[lg.filling];
    Entry entry = { level, { 0, L"" } };
    if (str_copy(&b->arena, message, &entry.text) != OK || deque_push_back(&b->queue, entry) != OK)
        b->dropped++;
    if (b->queue.count + b->dropped == 1 && g_main)   // the first of a batch wakes the UI thread
        PostMessageW(g_main, WM_APP_LOG, 0, 0);
}

int logview_common(Msg *m)
{
    if (m->msg != WM_APP_LOG)
        return 0;
    static const Str prefix[] = { STR_INIT(L"error: "), STR_INIT(L"warning: "), STR_INIT(L"") };
    EnterCriticalSection(&lg.lock);
    Batch *b = &lg.batches[lg.filling];
    lg.filling ^= 1;
    LeaveCriticalSection(&lg.lock);
    while (b->queue.count) {
        Entry entry = deque_pop_front(&b->queue);
        ARENA_SCOPE(scope, &lg.scratch);
        Buf line;
        if (buf_in_arena(&lg.scratch, entry.text.len + 16, &line) != OK)
            continue;
        Str pre = prefix[entry.level >= 0 && entry.level < COUNTOF(prefix) ? entry.level : 2];
        Str text = entry.text;
        while (text.len && (text.chars[text.len - 1] == L'\n' || text.chars[text.len - 1] == L'\r'))
            text.len--;
        if (pre.len) {
            buf_printf(&line, "%.*ls%.*ls", STR_ARG(pre), STR_ARG(text));
            log_line(buf_str(&line));
            continue;
        }
        // Info comes in dbghelp's fragments, newlines their own, as wx shows them. Its backspaces
        // (a percentage being rewritten): the first starts a line, the others are dots.
        Buf frag;
        if (buf_in_arena(&lg.scratch, entry.text.len * 2 + 1, &frag) != OK)
            continue;
        bool backspaced = false;
        for (int i = 0; i < entry.text.len; i++) {
            wchar_t c = entry.text.chars[i];
            if (c == L'\b' && !backspaced) {
                backspaced = true;
                buf_put(&frag, STR(L"\r\n"));
            } else if (c == L'\b') {
                buf_putc(&frag, L'.');
            } else if (c == L'\n') {
                buf_put(&frag, STR(L"\r\n"));
            } else if (c != L'\r') {
                buf_putc(&frag, c);
            }
        }
        HWND e = pages[PAGE_LOG].hwnd;
        int n = GetWindowTextLengthW(e);
        SendMessageW(e, EM_SETSEL, n, n);
        SendMessageW(e, EM_REPLACESEL, FALSE, (LPARAM)buf_cstr(&frag));
        if (frag.len)
            lg.mid_line = frag.chars[frag.len - 1] != L'\n';
        if (g_synthetic) {
            buf_printf(&line, "-- log: %.*ls", STR_ARG(text));
            out_buf(&line);
        } else if ((g_cmdline.run.len || g_cmdline.pid) && !g_cmdline.quiet) {
            out_line(text);   // as wx: one line per message on the console
        }
    }
    if (b->dropped) {
        BUF(line, 64);
        buf_printf(&line, "%d log lines were dropped", b->dropped);
        log_line(buf_str(&line));
        b->dropped = 0;
    }
    deque_init(&b->queue, &b->arena, 0);
    arena_reset(&b->arena, 0);
    ui_reply(m, 0);
    return 1;
}

// The page's context menu, as wx's: Copy, Select All, Clear Log (greyed when empty).
LRESULT CALLBACK logview_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data)
{
    (void)id;
    (void)data;
    if (msg != WM_CONTEXTMENU)
        return DefSubclassProc(h, msg, wp, lp);
    POINT at = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    if ((int)lp == -1) {   // the keyboard: at the window's corner
        at = (POINT){ S(8), S(8) };
        ClientToScreen(h, &at);
    }
    DWORD from = 0, to = 0;
    SendMessageW(h, EM_GETSEL, (WPARAM)&from, (LPARAM)&to);
    HMENU menu DEFER(defer_destroy_menu) = CreatePopupMenu();
    if (!menu)
        return 0;
    AppendMenuW(menu, MF_STRING | (from == to ? MF_GRAYED : 0), IDM_LOG_COPY, L"&Copy");
    AppendMenuW(menu, MF_STRING, IDM_LOG_SELECT_ALL, L"Select &All");
    AppendMenuW(menu, MF_STRING | (GetWindowTextLengthW(h) == 0 ? MF_GRAYED : 0), IDM_LOG_CLEAR, L"Clear &Log");
    int cmd;
    if (g_synthetic && g_ctx_inject) {
        cmd = g_ctx_inject;   // --auto: stands in for the user's choice
        g_ctx_inject = 0;
    } else {
        cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, at.x, at.y, 0, h, NULL);
    }
    if (cmd == IDM_LOG_COPY) {
        SendMessageW(h, WM_COPY, 0, 0);
    } else if (cmd == IDM_LOG_SELECT_ALL) {
        SendMessageW(h, EM_SETSEL, 0, -1);
    } else if (cmd == IDM_LOG_CLEAR) {
        SetWindowTextW(h, L"");
        lg.mid_line = false;
    }
    return 0;
}