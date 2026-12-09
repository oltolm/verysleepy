// The immediate-mode widget layer (src/gui/ui.c): creation, layout, applying only what changed,
// user input as events, the layer's own changes not as events, stale row events dropped, hiding,
// timers, owner-data rows. One hidden window; the pane's fiber declares the frames, the main
// fiber plays the user and checks. Then the fibers' scopes and the dispatcher's rules (fiber.h).
#include "ui.h"

int g_dark;
int dpi = 96;
HBRUSH g_br_edit;

LRESULT CALLBACK list_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)id;
    (void)ref;
    return DefSubclassProc(h, m, w, l);
}

LRESULT CALLBACK progress_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)id;
    (void)ref;
    return DefSubclassProc(h, m, w, l);
}

static HWND box;          // a window on the dispatcher, for its tests
static int box_common;   // WM_USER + 1 to box that went to common()

int common(Msg *m)
{
    if (m->hwnd == box && m->msg == WM_USER + 1)
        box_common++;
    return ui_common(m);
}

static int failures;

static void check(bool ok, Str what)
{
    BUF(line, 256);
    buf_put(&line, ok ? STR(L"ok      ") : STR(L"FAILED  "));
    buf_put(&line, what);
    out_buf(&line);
    failures += !ok;
}

// Runs the message loop for ms milliseconds.
static void pump(int ms)
{
    DWORD end = GetTickCount() + (DWORD)ms;
    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        DWORD now = GetTickCount();
        if ((int)(end - now) <= 0)
            break;
        MsgWaitForMultipleObjects(0, NULL, FALSE, end - now, QS_ALLINPUT);
    }
}

static bool text_is(HWND h, Str want)
{
    BUF(text, 64);
    buf_wrote(&text, GetWindowTextW(h, buf_room(&text), buf_room_len(&text)));
    return str_eq(buf_str(&text), want);
}

static bool shown(HWND h)
{
    return h && (GetWindowLongPtrW(h, GWL_STYLE) & WS_VISIBLE);
}

// ---- The pane's state and its frames ------------------------------------------------------------

static UiPane *pane;
static UiId id_label, id_edit, id_button, id_check, id_list, id_multi, id_up, id_down, id_timer;

static const UiColumn columns[] = { { STR_INIT(L"Name"), 100, false }, { STR_INIT(L"Count"), 60, true } };

static struct {
    int frames, clicks, changes, selected, activated, sort, context, selections, timers;
} seen = { .selected = -1, .activated = -1, .sort = -1, .context = -1 };

static BUF(edit_text, 32);
static bool checked, show_button = true, start_timer;
static int rows = 100, select_row = -1;

static void cell(void *ctx, int row, int col, Buf *out)
{
    (void)ctx;
    buf_printf(out, "r%dc%d", row, col);
}

static bool pane_unwound;
static void set_unwound(bool **p) { **p = true; }

static Err pane_fiber(void *arg)
{
    bool *unwound DEFER(set_unwound) = &pane_unwound;
    (void)arg;
    for (;;) {
        ui_begin(pane);
        ui_row(pane, UI_PX(30), UI_PAD);
        ui_label(pane, id_label, STR(L"Filter:"));
        if (ui_edit(pane, id_edit, &edit_text, STR(L"Name filter"), STR(L"Names containing...")))
            seen.changes++;
        if (show_button && ui_button(pane, id_button, STR(L"Go")))
            seen.clicks++;
        ui_check(pane, id_check, STR(L"Only mine"), &checked);
        ui_row(pane, UI_GROW, 0);
        UiList spec = { STR_INIT(L"Rows"), COUNTOF(columns), columns, .rows = rows,
                        .select = select_row, .reveal = -1, .sort_col = 1, .cell = cell };
        UiListEvent e = ui_list(pane, id_list, &spec);
        if (e.selected >= 0)
            seen.selected = e.selected;
        if (e.activated >= 0)
            seen.activated = e.activated;
        if (e.sort >= 0)
            seen.sort = e.sort;
        if (e.context >= 0)
            seen.context = e.context;
        ui_row(pane, UI_GROW, 0);
        UiList multi = { STR_INIT(L"Several"), COUNTOF(columns), columns, .multi = true, .rows = 10,
                         .select = -1, .reveal = -1, .sort_col = -1, .cell = cell };
        if (ui_list(pane, id_multi, &multi).selection)
            seen.selections++;
        ui_stack_begin(pane, UI_FIT);
        ui_button(pane, id_up, STR(L"Up"));
        ui_button(pane, id_down, STR(L"Down"));
        ui_stack_end(pane);
        if (start_timer) {
            start_timer = false;
            ui_timer_start(pane, id_timer, 50);
        }
        if (ui_timer(pane, id_timer))
            seen.timers++;
        seen.frames++;
        ui_end(pane);
        if (ui_next(pane, UI_NO_WANTS, NULL) != OK)
            return OK;
    }
}

