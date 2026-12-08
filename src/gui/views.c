// The main views over the open capture, as the wx window has them. Each page with controls is a
// pane (ui.h) whose fiber declares it; the lists are owner-data and read the core's answers,
// which stay cached here until a change of the view state asks again (refresh).
#include "views.h"
#include "menu.h"
#include "statusbar.h"
#include "open.h"
#include "logview.h"
#include "filedlg.h"
#include "source.h"
#include "complete.h"
#include "layout.h"
#include "settings.h"

enum { NVIEWS = VC_SAMPLES + 1, R_ALL = (1 << NVIEWS) - 1 };
#define R(v) (1u << (v))
enum { HISTORY_MAX = 256, FILTER_DELAY_MS = 200, NAME_CAP = 1024, FILTER_CAP = 1024 };
enum { F_NAME, F_EXCL, F_INCL, F_EXCL_PCT, F_INCL_PCT, F_MODULE, F_FILE, F_LINE, F_ADDR, F_TID };
enum { NOSORT = -1 };
enum { P_FUNCS, P_CALLERS, P_CALLEES, P_SAMPLES, P_STACK, P_FILTERS, NPANES };
enum { AVG_CALLERS, AVG_CALLEES, AVG_SAMPLES, AVG_NPAGES };
enum { STATE_ARENA = 4 << 20, SCRATCH_ARENA = 16 << 20, ORDER_ARENA = 4 << 20 };

// ---- Lists -------------------------------------------------------------------------------------

// What a column shows and how it sorts: a SleepySort in the function lists; in the thread lists
// they sort here by the field. asc_first: the direction a click on another column starts with.
typedef struct { int field; int sort; bool asc_first; } Field;

static const UiColumn ui_funcs[] = {
    { STR_INIT(L"Name"), 360, false }, { STR_INIT(L"Exclusive"), 80, true }, { STR_INIT(L"Inclusive"), 80, true },
    { STR_INIT(L"% Exclusive"), 90, true }, { STR_INIT(L"% Inclusive"), 90, true }, { STR_INIT(L"Module"), 110, false },
    { STR_INIT(L"Source File"), 270, false }, { STR_INIT(L"Source Line"), 90, true }, { STR_INIT(L"Address"), 110, false },
};
static const Field fields_funcs[] = {
    { F_NAME, SLEEPY_SORT_NAME, true }, { F_EXCL, SLEEPY_SORT_EXCLUSIVE, false }, { F_INCL, SLEEPY_SORT_INCLUSIVE, false },
    { F_EXCL_PCT, SLEEPY_SORT_EXCLUSIVE, false }, { F_INCL_PCT, SLEEPY_SORT_INCLUSIVE, false },
    { F_MODULE, SLEEPY_SORT_MODULE, true }, { F_FILE, SLEEPY_SORT_SOURCE_FILE, true },
    { F_LINE, SLEEPY_SORT_SOURCE_LINE, true }, { F_ADDR, SLEEPY_SORT_ADDRESS, true },
};
static const UiColumn ui_calls[] = {
    { STR_INIT(L"Name"), 260, false }, { STR_INIT(L"Samples"), 80, true }, { STR_INIT(L"% Calls"), 80, true },
    { STR_INIT(L"Module"), 110, false }, { STR_INIT(L"Source File"), 270, false }, { STR_INIT(L"Source Line"), 90, true },
    { STR_INIT(L"Address"), 110, false },
};
static const Field fields_calls[] = {
    { F_NAME, SLEEPY_SORT_NAME, true }, { F_EXCL, SLEEPY_SORT_EXCLUSIVE, false }, { F_EXCL_PCT, SLEEPY_SORT_EXCLUSIVE, false },
    { F_MODULE, SLEEPY_SORT_MODULE, true }, { F_FILE, SLEEPY_SORT_SOURCE_FILE, true },
    { F_LINE, SLEEPY_SORT_SOURCE_LINE, true }, { F_ADDR, SLEEPY_SORT_ADDRESS, true },
};
static const UiColumn ui_stack[] = {
    { STR_INIT(L"Name"), 260, false }, { STR_INIT(L"Module"), 110, false }, { STR_INIT(L"Source File"), 270, false },
    { STR_INIT(L"Source Line"), 90, true }, { STR_INIT(L"Address"), 110, false },
};
static const Field fields_stack[] = {
    { F_NAME, NOSORT, true }, { F_MODULE, NOSORT, true }, { F_FILE, NOSORT, true }, { F_LINE, NOSORT, true },
    { F_ADDR, NOSORT, true },
};
static const UiColumn ui_tfilter[] = { { STR_INIT(L"TID"), 80, true }, { STR_INIT(L"Thread Name"), 240, false } };
static const Field fields_tfilter[] = { { F_TID, 0, true }, { F_NAME, 0, true } };
static const UiColumn ui_samples[] = {
    { STR_INIT(L"TID"), 80, true }, { STR_INIT(L"Thread Name"), 200, false }, { STR_INIT(L"Exclusive"), 80, true },
    { STR_INIT(L"Inclusive"), 80, true }, { STR_INIT(L"% Exclusive"), 90, true }, { STR_INIT(L"% Inclusive"), 90, true },
};
static const Field fields_samples[] = {
    { F_TID, 0, true }, { F_NAME, 0, true }, { F_EXCL, 0, true }, { F_INCL, 0, true }, { F_EXCL_PCT, 0, true },
    { F_INCL_PCT, 0, true },
};
static_assert(COUNTOF(ui_funcs) == COUNTOF(fields_funcs) && COUNTOF(ui_calls) == COUNTOF(fields_calls) &&
              COUNTOF(ui_stack) == COUNTOF(fields_stack) && COUNTOF(ui_tfilter) == COUNTOF(fields_tfilter) &&
              COUNTOF(ui_samples) == COUNTOF(fields_samples), "a Field per column");

typedef struct {
    Str name;                                   // for screen readers
    int ncols;
    const UiColumn *columns COUNTED_BY(ncols);
    const Field *fields COUNTED_BY(ncols);
    int pane;
    int kept;                                   // its column widths and order: g_settings.columns[kept]
    int sort_col;                               // -1: unsorted
    bool asc;
    unsigned version;                           // bumped when the rows or the selection below change
    int select;                                 // the selected row, as the views know it; -1 for none
    int reveal;                                 // the thread filter: the focused thread's row, once
    bool has_sel;                               // a function list: its selected function, kept over a refresh
    unsigned long long sel_fn;
} List;

#define LIST(title, cols, fields, pane, kept, sort, asc) \
    { STR_INIT(title), COUNTOF(cols), cols, fields, pane, kept, sort, asc, 0, -1, -1 }

