// --auto: the main views against the C API. The scenario thread never calls the core itself (the
// views' cached results belong to the UI thread); it sends WM_APP_CALL and the function runs there.
#define COBJMACROS
#include <oleacc.h>
#include "autopilot.h"
#include "layout.h"
#include "menu.h"
#include "open.h"
#include "views.h"
#include "complete.h"
#include "theme.h"
#include "source.h"
#include "statusbar.h"
#include "logview.h"
#include "settings.h"
#include "Scintilla.h"
#include "SciLexer.h"

// The strings of Q live here. One thread uses it at a time: the scenario thread, or the UI thread
// while the scenario thread waits in on_ui.
static Arena auto_arena;
enum { AUTO_ARENA_BYTES = 1 << 20 };

// What a UI-thread function takes and hands back.
typedef struct {
    int list, col, row, n[6], bad;
    bool asc;
    double total;
    unsigned long long addr;
    Str name, text;   // literals or copies in auto_arena
} Q;

// Then waits for the panes to show what views_refresh asked for: input sent before that would be
// stale (sent messages go ahead of the posted WM_APP_UI) and dropped.
static LRESULT on_ui(LRESULT (*fn)(void *), Q *q)
{
    LRESULT r = SendMessageW(g_main, WM_APP_CALL, (WPARAM)q, (LPARAM)(void *)fn);
    sync_ui();
    return r;
}

// The list windows by number, as views.h numbers them: 0 functions, 1 callers, 2 callees, 3 frames,
// 4 thread filter, 5 thread samples.
static HWND list_of(int i)
{
    return views_control(i);
}

// The item's text replaces out's.
static void cell(HWND list, int row, int col, Buf *out)
{
    buf_clear(out);
    LVITEMW it = { .iSubItem = col, .pszText = buf_room(out), .cchTextMax = buf_room_len(out) };
    buf_wrote(out, (int)SendMessageW(list, LVM_GETITEMTEXTW, (WPARAM)row, (LPARAM)&it));
}

// Scintilla's UTF-8 answer to msg (SCI_GETTEXT, SCI_MARGINGETTEXT with the line in wp, or
// SCI_GETLEXERLANGUAGE) as text, replacing out's; over when it is longer than 4 KB.
static void sci_text(HWND sci, UINT msg, WPARAM wp, Buf *out)
{
    char mem[4096];
    buf_clear(out);
    int n = (int)SendMessageW(sci, msg, msg == SCI_GETTEXT ? 0 : wp, 0);   // the length
    if (n < 0 || n >= (int)sizeof mem) {
        out->over = true;
        return;
    }
    SendMessageW(sci, msg, msg == SCI_GETTEXT ? (WPARAM)n + 1 : wp, (LPARAM)mem);
    if (n)
        buf_wrote(out, MultiByteToWideChar(CP_UTF8, 0, mem, n, buf_room(out), buf_room_len(out) - 1));
}

// The text the function list shows for a row, as the columns are laid out; ERR_FULL if it was cut.
[[nodiscard]] static Err expect_function_cell(const SleepyFunction *f, int col, Buf *out)
{
    buf_clear(out);
    switch (col) {
    case 0: buf_put(out, f->name); break;
    case 1: buf_printf(out, "%.2fs", f->exclusive); break;
    case 2: buf_printf(out, "%.2fs", f->inclusive); break;
    case 3: buf_printf(out, "%.2f%%", f->exclusive_pct); break;
    case 4: buf_printf(out, "%.2f%%", f->inclusive_pct); break;
    case 5: buf_put(out, f->module); break;
    case 6: buf_put(out, f->source_file); break;
    case 7: buf_printf(out, "%u", f->source_line); break;
    default: buf_printf(out, "%#llx", f->address); break;
    }
    return buf_err(out);
}

// ---- Functions run on the UI thread ------------------------------------------------------

// q->name -> the function's rows in the unfiltered list: address (q->addr), exclusive (q->total).
static LRESULT ui_find(void *arg)
{
    Q *q = arg;
    SleepyFunctions fn;
    q->addr = 0;
    LRESULT found = -1;
    if (sleepy_capture_functions(g_capture, SLEEPY_SORT_EXCLUSIVE, false, &fn) == SLEEPY_OK)
        for (int i = 0; i < fn.count; i++)
            if (str_eq(fn.items[i].name, q->name)) {
                q->addr = fn.items[i].address;
                q->total = fn.items[i].exclusive;
                found = i;
                break;
            }
    views_refresh();
    return found;
}

// The function list as the core gives it with q->col sorted q->asc; the header arrow; every value of q->n[0] rows.
static LRESULT ui_funcs_match(void *arg)
{
    static const SleepySort sorts[] = { SLEEPY_SORT_NAME, SLEEPY_SORT_EXCLUSIVE, SLEEPY_SORT_INCLUSIVE, SLEEPY_SORT_EXCLUSIVE,
                                        SLEEPY_SORT_INCLUSIVE, SLEEPY_SORT_MODULE, SLEEPY_SORT_SOURCE_FILE,
                                        SLEEPY_SORT_SOURCE_LINE, SLEEPY_SORT_ADDRESS };
    Q *q = arg;
    HWND list = list_of(0);
    SleepyFunctions fn;
    q->bad = 0;
    if (sleepy_capture_functions(g_capture, sorts[q->col], q->asc, &fn) != SLEEPY_OK)
        return q->bad = 1;
    q->n[0] = ListView_GetItemCount(list);
    if (q->n[0] != fn.count)
        q->bad++;
    for (int i = 0; i < fn.count && i < q->n[0]; i++)
        for (int c = 0; c < 9; c++) {
            BUF(want, 512);
            BUF(got, 512);
            Err we = expect_function_cell(&fn.items[i], c, &want);
            cell(list, i, c, &got);
            if (we != OK || !str_eq(buf_str(&want), buf_str(&got)))
                q->bad++;
        }
    HDITEMW hi = { .mask = HDI_FORMAT };
    Header_GetItem(ListView_GetHeader(list), q->col, &hi);
    if (!(hi.fmt & (q->asc ? HDF_SORTUP : HDF_SORTDOWN)) || (hi.fmt & (q->asc ? HDF_SORTDOWN : HDF_SORTUP)))
        q->bad++;
    q->total = fn.total;
    views_refresh();
    return q->bad;
}

// The lists of the focused function (q->addr) against the core: counts, first rows, label, source text.
static LRESULT ui_focus_match(void *arg)
{
    Q *q = arg;
    SleepyFunctions callers, callees;
    SleepyCallstacks stacks;
    SleepyThreadSamples samples;
    SleepyFunction f;
    q->bad = 0;
    if (sleepy_capture_function(g_capture, q->addr, &f) != SLEEPY_OK ||
        sleepy_capture_callers(g_capture, q->addr, SLEEPY_SORT_EXCLUSIVE, false, &callers) != SLEEPY_OK ||
        sleepy_capture_callees(g_capture, q->addr, SLEEPY_SORT_EXCLUSIVE, false, &callees) != SLEEPY_OK ||
        sleepy_capture_callstacks(g_capture, q->addr, &stacks) != SLEEPY_OK ||
        sleepy_capture_function_threads(g_capture, q->addr, &samples) != SLEEPY_OK)
        return q->bad = 1;
    q->n[1] = ListView_GetItemCount(list_of(1));
    q->n[2] = ListView_GetItemCount(list_of(2));
    q->n[3] = ListView_GetItemCount(list_of(3));
    q->n[5] = ListView_GetItemCount(list_of(5));
    q->bad += q->n[1] != callers.count;
    q->bad += q->n[2] != callees.count;
    q->bad += stacks.count == 0 || q->n[3] != stacks.items[0].frame_count;
    q->bad += q->n[5] != samples.count;
    BUF(want, 512);
    BUF(got, 512);
    bool fits = true;   // a buffer too small for what it is meant to hold counts as a mismatch
    if (callers.count) {
        buf_clear(&want);
        buf_put(&want, callers.items[0].name);
        fits &= buf_err(&want) == OK;
        cell(list_of(1), 0, 0, &got);
        q->bad += !str_eq(buf_str(&want), buf_str(&got));
        buf_clear(&want);
        buf_printf(&want, "%.2fs", callers.items[0].exclusive);
        cell(list_of(1), 0, 1, &got);
        q->bad += !str_eq(buf_str(&want), buf_str(&got));
    }
    if (stacks.count) {
        buf_clear(&want);
        buf_printf(&want, "Call stack 1 of %d | Accounted for %.2fs (%.2f%%)", stacks.count, stacks.items[0].samples,
                   stacks.items[0].percent);
        fits &= buf_err(&want) == OK;
        text_of(views_control(VC_STACK_LABEL), &got);
        q->bad += !str_eq(buf_str(&want), buf_str(&got));
        buf_clear(&want);
        buf_put(&want, stacks.items[0].frames[0].name);
        fits &= buf_err(&want) == OK;
        cell(list_of(3), 0, 0, &got);
        q->bad += !str_eq(buf_str(&want), buf_str(&got));
    }
    if (samples.count) {
        buf_clear(&want);
        buf_printf(&want, "%u", samples.items[0].tid);
        cell(list_of(5), 0, 0, &got);
        q->bad += !str_eq(buf_str(&want), buf_str(&got));
    }
    buf_clear(&got);
    buf_put(&got, status_text());
    buf_clear(&want);
    buf_printf(&want, "Source file: %.*ls", STR_ARG(f.source_file));
    fits &= buf_err(&want) == OK;
    q->bad += !str_eq(buf_str(&got), buf_str(&want));
    buf_clear(&want);
    buf_printf(&want, "%.*ls:%u", STR_ARG(f.source_file), f.source_line);
    fits &= buf_err(&want) == OK && str_copy(&auto_arena, buf_str(&want), &q->text) == OK;
    q->bad += !fits;
    views_refresh();
    return q->bad;
}