// ---- The checks ---------------------------------------------------------------------------------

static RECT rect_in_pane(HWND h)
{
    RECT r;
    GetWindowRect(h, &r);
    MapWindowPoints(NULL, ui_pane_hwnd(pane), (POINT *)&r, 2);
    return r;
}

static void test_layout(void)
{
    HWND label = ui_hwnd(pane, id_label), edit = ui_hwnd(pane, id_edit), button = ui_hwnd(pane, id_button);
    HWND list = ui_hwnd(pane, id_list), multi = ui_hwnd(pane, id_multi);
    check(seen.frames >= 1 && label && edit && button && list && multi, STR(L"the first frame creates every control"));
    check(text_is(label, STR(L"Filter:")) && text_is(button, STR(L"Go")), STR(L"texts are applied"));
    check(shown(label) && shown(list), STR(L"declared controls are shown"));
    RECT rl = rect_in_pane(label), re = rect_in_pane(edit), rb = rect_in_pane(button), rc = rect_in_pane(ui_hwnd(pane, id_check));
    check(rl.left == 6 && re.left == rl.right + 4 && rb.left == re.right + 4 && rc.left == rb.right + 4 && rc.right == 600 - 6,
          STR(L"a padded row: margins, gaps, the edit takes what is left"));
    check(re.top == (30 - 22) / 2 && re.bottom - re.top == 22, STR(L"controls are centred in their row"));
    RECT r1 = rect_in_pane(list), r2 = rect_in_pane(multi);
    check(r1.left == 0 && r1.right == 600 && r1.top == 30 && r2.top == r1.bottom && r2.bottom == 400,
          STR(L"grown rows fill the rest"));
    check(r1.bottom - r1.top == (400 - 30) / 2, STR(L"grown rows share evenly"));
    RECT ru = rect_in_pane(ui_hwnd(pane, id_up)), rd = rect_in_pane(ui_hwnd(pane, id_down));
    check(ru.left == r2.right && ru.right == 600 && ru.top == r2.top && rd.top == ru.bottom && rd.left == ru.left &&
          rd.right == ru.right, STR(L"a stack: beside the list, its controls top to bottom from the row's top"));
    SetWindowPos(ui_pane_hwnd(pane), NULL, 0, 0, 500, 300, SWP_NOZORDER | SWP_NOMOVE);
    pump(20);
    check(rect_in_pane(multi).bottom == 300 && rect_in_pane(ui_hwnd(pane, id_check)).right == 500 - 6,
          STR(L"a resize lays the last frame out again"));
}

static void test_input(void)
{
    int frames = seen.frames;
    SendMessageW(ui_hwnd(pane, id_button), BM_CLICK, 0, 0);
    pump(20);
    check(seen.clicks == 1 && seen.frames == frames + 1, STR(L"a click is one event and one frame"));

    SetWindowTextW(ui_hwnd(pane, id_edit), L"abc");
    pump(20);
    check(seen.changes == 1 && str_eq(buf_str(&edit_text), STR(L"abc")), STR(L"typing changes the edit's buffer"));

    buf_clear(&edit_text);
    buf_put(&edit_text, STR(L"xyz"));
    ui_redraw(pane);
    pump(20);
    check(text_is(ui_hwnd(pane, id_edit), STR(L"xyz")) && seen.changes == 1,
          STR(L"setting the buffer changes the control, without an event"));

    SendMessageW(ui_hwnd(pane, id_check), BM_CLICK, 0, 0);
    pump(20);
    check(checked, STR(L"a check box click toggles the state"));
    checked = false;
    ui_redraw(pane);
    pump(20);
    check(Button_GetCheck(ui_hwnd(pane, id_check)) == BST_UNCHECKED, STR(L"the state unchecks the box"));

    int clicks = seen.clicks;
    SendMessageW(ui_hwnd(pane, id_button), BM_CLICK, 0, 0);
    SendMessageW(ui_hwnd(pane, id_check), BM_CLICK, 0, 0);
    pump(20);
    check(seen.clicks == clicks + 1 && checked && Button_GetCheck(ui_hwnd(pane, id_check)) == BST_CHECKED,
          STR(L"a toggle queued behind another event is not undone by that event's frame"));
    checked = false;
    ui_redraw(pane);
    pump(20);

    ui_focus(pane, id_edit);
    pump(20);
    check(GetFocus() == ui_hwnd(pane, id_edit), STR(L"ui_focus focuses the control at the next frame's end"));
}