static List lists[NVIEWS] = {
    [VC_FUNCS] = LIST(L"Functions", ui_funcs, fields_funcs, P_FUNCS, COLS_FUNCTIONS, 1, false),
    [VC_CALLERS] = LIST(L"Callers", ui_calls, fields_calls, P_CALLERS, COLS_CALLERS, 1, false),
    [VC_CALLEES] = LIST(L"Callees", ui_calls, fields_calls, P_CALLEES, COLS_CALLEES, 1, false),
    [VC_STACK] = LIST(L"Call stack frames", ui_stack, fields_stack, P_STACK, COLS_STACK, -1, false),
    [VC_TFILTER] = LIST(L"Thread filter", ui_tfilter, fields_tfilter, P_FILTERS, COLS_TFILTER, 0, true),
    [VC_SAMPLES] = LIST(L"Thread samples of the focused function", ui_samples, fields_samples, P_SAMPLES, COLS_SAMPLES, 2, false),
};

// The Averages page's, as wx's: stacked, each its own pane.
static Page avg_pages[AVG_NPAGES] = {
    { STR_INIT(L"Called From"), NULL, PK_PANE }, { STR_INIT(L"Child Calls"), NULL, PK_PANE },
    { STR_INIT(L"Per Thread Samples"), NULL, PK_PANE },
};
static const DockSpec *const averages_layout =
    STACKED(0.33f, TABS(AVG_CALLERS), STACKED(0.50f, TABS(AVG_CALLEES), TABS(AVG_SAMPLES)));
Dock *g_averages;

static Page *const pane_page[NPANES] = { &pages[PAGE_FUNCTIONS], &avg_pages[AVG_CALLERS], &avg_pages[AVG_CALLEES],
                                         &avg_pages[AVG_SAMPLES], &pages[PAGE_CALLSTACKS], &pages[PAGE_FILTERS] };
static UiPane *panes[NPANES];

static const struct { int pane; Str name; } controls[VC_COUNT] = {
    [VC_FUNCS] = { P_FUNCS, STR_INIT(L"functions") }, [VC_CALLERS] = { P_CALLERS, STR_INIT(L"callers") },
    [VC_CALLEES] = { P_CALLEES, STR_INIT(L"callees") }, [VC_STACK] = { P_STACK, STR_INIT(L"frames") },
    [VC_TFILTER] = { P_FILTERS, STR_INIT(L"thread filter") }, [VC_SAMPLES] = { P_SAMPLES, STR_INIT(L"thread samples") },
    [VC_FILTER] = { P_FILTERS, STR_INIT(L"filter") }, [VC_FILTER_MODULE] = { P_FILTERS, STR_INIT(L"module filter") },
    [VC_FILTER_FILE] = { P_FILTERS, STR_INIT(L"source filter") },
    [VC_STACK_PREV] = { P_STACK, STR_INIT(L"previous") }, [VC_STACK_NEXT] = { P_STACK, STR_INIT(L"next") },
    [VC_STACK_CSV] = { P_STACK, STR_INIT(L"export csv") }, [VC_STACK_LABEL] = { P_STACK, STR_INIT(L"stack label") },
};
static UiId ids[VC_COUNT];
static UiId id_filter_label, id_module_label, id_file_label, id_filter_timer, id_tfilter_label;

// ---- State -------------------------------------------------------------------------------------

// The core's answers for the view state; asked again on every change of it.
static struct {
    SleepyFunctions funcs, callers, callees;
    SleepyCallstacks stacks;
    SleepyThreads threads;
    SleepyThreadSamples samples;
    ARRAY(int) order[2];        // the thread lists: row -> index in threads / samples, in display order
    Arena order_arena[2];       // reset when that list is asked again
    Arena scratch;              // temporaries of one call that never waits
    int stack;                  // the call stack the Call Stacks page shows
    bool detached;              // a job owns the capture: the lists show nothing
} res;

// What the user did with the capture; reset when another one opens.
static struct {
    Arena arena;                         // the history and the highlights
    bool has_focus, has_src, has_tid;
    unsigned long long focus_addr;       // the function the views show, as inspected
    unsigned long long focus_fn;         // its function address
    unsigned long long src_addr;         // the source position
    unsigned focus_tid;                  // the thread focused in the thread filter
    DEQUE(unsigned long long) history;   // the newest HISTORY_MAX inspected addresses
    int hpos;                            // the history entry shown
    Table highlighted;                   // a set of function addresses
} st;

// The filters, each bound to its edit: the function name, module and source file contain them.
static BUF(filter_name, FILTER_CAP);
static BUF(filter_module, FILTER_CAP);
static BUF(filter_file, FILTER_CAP);
// Their suggestions: the capture's names, as wx's.
static Completion completions[3] = { COMPLETION_INIT, COMPLETION_INIT, COMPLETION_INIT };

volatile int g_ctx_inject;
BUF(g_job_name, 512);
volatile int g_job_flag;

static bool busy(void)
{
    return !g_capture || g_job_active || res.detached;
}

// ---- Rows --------------------------------------------------------------------------------------

typedef struct {
    Str name, module, file;
    unsigned line, tid;
    unsigned long long addr, fn;
    double excl, incl, excl_pct, incl_pct;
    bool collapsed, has_fn;
} Row;

static int row_count(int v)
{
    switch (v) {
    case VC_FUNCS: return res.funcs.count;
    case VC_CALLERS: return res.callers.count;
    case VC_CALLEES: return res.callees.count;
    case VC_STACK: return res.stack < res.stacks.count ? res.stacks.items[res.stack].frame_count : 0;
    case VC_TFILTER: return res.order[0].count;
    default: return res.order[1].count;
    }
}

static void row_of(int v, int row, Row *r)
{
    *r = (Row){ 0 };
    if (row < 0 || row >= row_count(v))
        return;
    if (v <= VC_CALLEES) {
        const SleepyFunction *f = v == VC_FUNCS ? &res.funcs.items[row]
                                : v == VC_CALLERS ? &res.callers.items[row] : &res.callees.items[row];
        *r = (Row){ .name = f->name, .module = f->module, .file = f->source_file, .line = f->source_line,
                    .addr = f->address, .fn = f->function_address, .excl = f->exclusive, .incl = f->inclusive,
                    .excl_pct = f->exclusive_pct, .incl_pct = f->inclusive_pct, .collapsed = f->collapsed,
                    .has_fn = true };
    } else if (v == VC_STACK) {
        const SleepyFrame *f = &res.stacks.items[res.stack].frames[row];
        *r = (Row){ .name = f->name, .module = f->module, .file = f->source_file, .line = f->source_line,
                    .addr = f->address, .fn = f->function_address, .collapsed = f->collapsed, .has_fn = true };
    } else if (v == VC_TFILTER) {
        const SleepyThreadRow *t = &res.threads.items[res.order[0].items[row]];
        *r = (Row){ .name = t->name, .tid = t->tid };
    } else {
        const SleepyThreadSample *s = &res.samples.items[res.order[1].items[row]];
        *r = (Row){ .name = s->name, .tid = s->tid, .excl = s->exclusive, .incl = s->inclusive,
                    .excl_pct = s->exclusive_pct, .incl_pct = s->inclusive_pct };
    }
}