// Fills q with the list sizes, the selected function row's name and address, the list's total.
static LRESULT ui_dropped(void *c)
{
    return complete_dropped(c);
}

static LRESULT ui_state(void *arg)
{
    Q *q = arg;
    SleepyFunctions fn;
    for (int i = 0; i < 6; i++)
        q->n[i] = ListView_GetItemCount(list_of(i));
    int sel = ListView_GetNextItem(list_of(0), -1, LVNI_SELECTED);
    q->row = sel;
    q->name = STR(L"");
    q->addr = 0;
    if (sel >= 0) {
        BUF(nm, 256);
        BUF(a, 64);
        cell(list_of(0), sel, 0, &nm);
        cell(list_of(0), sel, 8, &a);
        if (str_copy(&auto_arena, buf_str(&nm), &q->name) != OK || str_to_u64(buf_str(&a), 16, &q->addr) != OK)
            q->addr = 0;
    }
    q->total = 0;
    if (sleepy_capture_functions(g_capture, SLEEPY_SORT_EXCLUSIVE, false, &fn) == SLEEPY_OK)
        q->total = fn.total;
    unsigned long long root;
    q->bad = sleepy_capture_root(g_capture, &root);
    q->col = 0;
    SleepyThreads th;
    if (sleepy_capture_threads(g_capture, &th) == SLEEPY_OK)
        for (int i = 0; i < th.count; i++)
            q->col += th.items[i].selected;
    views_refresh();
    return 0;
}

// The row of the thread with the fewest samples (> 0) in the thread filter, and how many threads there are.
static LRESULT ui_thread_pick(void *arg)
{
    Q *q = arg;
    SleepyThreads th;
    q->row = -1;
    q->n[0] = 0;
    if (sleepy_capture_threads(g_capture, &th) != SLEEPY_OK)
        return 0;
    q->n[0] = th.count;
    for (int i = 0; i < th.count; i++)
        if (th.items[i].samples > 0 && (q->row < 0 || th.items[i].samples < th.items[q->row].samples))
            q->row = i;
    return 0;
}

// Runs a simulated item pre-paint on list q->list, row q->row; q->n[0] is the reply, q->n[1] the colours' source
// (1: text colour changed, 2: background changed), q->n[2] the text colour.
static LRESULT ui_draw(void *arg)
{
    Q *q = arg;
    HWND list = list_of(q->list);
    NMLVCUSTOMDRAW cd = { .nmcd = { .hdr = { list, (UINT_PTR)GetDlgCtrlID(list), NM_CUSTOMDRAW },
                                    .dwDrawStage = CDDS_ITEMPREPAINT, .dwItemSpec = (DWORD_PTR)q->row } };
    WindowDC wd DEFER(defer_release_dc) = { list, GetDC(list) };
    cd.nmcd.hdc = wd.dc;
    cd.clrText = 0x00123456;
    cd.clrTextBk = 0x00654321;
    q->n[0] = (int)SendMessageW(GetParent(list), WM_NOTIFY, (WPARAM)cd.nmcd.hdr.idFrom, (LPARAM)&cd);
    q->n[1] = (cd.clrText != 0x00123456) | (cd.clrTextBk != 0x00654321) << 1;
    q->n[2] = (int)cd.clrText;
    q->n[3] = (int)cd.clrTextBk;
    return 0;
}

// The row of the first line whose first column is q->name in list q->list, or -1.
static LRESULT ui_row_of(void *arg)
{
    Q *q = arg;
    HWND list = list_of(q->list);
    for (int i = 0, n = ListView_GetItemCount(list); i < n; i++) {
        BUF(t, 512);
        cell(list, i, 0, &t);
        if (str_eq(buf_str(&t), q->name))
            return i;
    }
    return -1;
}

static LRESULT ui_clipboard(void *arg)
{
    Q *q = arg;
    q->text = STR(L"");
    if (OpenClipboard(g_main)) {
        HANDLE h = GetClipboardData(CF_UNICODETEXT);
        const wchar_t *t = h ? GlobalLock(h) : NULL;
        if (t) {
            // The clipboard owns t: copied.
            if (str_copy(&auto_arena, str_from_win32(t, (int)(GlobalSize(h) / sizeof(wchar_t))), &q->text) != OK)
                q->text = STR(L"");
            GlobalUnlock(h);
        }
        CloseClipboard();
    }
    return 0;
}

// What the core says about the function filter: the functions in the unfiltered-by-name list count.
static LRESULT ui_funcs_count(void *arg)
{
    Q *q = arg;
    SleepyFunctions fn;
    q->n[0] = 0;
    q->bad = 0;
    if (sleepy_capture_functions(g_capture, SLEEPY_SORT_NAME, true, &fn) == SLEEPY_OK) {
        q->n[0] = fn.count;
        for (int i = 0; i < fn.count; i++)
            q->bad += str_find(fn.items[i].name, q->name) < 0;   // names that do not contain q->name
    }
    q->n[1] = ListView_GetItemCount(list_of(0));
    views_refresh();
    return 0;
}

// ---- The scenario --------------------------------------------------------------------------

static void click_header(int list, int col)
{
    HWND l = list_of(list);
    NMLISTVIEW nm = { .hdr = { l, (UINT_PTR)GetDlgCtrlID(l), LVN_COLUMNCLICK }, .iItem = -1, .iSubItem = col };
    SendMessageW(GetParent(l), WM_NOTIFY, nm.hdr.idFrom, (LPARAM)&nm);
    sync_ui();
}