static void test_list(void)
{
    HWND list = ui_hwnd(pane, id_list);
    BUF(text, 32);
    ListView_GetItemText(list, 5, 1, text.chars, text.cap);
    check(str_eq(str_from_win32(text.chars, text.cap), STR(L"r5c1")), STR(L"rows come from the cell callback"));
    check(ListView_GetItemCount(list) == 100, STR(L"the row count is applied"));

    ListView_SetItemState(list, 7, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    pump(20);
    check(seen.selected == 7, STR(L"selecting a row is an event"));

    select_row = 3;
    ui_redraw(pane);
    pump(20);
    check(ListView_GetNextItem(list, -1, LVNI_SELECTED) == 7, STR(L"the list keeps the user's selection"));

    ui_list_reselect(pane, id_list);
    pump(20);
    check(ListView_GetNextItem(list, -1, LVNI_SELECTED) == 3 && seen.selected == 7,
          STR(L"a reselect applies the selection, without an event"));

    NMLISTVIEW nl = { .hdr = { list, (UINT_PTR)GetDlgCtrlID(list), LVN_COLUMNCLICK }, .iItem = -1, .iSubItem = 1 };
    SendMessageW(ui_pane_hwnd(pane), WM_NOTIFY, nl.hdr.idFrom, (LPARAM)&nl);
    pump(20);
    check(seen.sort == 1, STR(L"a header click is a sort event"));

    ListView_SetItemState(list, 4, LVIS_FOCUSED, LVIS_FOCUSED);
    SendMessageW(ui_pane_hwnd(pane), WM_CONTEXTMENU, (WPARAM)list, -1);
    pump(20);
    check(seen.context == 4, STR(L"the menu key asks for a menu on the focused row"));

    rows = 20;
    ui_redraw(pane);
    pump(20);
    check(ListView_GetItemCount(list) == 20, STR(L"a new row count is applied without a reselect"));

    HWND multi = ui_hwnd(pane, id_multi);
    ListView_SetItemState(multi, 2, LVIS_SELECTED, LVIS_SELECTED);
    ListView_SetItemState(multi, 5, LVIS_SELECTED, LVIS_SELECTED);
    pump(20);
    check(seen.selections == 0, STR(L"a multiple selection waits to settle"));
    pump(250);
    check(seen.selections == 1 && ui_list_selected(pane, id_multi, 2) && ui_list_selected(pane, id_multi, 5) &&
          !ui_list_selected(pane, id_multi, 3), STR(L"then it is one event"));
}

static void test_hide_and_timer(void)
{
    show_button = false;
    ui_redraw(pane);
    pump(20);
    check(!shown(ui_hwnd(pane, id_button)), STR(L"a control the frame does not declare is hidden"));
    check(rect_in_pane(ui_hwnd(pane, id_check)).left == rect_in_pane(ui_hwnd(pane, id_edit)).right + 4,
          STR(L"and the row closes up"));
    show_button = true;
    ui_redraw(pane);
    pump(20);
    check(shown(ui_hwnd(pane, id_button)), STR(L"declared again, it is shown again"));

    start_timer = true;
    ui_redraw(pane);
    pump(250);
    check(seen.timers == 1, STR(L"a timer fires once"));

    start_timer = true;
    ui_redraw(pane);
    pump(20);
    ui_timer_stop(pane, id_timer);
    pump(250);
    check(seen.timers == 1, STR(L"a stopped timer does not fire"));

    int frames = seen.frames;
    pump(100);
    check(seen.frames == frames, STR(L"an idle pane declares no frames"));
    check(ui_err(pane) == OK, STR(L"no failures were noted"));
}

// Counts the messages that would show a frame re-applying what had not changed.
static int moves, texts;

static LRESULT CALLBACK spy(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
{
    (void)id;
    (void)ref;
    moves += m == WM_WINDOWPOSCHANGING;
    texts += m == WM_SETTEXT;
    return DefSubclassProc(h, m, w, l);
}

static void test_diff(void)
{
    HWND label = ui_hwnd(pane, id_label), list = ui_hwnd(pane, id_list);
    SetWindowSubclass(label, spy, 1, 0);
    SetWindowSubclass(list, spy, 1, 0);
    int frames = seen.frames;
    ui_redraw(pane);
    pump(20);
    check(seen.frames == frames + 1 && moves == 0 && texts == 0, STR(L"an unchanged frame moves and sets nothing"));
    SetWindowPos(ui_pane_hwnd(pane), NULL, 0, 0, 520, 300, SWP_NOZORDER | SWP_NOMOVE);
    pump(20);
    check(moves > 0 && texts == 0, STR(L"a resize moves, and sets no text"));
    RemoveWindowSubclass(label, spy, 1);
    RemoveWindowSubclass(list, spy, 1);
}

// ---- Scopes ---------------------------------------------------------------------------------------

enum { MSG_NEVER = WM_APP + 99, MSG_GO = WM_APP + 98 };

static int trail[16], ntrail;   // who unwound, in order
static void note_unwound(int *who) { if (ntrail < COUNTOF(trail)) trail[ntrail++] = *who; }

// Waits for a message that never comes, until cancelled; its cleanup notes arg's number.
static Err waiter(void *arg)
{
    int who DEFER(note_unwound) = (int)(intptr_t)arg;
    const Want w[] = { { NULL, MSG_NEVER, MSG_NEVER, 0 } };
    while (ui_wait(WANTS(w)))
        ;
    return OK;
}

static Err counter(void *arg)
{
    (*(int *)arg)++;
    return OK;
}

static Err failer(void *arg)
{
    (void)arg;
    return ERR_IO;
}

static struct { Err closed; int counted, after_close; bool done; } sc;

// Opens a scope, spawns two counters and closes: they have run by then.
static Err close_waits(void *arg)
{
    (void)arg;
    Scope s;
    scope_open(&s);
    Err e = scope_spawn(&s, STR(L"c1"), counter, &sc.counted);
    if (e == OK)
        e = scope_spawn(&s, STR(L"c2"), counter, &sc.counted);
    sc.closed = scope_close(&s);
    sc.after_close = sc.counted;
    sc.done = true;
    return e;
}

// Spawns two waiters, cancels them and closes.
static Err cancel_unwinds(void *arg)
{
    (void)arg;
    Scope s;
    scope_open(&s);
    Err e = scope_spawn(&s, STR(L"w1"), waiter, (void *)1);
    if (e == OK)
        e = scope_spawn(&s, STR(L"w2"), waiter, (void *)2);
    const Want w[] = { { NULL, MSG_GO, MSG_GO, 0 } };
    if (ui_wait(WANTS(w)))   // the waiters wait by now
        scope_cancel(&s);
    sc.closed = scope_close(&s);
    sc.done = true;
    return e;
}

// A waiter and a failer: the error cancels the waiter and comes out of scope_close.
static Err error_cancels(void *arg)
{
    (void)arg;
    Scope s;
    scope_open(&s);
    Err e = scope_spawn(&s, STR(L"w3"), waiter, (void *)3);
    if (e == OK)
        e = scope_spawn(&s, STR(L"failer"), failer, NULL);
    sc.closed = scope_close(&s);
    sc.done = true;
    return e;
}

// Child of grand: a scope of its own with a waiter, then waits itself.
static Err middle(void *arg)
{
    (void)arg;
    int who DEFER(note_unwound) = 5;
    Scope s;
    scope_open(&s);
    Err e = scope_spawn(&s, STR(L"w4"), waiter, (void *)4);
    const Want w[] = { { NULL, MSG_NEVER, MSG_NEVER, 0 } };
    while (e == OK && ui_wait(WANTS(w)))
        ;
    Err c = scope_close(&s);
    return e != OK ? e : c;
}

// Cancelling a scope reaches the scopes its fibers have open: the grandchild unwinds first.
static Err grand(void *arg)
{
    (void)arg;
    Scope s;
    scope_open(&s);
    Err e = scope_spawn(&s, STR(L"middle"), middle, NULL);
    const Want w[] = { { NULL, MSG_GO, MSG_GO, 0 } };
    if (ui_wait(WANTS(w)))
        scope_cancel(&s);
    sc.closed = scope_close(&s);
    sc.done = true;
    return e;
}

static void run_parent(Str name, Err (*fn)(void *))
{
    sc = (typeof(sc)){ .closed = ERR_FULL };
    ntrail = 0;
    if (scope_spawn(ui_root(), name, fn, NULL) != OK) {
        check(false, STR(L"spawn a test parent"));
        return;
    }
    start_pending();
    pump(20);
}

static void test_scopes(void)
{
    run_parent(STR(L"close-waits"), close_waits);
    check(sc.done && sc.closed == OK && sc.after_close == 2, STR(L"scope_close returns once its fibers have run"));

    run_parent(STR(L"cancel-unwinds"), cancel_unwinds);
    check(!sc.done && ntrail == 0, STR(L"a scope's fibers wait until something happens"));
    PostMessageW(ui_pane_hwnd(pane), MSG_GO, 0, 0);
    pump(20);
    check(sc.done && sc.closed == OK && ntrail == 2, STR(L"cancelling a scope unwinds its fibers through their cleanups"));

    run_parent(STR(L"error-cancels"), error_cancels);
    check(sc.done && sc.closed == ERR_IO && ntrail == 1 && trail[0] == 3,
          STR(L"an error cancels the siblings and comes out of scope_close"));

    run_parent(STR(L"grand"), grand);
    PostMessageW(ui_pane_hwnd(pane), MSG_GO, 0, 0);
    pump(20);
    check(sc.done && sc.closed == OK && ntrail == 2 && trail[0] == 4 && trail[1] == 5,
          STR(L"cancellation reaches the grandchildren, which unwind before their parent"));
}

// ---- The dispatcher's rules ----------------------------------------------------------------------

enum { MSG_PING = WM_APP + 90, MSG_PING2, MSG_MODAL, MSG_STOP };
enum { REC_MAX = 300 };

// A fiber that waits for one Want and notes the wp of each message it gets.
typedef struct {
    Str name;
    Want want;
    int n;
    WPARAM wp[REC_MAX];
} Rec;

static Rec r_old, r_new, r_cmd, r_close, r_user, r_ping, r_many, r_timer;
static Rec *const recs[] = { &r_old, &r_new, &r_cmd, &r_close, &r_user, &r_ping, &r_many, &r_timer };
static int late_runs;
static struct { int ping, many, timer, late; } in_modal;

static Err recorder(void *arg)
{
    Rec *r = arg;
    for (Msg *m; (m = ui_wait((Wants){ 1, &r->want }));) {
        if (r->n < REC_MAX)
            r->wp[r->n] = m->wp;
        r->n++;
    }
    return OK;
}

// What the user does while a dialog is open; its message loop is the pump.
static void during_modal(void)
{
    PostMessageW(box, MSG_PING2, 0, 0);
    for (int i = 0; i < 3; i++)
        PostMessageW(box, WM_TIMER, 5, 0);
    if (scope_spawn(ui_root(), STR(L"late"), counter, &late_runs) != OK)
        check(false, STR(L"spawn in a modal loop"));
    pump(20);
    for (int i = 0; i < 260; i++)
        SendMessageW(box, WM_COMMAND, MAKEWPARAM(8, i), 0);
    pump(20);
    in_modal.ping = r_ping.n;
    in_modal.many = r_many.n;
    in_modal.timer = r_timer.n;
    in_modal.late = late_runs;
}

// Runs a message loop of its own on MSG_MODAL, as a file dialog or a context menu would.
static Err modal(void *arg)
{
    (void)arg;
    const Want w[] = { { NULL, MSG_MODAL, MSG_MODAL, 0 } };
    while (ui_wait(WANTS(w)))
        during_modal();
    return OK;
}

// The recorders, oldest first, and the modal fiber, until MSG_STOP.
static Err holder(void *arg)
{
    (void)arg;
    Scope s;
    scope_open(&s);
    Err e = OK;
    for (int i = 0; i < COUNTOF(recs) && e == OK; i++)
        e = scope_spawn(&s, recs[i]->name, recorder, recs[i]);
    if (e == OK)
        e = scope_spawn(&s, STR(L"modal"), modal, NULL);
    const Want w[] = { { NULL, MSG_STOP, MSG_STOP, 0 } };
    if (e == OK)
        (void)ui_wait(WANTS(w));
    scope_cancel(&s);
    Err c = scope_close(&s);
    return e != OK ? e : c;
}

static void test_dispatch(void)
{
    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSW wc = { .lpfnWndProc = wndproc, .hInstance = inst, .lpszClassName = L"DispatchTest" };
    RegisterClassW(&wc);
    box = CreateWindowExW(0, L"DispatchTest", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, inst, NULL);
    if (!box) {
        check(false, STR(L"create the dispatcher's test window"));
        return;
    }
    r_old = (Rec){ .name = STR(L"old"), .want = { box, MSG_PING, MSG_PING, 0 } };
    r_new = (Rec){ .name = STR(L"new"), .want = { box, MSG_PING, MSG_PING, 0 } };
    r_cmd = (Rec){ .name = STR(L"command"), .want = { box, WM_COMMAND, WM_COMMAND, 7 } };
    r_close = (Rec){ .name = STR(L"close"), .want = { box, WM_CLOSE, WM_CLOSE, 0 } };
    r_user = (Rec){ .name = STR(L"user"), .want = { box, WM_USER + 1, WM_USER + 1, 0 } };
    r_ping = (Rec){ .name = STR(L"ping"), .want = { box, MSG_PING2, MSG_PING2, 0 } };
    r_many = (Rec){ .name = STR(L"many"), .want = { box, WM_COMMAND, WM_COMMAND, 8 } };
    r_timer = (Rec){ .name = STR(L"timer"), .want = { box, WM_TIMER, WM_TIMER, 5 } };
    if (scope_spawn(ui_root(), STR(L"holder"), holder, NULL) != OK) {
        check(false, STR(L"spawn the dispatcher's test fibers"));
        return;
    }
    start_pending();
    pump(20);

    PostMessageW(box, MSG_PING, 0, 0);
    pump(20);
    check(r_new.n == 1 && r_old.n == 0, STR(L"a posted message goes to the newest fiber waiting for it"));

    LRESULT r = SendMessageW(box, WM_COMMAND, MAKEWPARAM(7, 1), 0);
    int inside = r_cmd.n;
    SendMessageW(box, WM_COMMAND, MAKEWPARAM(7, 2), 0);
    SendMessageW(box, WM_COMMAND, MAKEWPARAM(7, 3), 0);
    pump(20);
    check(r == 0 && inside == 0 && r_cmd.n == 3,
          STR(L"a sent WM_COMMAND is answered 0 at once; the fiber gets it after the send, not in it"));
    check(r_cmd.n == 3 && HIWORD(r_cmd.wp[0]) == 1 && HIWORD(r_cmd.wp[1]) == 2 && HIWORD(r_cmd.wp[2]) == 3,
          STR(L"queued messages reach the fiber in order"));

    SendMessageW(box, WM_CLOSE, 0, 0);
    pump(20);
    check(IsWindow(box) && r_close.n == 1, STR(L"a sent WM_CLOSE goes to the fiber without the default: the window stays"));

    SendMessageW(box, WM_USER + 1, 0, 0);
    check(r_user.n == 0 && box_common == 1, STR(L"another sent message never reaches a fiber: common() gets it"));
    PostMessageW(box, WM_USER + 1, 0, 0);
    pump(20);
    check(r_user.n == 1 && box_common == 1, STR(L"a posted one does, whatever its kind"));

    PostMessageW(box, MSG_MODAL, 0, 0);
    pump(50);
    check(in_modal.ping == 0 && in_modal.many == 0 && in_modal.timer == 0 && in_modal.late == 0,
          STR(L"while a fiber is in a modal loop, no other fiber runs, and none starts"));
    check(r_ping.n == 1 && late_runs == 1, STR(L"once the loop ends, they do"));
    // The queue holds 256: the ping, one timer and 254 of the 260 commands, in order.
    bool ordered = r_many.n == 254;
    for (int i = 0; ordered && i < r_many.n; i++)
        ordered = HIWORD(r_many.wp[i]) == i;
    check(ordered, STR(L"a full queue keeps what came first, in order, and drops the rest"));
    check(r_timer.n == 1, STR(L"a timer queued three times arrives once"));

    PostMessageW(box, MSG_STOP, 0, 0);
    pump(20);
    DestroyWindow(box);
}

// ---- Experiment: telling sent from posted with hooks --------------------------------------------
//
// Two ways, each checked on the same cases and timed:
// - WH_CALLWNDPROC / WH_CALLWNDPROCRET run around every message sent to this thread's windows. A
//   stack of the sends in progress says, in a window procedure, whether its message was sent. It
//   takes SendMessage off user32's fast path: from about 70 ns to about 7 us (2026-12-07, without
//   other programs' global hooks). Not for the dispatcher.
// - WH_GETMESSAGE runs when a message loop takes a posted message from the queue. The window
//   procedure that gets exactly that message, first, has a posted one; anything else was sent.
//   SendMessage stays at about 50 ns; a posted message goes from about 3 to about 4.3 us.

enum { PROBE_SEND = WM_APP + 50, PROBE_POST, PROBE_NEST, PROBE_INNER, PROBE_THREAD };
enum { KIND_NONE, KIND_SENT, KIND_POSTED };
enum { BY_SENDS, BY_RETRIEVED };

typedef struct {
    HWND hwnd;
    UINT msg;
    WPARAM wp;
    LPARAM lp;
} Send;

static int probe_by;
static Send sends[64];
static int nsends, send_overflow;
static MSG retrieved;
static bool retrieved_fresh;
static int probe_kind[5], command_kind;   // per PROBE_* message, and the edit's EN_CHANGE
static HWND probe;

static LRESULT CALLBACK on_send(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION) {
        CWPSTRUCT *c = (CWPSTRUCT *)lp;
        if (nsends < COUNTOF(sends))
            sends[nsends] = (Send){ c->hwnd, c->message, c->wParam, c->lParam };
        else
            send_overflow++;
        nsends++;
    }
    return CallNextHookEx(NULL, code, wp, lp);
}

static LRESULT CALLBACK on_sent(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION && nsends > 0)
        nsends--;
    return CallNextHookEx(NULL, code, wp, lp);
}