// Puts the cell's text into out; cut at its capacity.
static void cell_text(int v, int row, int col, Buf *out)
{
    Row r;
    if (col < 0 || col >= lists[v].ncols)
        return;
    row_of(v, row, &r);
    switch (lists[v].fields[col].field) {
    case F_NAME: buf_put(out, r.name); break;
    case F_MODULE: buf_put(out, r.module); break;
    case F_FILE: buf_put(out, r.file); break;
    case F_EXCL: buf_printf(out, "%.2fs", r.excl); break;
    case F_INCL: buf_printf(out, "%.2fs", r.incl); break;
    case F_EXCL_PCT: buf_printf(out, "%.2f%%", r.excl_pct); break;
    case F_INCL_PCT: buf_printf(out, "%.2f%%", r.incl_pct); break;
    case F_LINE: buf_printf(out, "%u", r.line); break;
    case F_ADDR: buf_printf(out, "%#llx", r.addr); break;
    case F_TID: buf_printf(out, "%u", r.tid); break;
    }
}

// The list callbacks; ctx is the List.
static void cell(void *ctx, int row, int col, Buf *out)
{
    cell_text((int)((List *)ctx - lists), row, col, out);
}

static void style(void *ctx, int row, UiRowStyle *out)
{
    int v = (int)((List *)ctx - lists);
    Row r;
    row_of(v, row, &r);
    if (r.collapsed || (v == VC_TFILTER && st.has_tid && r.tid == st.focus_tid))
        out->tone = UI_TONE_ACCENT;
    else if (v <= VC_CALLEES && r.incl == 0 && r.excl == 0)
        out->tone = UI_TONE_DIM;
    out->highlight = r.has_fn && table_has(&st.highlighted, KEY_U(r.fn));
    out->bold = v == VC_STACK && r.has_fn && st.has_focus && r.fn == st.focus_fn;
}

static bool thread_selected(void *ctx, int row)
{
    (void)ctx;
    return row >= 0 && row < res.order[0].count && res.threads.items[res.order[0].items[row]].selected;
}

// The thread lists' order; ctx is the List. Exclusive and inclusive break ties with each other, as in wx.
static int compare_threads(void *ctx, int a, int b)
{
    const List *l = ctx;
    int field = l->fields[l->sort_col].field, c;
    if (l == &lists[VC_TFILTER]) {
        const SleepyThreadRow *x = &res.threads.items[a], *y = &res.threads.items[b];
        c = field == F_TID ? (x->tid > y->tid) - (x->tid < y->tid) : str_cmp_nocase(x->name, y->name);
    } else {
        const SleepyThreadSample *x = &res.samples.items[a], *y = &res.samples.items[b];
        if (field == F_TID) {
            c = (x->tid > y->tid) - (x->tid < y->tid);
        } else if (field == F_NAME) {
            c = str_cmp_nocase(x->name, y->name);
        } else {
            bool excl = field == F_EXCL || field == F_EXCL_PCT;
            double p = excl ? x->exclusive : x->inclusive, q = excl ? y->exclusive : y->inclusive;
            double p2 = excl ? x->inclusive : x->exclusive, q2 = excl ? y->inclusive : y->exclusive;
            c = p != q ? (p > q) - (p < q) : (p2 > q2) - (p2 < q2);
        }
    }
    return l->asc ? c : -c;
}

// The row of the function fn in a function list, -1 when it has none.
static int row_of_fn(int v, unsigned long long fn)
{
    for (int i = 0; i < row_count(v); i++) {
        Row r;
        row_of(v, i, &r);
        if (r.fn == fn)
            return i;
    }
    return -1;
}

// ---- Refreshing --------------------------------------------------------------------------------

// The lists show their rows and selection again.
static void show_lists(unsigned what)
{
    for (int v = 0; v < NVIEWS; v++)
        if (what & R(v)) {
            lists[v].version++;
            ui_redraw(panes[lists[v].pane]);
        }
}

// The source position: the Source page shows the function's file, and the status bar names it.
static void show_source(void)
{
    SleepyFunction f;
    if (busy() || !st.has_src || sleepy_capture_function(g_capture, st.src_addr, &f) != SLEEPY_OK) {
        st.has_src = false;
        source_reset();
        if (!busy())
            show_capture();
        return;
    }
    BUF(text, 1200);   // display text: cut when too long
    BUF(line, 32);
    source_show(&f);
    buf_printf(&text, "Source file: %.*ls", STR_ARG(f.source_file));
    buf_printf(&line, "Line %u", f.source_line);
    status_set(buf_str(&text));
    status_detail(buf_str(&line));
}