static void select_row(int list, int row)
{
    ListView_SetItemState(list_of(list), -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetItemState(list_of(list), row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    sync_ui();
}

// Opens the context menu on the focused row of a list; cmd (0: track it for real) is what it returns.
static void context_menu(int list, int cmd)
{
    HWND l = list_of(list);
    g_ctx_inject = cmd;
    if (cmd)
        SendMessageW(GetParent(l), WM_CONTEXTMENU, (WPARAM)l, (LPARAM)-1);
    else
        PostMessageW(GetParent(l), WM_CONTEXTMENU, (WPARAM)l, (LPARAM)-1);
    sync_ui();
}

// Presses a button of a pane, as a click does.
static void click(HWND button)
{
    SendMessageW(GetParent(button), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(button), BN_CLICKED), (LPARAM)button);
    sync_ui();
}

// The colour at (x, y) of a window, as it paints itself.
static COLORREF pixel_of(HWND h, int x, int y)
{
    RECT r;
    GetWindowRect(h, &r);
    WindowDC screen DEFER(defer_release_dc) = { NULL, GetDC(NULL) };
    HDC dc DEFER(defer_delete_dc) = CreateCompatibleDC(screen.dc);
    HBITMAP bmp DEFER(defer_delete_object) = CreateCompatibleBitmap(screen.dc, r.right - r.left, r.bottom - r.top);
    if (!dc || !bmp)
        return CLR_INVALID;
    Selected sel DEFER(defer_deselect) = { dc, SelectObject(dc, bmp) };
    PrintWindow(h, dc, PW_RENDERFULLCONTENT);
    return GetPixel(dc, x, y);
}

static void show_page(int page)
{
    for (int g = 0; g < ngroups; g++)
        for (int i = 0; i < groups[g].n; i++)
            if (groups[g].page[i] == page) {
                groups[g].active = i;
                TabCtrl_SetCurSel(g_tabs[g], i);
            }
    SendMessageW(g_main, WM_APP_RELAYOUT, 0, 0);
    sync_ui();
}

// Every page and every control of the views has an accessible name (MSAA, as a screen reader asks).
static void accessible_test(void)
{
    HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    int named = 0, total = 0;
    HWND wins[40];
    int n = 0;
    for (int p = 0; p < NPAGES; p++) {
        wins[n++] = pages[p].hwnd;
        for (HWND c = GetWindow(pages[p].hwnd, GW_CHILD); c && n < COUNTOF(wins); c = GetWindow(c, GW_HWNDNEXT))
            wins[n++] = c;
    }
    for (int i = 0; i < n; i++) {
        IAccessible *acc = NULL;
        BUF(cls, 32);
        buf_wrote(&cls, GetClassNameW(wins[i], buf_room(&cls), buf_room_len(&cls)));
        if (str_eq(buf_str(&cls), STR(L"SysHeader32")))
            continue;   // the list's own header
        total++;
        if (FAILED(AccessibleObjectFromWindow(wins[i], OBJID_CLIENT, &IID_IAccessible, (void **)&acc)) || !acc)
            continue;
        VARIANT self = { .vt = VT_I4, .lVal = CHILDID_SELF };
        BSTR name = NULL;
        if (IAccessible_get_accName(acc, self, &name) == S_OK && name && SysStringLen(name) > 0)
            named++;
        else
            say("a11y: no name for %.*ls window %d", STR_ARG(buf_str(&cls)), GetDlgCtrlID(wins[i]));
        SysFreeString(name);
        IAccessible_Release(acc);
    }
    if (SUCCEEDED(com))
        CoUninitialize();
    say("a11y: %d of %d windows have an MSAA name", named, total);
    check(named == total && total > 0, "every page and control of the views has an accessible name");
}

static bool source_colours_ok(void);

// After a theme switch: every list has the mode's colours and paints them, the panes follow, shots of the pages.
void views_theme_test(void)
{
    if (!g_capture)
        return;
    int bad = 0, sampled = 0;
    COLORREF want_bk = g_dark ? CLR_EDIT : GetSysColor(COLOR_WINDOW);
    COLORREF want_tx = g_dark ? CLR_FG : GetSysColor(COLOR_WINDOWTEXT);
    COLORREF want_pane = g_dark ? CLR_EDIT : GetSysColor(COLOR_BTNFACE);
    static const struct { int page; int lists[2]; } pg[] = { { PAGE_FUNCTIONS, { 0, -1 } }, { PAGE_CALLERS, { 1, -1 } },
                                                              { PAGE_CALLEES, { 2, -1 } }, { PAGE_CALLSTACKS, { 3, -1 } },
                                                              { PAGE_THREADS, { 4, 5 } } };
    for (int p = 0; p < COUNTOF(pg); p++) {
        show_page(pg[p].page);
        Sleep(100);
        for (int k = 0; k < 2 && pg[p].lists[k] >= 0; k++) {
            HWND l = list_of(pg[p].lists[k]);
            RECT r;
            GetWindowRect(l, &r);
            COLORREF bk = (COLORREF)SendMessageW(l, LVM_GETBKCOLOR, 0, 0), tx = (COLORREF)SendMessageW(l, LVM_GETTEXTCOLOR, 0, 0);
            COLORREF px = pixel_of(l, r.right - r.left - S(30), r.bottom - r.top - S(30));
            if (bk != want_bk || tx != want_tx || px != want_bk)
                say("theme: list %d bk %06lX text %06lX pixel %06lX, wanted %06lX / %06lX", pg[p].lists[k], bk, tx, px,
                    want_bk, want_tx);
            bad += bk != want_bk || tx != want_tx || px != want_bk;
            sampled++;
        }
        if (pg[p].page == PAGE_CALLSTACKS || pg[p].page == PAGE_FUNCTIONS || pg[p].page == PAGE_THREADS) {
            RECT r;
            GetWindowRect(pages[pg[p].page].hwnd, &r);
            COLORREF px = pixel_of(pages[pg[p].page].hwnd, r.right - r.left - S(4), S(2));
            if (pg[p].page == PAGE_THREADS)
                px = pixel_of(pages[pg[p].page].hwnd, r.right - r.left - S(4), S(8));
            if (px != want_pane)
                say("theme: pane %d pixel %06lX, wanted %06lX", pg[p].page, px, want_pane);
            bad += px != want_pane;
            sampled++;
        }
    }
    say("theme (%s): %d areas sampled, %d wrong", g_dark ? "dark" : "light", sampled, bad);
    check(bad == 0 && sampled == 9, "every view repainted in the mode's colours after the switch");
    show_page(PAGE_SOURCE);
    Sleep(100);
    check(source_colours_ok(), "the Source view has the new mode's colours after the switch");
    {
        RECT r;
        HWND sci = pages[PAGE_SOURCE].hwnd;
        GetWindowRect(sci, &r);
        COLORREF px = pixel_of(sci, r.right - r.left - S(40), S(8));   // right of the first line, away from the hot lines
        COLORREF want = g_dark ? RGB(0x1F, 0x1F, 0x1F) : RGB(0xFF, 0xFF, 0xFF);
        say("theme: source pixel %06lX, wanted %06lX", px, want);
        check(px == want, "the Source view paints the new mode's background");
    }
    shot(g_main, STR(L"source-after-switch"), 0);
    show_page(PAGE_FUNCTIONS);
    shot(g_main, STR(L"main-after-switch"), 0);
    show_page(PAGE_CALLSTACKS);
    shot(g_main, STR(L"main-callstacks-after-switch"), 0);
    show_page(PAGE_FUNCTIONS);
}

// ---- The Source view -----------------------------------------------------------------------

// Hot line of the focused function's file (q->addr): its number (q->n[1]), the focused line (q->n[0]), the
// wx-formatted count text (q->text), and how many lines' margin text differs from the core's counts (q->n[3]).
static LRESULT ui_source_expect(void *arg)
{
    Q *q = arg;
    HWND sci = pages[PAGE_SOURCE].hwnd;
    SleepyFunction f;
    SleepyLines lines;
    q->bad = 1;
    if (sleepy_capture_function(g_capture, q->addr, &f) != SLEEPY_OK ||
        sleepy_capture_lines(g_capture, f.source_file, &lines) != SLEEPY_OK || lines.count < 2)
        return 1;
    int hot = 1;
    q->n[3] = 0;
    for (int i = 1; i < lines.count; i++) {
        if (lines.samples[i] > lines.samples[hot])
            hot = i;
        BUF(want, 32);
        BUF(got, 32);
        buf_printf(&want, "%.2fs ", lines.samples[i]);
        sci_text(sci, SCI_MARGINGETTEXT, (WPARAM)(i - 1), &got);
        q->n[3] += lines.samples[i] != 0 ? !str_eq(buf_str(&want), buf_str(&got)) : got.len != 0;
    }
    BUF(count, 32);
    buf_printf(&count, "%.2fs ", lines.samples[hot]);
    if (str_copy(&auto_arena, f.source_file, &q->name) != OK || buf_err(&count) != OK ||
        str_copy(&auto_arena, buf_str(&count), &q->text) != OK)
        return 1;   // q->bad is still 1
    q->total = lines.samples[hot];
    q->n[0] = (int)f.source_line;
    q->n[1] = hot;
    q->n[2] = lines.count;
    q->bad = 0;
    return 0;
}

// Shows the file q->name at line q->row as if a function of that name (q->text if set) lived there.
static LRESULT ui_source_fake(void *arg)
{
    Q *q = arg;
    SleepyFunction f = { 0 };
    f.name = q->text.len ? q->text : STR(L"fake");
    f.source_file = q->name;
    f.source_line = (unsigned)q->row;
    source_show(&f);
    return 0;
}

// The margin widths at 144 dpi (q->n[0]) and back at the real one (q->n[1]).
static LRESULT ui_source_dpi(void *arg)
{
    Q *q = arg;
    HWND sci = pages[PAGE_SOURCE].hwnd;
    int old = dpi;
    dpi = 144;
    source_dpi();
    q->n[0] = (int)SendMessageW(sci, SCI_GETMARGINWIDTHN, 1, 0) + 1000 * (int)SendMessageW(sci, SCI_GETMARGINWIDTHN, 0, 0);
    dpi = old;
    source_dpi();
    q->n[1] = (int)SendMessageW(sci, SCI_GETMARGINWIDTHN, 1, 0) + 1000 * (int)SendMessageW(sci, SCI_GETMARGINWIDTHN, 0, 0);
    return 0;
}

// The editor, comment and margin colours are the mode's (Dark Modern or Light Modern).
static bool source_colours_ok(void)
{
    HWND sci = pages[PAGE_SOURCE].hwnd;
    COLORREF bg = g_dark ? RGB(0x1F, 0x1F, 0x1F) : RGB(0xFF, 0xFF, 0xFF);
    COLORREF comment = g_dark ? RGB(0x6A, 0x99, 0x55) : RGB(0x00, 0x80, 0x00);
    COLORREF keyword = g_dark ? RGB(0x56, 0x9C, 0xD6) : RGB(0x00, 0x00, 0xFF);
    COLORREF cost = g_dark ? RGB(0xE2, 0xC0, 0x8D) : RGB(0x89, 0x55, 0x03);
    return (COLORREF)SendMessageW(sci, SCI_STYLEGETBACK, STYLE_DEFAULT, 0) == bg &&
           (COLORREF)SendMessageW(sci, SCI_STYLEGETFORE, SCE_C_COMMENTLINE, 0) == comment &&
           (COLORREF)SendMessageW(sci, SCI_STYLEGETFORE, SCE_C_WORD, 0) == keyword &&
           (COLORREF)SendMessageW(sci, SCI_STYLEGETFORE, STYLE_LASTPREDEFINED + 1, 0) == cost &&
           (COLORREF)SendMessageW(sci, SCI_GETMARGINBACKN, 0, 0) == bg;
}

// Focuses spin and checks what the Source view shows against the core and the file; then the messages,
// the encodings, a changed file, a big file and the DPI. Starts with nothing focused.
static void source_autotest(unsigned long long spin)
{
    Q q = { 0 }, r = { .list = 0 };
    HWND sci = pages[PAGE_SOURCE].hwnd;
    BUF(text, 2048);
    BUF(lexer, 32);
    BUF(tmp, PATH_CAP);
    BUF(dir, PATH_CAP);
    bool paths_ok = true;   // a temp path that does not fit fails the checks that need it
    say("source view tests");
    show_page(PAGE_SOURCE);
    sci_text(sci, SCI_GETTEXT, 0, &text);
    check(str_eq(buf_str(&text), STR(L"Select a procedure from the list above.")) &&
          SendMessageW(sci, SCI_GETMARGINWIDTHN, 1, 0) == 0 && SendMessageW(sci, SCI_GETREADONLY, 0, 0),
          "the Source view starts with the wx hint, read-only and without margins");

    r.name = STR(L"spin");
    int applied = g_source_applied;
    select_row(0, (int)on_ui(ui_row_of, &r));
    check(wait_for(&g_source_applied, applied + 1, 5000), "focusing spin loads its file");
    q.addr = spin;
    on_ui(ui_source_expect, &q);
    SendMessageW(sci, SCI_COLOURISE, 0, -1);
    sci_text(sci, SCI_GETLEXERLANGUAGE, 0, &lexer);
    int len = (int)SendMessageW(sci, SCI_GETLENGTH, 0, 0);
    Path file;
    WIN32_FILE_ATTRIBUTE_DATA fa;
    long long size = path_set(&file, q.name) == OK && GetFileAttributesExW(path_cstr(&file), GetFileExInfoStandard, &fa)
                         ? (long long)fa.nFileSizeHigh << 32 | fa.nFileSizeLow : -1;
    say("source: file %.*ls, %lld bytes (view %d), lexer \"%.*ls\", focused line %d, hottest line %d with %.*ls",
        STR_ARG(q.name), size, len, STR_ARG(buf_str(&lexer)), q.n[0], q.n[1], STR_ARG(q.text));
    check(!q.bad && size == len, "the Source view holds the file's text (the focused function's source file)");
    check(str_eq(buf_str(&lexer), STR(L"cpp")) && SendMessageW(sci, SCI_GETSTYLEAT, 0, 0) == SCE_C_COMMENTLINE,
          "the cpp lexer styles it");
    check(SendMessageW(sci, SCI_GETREADONLY, 0, 0) != 0, "the view is read-only");
    SendMessageW(sci, SCI_INSERTTEXT, 0, (LPARAM)"X");
    SendMessageW(sci, WM_CHAR, 'x', 0);
    SendMessageW(sci, SCI_REPLACESEL, 0, (LPARAM)"Y");
    check(SendMessageW(sci, SCI_GETLENGTH, 0, 0) == len, "inserting text is refused");
    BUF(got, 32);
    BUF(want, 32);
    buf_printf(&want, "%.2fs ", q.total);
    sci_text(sci, SCI_MARGINGETTEXT, (WPARAM)(q.n[1] - 1), &got);
    say("source: margin of line %d \"%.*ls\", %d lines differ from the core's counts", q.n[1], STR_ARG(buf_str(&got)), q.n[3]);
    check(str_eq(buf_str(&got), buf_str(&want)) && q.n[3] == 0,
          "the margin shows the core's per-line counts, \"%%0.2fs \" as wx does, on every line");
    int marks = (int)SendMessageW(sci, SCI_MARKERGET, (WPARAM)(q.n[1] - 1), 0);
    check((marks & 4) != 0, "the hottest line has the hot background marker");
    int onscreen = (int)SendMessageW(sci, SCI_LINESONSCREEN, 0, 0);
    int first = (int)SendMessageW(sci, SCI_GETFIRSTVISIBLELINE, 0, 0);
    int caret = (int)SendMessageW(sci, SCI_LINEFROMPOSITION, SendMessageW(sci, SCI_GETCURRENTPOS, 0, 0), 0) + 1;
    int expect_first = q.n[0] - 1 - onscreen / 2 < 0 ? 0 : q.n[0] - 1 - onscreen / 2;
    say("source: focused line %d, caret line %d, first visible %d (centred: %d), %d lines on screen", q.n[0], caret,
        first + 1, expect_first + 1, onscreen);
    check(caret == q.n[0] && first == expect_first && onscreen > 3, "the focused function's line is centred and has the caret");
    check((SendMessageW(sci, SCI_MARKERGET, (WPARAM)(q.n[0] - 1), 0) & 1) != 0, "the focused function's line has the focus marker");
    check(source_colours_ok(), "the editor, token, count and margin colours are the mode's Modern theme");
    Sleep(200);
    shot(g_main, STR(L"source-spin"), 0);

    // As wx: the status bar's line follows the caret.
    SendMessageW(sci, SCI_GOTOLINE, 2, 0);
    Sleep(100);   // Scintilla tells of the move when it next paints
    sync_ui();
    BUF(part, 32);
    int plen = LOWORD(SendMessageW(g_status, SB_GETTEXTLENGTHW, 1, 0));
    if (plen < part.cap) {
        SendMessageW(g_status, SB_GETTEXTW, 1, (LPARAM)part.chars);
        part.len = plen;
    }
    check(str_eq(buf_str(&part), STR(L"Line 3")), "the status bar shows the caret's line");
    SendMessageW(sci, SCI_GOTOLINE, (WPARAM)(q.n[0] - 1), 0);

    // A function further down the file is centred.
    r.name = STR(L"main");
    check(on_ui(ui_find, &r) >= 0 && r.addr, "the capture has a function named main");
    applied = g_source_applied;
    select_row(0, (int)on_ui(ui_row_of, &r));
    wait_for(&g_source_applied, applied + 1, 5000);
    q = (Q){ .addr = r.addr };
    on_ui(ui_source_expect, &q);
    first = (int)SendMessageW(sci, SCI_GETFIRSTVISIBLELINE, 0, 0);
    caret = (int)SendMessageW(sci, SCI_LINEFROMPOSITION, SendMessageW(sci, SCI_GETCURRENTPOS, 0, 0), 0) + 1;
    expect_first = q.n[0] - 1 - onscreen / 2;
    say("source: main at line %d, caret line %d, first visible %d (centred: %d)", q.n[0], caret, first + 1, expect_first + 1);
    check(q.n[0] > 40 && caret == q.n[0] && first == expect_first, "a function lower in the file has its line centred");
    Sleep(150);
    shot(g_main, STR(L"source-main"), 0);
    r.name = STR(L"spin");

    // Refreshing the same function does not reload the text or move what the user scrolled.
    SendMessageW(sci, SCI_LINESCROLL, 0, 3);
    int scrolled = (int)SendMessageW(sci, SCI_GETFIRSTVISIBLELINE, 0, 0);
    applied = g_source_applied;
    on_ui(ui_state, &q);
    check(wait_for(&g_source_applied, applied + 1, 5000) && (int)SendMessageW(sci, SCI_GETFIRSTVISIBLELINE, 0, 0) == scrolled &&
          SendMessageW(sci, SCI_GETLENGTH, 0, 0) == len, "an unchanged file is not reloaded and the scroll position stays");

    // Messages in place of the file.
    q = (Q){ 0 };
    q.name = STR(L"C:\\no\\such dir\\\u00e9.cpp");
    applied = g_source_applied;
    on_ui(ui_source_fake, &q);
    check(wait_for(&g_source_applied, applied + 1, 5000), "a missing file is answered");
    sci_text(sci, SCI_GETTEXT, 0, &text);
    sci_text(sci, SCI_GETLEXERLANGUAGE, 0, &lexer);
    say("source: missing file shows \"%.*ls\"", STR_ARG(buf_str(&text)));
    check(str_eq(buf_str(&text), STR(L"[ Could not open file 'C:\\no\\such dir\\\u00e9.cpp'. ]")) && lexer.len == 0 &&
          SendMessageW(sci, SCI_GETMARGINWIDTHN, 0, 0) == 0, "a missing file shows wx's message, plain, without margins");
    Sleep(100);
    shot(g_main, STR(L"source-missing"), 0);
    q = (Q){ 0 };
    on_ui(ui_source_fake, &q);   // an empty file name
    sci_text(sci, SCI_GETTEXT, 0, &text);
    check(str_eq(buf_str(&text), STR(L"[ No source file available for this location. ]")), "no source file shows wx's message");
    q.text = STR(L"KiFastSystemCallRet");
    q.name = STR(L"x.cpp");
    on_ui(ui_source_fake, &q);
    sci_text(sci, SCI_GETTEXT, 0, &text);
    check(str_starts(buf_str(&text), STR(L" Hint: KiFastSystemCallRet often means the thread was waiting")) &&
          str_find(buf_str(&text), STR(L"calling Sleep().")) >= 0, "KiFastSystemCallRet shows wx's hint");

    // Encodings, and a file that changes: written to the temp folder.
    buf_wrote(&dir, (int)GetTempPathW((DWORD)buf_room_len(&dir), buf_room(&dir)));
    static const struct { const char *what; const unsigned char bytes[24]; int n; Str want; } enc[] = {
        { "UTF-16 with a byte order mark", { 0xFF, 0xFE, 'i', 0, 'n', 0, 't', 0, ' ', 0, 0xE9, 0, ';', 0 }, 14,
          STR_INIT(L"int \u00e9;") },
        { "UTF-16 big endian", { 0xFE, 0xFF, 0, 'a', 0x20, 0xAC }, 6, STR_INIT(L"a\u20ac") },
        { "UTF-8 with a byte order mark", { 0xEF, 0xBB, 0xBF, 'a', 0xC3, 0xA9 }, 6, STR_INIT(L"a\u00e9") },
        { "UTF-8", { 'a', 0xE2, 0x82, 0xAC, '\n' }, 5, STR_INIT(L"a\u20ac\n") },
        { "ANSI", { 'c', 'a', 'f', 0xE9, '\n' }, 5, STR_INIT(L"caf\u00e9\n") },
    };
    int enc_bad = 0;
    for (int i = 0; i < COUNTOF(enc); i++) {
        buf_clear(&tmp);
        buf_printf(&tmp, "%.*lsvs_source_test_%d.cpp", STR_ARG(buf_str(&dir)), i);
        paths_ok &= buf_err(&tmp) == OK;
        {
            HANDLE f DEFER(defer_close_handle) =
                CreateFileW(buf_cstr(&tmp), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            DWORD wrote = 0;
            if (f == INVALID_HANDLE_VALUE || !WriteFile(f, enc[i].bytes, (DWORD)enc[i].n, &wrote, NULL) ||
                wrote != (DWORD)enc[i].n) {
                enc_bad++;
                continue;
            }
        }
        q = (Q){ 0 };
        paths_ok &= str_copy(&auto_arena, buf_str(&tmp), &q.name) == OK;
        applied = g_source_applied;
        on_ui(ui_source_fake, &q);
        wait_for(&g_source_applied, applied + 1, 5000);
        sci_text(sci, SCI_GETTEXT, 0, &text);
        if (!str_eq(buf_str(&text), enc[i].want)) {
            say("source: %s read as \"%.*ls\"", enc[i].what, STR_ARG(buf_str(&text)));
            enc_bad++;
        }
        DeleteFileW(buf_cstr(&tmp));
    }
    check(enc_bad == 0 && paths_ok, "UTF-8, UTF-16 and ANSI files are all shown as UTF-8 text");

    buf_clear(&tmp);
    buf_printf(&tmp, "%.*lsvs_source_test.cpp", STR_ARG(buf_str(&dir)));
    paths_ok &= buf_err(&tmp) == OK;
    {
        BYTES(body, 8192);
        for (int i = 1; i <= 300; i++) {
            BUF(line, 32);
            buf_printf(&line, "int line%d;\r\n", i);
            bytes_put_str(&body, buf_str(&line));
        }
        HANDLE f DEFER(defer_close_handle) =
            CreateFileW(buf_cstr(&tmp), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        DWORD wrote = 0;
        paths_ok &= bytes_err(&body) == OK && f != INVALID_HANDLE_VALUE &&
                    WriteFile(f, body.chars, (DWORD)body.len, &wrote, NULL) && wrote == (DWORD)body.len;
    }
    q = (Q){ .row = 200 };
    paths_ok &= str_copy(&auto_arena, buf_str(&tmp), &q.name) == OK;
    applied = g_source_applied;
    on_ui(ui_source_fake, &q);
    wait_for(&g_source_applied, applied + 1, 5000);
    int lines1 = (int)SendMessageW(sci, SCI_GETLINECOUNT, 0, 0);
    SendMessageW(sci, SCI_LINESCROLL, 0, 7);
    scrolled = (int)SendMessageW(sci, SCI_GETFIRSTVISIBLELINE, 0, 0);
    {
        static const char appended[] = "int appended;\r\n";
        HANDLE f DEFER(defer_close_handle) =
            CreateFileW(buf_cstr(&tmp), FILE_APPEND_DATA, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        DWORD wrote = 0;
        paths_ok &= f != INVALID_HANDLE_VALUE && WriteFile(f, appended, sizeof appended - 1, &wrote, NULL) &&
                    wrote == sizeof appended - 1;
    }
    applied = g_source_applied;
    on_ui(ui_source_fake, &q);
    wait_for(&g_source_applied, applied + 1, 5000);
    int lines2 = (int)SendMessageW(sci, SCI_GETLINECOUNT, 0, 0);
    int after = (int)SendMessageW(sci, SCI_GETFIRSTVISIBLELINE, 0, 0);
    say("source: changed file: %d lines then %d, first visible %d then %d", lines1, lines2, scrolled + 1, after + 1);
    check(lines1 == 301 && lines2 == 302 && after == scrolled && paths_ok,
          "a file that changed on disk is reloaded and keeps its scroll position");
    DeleteFileW(buf_cstr(&tmp));

    // A big file arrives without the UI standing still (the read is on a worker thread).
    buf_clear(&tmp);
    buf_printf(&tmp, "%.*lsvs_source_big.cpp", STR_ARG(buf_str(&dir)));
    paths_ok &= buf_err(&tmp) == OK;
    {
        static const char line[] = "int filler = 12345; // a line of a big file\n";
        enum { PER_CHUNK = 1000 };
        static char chunk[PER_CHUNK * (sizeof line - 1)];
        for (int i = 0; i < PER_CHUNK; i++)
            mem_copy(chunk + i * (sizeof line - 1), line, sizeof line - 1);
        HANDLE f DEFER(defer_close_handle) =
            CreateFileW(buf_cstr(&tmp), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        DWORD wrote = 0;
        for (int i = 0; f != INVALID_HANDLE_VALUE && i < 300000 / PER_CHUNK; i++)
            paths_ok &= WriteFile(f, chunk, sizeof chunk, &wrote, NULL) && wrote == sizeof chunk;
        paths_ok &= f != INVALID_HANDLE_VALUE;
    }
    q = (Q){ .row = 150000 };
    paths_ok &= str_copy(&auto_arena, buf_str(&tmp), &q.name) == OK;
    applied = g_source_applied;
    int ticks = g_ticks;
    ULONGLONG t0 = GetTickCount64();
    on_ui(ui_source_fake, &q);
    bool loaded = wait_for(&g_source_applied, applied + 1, 20000);
    ULONGLONG ms = GetTickCount64() - t0;
    say("source: 300000 lines (%.1f MB) shown in %llu ms, %d heartbeat ticks meanwhile, caret line %d",
        300000.0 * 44 / 1048576, ms, g_ticks - ticks,
        (int)SendMessageW(sci, SCI_LINEFROMPOSITION, SendMessageW(sci, SCI_GETCURRENTPOS, 0, 0), 0) + 1);
    check(loaded && SendMessageW(sci, SCI_GETLINECOUNT, 0, 0) == 300001 && ms < 10000 && paths_ok, "a 13 MB file loads");
    DeleteFileW(buf_cstr(&tmp));

    // A DPI change re-applies the margin widths.
    on_ui(ui_source_dpi, &q);
    say("source: margin widths (line numbers * 1000 + counts) at 144 dpi %d, at %d dpi %d", q.n[0], dpi, q.n[1]);
    check(q.n[0] > q.n[1] && q.n[1] > 0, "the margin widths follow the DPI");

    // Back to the real function for the tests that follow.
    r = (Q){ .list = 0 };
    r.name = STR(L"spin");
    applied = g_source_applied;
    select_row(0, (int)on_ui(ui_row_of, &r));
    wait_for(&g_source_applied, applied + 1, 5000);
}

void views_autotest(void)
{
    if (!g_auto_file.len) {
        say("no capture file; the view tests are skipped");
        return;
    }
    if (arena_init(&auto_arena, AUTO_ARENA_BYTES) != OK) {
        check(false, "the view tests' string arena could not be reserved");
        return;
    }
    Q q = { 0 };
    BUF(text, 600);
    say("view tests");
    layout_reset();
    SendMessageW(g_main, WM_APP_RELAYOUT, 0, 0);
    sync_ui();
    show_page(PAGE_FUNCTIONS);
    HWND flist = list_of(0);
    HWND fedit = views_control(VC_FILTER);

    // The function list's rows and values against the core, `spin` in particular.
    q.col = 1;
    q.asc = false;
    on_ui(ui_funcs_match, &q);
    say("function list: %d rows, %d value mismatches, total %.2f", q.n[0], q.bad, q.total);
    check(q.n[0] > 3 && q.bad == 0, "the function list's rows and values match the core (default sort, exclusive descending)");
    int all = q.n[0];
    double total = q.total;
    q.name = STR(L"spin");
    check(on_ui(ui_find, &q) >= 0 && q.addr, "the capture has a function named spin");
    unsigned long long spin = q.addr;
    {
        BUF(sbuf, 64);
        Q r = { .list = 0 };
        r.name = STR(L"spin");
        int srow = (int)on_ui(ui_row_of, &r);
        cell(flist, srow, 1, &sbuf);
        say("spin is row %d, exclusive %.*ls (core: %.2fs)", srow, STR_ARG(buf_str(&sbuf)), q.total);
        buf_printf(&text, "%.2fs", q.total);
        check(srow >= 0 && str_eq(buf_str(&sbuf), buf_str(&text)), "spin's row shows the core's exclusive time");
    }
    source_autotest(spin);
    if (g_source_only)
        return;

    // Sorting by every column, both ways, from the header notification; the arrow follows.
    static const bool first_asc[9] = { 1, 0, 0, 0, 0, 1, 1, 1, 1 };
    int sort_bad = 0;
    for (int c = 0; c < 9; c++) {
        click_header(0, c);
        q.col = c;
        q.asc = first_asc[c];
        on_ui(ui_funcs_match, &q);
        sort_bad += q.bad;
        click_header(0, c);
        q.asc = !first_asc[c];
        on_ui(ui_funcs_match, &q);
        sort_bad += q.bad;
    }
    check(sort_bad == 0, "sorting by each of the 9 columns, both directions, matches the core and shows the arrow");
    click_header(0, 1);   // back to exclusive, descending
    q.col = 1;
    q.asc = false;
    on_ui(ui_funcs_match, &q);
    check(q.bad == 0, "clicking Exclusive again starts descending");

    // Focus spin by selecting its row; the other views follow, and Source comes to the front (as wx).
    SendMessageW(g_main, WM_APP_FOCUS, (WPARAM)list_of(0), 0);
    show_page(PAGE_LOG);
    Q r = { .list = 0 };
    r.name = STR(L"spin");
    select_row(0, (int)on_ui(ui_row_of, &r));
    bool source_front = false;
    for (int g = 0; g < ngroups; g++)
        source_front |= groups[g].page[groups[g].active] == PAGE_SOURCE;
    check(source_front, "selecting a function brings the Source page to the front");
    q.addr = spin;
    on_ui(ui_focus_match, &q);
    say("focus spin: callers %d, callees %d, frames %d, thread samples %d, source text \"%.*ls\"", q.n[1], q.n[2], q.n[3],
        q.n[5], STR_ARG(q.text));
    check(q.bad == 0, "selecting spin fills callers, callees, call stacks, thread samples, the Source text and the status bar");
    on_ui(ui_state, &q);
    check(q.row >= 0 && str_eq(q.name, STR(L"spin")), "spin stays selected in the function list");

    // The selection survives a re-sort.
    click_header(0, 0);
    on_ui(ui_state, &q);
    check(q.row >= 0 && str_eq(q.name, STR(L"spin")), "the selection survives a sort by Name");
    click_header(0, 1);
    click_header(0, 1);

    // Row colours: the focused frame is bold, a collapsed or empty row has its colour.
    Q d = { .list = 3, .row = 0 };
    int bold_rows = 0;
    for (int i = 0; i < q.n[3]; i++) {
        d.row = i;
        on_ui(ui_draw, &d);
        bold_rows += (d.n[0] & CDRF_NEWFONT) && !(d.n[1] & 1);   // a new font without a new colour
    }
    say("call stack frames: %d in bold, %d not", bold_rows, q.n[3] - bold_rows);
    check(bold_rows >= 1 && bold_rows < q.n[3], "the focused function's frame is drawn in bold in the call stack");

    // Callers: a double click focuses the caller (the function list follows).
    Q cl = { 0 };
    on_ui(ui_state, &cl);
    if (cl.n[1] > 0) {
        HWND callers = list_of(1);
        BUF(caller, 256);
        cell(callers, 0, 0, &caller);
        // Selecting a caller only moves the source position and the function list's selection ...
        show_page(PAGE_CALLERS);
        select_row(1, 0);
        on_ui(ui_state, &q);
        check(str_eq(q.name, buf_str(&caller)) && q.n[2] == cl.n[2],
              "selecting a caller selects that function in the list and leaves the other views");
        // As wx: a list keeps its own selection when it is filled again.
        click_header(1, 0);
        int crow = ListView_GetNextItem(callers, -1, LVNI_SELECTED);
        BUF(again, 256);
        if (crow >= 0)
            cell(callers, crow, 0, &again);
        check(crow >= 0 && str_eq(buf_str(&again), buf_str(&caller)), "the caller stays selected over a sort of Callers");
        click_header(1, 0);
        click_header(1, 1);
        // ... Enter (as a double click does: LVN_ITEMACTIVATE) focuses it.
        SendMessageW(g_main, WM_APP_FOCUS, (WPARAM)callers, 0);
        NMITEMACTIVATE act = { .hdr = { callers, (UINT_PTR)GetDlgCtrlID(callers), LVN_ITEMACTIVATE }, .iItem = 0 };
        SendMessageW(GetParent(callers), WM_NOTIFY, act.hdr.idFrom, (LPARAM)&act);
        sync_ui();
        Sleep(100);
        on_ui(ui_state, &q);
        say("callers row 0 is %.*ls; after Enter the function list shows %.*ls, %d callers, %d callees",
            STR_ARG(buf_str(&caller)), STR_ARG(q.name), q.n[1], q.n[2]);
        check(str_eq(q.name, buf_str(&caller)) && q.n[3] > 0, "Enter in Callers focuses the caller (all views follow)");
        show_page(PAGE_FUNCTIONS);
        Str first_caller = q.name;   // a copy in auto_arena (ui_state's)

        // Back and forward: the menu, Alt+Left, the mouse's extra buttons (WM_APPCOMMAND).
        check((GetMenuState(g_menu, IDM_BACK, MF_BYCOMMAND) & MF_GRAYED) == 0 &&
              (GetMenuState(g_menu, IDM_FORWARD, MF_BYCOMMAND) & MF_GRAYED) != 0,
              "Back is enabled and Forward is not after two focuses");
        PostMessageW(g_main, WM_COMMAND, IDM_BACK, 0);
        sync_ui();
        on_ui(ui_state, &q);
        check(str_eq(q.name, STR(L"spin")) && (GetMenuState(g_menu, IDM_FORWARD, MF_BYCOMMAND) & MF_GRAYED) == 0,
              "Back (menu) returns to spin and enables Forward");
        // Accelerators read the real Alt key state, so only the table is checked; the command is the menu's.
        ACCEL acc[64];
        int nacc = CopyAcceleratorTableW(g_accel, acc, COUNTOF(acc)), alt_left = 0, alt_right = 0;
        for (int i = 0; i < nacc; i++) {
            alt_left |= acc[i].key == VK_LEFT && (acc[i].fVirt & FALT) && acc[i].cmd == IDM_BACK;
            alt_right |= acc[i].key == VK_RIGHT && (acc[i].fVirt & FALT) && acc[i].cmd == IDM_FORWARD;
        }
        check(alt_left && alt_right, "Alt+Left and Alt+Right are the Back and Forward accelerators");
        PostMessageW(g_main, WM_COMMAND, IDM_FORWARD, 0);
        sync_ui();
        on_ui(ui_state, &q);
        check(str_eq(q.name, first_caller), "Forward (menu) goes to the caller");
        PostMessageW(g_main, WM_COMMAND, IDM_BACK, 0);
        sync_ui();
        on_ui(ui_state, &q);
        check(str_eq(q.name, STR(L"spin")), "Back (menu) goes back to spin again");
        SendMessageW(g_main, WM_APPCOMMAND, 0, MAKELPARAM(0, APPCOMMAND_BROWSER_FORWARD));
        sync_ui();
        on_ui(ui_state, &q);
        check(str_eq(q.name, first_caller), "the mouse's Forward button (WM_APPCOMMAND) goes forward");
        SendMessageW(g_main, WM_APPCOMMAND, 0, MAKELPARAM(0, APPCOMMAND_BROWSER_BACKWARD));
        sync_ui();
        on_ui(ui_state, &q);
        check(str_eq(q.name, STR(L"spin")), "the mouse's Back button goes back");
    } else {
        say("spin has no callers in this capture; the Callers double click and history checks are skipped");
    }

    // Call stack buttons.
    HWND prev = views_control(VC_STACK_PREV), next = views_control(VC_STACK_NEXT);
    check(!IsWindowEnabled(prev), "Previous is disabled on the first call stack");
    if (IsWindowEnabled(next)) {
        click(next);
        text_of(views_control(VC_STACK_LABEL), &text);
        check(str_starts(buf_str(&text), STR(L"Call stack 2 of ")) && IsWindowEnabled(prev),
              "Next shows call stack 2 and enables Previous");
        click(prev);
        text_of(views_control(VC_STACK_LABEL), &text);
        check(str_starts(buf_str(&text), STR(L"Call stack 1 of ")), "Previous goes back to call stack 1");
    } else {
        say("spin has one call stack only; Next/Previous are not exercised");
    }

    // The name filter narrows the list; clearing it restores.
    SendMessageW(g_main, WM_APP_FOCUS, (WPARAM)fedit, 0);
    SendMessageW(fedit, WM_SETTEXT, 0, (LPARAM)L"spin");
    Sleep(500);
    sync_ui();
    q.name = STR(L"spin");
    on_ui(ui_funcs_count, &q);
    say("name filter \"spin\": list %d rows (core %d, %d without the text), unfiltered %d", q.n[1], q.n[0], q.bad, all);
    check(q.n[1] == q.n[0] && q.n[0] > 0 && q.n[0] < all && q.bad == 0,
          "the name filter narrows the function list to the names containing the text");
    SendMessageW(fedit, WM_SETTEXT, 0, (LPARAM)L"");
    Sleep(500);
    sync_ui();
    on_ui(ui_funcs_count, &q);
    check(q.n[1] == all, "clearing the name filter restores the list");

    // Set root: the totals change; Reset Profile Root restores them.
    on_ui(ui_state, &q);
    check((GetMenuState(g_menu, IDM_SETROOT, MF_BYCOMMAND) & MF_GRAYED) == 0 &&
          (GetMenuState(g_menu, IDM_RESETROOT, MF_BYCOMMAND) & MF_GRAYED) != 0,
          "Set Root is enabled and Reset Root is not before a root is set");
    Q mains = { 0 };
    mains.name = STR(L"spin");
    select_row(0, (int)on_ui(ui_row_of, &(Q){ .list = 0, .name = STR(L"spin") }));
    context_menu(0, IDM_CTX_SET_ROOT);
    on_ui(ui_state, &mains);
    say("set root to spin: total %.2f -> %.2f, root set %d", total, mains.total, mains.bad);
    check(mains.bad && mains.total > 0 && mains.total < total, "Set root (context menu) changes the totals");
    check((GetMenuState(g_menu, IDM_RESETROOT, MF_BYCOMMAND) & MF_GRAYED) == 0, "Reset Profile Root is enabled with a root");
    PostMessageW(g_main, WM_COMMAND, IDM_RESETROOT, 0);
    sync_ui();
    on_ui(ui_state, &q);
    check(!q.bad && q.total == total && q.n[0] == all, "Reset Profile Root restores the totals and the list");
    PostMessageW(g_main, WM_COMMAND, IDM_SETROOT, 0);   // the menu item sets the root to the focused function
    sync_ui();
    on_ui(ui_state, &q);
    check(q.bad && q.total < total, "View > Set Profile Root sets the root to the focused function");
    PostMessageW(g_main, WM_COMMAND, IDM_RESETROOT, 0);
    sync_ui();

    // Thread selection changes the totals.
    Q tp = { 0 };
    on_ui(ui_thread_pick, &tp);
    if (tp.n[0] > 1 && tp.row >= 0) {
        show_page(PAGE_THREADS);
        select_row(4, tp.row);
        Sleep(400);
        sync_ui();
        on_ui(ui_state, &q);
        say("thread row %d selected: total %.2f -> %.2f, %d thread(s) selected in the core", tp.row, total, q.total, q.col);
        check(q.col == 1 && q.total > 0 && q.total < total, "selecting a thread in the thread filter changes the totals");
        // Collapse a function with a root, a thread selection and history in place: all survive the reload.
        show_page(PAGE_FUNCTIONS);
        r.name = STR(L"spin");
        select_row(0, (int)on_ui(ui_row_of, &r));
        context_menu(0, IDM_CTX_SET_ROOT);
        on_ui(ui_state, &mains);
        int done = g_jobs_done;
        g_job_delay_ms = 120;
        g_job_progress = 0;
        context_menu(0, IDM_CTX_COLLAPSE_FUNC);
        for (int i = 0; i < 500 && !g_job_active; i++)
            Sleep(10);
        int answered = 0, polls = 0;
        while (g_job_active && polls < 400) {
            DWORD_PTR rr;
            polls++;
            answered += SendMessageTimeoutW(g_main, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 500, &rr) != 0;
            Sleep(10);
        }
        wait_for(&g_jobs_done, done + 1, 30000);
        g_job_delay_ms = 0;
        sync_ui();
        on_ui(ui_state, &q);
        say("collapse reload: result %d, %d ticks, %d probes answered of %d; root %d, total %.2f (was %.2f), "
            "threads selected %d, %d rows",
            g_job_result, g_job_ticks, answered, polls, q.bad, q.total, mains.total, q.col, q.n[0]);
        check(g_job_result == SLEEPY_OK && g_job_ticks >= 2 && answered == polls && polls > 0,
              "the UI kept dispatching during the collapse reload");
        check(q.bad && q.col == 1 && q.n[0] > 0, "collapsing a function keeps the root and the thread selection");
        check(str_eq(q.name, STR(L"spin")), "the focused function is still selected after the reload");
        check((GetMenuState(g_menu, IDM_BACK, MF_BYCOMMAND) & MF_GRAYED) == 0 ||
              (GetMenuState(g_menu, IDM_FORWARD, MF_BYCOMMAND) & MF_GRAYED) == 0, "the history survives the reload");
        // Collapsed rows have their colour; put the setting back.
        on_ui(ui_funcs_count, &q);
        done = g_jobs_done;
        context_menu(0, IDM_CTX_COLLAPSE_FUNC);
        wait_for(&g_jobs_done, done + 1, 30000);
        sync_ui();
        PostMessageW(g_main, WM_COMMAND, IDM_RESETROOT, 0);
        sync_ui();
        show_page(PAGE_THREADS);
        select_row(4, tp.row);   // toggling the only selected row off is a click; select it, then clear below
        ListView_SetItemState(list_of(4), -1, 0, LVIS_SELECTED);
        Sleep(400);
        sync_ui();
        on_ui(ui_state, &q);
        check(q.col == 0 && q.total == total, "deselecting the thread restores the totals");
        show_page(PAGE_FUNCTIONS);
    } else {
        say("the capture has fewer than 2 threads with samples; the thread and reload checks are skipped");
    }

    // The context menu: its commands, with the real menu for Copy.
    r.name = STR(L"spin");
    select_row(0, (int)on_ui(ui_row_of, &r));
    SendMessageW(g_main, WM_APP_FOCUS, (WPARAM)flist, 0);
    context_menu(0, 0);   // tracked for real
    Sleep(300);
    int opened = in_menu_mode();
    shot(g_main, STR(L"shot-context-menu"), 1);
    PostMessageW(g_main, WM_CHAR, 'c', 0);   // &Copy
    for (int i = 0; i < 100 && in_menu_mode(); i++)
        Sleep(20);
    sync_ui();
    on_ui(ui_clipboard, &q);
    say("context menu opened %d; clipboard: \"%.*ls\"", opened, q.text.len < 60 ? q.text.len : 60, q.text.chars);
    check(opened && str_starts(q.text, STR(L"spin\t")), "the context menu opens on the focused row and Copy puts the row on the clipboard");
    check(g_menu_last == IDM_CTX_COPY, "the Copy command ran");

    // The same menu from the keyboard (the context-menu key), closed with Escape.
    SendMessageW(g_main, WM_APP_FOCUS, (WPARAM)flist, 0);
    // (Posted VK_APPS key messages do not make the list send WM_CONTEXTMENU, so the message itself is posted.)
    PostMessageW(GetParent(flist), WM_CONTEXTMENU, (WPARAM)flist, (LPARAM)-1);
    Sleep(300);
    int by_key = in_menu_mode();
    GUITHREADINFO ki = { .cbSize = sizeof ki };
    GetGUIThreadInfo(ui_thread, &ki);
    say("context-menu key: menu mode %d, focus is the list %d", by_key, ki.hwndFocus == flist);
    menu_key(VK_ESCAPE);
    for (int i = 0; i < 50 && in_menu_mode(); i++)
        Sleep(20);
    check(by_key && !in_menu_mode(), "the context-menu key opens the function menu and Escape closes it");

    // Filter items fill the filter boxes, as typing would.
    HWND medit = views_control(VC_FILTER_MODULE), sedit = views_control(VC_FILTER_FILE);
    context_menu(0, IDM_CTX_FILTER_MODULE);
    on_ui(ui_state, &q);
    text_of(medit, &text);
    say("module filter: %d rows, box \"%.*ls\"", q.n[0], STR_ARG(buf_str(&text)));
    check(q.n[0] > 0 && q.n[0] <= all && str_find_nocase(buf_str(&text), STR(L"spinsleep")) >= 0,
          "Filter modules to the function's module fills the module box");
    context_menu(0, IDM_CTX_FILTER_SOURCE);
    text_of(sedit, &text);
    check(str_ends(buf_str(&text), STR(L"spinsleep.cpp")), "Filter source files to the function's file fills the source box");
    context_menu(0, IDM_CTX_FILTER_FUNC);
    on_ui(ui_state, &q);
    text_of(fedit, &text);
    check(str_eq(buf_str(&text), STR(L"spin")) && q.n[0] >= 1, "Filter functions to spin fills the name box and narrows the list");
    PostMessageW(g_main, WM_COMMAND, IDM_RESETFILTERS, 0);
    sync_ui();
    on_ui(ui_state, &q);
    BUF(mtext, 64);
    BUF(stext, 64);
    text_of(fedit, &text);
    text_of(medit, &mtext);
    text_of(sedit, &stext);
    check(q.n[0] == all && text.len == 0 && mtext.len == 0 && stext.len == 0, "Reset Filters clears the three filters");

    // Typing in the module box filters too.
    SendMessageW(medit, WM_SETTEXT, 0, (LPARAM)L"no such module");
    Sleep(500);
    sync_ui();
    on_ui(ui_state, &q);
    check(q.n[0] == 0, "a module no function is in leaves the list empty (%d rows)", q.n[0]);
    SendMessageW(medit, WM_SETTEXT, 0, (LPARAM)L"");
    Sleep(500);
    sync_ui();
    on_ui(ui_state, &q);
    check(q.n[0] == all, "clearing the module box restores the list");

    // Suggestions, read from this thread as the shell's worker reads them: the names and their parts.
    const struct { int box; Str want; } wants[] = {
        { VC_FILTER, STR_INIT(L"spin") }, { VC_FILTER_MODULE, STR_INIT(L"spinsleep") },
        { VC_FILTER_FILE, STR_INIT(L"spinsleep.cpp") },
    };
    for (int w = 0; w < COUNTOF(wants); w++) {
        IEnumString *es = &views_completion(wants[w].box)->iface;
        es->lpVtbl->Reset(es);
        int n = 0, found = 0;
        LPOLESTR got[64];
        ULONG fetched;
        while (SUCCEEDED(es->lpVtbl->Next(es, COUNTOF(got), got, &fetched)) && fetched) {
            for (ULONG k = 0; k < fetched; k++) {
                Str s = str_from_win32(got[k], 4096);
                found |= wants[w].box == VC_FILTER_MODULE ? str_find_nocase(s, wants[w].want) >= 0 : str_eq(s, wants[w].want);
                CoTaskMemFree(got[k]);
            }
            n += (int)fetched;
        }
        say("filter box %d: %d suggestions", w, n);
        check(found, "the filter box suggests \"%.*ls\"", STR_ARG(wants[w].want));
    }
    // Typing shows the list.
    SendMessageW(g_main, WM_APP_FOCUS, (WPARAM)medit, 0);
    PostMessageW(medit, WM_CHAR, L's', 1);
    bool dropped = false;
    for (int i = 0; i < 200 && !dropped; i++, Sleep(10))
        dropped = SendMessageW(g_main, WM_APP_CALL, (WPARAM)views_completion(VC_FILTER_MODULE),
                               (LPARAM)(void *)ui_dropped) != 0;
    Sleep(200);
    shot(g_main, STR(L"shot-suggest"), 1);
    check(dropped, "typing in the module box shows the suggestions");
    PostMessageW(medit, WM_KEYDOWN, VK_ESCAPE, 0);
    SendMessageW(medit, WM_SETTEXT, 0, (LPARAM)L"");
    Sleep(500);
    sync_ui();

    // Highlight paints the row; Unhighlight puts it back.
    r.name = STR(L"spin");
    int hrow = (int)on_ui(ui_row_of, &r);
    int other_row = hrow == 0 ? 1 : 0;
    select_row(0, hrow);
    context_menu(0, IDM_CTX_HIGHLIGHT);
    select_row(0, other_row);
    ListView_EnsureVisible(flist, hrow, FALSE);   // the other row's selection may have scrolled it away
    Sleep(150);
    RECT ir;
    shot(g_main, STR(L"shot-highlight"), 0);
    ListView_GetItemRect(flist, hrow, &ir, LVIR_BOUNDS);
    COLORREF px = pixel_of(flist, S(300), (ir.top + ir.bottom) / 2);
    COLORREF want = g_dark ? CLR_HIGHLIGHT_DARK : CLR_HIGHLIGHT_LIGHT;
    say("highlighted row %d at y %ld..%ld, pixel %06lX, wanted %06lX", hrow, ir.top, ir.bottom, px, want);
    check(px == want, "Highlight paints the function's row");
    d = (Q){ .list = 0, .row = hrow };
    on_ui(ui_draw, &d);
    check((d.n[1] & 2) != 0, "the row's custom draw sets the highlight colour");
    select_row(0, hrow);
    context_menu(0, IDM_CTX_UNHIGHLIGHT);
    select_row(0, other_row);
    ListView_EnsureVisible(flist, hrow, FALSE);
    Sleep(150);
    ListView_GetItemRect(flist, hrow, &ir, LVIR_BOUNDS);
    px = pixel_of(flist, S(300), (ir.top + ir.bottom) / 2);
    check(px != want, "Unhighlight removes it");

    // Rows without samples are dimmed; collapsed functions get their colour (the line is in the callees or the list).
    show_page(PAGE_FUNCTIONS);
    int dim = 0;
    for (int i = 0; i < all; i++) {
        d = (Q){ .list = 0, .row = i };
        on_ui(ui_draw, &d);
        dim += d.n[2] == (int)(g_dark ? CLR_DIMMED_DARK : CLR_DIMMED_LIGHT);
    }
    say("%d dimmed rows of %d", dim, all);

    // Keyboard: Tab moves between the filter box and the list.
    SendMessageW(g_main, WM_APP_FOCUS, (WPARAM)flist, 0);
    post_key(VK_TAB, 0);
    GUITHREADINFO gi = { .cbSize = sizeof gi };
    GetGUIThreadInfo(ui_thread, &gi);
    check(gi.hwndFocus == fedit, "Tab in the function list moves to the filter box");

    // Column widths and order are kept, as wx's lists keep them: a resize (the header's notification)
    // and a move (its end of drag) rewrite the list's saved text.
    HWND fl = list_of(0), fh = ListView_GetHeader(fl);
    int w0 = ListView_GetColumnWidth(fl, 0);
    ListView_SetColumnWidth(fl, 0, S(200));
    sync_ui();
    Str kept = buf_str(&g_settings.columns[COLS_FUNCTIONS]);
    check(str_starts(kept, STR(L"200,")), "a column's new width is kept (%.*ls)", STR_ARG(kept));
    int order[9] = { 1, 0, 2, 3, 4, 5, 6, 7, 8 };
    ListView_SetColumnOrderArray(fl, 9, order);
    NMHEADERW nh = { .hdr = { fh, (UINT_PTR)GetDlgCtrlID(fh), HDN_ENDDRAG }, .iItem = 1 };
    SendMessageW(GetParent(fl), WM_NOTIFY, nh.hdr.idFrom, (LPARAM)&nh);
    sync_ui();
    kept = buf_str(&g_settings.columns[COLS_FUNCTIONS]);
    check(str_find(kept, STR(L";1,0,2,3,4,5,6,7,8")) >= 0, "a column's new place is kept (%.*ls)", STR_ARG(kept));
    order[0] = 0;
    order[1] = 1;
    ListView_SetColumnOrderArray(fl, 9, order);
    ListView_SetColumnWidth(fl, 0, w0);
    SendMessageW(GetParent(fl), WM_NOTIFY, nh.hdr.idFrom, (LPARAM)&nh);
    sync_ui();

    // The Log page, as wx's: Clear Log in its context menu; dbghelp's backspaces become a new line, then dots.
    HWND logw = pages[PAGE_LOG].hwnd;
    g_ctx_inject = IDM_LOG_CLEAR;
    SendMessageW(logw, WM_CONTEXTMENU, (WPARAM)logw, (LPARAM)-1);
    check(GetWindowTextLengthW(logw) == 0, "Clear Log empties the Log page");
    log_from_core(NULL, SLEEPY_LOG_INFO, (SleepyStr){ 7, L"a\bb\bc\n" });
    log_from_core(NULL, SLEEPY_LOG_INFO, (SleepyStr){ 2, L"d\n" });
    sync_ui();
    BUF(logtext, 64);
    text_of(logw, &logtext);
    check(str_eq(buf_str(&logtext), STR(L"a\r\nb.c\r\nd\r\n")), "dbghelp's backspaces show as wx shows them");

    // The populated window in this mode.
    r.name = STR(L"spin");
    select_row(0, (int)on_ui(ui_row_of, &r));
    show_page(PAGE_FUNCTIONS);
    Sleep(200);
    shot(g_main, STR(L"main-functions"), 0);
    show_page(PAGE_CALLERS);
    shot(g_main, STR(L"main-callers"), 0);
    show_page(PAGE_CALLSTACKS);
    shot(g_main, STR(L"main-callstacks"), 0);
    show_page(PAGE_THREADS);
    shot(g_main, STR(L"main-threads"), 0);
    show_page(PAGE_FUNCTIONS);

    accessible_test();
    a11y_check(g_main, "main window");
}