static LRESULT CALLBACK on_get(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION && wp == PM_REMOVE) {
        retrieved = *(MSG *)lp;
        retrieved_fresh = true;
    }
    return CallNextHookEx(NULL, code, wp, lp);
}

static LRESULT CALLBACK probe_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    int kind;
    if (probe_by == BY_SENDS) {
        const Send *top = nsends > 0 && nsends <= COUNTOF(sends) ? &sends[nsends - 1] : NULL;
        kind = top && top->hwnd == h && top->msg == m && top->wp == w && top->lp == l ? KIND_SENT : KIND_POSTED;
    } else {
        kind = retrieved_fresh && retrieved.hwnd == h && retrieved.message == m && retrieved.wParam == w &&
               retrieved.lParam == l ? KIND_POSTED : KIND_SENT;
        if (kind == KIND_POSTED)
            retrieved_fresh = false;
    }
    if (m >= PROBE_SEND && m <= PROBE_THREAD)
        probe_kind[m - PROBE_SEND] = kind;
    if (m == WM_COMMAND && HIWORD(w) == EN_CHANGE)
        command_kind = kind;
    if (m == PROBE_NEST) {
        PostMessageW(h, PROBE_INNER, 0, 0);
        pump(10);   // a message loop inside a send, as a modal one would be
    }
    return DefWindowProcW(h, m, w, l);
}