// Asks the core again for the views in 'what' (after a state change: all of them), and shows them.
static void refresh(unsigned what)
{
    SleepyCapture *c = g_capture;
    bool live = !busy();
    SleepyFunction f;
    if (live && st.has_focus && sleepy_capture_function(c, st.focus_addr, &f) == SLEEPY_OK)
        st.focus_fn = f.function_address;
    else
        st.has_focus = false;

    // The shown call stack stays when the new list has one with the same frames.
    ARENA_SCOPE(scope, &res.scratch);
    ARRAY(unsigned long long) keep;
    array_init(&keep, &res.scratch);
    if (live && (what & R(VC_STACK)) && res.stack < res.stacks.count) {
        const SleepyCallstack *s = &res.stacks.items[res.stack];
        if (array_reserve(&keep, s->frame_count) == OK)
            for (int i = 0; i < s->frame_count; i++)
                keep.items[keep.count++] = s->frames[i].address;
    }

    if (what & R(VC_FUNCS)) {
        const List *l = &lists[VC_FUNCS];
        res.funcs = (SleepyFunctions){ 0 };
        if (live && sleepy_capture_functions(c, (SleepySort)l->fields[l->sort_col].sort, l->asc, &res.funcs) != SLEEPY_OK)
            res.funcs = (SleepyFunctions){ 0 };
    }
    if (what & R(VC_CALLERS)) {
        const List *l = &lists[VC_CALLERS];
        res.callers = (SleepyFunctions){ 0 };
        if (live && st.has_focus && sleepy_capture_callers(c, st.focus_addr, (SleepySort)l->fields[l->sort_col].sort,
                                                           l->asc, &res.callers) != SLEEPY_OK)
            res.callers = (SleepyFunctions){ 0 };
    }
    if (what & R(VC_CALLEES)) {
        const List *l = &lists[VC_CALLEES];
        res.callees = (SleepyFunctions){ 0 };
        if (live && st.has_focus && sleepy_capture_callees(c, st.focus_addr, (SleepySort)l->fields[l->sort_col].sort,
                                                           l->asc, &res.callees) != SLEEPY_OK)
            res.callees = (SleepyFunctions){ 0 };
    }
    if (what & R(VC_STACK)) {
        res.stacks = (SleepyCallstacks){ 0 };
        if (live && st.has_focus && sleepy_capture_callstacks(c, st.focus_addr, &res.stacks) != SLEEPY_OK)
            res.stacks = (SleepyCallstacks){ 0 };
        res.stack = 0;
        for (int i = 0; keep.count && i < res.stacks.count; i++) {
            const SleepyCallstack *s = &res.stacks.items[i];
            bool same = s->frame_count == keep.count;
            for (int k = 0; same && k < keep.count; k++)
                same = s->frames[k].address == keep.items[k];
            if (same) {
                res.stack = i;
                break;
            }
        }
    }
    if (what & R(VC_TFILTER)) {
        res.threads = (SleepyThreads){ 0 };
        if (live && sleepy_capture_threads(c, &res.threads) != SLEEPY_OK)
            res.threads = (SleepyThreads){ 0 };
        bool found = false;   // the focused thread may be gone after a reload
        for (int i = 0; i < res.threads.count; i++)
            found |= res.threads.items[i].tid == st.focus_tid;
        if (live)
            st.has_tid &= found;
    }
    if (what & R(VC_SAMPLES)) {
        res.samples = (SleepyThreadSamples){ 0 };
        if (live && st.has_focus && sleepy_capture_function_threads(c, st.focus_addr, &res.samples) != SLEEPY_OK)
            res.samples = (SleepyThreadSamples){ 0 };
    }
    for (int v = VC_TFILTER; v <= VC_SAMPLES; v++) {
        if (!(what & R(v)))
            continue;
        int i = v - VC_TFILTER, n = v == VC_TFILTER ? res.threads.count : res.samples.count;
        arena_reset(&res.order_arena[i], 0);
        array_init(&res.order[i], &res.order_arena[i]);
        if (array_reserve(&res.order[i], n) != OK) {
            log_line(STR(L"too many threads to show"));
            continue;   // the list shows no rows
        }
        for (int k = 0; k < n; k++)
            res.order[i].items[k] = k;
        res.order[i].count = n;
        if (sort_ints(res.order[i].items, n, compare_threads, &lists[v], &res.order_arena[i]) != OK)
            log_line(STR(L"the thread list could not be sorted"));
    }
    if (!st.has_focus)
        st.has_src = false;
    else if (st.has_src && live && sleepy_capture_function(c, st.src_addr, &f) != SLEEPY_OK)
        st.src_addr = st.focus_addr;

    for (int v = VC_FUNCS; v <= VC_CALLEES; v++)
        if (what & R(v))
            lists[v].select = st.has_focus && lists[v].has_sel ? row_of_fn(v, lists[v].sel_fn) : -1;
    if (what & R(VC_STACK))
        lists[VC_STACK].select = -1;
    if (what & R(VC_TFILTER))
        lists[VC_TFILTER].reveal = -1;
    show_lists(what);
    show_source();
    menu_update();
}

void views_refresh(void)
{
    refresh(R_ALL);
}

void views_detach(void)
{
    res.detached = true;
    refresh(R_ALL);
}

static void apply_filters(void)
{
    SleepyFilters f = { buf_str(&filter_name), buf_str(&filter_module), buf_str(&filter_file) };
    if (sleepy_capture_set_filters(g_capture, &f) != SLEEPY_OK)
        log_line(sleepy_last_error());
}

// Back to a fresh capture's state: nothing focused, no history, no highlights, no filters.
static void reset_state(void)
{
    Arena arena = st.arena;
    arena_reset(&arena, 0);
    st = (typeof(st)){ .arena = arena };
    deque_init(&st.history, &st.arena, HISTORY_MAX);
    set_init(&st.highlighted, &st.arena, KEY_U64);
    buf_clear(&filter_name);
    buf_clear(&filter_module);
    buf_clear(&filter_file);
    ui_timer_stop(panes[P_FILTERS], id_filter_timer);
    ui_redraw(panes[P_FILTERS]);
    for (int v = VC_FUNCS; v <= VC_CALLEES; v++)
        lists[v].has_sel = false;
}

void views_after_job(int kind, bool ok)
{
    bool reload = kind == JOB_MINIDUMP || kind == JOB_COLLAPSE || kind == JOB_OS_FUNCTION || kind == JOB_OS_MODULE;
    if ((kind == JOB_OPEN || kind == JOB_SESSION) && ok) {
        res.detached = false;
        reset_state();
        res.stack = 0;
        refresh(R_ALL);
    } else if (reload) {
        res.detached = false;
        if (!ok) {
            reset_state();   // a failed reload leaves the capture empty, as in wx
            apply_filters();
        } else {
            // Addresses survive a reload; the history entries the capture no longer has go.
            SleepyFunction f;
            int kept = 0, pos = 0;
            for (int i = 0; i < st.history.count; i++) {   // in place: kept never passes i
                unsigned long long a = deque_at(&st.history, i);
                if (sleepy_capture_function(g_capture, a, &f) != SLEEPY_OK)
                    continue;
                if (i <= st.hpos)
                    pos = kept;
                deque_at(&st.history, kept++) = a;
            }
            deque_truncate(&st.history, kept);
            st.hpos = pos;
            if (!st.has_focus && st.history.count) {
                st.has_focus = st.has_src = true;
                st.focus_addr = st.src_addr = deque_at(&st.history, st.hpos);
            }
        }
        refresh(R_ALL);
    }
    // The suggestions follow the capture's names, as wx's do after an open or a reload.
    SleepyNames names;
    if ((((kind == JOB_OPEN || kind == JOB_SESSION) && ok) || reload) && sleepy_capture_names(g_capture, &names) == SLEEPY_OK &&
        (complete_set(&completions[0], &names.functions, STR(L":")) != OK ||
         complete_set(&completions[1], &names.modules, STR(L"")) != OK ||
         complete_set(&completions[2], &names.source_files, STR(L"\\/")) != OK))
        log_line(STR(L"out of memory for the filter suggestions"));
    menu_update();
}

bool views_can_back(void) { return !busy() && st.hpos > 0; }
bool views_can_forward(void) { return !busy() && st.hpos + 1 < st.history.count; }
bool views_has_focus(void) { return !busy() && st.has_focus; }
bool views_has_root(void) { return !busy() && sleepy_capture_root(g_capture, NULL); }

Completion *views_completion(int which)
{
    return which >= VC_FILTER && which <= VC_FILTER_FILE ? &completions[which - VC_FILTER] : NULL;
}

HWND views_control(int which)
{
    return which >= 0 && which < VC_COUNT ? ui_hwnd(panes[controls[which].pane], ids[which]) : NULL;
}

// ---- Focusing ----------------------------------------------------------------------------------

// Shows a function in every view; adds it to the history unless it came from Back or Forward.
static void inspect(unsigned long long addr, bool add_history)
{
    SleepyFunction f;
    if (busy() || sleepy_capture_function(g_capture, addr, &f) != SLEEPY_OK)
        return;
    st.has_focus = st.has_src = true;
    st.focus_addr = st.src_addr = addr;
    st.focus_fn = f.function_address;
    if (add_history && (!st.history.count || deque_at(&st.history, st.hpos) != addr)) {
        deque_truncate(&st.history, st.history.count ? st.hpos + 1 : 0);   // the forward part goes
        if (deque_push_back(&st.history, addr) != OK)   // when full, the oldest goes
            log_line(STR(L"out of memory for the history"));
        st.hpos = st.history.count - 1;
    }
    for (int v = VC_FUNCS; v <= VC_CALLEES; v++) {
        lists[v].has_sel = true;
        lists[v].sel_fn = st.focus_fn;
    }
    refresh(R_ALL & ~R(VC_TFILTER));
    dock_show_page(g_dock, PAGE_SOURCE, false);
}

// Only the source position moves; the other function lists select the same function.
static void focus_symbol(unsigned long long addr, int origin)
{
    SleepyFunction f;
    if (busy() || sleepy_capture_function(g_capture, addr, &f) != SLEEPY_OK)
        return;
    st.has_src = true;
    st.src_addr = addr;
    for (int v = VC_FUNCS; v <= VC_CALLEES; v++)
        if (v != origin) {
            lists[v].has_sel = true;
            lists[v].sel_fn = f.function_address;
            lists[v].select = row_of_fn(v, f.function_address);
            show_lists(R(v));
        }
    show_source();
    dock_show_page(g_dock, PAGE_SOURCE, false);
}

// Double click on a thread's samples: that thread is the focused one in the filter list.
static void focus_thread(unsigned tid)
{
    st.has_tid = true;
    st.focus_tid = tid;
    for (int i = 0; i < res.order[0].count; i++)
        if (res.threads.items[res.order[0].items[i]].tid == tid)
            lists[VC_TFILTER].reveal = i;
    show_lists(R(VC_TFILTER));
    ui_focus(panes[P_FILTERS], ids[VC_TFILTER]);
}

static void column_click(int v, int col)
{
    List *l = &lists[v];
    if (col < 0 || col >= l->ncols || l->fields[col].sort == NOSORT)
        return;
    if (col == l->sort_col) {
        l->asc = !l->asc;
    } else {
        l->sort_col = col;
        l->asc = l->fields[col].asc_first;
    }
    refresh(R(v));
}

// The thread filter's selection settled: it is the filter now.
static void apply_thread_filter(UiPane *p)
{
    ARENA_SCOPE(scope, &res.scratch);
    unsigned *tids = ARENA_NEW(&res.scratch, unsigned, res.order[0].count + 1);
    int n = 0;
    for (int i = 0; tids && i < res.order[0].count; i++)
        if (ui_list_selected(p, ids[VC_TFILTER], i))
            tids[n++] = res.threads.items[res.order[0].items[i]].tid;
    if (!tids)
        log_line(STR(L"out of memory for the thread filter"));
    else if (sleepy_capture_set_threads(g_capture, tids, n) != SLEEPY_OK)
        log_line(sleepy_last_error());
    refresh(R_ALL);
}

static void reset_filters(void)
{
    // As wx: the three filters and the thread selection.
    buf_clear(&filter_name);
    buf_clear(&filter_module);
    buf_clear(&filter_file);
    ui_timer_stop(panes[P_FILTERS], id_filter_timer);
    ui_redraw(panes[P_FILTERS]);
    apply_filters();
    if (sleepy_capture_set_threads(g_capture, NULL, 0) != SLEEPY_OK)
        log_line(STR(L"could not reset the thread filter"));
    refresh(R_ALL);
}

// ---- Modal work: the context menu and the export ------------------------------------------------

typedef struct { int list, row; POINT at; } MenuRequest;   // list -1: none

// A menu label with the name in it; '&' in the name must not become a mnemonic.
static void menu_text(Buf *out, Str format, Str name)
{
    buf_clear(out);
    for (int i = 0; i < format.len; i++) {
        if (format.chars[i] != L'%') {
            buf_putc(out, format.chars[i]);
            continue;
        }
        for (int k = 0; k < name.len; k++) {
            buf_putc(out, name.chars[k]);
            if (name.chars[k] == L'&')
                buf_putc(out, L'&');
        }
    }
}