static DWORD WINAPI send_from_thread(void *arg)
{
    SendMessageW((HWND)arg, PROBE_THREAD, 0, 0);
    return 0;
}

// Nanoseconds per SendMessage to h, n times.
static double send_cost(HWND h, UINT msg, int n)
{
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    for (int i = 0; i < n; i++)
        SendMessageW(h, msg, 0, 0);
    QueryPerformanceCounter(&b);
    return (double)(b.QuadPart - a.QuadPart) * 1e9 / (double)f.QuadPart / n;
}

// Nanoseconds per posted message to h, taken from the queue and dispatched, n times.
static double post_cost(HWND h, int n)
{
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    for (int i = 0; i < n; i++) {
        MSG msg;
        PostMessageW(h, WM_NULL, 0, 0);
        if (PeekMessageW(&msg, h, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
    }
    QueryPerformanceCounter(&b);
    return (double)(b.QuadPart - a.QuadPart) * 1e9 / (double)f.QuadPart / n;
}

static void test_send_hook(void)
{
    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSW wc = { .lpfnWndProc = probe_proc, .hInstance = inst, .lpszClassName = L"SendProbe" };
    RegisterClassW(&wc);
    probe = CreateWindowExW(0, L"SendProbe", L"", WS_OVERLAPPEDWINDOW, 0, 0, 200, 100, NULL, NULL, inst, NULL);
    HWND edit = probe ? CreateWindowExW(0, WC_EDITW, L"", WS_CHILD | WS_VISIBLE, 0, 0, 100, 20, probe, NULL, inst, NULL) : NULL;
    if (!edit) {
        check(false, STR(L"create the send probe"));
        return;
    }
    enum { N = 200000, NP = 50000 };
    double plain_probe = send_cost(probe, WM_NULL, N), plain_edit = send_cost(edit, WM_GETTEXTLENGTH, N);
    double plain_post = post_cost(probe, NP);
    out_printf("no hook: SendMessage %.0f ns to our window, %.0f ns to an edit; a posted message %.0f ns",
               plain_probe, plain_edit, plain_post);

    DWORD tid = GetCurrentThreadId();
    for (probe_by = BY_SENDS; probe_by <= BY_RETRIEVED; probe_by++) {
        Str by = probe_by == BY_SENDS ? STR(L"WH_CALLWNDPROC") : STR(L"WH_GETMESSAGE");
        HHOOK hooks[2] = { 0 };
        if (probe_by == BY_SENDS) {
            hooks[0] = SetWindowsHookExW(WH_CALLWNDPROC, on_send, NULL, tid);
            hooks[1] = SetWindowsHookExW(WH_CALLWNDPROCRET, on_sent, NULL, tid);
        } else {
            hooks[0] = SetWindowsHookExW(WH_GETMESSAGE, on_get, NULL, tid);
        }
        BUF(what, 160);
        if (!hooks[0] || (probe_by == BY_SENDS && !hooks[1])) {
            buf_printf(&what, "%.*ls: install the hook", STR_ARG(by));
            check(false, buf_str(&what));
            continue;
        }
        for (int i = 0; i < COUNTOF(probe_kind); i++)
            probe_kind[i] = KIND_NONE;
        command_kind = KIND_NONE;

        SendMessageW(probe, PROBE_SEND, 1, 2);
        buf_clear(&what);
        buf_printf(&what, "%.*ls: a same-thread SendMessage reads as sent", STR_ARG(by));
        check(probe_kind[0] == KIND_SENT, buf_str(&what));

        PostMessageW(probe, PROBE_POST, 1, 2);
        pump(10);
        buf_clear(&what);
        buf_printf(&what, "%.*ls: a posted message reads as posted", STR_ARG(by));
        check(probe_kind[1] == KIND_POSTED, buf_str(&what));

        SetWindowTextW(edit, probe_by == BY_SENDS ? L"x" : L"y");
        buf_clear(&what);
        buf_printf(&what, "%.*ls: a control's notification to its parent (EN_CHANGE) reads as sent", STR_ARG(by));
        check(command_kind == KIND_SENT, buf_str(&what));

        SendMessageW(probe, PROBE_NEST, 0, 0);
        buf_clear(&what);
        buf_printf(&what, "%.*ls: a message posted and dispatched by a loop inside a send reads as posted", STR_ARG(by));
        check(probe_kind[2] == KIND_SENT && probe_kind[3] == KIND_POSTED, buf_str(&what));

        HANDLE t = CreateThread(NULL, 0, send_from_thread, probe, 0, NULL);
        for (int i = 0; t && i < 50 && !probe_kind[4]; i++)
            pump(10);
        if (t) {
            WaitForSingleObject(t, 1000);
            CloseHandle(t);
        }
        buf_clear(&what);
        buf_printf(&what, "%.*ls: a send from another thread reads as sent", STR_ARG(by));
        check(probe_kind[4] == KIND_SENT, buf_str(&what));

        if (probe_by == BY_SENDS)
            check(nsends == 0 && send_overflow == 0, STR(L"WH_CALLWNDPROC: every send is matched by its return"));

        double hooked_probe = send_cost(probe, WM_NULL, N), hooked_edit = send_cost(edit, WM_GETTEXTLENGTH, N);
        double hooked_post = post_cost(probe, NP);
        out_printf("%.*ls: SendMessage %.0f ns to our window, %.0f ns to an edit; a posted message %.0f ns",
                   STR_ARG(by), hooked_probe, hooked_edit, hooked_post);
        for (int i = 0; i < COUNTOF(hooks); i++)
            if (hooks[i])
                UnhookWindowsHookEx(hooks[i]);
    }
    DestroyWindow(probe);
}

int main(void)
{
    out_init();
    test_send_hook();   // before fibers_init installs the dispatcher's own hook
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED)) || !ConvertThreadToFiber(NULL) ||
        fibers_init() != OK || ui_init(GetModuleHandleW(NULL)) != OK) {
        out_line(STR(L"FAILED  setup"));
        return 1;
    }
    WNDCLASSW wc = { .lpfnWndProc = DefWindowProcW, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"UiTest" };
    RegisterClassW(&wc);
    HWND top = CreateWindowExW(0, L"UiTest", L"ui test", WS_OVERLAPPEDWINDOW, 0, 0, 800, 600, NULL, NULL,
                               GetModuleHandleW(NULL), NULL);
    if (!top || ui_pane_create(top, 100, STR(L"Test pane"), &pane) != OK) {
        out_line(STR(L"FAILED  setup"));
        return 1;
    }
    SetWindowPos(ui_pane_hwnd(pane), NULL, 0, 0, 600, 400, SWP_NOZORDER | SWP_SHOWWINDOW);
    id_label = ui_id(STR(L"label"));
    id_edit = ui_id(STR(L"edit"));
    id_button = ui_id(STR(L"button"));
    id_check = ui_id(STR(L"check"));
    id_list = ui_id(STR(L"list"));
    id_multi = ui_id(STR(L"multi"));
    id_up = ui_id(STR(L"up"));
    id_down = ui_id(STR(L"down"));
    id_timer = ui_id(STR(L"timer"));
    if (scope_spawn(ui_root(), STR(L"pane"), pane_fiber, NULL) != OK) {
        out_line(STR(L"FAILED  setup"));
        return 1;
    }
    start_pending();
    pump(20);

    test_layout();
    test_input();
    test_list();
    test_hide_and_timer();
    test_diff();
    test_scopes();
    test_dispatch();

    fibers_shutdown();
    check(pane_unwound, STR(L"shutdown cancels the root: the pane's fiber returns through its cleanups"));
    out_printf("%d check(s) failed", failures);
    return failures != 0;
}