static void copy_row(int v, int row)
{
    BUF(text, 8192);   // display text: cut when too long
    for (int col = 0; col < lists[v].ncols; col++) {
        if (col)
            buf_putc(&text, L'\t');
        cell_text(v, row, col, &text);
    }
    buf_putc(&text, L'\n');
    size_t bytes = ((size_t)text.len + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    wchar_t *dst = mem ? GlobalLock(mem) : NULL;
    if (dst) {
        mem_copy(dst, buf_cstr(&text), bytes);
        GlobalUnlock(mem);
    }
    if (dst && OpenClipboard(g_main)) {
        EmptyClipboard();
        if (SetClipboardData(CF_UNICODETEXT, mem))
            mem = NULL;   // the clipboard owns it
        CloseClipboard();
    }
    if (mem)
        GlobalFree(mem);
}

// The function context menu on a list row, and the command chosen. Modal: run between frames.
static void context_menu(const MenuRequest *mr)
{
    Row r;
    SleepyFunction sym;
    row_of(mr->list, mr->row, &r);
    if (busy() || !r.has_fn || sleepy_capture_function(g_capture, r.addr, &sym) != SLEEPY_OK)
        return;

    // Copies on the fiber's stack: a reload replaces the capture's strings while the menu is open.
    BUF(name, NAME_CAP);
    BUF(module, NAME_CAP);
    BUF(upper, NAME_CAP);
    BUF(file, PATH_CAP);
    BUF(label, 3 * NAME_CAP);   // display text: cut when too long
    buf_put(&name, sym.name);
    buf_put(&module, sym.module);
    buf_put(&upper, sym.module);
    buf_put(&file, sym.source_file);
    if (buf_err(&name) != OK || buf_err(&module) != OK || buf_err(&file) != OK) {
        log_line(STR(L"the name is too long for the context menu"));
        return;
    }
    CharUpperBuffW(upper.chars, (DWORD)upper.len);
    unsigned long long fn = sym.function_address;
    bool is_hl = table_has(&st.highlighted, KEY_U(fn));

    HMENU menu DEFER(defer_destroy_menu) = CreatePopupMenu();
    if (!menu)
        return;
    AppendMenuW(menu, MF_STRING, IDM_CTX_COPY, L"&Copy");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | (sleepy_is_os_function(buf_str(&name)) ? MF_CHECKED : 0), IDM_CTX_COLLAPSE_FUNC,
                L"Collapse chil&d calls");
    menu_text(&label, STR(L"Collapse &all % calls"), buf_str(&upper));
    AppendMenuW(menu, MF_STRING | (sleepy_is_os_module(buf_str(&upper)) ? MF_CHECKED : 0), IDM_CTX_COLLAPSE_MOD,
                buf_cstr(&label));
    menu_text(&label, STR(L"Set &root to %"), buf_str(&name));
    AppendMenuW(menu, MF_STRING, IDM_CTX_SET_ROOT, buf_cstr(&label));
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    menu_text(&label, STR(L"Filter &functions to %"), buf_str(&name));
    AppendMenuW(menu, MF_STRING, IDM_CTX_FILTER_FUNC, buf_cstr(&label));
    menu_text(&label, STR(L"Filter &modules to %"), buf_str(&module));
    AppendMenuW(menu, MF_STRING, IDM_CTX_FILTER_MODULE, buf_cstr(&label));
    menu_text(&label, STR(L"Filter &source files to %"), buf_str(&file));
    AppendMenuW(menu, MF_STRING, IDM_CTX_FILTER_SOURCE, buf_cstr(&label));
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    menu_text(&label, is_hl ? STR(L"Un&highlight %") : STR(L"&Highlight %"), buf_str(&name));
    AppendMenuW(menu, MF_STRING, is_hl ? IDM_CTX_UNHIGHLIGHT : IDM_CTX_HIGHLIGHT, buf_cstr(&label));

    int cmd;
    if (g_synthetic && g_ctx_inject) {
        cmd = g_ctx_inject;   // --auto: stands in for the user's choice
        g_ctx_inject = 0;
    } else {
        cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, mr->at.x, mr->at.y, 0, g_main, NULL);
        PostMessageW(g_main, WM_NULL, 0, 0);
    }
    if (busy())
        return;   // a job started while the menu was open
    menu_note(cmd);
    switch (cmd) {
    case IDM_CTX_COPY:
        copy_row(mr->list, mr->row);
        break;
    case IDM_CTX_COLLAPSE_FUNC:
    case IDM_CTX_COLLAPSE_MOD:
        // These reload the capture: the open fiber runs them on the worker.
        buf_clear(&g_job_name);
        buf_put(&g_job_name, cmd == IDM_CTX_COLLAPSE_FUNC ? buf_str(&name) : buf_str(&module));
        if (buf_err(&g_job_name) != OK)
            log_line(STR(L"the name is too long and was cut"));
        g_job_flag = cmd == IDM_CTX_COLLAPSE_FUNC ? !sleepy_is_os_function(buf_str(&name))
                                                  : !sleepy_is_os_module(buf_str(&upper));
        PostMessageW(g_main, WM_APP_JOB_REQ, cmd == IDM_CTX_COLLAPSE_FUNC ? JOB_OS_FUNCTION : JOB_OS_MODULE, 0);
        break;
    case IDM_CTX_SET_ROOT:
        if (sleepy_capture_set_root(g_capture, fn) != SLEEPY_OK)
            log_line(STR(L"could not set the root"));
        refresh(R_ALL & ~R(VC_TFILTER));
        break;
    case IDM_CTX_FILTER_FUNC:
    case IDM_CTX_FILTER_MODULE:
    case IDM_CTX_FILTER_SOURCE: {
        // Into that filter's box, as the user could type it.
        Buf *to = cmd == IDM_CTX_FILTER_FUNC ? &filter_name : cmd == IDM_CTX_FILTER_MODULE ? &filter_module : &filter_file;
        buf_clear(to);
        buf_put(to, buf_str(cmd == IDM_CTX_FILTER_FUNC ? &name : cmd == IDM_CTX_FILTER_MODULE ? &module : &file));
        if (buf_err(to) != OK)
            log_line(STR(L"the text is too long for the filter and was cut"));
        ui_timer_stop(panes[P_FILTERS], id_filter_timer);
        ui_redraw(panes[P_FILTERS]);
        apply_filters();
        refresh(R(VC_FUNCS));
        break;
    }
    case IDM_CTX_HIGHLIGHT:
        if (set_add(&st.highlighted, KEY_U(fn)) != OK)
            log_line(STR(L"out of memory for the highlights"));
        show_lists(R(VC_FUNCS) | R(VC_CALLERS) | R(VC_CALLEES) | R(VC_STACK));
        break;
    case IDM_CTX_UNHIGHLIGHT:
        table_remove(&st.highlighted, KEY_U(fn));
        show_lists(R(VC_FUNCS) | R(VC_CALLERS) | R(VC_CALLEES) | R(VC_STACK));
        break;
    }
}

static void export_stack_csv(void)
{
    static const FileDialog dlg = { FD_SAVE, STR_INIT(L"Export Callstack As"), STR_INIT(L"callstack.csv"),
                                    STR_INIT(L"csv"), STR_INIT(L"CSV Files (*.csv)"), STR_INIT(L"*.csv"), false };
    Path path;
    Err e = filedlg_run(g_main, &dlg, &path);
    if (e == ERR_CANCELLED)
        return;
    if (e != OK || busy()) {
        log_line(STR(L"the file dialog failed"));
        return;
    }
    HANDLE f DEFER(defer_close_handle) = CreateFileW(path_cstr(&path), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                                                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        log_line(STR(L"Could not export profile data."));
        return;
    }
    // A header row, then a row per frame; every cell quoted with its quotes doubled; UTF-8.
    const List *l = &lists[VC_STACK];
    char line_mem[64 << 10];
    Bytes line = { 0, false, sizeof line_mem, line_mem };
    bool ok = true;
    for (int row = -1; ok && row < row_count(VC_STACK); row++) {
        bytes_clear(&line);
        for (int col = 0; col < l->ncols; col++) {
            BUF(text, NAME_CAP);
            BUF(quoted, 2 * NAME_CAP + 2);   // holds every character of text doubled
            if (row < 0)
                buf_put(&text, l->columns[col].title);
            else
                cell_text(VC_STACK, row, col, &text);
            buf_putc(&quoted, L'"');
            for (int i = 0; i < text.len; i++) {
                if (text.chars[i] == L'"')
                    buf_putc(&quoted, L'"');
                buf_putc(&quoted, text.chars[i]);
            }
            buf_putc(&quoted, L'"');
            buf_putc(&quoted, col == l->ncols - 1 ? L'\n' : L',');
            bytes_put_str(&line, buf_str(&quoted));
            ok &= buf_err(&text) == OK && buf_err(&quoted) == OK;
        }
        DWORD wrote = 0;
        ok &= bytes_err(&line) == OK && WriteFile(f, line.chars, (DWORD)line.len, &wrote, NULL) &&
              wrote == (DWORD)line.len;
    }
    log_line(ok ? STR(L"call stack exported") : STR(L"Could not export profile data."));
}

// ---- Fibers: one per pane, and the commands --------------------------------------------------

// Declares a list and reacts to its input; a context menu is asked for in *menu.
static void list_frame(UiPane *p, int v, MenuRequest *menu)
{
    List *l = &lists[v];
    UiList spec = { .name = l->name, .ncolumns = l->ncols, .columns = l->columns, .multi = v == VC_TFILTER,
                    .rows = row_count(v), .version = l->version, .select = l->select,
                    .selected = v == VC_TFILTER ? thread_selected : NULL, .reveal = l->reveal,
                    .sort_col = l->sort_col, .sort_asc = l->asc, .cell = cell, .style = style, .ctx = l,
                    .column_state = g_settings.columns ? &g_settings.columns[l->kept] : NULL };
    UiListEvent e = ui_list(p, ids[v], &spec);
    if (busy())
        return;
    Row r;
    if (e.selected >= 0) {
        l->select = e.selected;
        row_of(v, e.selected, &r);
        l->has_sel = r.has_fn;
        l->sel_fn = r.fn;
        if (r.has_fn && v == VC_FUNCS)
            inspect(r.addr, true);
        else if (r.has_fn)
            focus_symbol(r.addr, v);
    }
    if (e.activated >= 0) {
        row_of(v, e.activated, &r);
        if (r.has_fn && (v == VC_CALLERS || v == VC_CALLEES))
            inspect(r.addr, true);
        else if (v == VC_SAMPLES && r.tid)
            focus_thread(r.tid);
    }
    if (e.sort >= 0)
        column_click(v, e.sort);
    if (e.selection)
        apply_thread_filter(p);
    if (e.context >= 0 && v <= VC_STACK)
        *menu = (MenuRequest){ v, e.context, e.context_at };
}

// A page of one list: arg is the list.
static Err calls_fiber(void *arg)
{
    int v = (int)(intptr_t)arg;
    UiPane *p = panes[lists[v].pane];
    for (;;) {
        MenuRequest menu = { -1, -1, { 0, 0 } };
        ui_begin(p);
        ui_row(p, UI_GROW(1), 0);
        list_frame(p, v, &menu);
        ui_end(p);
        if (menu.list >= 0)
            context_menu(&menu);
        if (ui_next(p, UI_NO_WANTS, NULL) != OK)
            return OK;
    }
}

static Err stack_fiber(void *arg)
{
    (void)arg;
    UiPane *p = panes[P_STACK];
    for (;;) {
        MenuRequest menu = { -1, -1, { 0, 0 } };
        bool export = false;
        ui_begin(p);
        ui_row(p, UI_PX(30), UI_PAD);
        ui_enabled(p, !busy() && res.stack > 0);
        ui_tip(p, STR(L"Previous"));
        ui_icon(p, PNG_PREVIOUS, true);
        if (ui_button(p, ids[VC_STACK_PREV], STR(L"Previous")) && !busy() && res.stack > 0) {
            res.stack--;
            refresh(R(VC_STACK));
        }
        ui_enabled(p, !busy() && res.stack + 1 < res.stacks.count);
        ui_tip(p, STR(L"Next"));
        ui_icon(p, PNG_NEXT, true);
        if (ui_button(p, ids[VC_STACK_NEXT], STR(L"Next")) && !busy() && res.stack + 1 < res.stacks.count) {
            res.stack++;
            refresh(R(VC_STACK));
        }
        const SleepyCallstack *s = !busy() && res.stack < res.stacks.count ? &res.stacks.items[res.stack] : NULL;
        ui_enabled(p, s != NULL);
        ui_tip(p, STR(L"Export as CSV"));
        ui_icon(p, PNG_EXPORTCSV, true);
        export = ui_button(p, ids[VC_STACK_CSV], STR(L"Export CSV...")) && s;
        ui_enabled(p, true);
        BUF(label, 200);
        if (s)
            buf_printf(&label, "Call stack %d of %d | Accounted for %.2fs (%.2f%%)",
                       res.stack + 1, res.stacks.count, s->samples, s->percent);
        ui_width(p, UI_GROW(1));
        ui_label(p, ids[VC_STACK_LABEL], buf_str(&label));
        ui_row(p, UI_GROW(1), 0);
        list_frame(p, VC_STACK, &menu);
        ui_end(p);
        if (menu.list >= 0)
            context_menu(&menu);
        if (export)
            export_stack_csv();
        if (ui_next(p, UI_NO_WANTS, NULL) != OK)
            return OK;
    }
}

// wx's Filters page: its property grid's boxes, with suggestions, over the threads. A change applies
// once typing pauses.
static Err filters_fiber(void *arg)
{
    (void)arg;
    UiPane *p = panes[P_FILTERS];
    for (bool first = true;; first = false) {
        MenuRequest menu = { -1, -1, { 0, 0 } };
        ui_begin(p);
        ui_row(p, UI_PX(30), UI_PAD);
        ui_width(p, UI_PX(90));
        ui_label(p, id_filter_label, STR(L"Function Name"));
        bool typed = ui_edit(p, ids[VC_FILTER], &filter_name, STR(L"Function name filter"),
                             STR(L"Function names containing..."));
        ui_row(p, UI_PX(30), UI_PAD);
        ui_width(p, UI_PX(90));
        ui_label(p, id_module_label, STR(L"Module"));
        typed |= ui_edit(p, ids[VC_FILTER_MODULE], &filter_module, STR(L"Module filter"), STR(L"Modules containing..."));
        ui_row(p, UI_PX(30), UI_PAD);
        ui_width(p, UI_PX(90));
        ui_label(p, id_file_label, STR(L"Source File"));
        typed |= ui_edit(p, ids[VC_FILTER_FILE], &filter_file, STR(L"Source file filter"),
                         STR(L"Source files containing..."));
        if (typed)
            ui_timer_start(p, id_filter_timer, FILTER_DELAY_MS);
        if (ui_timer(p, id_filter_timer) && !busy()) {
            apply_filters();
            refresh(R(VC_FUNCS));
        }
        ui_row(p, UI_PX(22), UI_PAD);
        ui_width(p, UI_GROW(1));
        ui_label(p, id_tfilter_label, STR(L"Threads"));
        ui_row(p, UI_GROW(1), 0);
        list_frame(p, VC_TFILTER, &menu);
        ui_end(p);
        for (int v = VC_FILTER; first && v <= VC_FILTER_FILE; v++)
            if (complete_attach(&completions[v - VC_FILTER], ui_hwnd(p, ids[v])) != OK)
                log_line(STR(L"the filter boxes have no suggestions: the shell's autocomplete failed"));
        if (ui_next(p, UI_NO_WANTS, NULL) != OK)
            return OK;
    }
}

// Back and Forward (menu, keys, mouse buttons), the root, and resetting the filters.
static Err command_fiber(void *arg)
{
    (void)arg;
    const Want wants[] = {
        { g_main, WM_COMMAND, WM_COMMAND, IDM_BACK }, { g_main, WM_COMMAND, WM_COMMAND, IDM_FORWARD },
        { g_main, WM_COMMAND, WM_COMMAND, IDM_SETROOT },
        { g_main, WM_COMMAND, WM_COMMAND, IDM_RESETROOT }, { g_main, WM_COMMAND, WM_COMMAND, IDM_RESETFILTERS },
    };
    for (;;) {
        Msg *m = ui_wait(WANTS(wants));
        if (!m)
            return OK;
        int id = LOWORD(m->wp);
        menu_note(id);
        if (busy())
            continue;
        switch (id) {
        case IDM_BACK:
            if (st.hpos > 0) {
                st.hpos--;
                inspect(deque_at(&st.history, st.hpos), false);
            }
            break;
        case IDM_FORWARD:
            if (st.hpos + 1 < st.history.count) {
                st.hpos++;
                inspect(deque_at(&st.history, st.hpos), false);
            }
            break;
        case IDM_SETROOT:
            if (st.has_focus) {
                if (sleepy_capture_set_root(g_capture, st.focus_fn) != SLEEPY_OK)
                    log_line(sleepy_last_error());
                refresh(R_ALL & ~R(VC_TFILTER));
            }
            break;
        case IDM_RESETROOT:
            sleepy_capture_reset_root(g_capture);
            refresh(R_ALL & ~R(VC_TFILTER));
            break;
        case IDM_RESETFILTERS:
            reset_filters();
            break;
        }
    }
}

Err views_start(void)
{
    Err e = scope_spawn(ui_root(), STR(L"functions"), calls_fiber, (void *)(intptr_t)VC_FUNCS);
    if (e == OK)
        e = scope_spawn(ui_root(), STR(L"callers"), calls_fiber, (void *)(intptr_t)VC_CALLERS);
    if (e == OK)
        e = scope_spawn(ui_root(), STR(L"callees"), calls_fiber, (void *)(intptr_t)VC_CALLEES);
    if (e == OK)
        e = scope_spawn(ui_root(), STR(L"thread samples"), calls_fiber, (void *)(intptr_t)VC_SAMPLES);
    if (e == OK)
        e = scope_spawn(ui_root(), STR(L"call stacks"), stack_fiber, NULL);
    if (e == OK)
        e = scope_spawn(ui_root(), STR(L"filters"), filters_fiber, NULL);
    if (e == OK)
        e = scope_spawn(ui_root(), STR(L"commands"), command_fiber, NULL);
    return e;
}

// ---- Creation ----------------------------------------------------------------------------------

Err views_create(HINSTANCE inst)
{
    Err e = arena_init(&st.arena, STATE_ARENA);
    if (e == OK)
        e = arena_init(&res.scratch, SCRATCH_ARENA);
    for (int i = 0; e == OK && i < 2; i++)
        e = arena_init(&res.order_arena[i], ORDER_ARENA);
    if (e != OK)
        return e;
    for (int i = 0; i < VC_COUNT; i++)
        ids[i] = ui_id(controls[i].name);
    id_filter_label = ui_id(STR(L"filter label"));
    id_module_label = ui_id(STR(L"module filter label"));
    id_file_label = ui_id(STR(L"source filter label"));
    id_filter_timer = ui_id(STR(L"filter timer"));
    id_tfilter_label = ui_id(STR(L"thread filter label"));
    // The Averages page holds a dock of its own panes.
    HWND averages = CreateWindowExW(0, L"VerySleepy", L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0, g_main,
                                    (HMENU)(INT_PTR)(IDC_PAGE + PAGE_AVERAGES), inst, NULL);
    if (!averages)
        return ERR_WIN32;
    ui_acc_name(averages, pages[PAGE_AVERAGES].title);
    pages[PAGE_AVERAGES].hwnd = averages;
    for (int i = 0; i < NPANES; i++) {
        Page *page = pane_page[i];
        bool inside = page >= avg_pages && page < avg_pages + AVG_NPAGES;
        int ctl = IDC_PAGE + (int)(inside ? page - avg_pages : page - pages);
        e = ui_pane_create(inside ? averages : g_main, ctl, page->title, &panes[i]);
        if (e != OK)
            return e;
        page->hwnd = ui_pane_hwnd(panes[i]);
    }
    e = dock_create(averages, avg_pages, AVG_NPAGES, averages_layout, NULL, &g_averages);
    if (e != OK)
        return e;
    for (int i = 0; i < 2; i++)
        array_init(&res.order[i], &res.order_arena[i]);
    reset_state();

    // Scintilla has no MSAA or UIA provider on Win32: the name below is all a screen reader gets.
    e = source_create(g_main, IDC_PAGE + PAGE_SOURCE, &pages[PAGE_SOURCE].hwnd);
    if (e != OK)
        return e;
    ui_acc_name(pages[PAGE_SOURCE].hwnd, STR(L"Source"));
    pages[PAGE_LOG].hwnd = CreateWindowExW(0, WC_EDITW, L"", WS_CHILD | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                                           0, 0, 0, 0, g_main, (HMENU)(INT_PTR)(IDC_PAGE + PAGE_LOG), inst, NULL);
    if (!pages[PAGE_LOG].hwnd)
        return ERR_WIN32;
    ui_acc_name(pages[PAGE_LOG].hwnd, STR(L"Log"));
    if (!SetWindowSubclass(pages[PAGE_LOG].hwnd, logview_proc, 1, 0))
        return ERR_WIN32;
    return OK;
}

Err views_set_fonts(HFONT font)
{
    SendMessageW(pages[PAGE_SOURCE].hwnd, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(pages[PAGE_LOG].hwnd, WM_SETFONT, (WPARAM)font, TRUE);
    return ui_set_font(font);
}
