// The capture flow. One fiber shows the picker, the launch dialog and the capture window in turn,
// each a pane dialog it drives with frames; the picker's blocking calls (refresh, symbol
// download) run on a worker thread meanwhile.
#include "profile.h"
#include "dialogs.h"
#include "settings.h"
#include "filedlg.h"
#include "logview.h"
#include "open.h"
#include "appinfo.h"
#include "options.h"
#include "cmdline.h"
#include "menu.h"
#include "handover.h"

volatile int g_picker_refreshes, g_sessions_done, g_session_state = -1;

enum { REQ_NONE, REQ_ATTACH, REQ_LAUNCH };
// WORK_LOCATE runs each second behind the user's back: it does not make the picker busy.
enum { WORK_NONE, WORK_REFRESH, WORK_DOWNLOAD, WORK_SYMBOLS, WORK_LOCATE };
enum { COMMAND_CAP = 4096, SETTLE_MS = 200, UPDATE_MS = 1000, LOCATE_MAX = 100 };

// What the picker or the command line asks for; the texts and threads are in the caller's arena.
typedef struct {
    int kind;
    bool console;                       // the command line's: errors go to the console, not a popup
    int delay_s;
    int time_limit_s;                   // -1: none
    unsigned pid;                       // attach
    bool follow;
    int ntids;
    unsigned *tids COUNTED_BY(ntids);   // 0: all of them
    Str command, cwd;                   // launch
} Request;

typedef struct {
    int kind;
    unsigned pid;               // download
    int ntids;                  // locate: as wx, the first rows shown
    unsigned tids[LOCATE_MAX];
} Job;

// A progress report, handed whole from the worker to the dialog.
typedef struct {
    int done, total;
    Buf message;
    wchar_t message_mem[160];
} Report;

// The picker's worker, one job at a time. Who owns what:
// - job: handed to the worker when it starts; only read while it runs.
// - next: the dialog's command, a job asked for while one runs, started when that one is done
//   (the last asked counts); kind WORK_NONE: none.
// - reports: progress, latest wins (handover.h). The worker posts WM_APP_WORK_PROGRESS when the
//   dialog had taken the last one, and the dialog takes the newest when it comes.
// - stage: the worker's, the last stage text, which every report repeats.
// - err, error: the worker's until WM_APP_WORK_DONE, the dialog's once it has joined the thread.
typedef struct {
    Job job;
    Job next;
    SleepyPicker *picker;
    HWND to;
    Report reports[3];
    Handover handover;
    Buf stage;
    SleepyErr err;
    Buf error;                  // sleepy_last_error() of the worker's thread
    wchar_t error_mem[512], stage_mem[160];
} Work;

typedef struct {
    SleepyPicker *picker;
    SleepyProcesses procs;      // empty while a refresh runs
    SleepyProcThreads threads;
    Arena *pa, *ta;             // the row orders, and the sorts' scratch above them
    Arena *sa;                  // tsel
    ARRAY(unsigned) tsel;       // the selected threads, kept over a new sort
    UiPane *pane;               // the lists', NULL before the dialog
    UiId id_procs, id_threads;
    ARRAY(int) porder;          // row -> index in procs
    ARRAY(int) torder;
    int psort, tsort;
    bool pasc, tasc;
    unsigned pid;               // the selected process, 0 for none
} Picker;

static inline void defer_picker_free(SleepyPicker **p) { if (*p) sleepy_picker_free(*p); }
static inline void defer_dialog(Dialog *d) { if (d->hwnd) dialog_close(d); }
static inline void defer_join(HANDLE *h)
{
    if (*h) {
        WaitForSingleObject(*h, INFINITE);
        CloseHandle(*h);
    }
}

static const UiColumn proc_columns[] = {
    { STR_INIT(L"Name"), 270, false }, { STR_INIT(L"Type"), 50, false }, { STR_INIT(L"CPU"), 50, true },
    { STR_INIT(L"Total CPU"), 70, true }, { STR_INIT(L"PID"), 60, true },
};
static const UiColumn thread_columns[] = {
    { STR_INIT(L"Location"), 220, false }, { STR_INIT(L"CPU"), 50, true }, { STR_INIT(L"Total CPU"), 70, true },
    { STR_INIT(L"ID"), 60, true }, { STR_INIT(L"Name"), 140, false },
};

#define CMP(a, b) (((a) > (b)) - ((a) < (b)))

static int cmp_procs(void *ctx, int a, int b)
{
    Picker *pk = ctx;
    const SleepyProcess *x = &pk->procs.items[a], *y = &pk->procs.items[b];
    int r;
    switch (pk->psort) {
    case 0: r = str_cmp_nocase(x->name, y->name); break;
    case 1: r = x->is_64bit != y->is_64bit ? CMP(x->is_64bit, y->is_64bit) : CMP(x->cpu_percent, y->cpu_percent); break;
    case 2: r = CMP(x->cpu_percent, y->cpu_percent); break;
    case 3: r = CMP(x->cpu_total_ms, y->cpu_total_ms); break;
    default: r = CMP(x->pid, y->pid); break;
    }
    return pk->pasc ? r : -r;
}

static int cmp_threads(void *ctx, int a, int b)
{
    Picker *pk = ctx;
    const SleepyProcThread *x = &pk->threads.items[a], *y = &pk->threads.items[b];
    int r;
    switch (pk->tsort) {
    case 0: r = str_cmp_nocase(x->location, y->location); break;
    case 1: r = CMP(x->cpu_percent, y->cpu_percent); break;
    case 2: r = CMP(x->cpu_total_ms, y->cpu_total_ms); break;
    case 3: r = CMP(x->tid, y->tid); break;
    default: r = str_cmp_nocase(x->name, y->name); break;
    }
    return pk->tasc ? r : -r;
}

static void sort_procs(Picker *pk)
{
    arena_reset(pk->pa, 0);
    array_init(&pk->porder, pk->pa);
    for (int i = 0; i < pk->procs.count; i++)
        if (array_push(&pk->porder, i) != OK)
            break;
    ARENA_SCOPE(scope, pk->pa);
    if (sort_ints(pk->porder.items, pk->porder.count, cmp_procs, pk, pk->pa) != OK)
        log_line(STR(L"could not sort the processes"));
    if (pk->pane)
        ui_list_reselect(pk->pane, pk->id_procs);
}

// The selected process's threads again, sorted; keep: the selected ones stay selected.
static void load_threads(Picker *pk, bool keep)
{
    arena_reset(pk->sa, 0);
    array_init(&pk->tsel, pk->sa);
    for (int r = 0; keep && pk->pane && r < pk->torder.count; r++)
        if (ui_list_selected(pk->pane, pk->id_threads, r) &&
            array_push(&pk->tsel, pk->threads.items[pk->torder.items[r]].tid) != OK)
            break;
    pk->threads = (SleepyProcThreads){ 0 };
    if (pk->pid && sleepy_picker_threads(pk->picker, &pk->threads) != SLEEPY_OK)
        log_line(sleepy_last_error());
    arena_reset(pk->ta, 0);
    array_init(&pk->torder, pk->ta);
    for (int i = 0; i < pk->threads.count; i++)
        if (array_push(&pk->torder, i) != OK)
            break;
    ARENA_SCOPE(scope, pk->ta);
    if (sort_ints(pk->torder.items, pk->torder.count, cmp_threads, pk, pk->ta) != OK)
        log_line(STR(L"could not sort the threads"));
    if (pk->pane)
        ui_list_reselect(pk->pane, pk->id_threads);
}

static void select_process(Picker *pk, unsigned pid)
{
    pk->pid = pid;
    if (sleepy_picker_select(pk->picker, pid) != SLEEPY_OK) {
        log_line(sleepy_last_error());
        pk->pid = 0;
    }
    load_threads(pk, false);
}

static bool thread_selected(void *ctx, int row)
{
    Picker *pk = ctx;
    if (row < 0 || row >= pk->torder.count)
        return false;
    unsigned tid = pk->threads.items[pk->torder.items[row]].tid;
    for (int i = 0; i < pk->tsel.count; i++)
        if (pk->tsel.items[i] == tid)
            return true;
    return false;
}

static int row_of(const Picker *pk, unsigned pid)
{
    for (int r = 0; pid && r < pk->porder.count; r++)
        if (pk->procs.items[pk->porder.items[r]].pid == pid)
            return r;
    return -1;
}

static void proc_cell(void *ctx, int row, int col, Buf *out)
{
    Picker *pk = ctx;
    if (row >= pk->porder.count)
        return;
    const SleepyProcess *p = &pk->procs.items[pk->porder.items[row]];
    switch (col) {
    case 0: buf_put(out, p->name); break;
    case 1: buf_put(out, p->is_64bit ? STR(L"64-bit") : STR(L"32-bit")); break;
    case 2:
        if (p->cpu_percent >= 0)
            buf_printf(out, "%d%%", p->cpu_percent);
        else
            buf_put(out, STR(L"-"));
        break;
    case 3:
        if (p->cpu_total_ms >= 0)
            buf_printf(out, "%.1f s", (double)p->cpu_total_ms / 1000);
        else
            buf_put(out, STR(L"-"));
        break;
    default: buf_printf(out, "%u", p->pid); break;
    }
}

static void thread_cell(void *ctx, int row, int col, Buf *out)
{
    Picker *pk = ctx;
    if (row >= pk->torder.count)
        return;
    const SleepyProcThread *t = &pk->threads.items[pk->torder.items[row]];
    switch (col) {
    case 0: buf_put(out, t->location); break;
    case 1:
        if (t->cpu_percent >= 0)
            buf_printf(out, "%d%%", t->cpu_percent);
        else
            buf_put(out, STR(L"-"));
        break;
    case 2:
        if (t->cpu_total_ms >= 0)
            buf_printf(out, "%.1f s", (double)t->cpu_total_ms / 1000);
        else
            buf_put(out, STR(L"-"));
        break;
    case 3: buf_printf(out, "%u", t->tid); break;
    default: buf_put(out, t->name); break;
    }
}

// ---- The worker ----------------------------------------------------------------------------

static bool work_progress(void *ctx, SleepyStr message, int done, int total)
{
    Work *w = ctx;
    if (message.len) {
        buf_clear(&w->stage);
        buf_put(&w->stage, message);   // a long stage text is shown cut off
    }
    Report *r = &w->reports[w->handover.back];
    buf_clear(&r->message);
    buf_put(&r->message, buf_str(&w->stage));
    r->done = done;
    r->total = total;
    if (handover_put(&w->handover))
        PostMessageW(w->to, WM_APP_WORK_PROGRESS, 0, 0);
    return true;
}

static DWORD WINAPI work_thread(void *arg)
{
    Work *w = arg;
    const Job *job = &w->job;
    if (job->kind == WORK_REFRESH) {
        w->err = sleepy_picker_refresh(w->picker);
        if (w->err == SLEEPY_OK) {
            Sleep(SETTLE_MS);   // CPU figures need time since the baseline
            w->err = sleepy_picker_update(w->picker);
        }
    } else if (job->kind == WORK_DOWNLOAD) {
        w->err = sleepy_download_symbols(job->pid, work_progress, w);
        if (w->err == SLEEPY_OK)
            w->err = sleepy_picker_load_symbols(w->picker);   // as wx: the new symbols for the locations
    } else if (job->kind == WORK_SYMBOLS) {
        w->err = sleepy_picker_load_symbols(w->picker);
    } else {
        w->err = sleepy_picker_locate(w->picker, job->tids, job->ntids);
    }
    if (w->err != SLEEPY_OK)
        buf_put(&w->error, sleepy_last_error());
    PostMessageW(w->to, WM_APP_WORK_DONE, 0, 0);
    return 0;
}

// ---- Launch dialog -------------------------------------------------------------------------

// true: launch rq->command in rq->cwd (in arena). ERR_CANCELLED in *err when the fiber is.
static bool launch_dialog(HWND owner, Arena *arena, Request *rq, Err *err)
{
    *err = OK;
    Dialog d DEFER(defer_dialog) = { 0 };
    if (dialog_open(owner, STR(L"Launch an EXE"), 560, 170, true, &d) != OK) {
        log_line(STR(L"could not open the launch dialog"));
        return false;
    }
    const UiId id_cmd_label = ui_id(STR(L"cmd label")), id_cmd = ui_id(STR(L"command")),
               id_cmd_pick = ui_id(STR(L"pick command")), id_cwd_label = ui_id(STR(L"cwd label")),
               id_cwd = ui_id(STR(L"directory")), id_cwd_pick = ui_id(STR(L"pick directory")),
               id_gap = ui_id(STR(L"gap")), id_launch = ui_id(STR(L"launch")), id_cancel = ui_id(STR(L"cancel"));
    const Want wants[] = { { d.hwnd, WM_CLOSE, WM_CLOSE, 0 }, { d.hwnd, WM_COMMAND, WM_COMMAND, IDOK } };
    static const FileDialog pick_exe = { FD_OPEN, STR_INIT(L"Choose an executable to launch"), STR_INIT(L""),
                                         STR_INIT(L"exe"), STR_INIT(L"Executable files (*.exe)"), STR_INIT(L"*.exe"), true };
    static const FileDialog pick_dir = { FD_FOLDER, STR_INIT(L"Choose the working directory"), STR_INIT(L""),
                                         STR_INIT(L""), STR_INIT(L""), STR_INIT(L""), false };
    BUF(cmd, COMMAND_CAP);
    BUF(cwd, PATH_CAP);
    buf_put(&cmd, g_settings.prev_launch_path);
    buf_put(&cwd, g_settings.prev_launch_cwd);
    UiPane *p = d.pane;
    for (bool first = true;; first = false) {
        ui_begin(p);
        ui_row(p, UI_FIT, UI_PAD);
        ui_label(p, id_cmd_label, STR(L"Enter a command to execute, with any additional arguments."));
        ui_row(p, UI_FIT, UI_PAD);
        ui_edit(p, id_cmd, &cmd, STR(L"Command"), STR(L""));
        ui_width(p, UI_PX(28));
        bool pick_cmd = ui_button(p, id_cmd_pick, STR(L"..."));
        ui_row(p, UI_FIT, UI_PAD);
        ui_label(p, id_cwd_label, STR(L"Working directory."));
        ui_row(p, UI_FIT, UI_PAD);
        ui_edit(p, id_cwd, &cwd, STR(L"Working directory"), STR(L""));
        ui_width(p, UI_PX(28));
        bool pick_cwd = ui_button(p, id_cwd_pick, STR(L"..."));
        ui_row(p, UI_FIT, UI_PAD);
        ui_width(p, UI_GROW);
        ui_label(p, id_gap, STR(L""));
        ui_default(p);
        bool launch = ui_button(p, id_launch, STR(L"&Launch"));
        bool cancel = ui_button(p, id_cancel, STR(L"Cancel"));
        ui_end(p);
        if (first) {
            ui_focus(p, id_cmd);
            SendMessageW(ui_hwnd(p, id_cmd), EM_SETSEL, 0, -1);   // as wx: the last command, selected
        }

        if (pick_cmd || pick_cwd) {
            Path path;
            Err e = filedlg_run(d.hwnd, pick_cmd ? &pick_exe : &pick_dir, &path);
            if (e == OK && pick_cmd) {
                buf_clear(&cmd);
                buf_printf(&cmd, "\"%.*ls\"", STR_ARG(path_str(&path)));
            } else if (e == OK) {
                buf_clear(&cwd);
                buf_put(&cwd, path_str(&path));
            } else if (e != ERR_CANCELLED) {
                log_line(STR(L"the file dialog failed"));
            }
            ui_redraw(p);
        }
        Msg *m = NULL;
        if (!launch && !cancel && ui_next(p, WANTS(wants), &m) != OK) {
            *err = ERR_CANCELLED;
            return false;
        }
        if (cancel || (m && m->msg == WM_CLOSE))
            return false;
        if ((launch || m) && str_trim(buf_str(&cmd)).len) {
            Str c = str_trim(buf_str(&cmd)), w = str_trim(buf_str(&cwd));
            if (str_copy(arena, c, &rq->command) != OK || str_copy(arena, w, &rq->cwd) != OK ||
                str_copy(&g_settings_arena, c, &g_settings.prev_launch_path) != OK ||
                str_copy(&g_settings_arena, w, &g_settings.prev_launch_cwd) != OK) {
                log_line(STR(L"could not keep the command"));
                return false;
            }
            rq->kind = REQ_LAUNCH;
            rq->delay_s = g_cmdline.delay_s;   // as wx: /d applies to a launch from the menu too
            return true;
        }
    }
}

// ---- Picker --------------------------------------------------------------------------------

// Starts job now, or as next when the running one is done.
static Err start_work(Work *w, HANDLE *thread, const Job *job)
{
    if (*thread) {
        w->next = *job;
        return OK;
    }
    w->job = *job;
    w->next.kind = WORK_NONE;
    w->err = SLEEPY_OK;
    handover_init(&w->handover);
    buf_clear(&w->error);
    buf_clear(&w->stage);
    *thread = CreateThread(NULL, 0, work_thread, w, 0, NULL);
    return *thread ? OK : ERR_WIN32;
}

// rq->kind REQ_NONE: closed without a capture.
static Err picker(Arena *arena, Request *rq)
{
    SleepyPicker *sp DEFER(defer_picker_free) = NULL;
    if (sleepy_picker_new(&sp) != SLEEPY_OK) {
        log_line(sleepy_last_error());
        return ERR_CORE;
    }
    Arena pa DEFER(defer_arena_release) = { 0 }, ta DEFER(defer_arena_release) = { 0 },
          sa DEFER(defer_arena_release) = { 0 };
    if (arena_init(&pa, 1 << 20) != OK || arena_init(&ta, 1 << 20) != OK || arena_init(&sa, 256 << 10) != OK)
        return ERR_FULL;
    Picker pk = { .picker = sp, .pa = &pa, .ta = &ta, .sa = &sa, .psort = 2, .tsort = 1 };
    array_init(&pk.porder, &pa);
    array_init(&pk.torder, &ta);
    array_init(&pk.tsel, &sa);

    Dialog d DEFER(defer_dialog) = { 0 };
    Err e = dialog_open(g_main, STR(L"" APPNAME L" - Profile"), 900, 520, true, &d);
    if (e != OK)
        return e;
    Work work = { .picker = sp, .to = d.hwnd };
    work.error = (Buf){ 0, false, COUNTOF(work.error_mem), work.error_mem };
    work.stage = (Buf){ 0, false, COUNTOF(work.stage_mem), work.stage_mem };
    for (int i = 0; i < 3; i++)
        work.reports[i].message = (Buf){ 0, false, COUNTOF(work.reports[i].message_mem), work.reports[i].message_mem };
    HANDLE thread DEFER(defer_join) = NULL;

    const UiId id_plabel = ui_id(STR(L"processes label")), id_tlabel = ui_id(STR(L"threads label")),
               id_procs = ui_id(STR(L"processes")), id_threads = ui_id(STR(L"threads")),
               id_refresh = ui_id(STR(L"refresh")), id_download = ui_id(STR(L"download")),
               id_gap1 = ui_id(STR(L"gap 1")), id_timed = ui_id(STR(L"timed")), id_seconds = ui_id(STR(L"seconds")),
               id_gap2 = ui_id(STR(L"gap 2")), id_all = ui_id(STR(L"all")), id_selected = ui_id(STR(L"selected")),
               id_status = ui_id(STR(L"status")), id_bar = ui_id(STR(L"bar")), id_update = ui_id(STR(L"update"));
    const Want wants[] = {
        { d.hwnd, WM_CLOSE, WM_CLOSE, 0 },
        { d.hwnd, WM_COMMAND, WM_COMMAND, IDOK },
        { d.hwnd, WM_COMMAND, WM_COMMAND, IDC_DIALOG_REFRESH },
        { d.hwnd, WM_APP_WORK_PROGRESS, WM_APP_WORK_DONE, 0 },
        { g_main, WM_APP_OPENED, WM_APP_OPENED, 0 },
    };
    BUF(seconds, 12);
    buf_put(&seconds, STR(L"100"));
    BUF(status, 512);   // cut when too long
    bool timed = false, first_refresh = true, refresh = true;
    int permille = -1;
    UiPane *p = d.pane;
    pk.pane = p;
    pk.id_procs = id_procs;
    pk.id_threads = id_threads;
    for (;;) {
        if (refresh) {
            // The lists stay empty while it runs: what they show is not valid until it ends.
            refresh = false;
            pk.procs = (SleepyProcesses){ 0 };
            sort_procs(&pk);
            pk.threads = (SleepyProcThreads){ 0 };
            arena_reset(&ta, 0);
            array_init(&pk.torder, &ta);
            ui_list_reselect(p, id_threads);
            permille = -1;
            buf_clear(&status);
            buf_put(&status, STR(L"Reading the processes..."));
            e = start_work(&work, &thread, &(Job){ .kind = WORK_REFRESH });
            if (e != OK)
                return e;
        }
        bool busy = (thread != NULL && work.job.kind != WORK_LOCATE) || work.next.kind != WORK_NONE, can_profile = !busy && pk.pid && pk.torder.count && !g_job_active;
        ui_begin(p);
        ui_row(p, UI_FIT, UI_PAD);
        ui_width(p, UI_PCT(60));
        ui_label(p, id_plabel, STR(L"Select a process to profile:"));
        ui_width(p, UI_PCT(40));
        ui_label(p, id_tlabel, STR(L"Select thread(s) to profile (Ctrl+click for several):"));
        ui_row(p, UI_GROW, UI_PAD);
        ui_width(p, UI_PCT(60));
        UiListEvent pe = ui_list(p, id_procs, &(UiList){
            .name = STR(L"Processes"), .ncolumns = COUNTOF(proc_columns), .columns = proc_columns,
            .rows = pk.porder.count, .select = row_of(&pk, pk.pid),
            .reveal = row_of(&pk, pk.pid), .sort_col = pk.psort, .sort_asc = pk.pasc, .cell = proc_cell, .ctx = &pk,
            .column_state = g_settings.columns ? &g_settings.columns[COLS_PROCESSES] : NULL });
        ui_width(p, UI_PCT(40));
        UiListEvent te = ui_list(p, id_threads, &(UiList){
            .name = STR(L"Threads"), .ncolumns = COUNTOF(thread_columns), .columns = thread_columns, .multi = true,
            .rows = pk.torder.count, .selected = thread_selected, .reveal = -1,
            .sort_col = pk.tsort, .sort_asc = pk.tasc, .cell = thread_cell, .ctx = &pk,
            .column_state = g_settings.columns ? &g_settings.columns[COLS_THREADS] : NULL });
        ui_row(p, UI_FIT, UI_PAD);
        ui_enabled(p, !busy);
        ui_tip(p, STR(L"Refreshes the list of processes and threads."));
        ui_icon(p, PNG_REFRESH, false);
        refresh = ui_button(p, id_refresh, STR(L"Refresh"));
        ui_enabled(p, !busy && pk.pid);
        ui_tip(p, STR(L"Downloads symbols from a remote symbol server."));
        ui_icon(p, PNG_DOWNLOAD, false);
        bool download = ui_button(p, id_download, STR(L"Download"));
        ui_enabled(p, true);
        ui_width(p, UI_GROW);
        ui_label(p, id_gap1, STR(L""));
        ui_check(p, id_timed, STR(L"Profile for set time (s)"), &timed);
        ui_enabled(p, timed);
        ui_width(p, UI_PX(60));
        ui_tip(p, STR(L"When enabled, this will limit the profile to run for a set time in seconds."));
        ui_edit(p, id_seconds, &seconds, STR(L"Seconds to profile"), STR(L""));
        ui_enabled(p, true);
        ui_width(p, UI_GROW);
        ui_label(p, id_gap2, STR(L""));
        ui_enabled(p, can_profile);
        ui_tip(p, STR(L"Begins profiling all threads in the selected process."));
        ui_default(p);
        ui_icon(p, PNG_PROFILEALL, false);
        bool all = ui_button(p, id_all, STR(L"Profile &All"));
        bool any_thread = false;   // as wx: Profile Selected waits for a selected thread
        for (int r = 0; !any_thread && r < pk.torder.count; r++)
            any_thread = ui_list_selected(p, id_threads, r);
        ui_enabled(p, can_profile && any_thread);
        ui_tip(p, STR(L"Begins profiling selected threads."));
        ui_icon(p, PNG_PROFILESEL, false);
        bool selected = ui_button(p, id_selected, STR(L"Profile &Selected"));
        ui_enabled(p, true);
        ui_row(p, UI_FIT, UI_PAD);
        ui_width(p, UI_GROW);
        ui_label(p, id_status, buf_str(&status));
        if (busy) {
            ui_width(p, UI_PX(160));
            ui_progress(p, id_bar, permille);
        }
        bool update = ui_timer(p, id_update);
        ui_end(p);

        if (pe.selected >= 0 && pe.selected < pk.porder.count && !busy) {
            select_process(&pk, pk.procs.items[pk.porder.items[pe.selected]].pid);
            if (pk.pid) {   // as wx: its symbols, for the threads' locations
                buf_clear(&status);
                buf_put(&status, STR(L"Loading symbols..."));
                permille = -1;
                if (start_work(&work, &thread, &(Job){ .kind = WORK_SYMBOLS }) != OK)
                    log_line(STR(L"could not start the worker thread"));
            }
            ui_redraw(p);
        }
        if ((pe.sort >= 0 || te.sort >= 0) && !busy) {
            if (pe.sort >= 0) {
                pk.pasc = pe.sort == pk.psort ? !pk.pasc : pe.sort == 0;
                pk.psort = pe.sort;
                sort_procs(&pk);
            } else {
                pk.tasc = te.sort == pk.tsort ? !pk.tasc : te.sort == 0 || te.sort == 4;
                pk.tsort = te.sort;
                load_threads(&pk, true);
            }
            ui_redraw(p);
        }
        if (update && !busy) {
            if (sleepy_picker_update(sp) != SLEEPY_OK || sleepy_picker_processes(sp, &pk.procs) != SLEEPY_OK)
                log_line(sleepy_last_error());
            load_threads(&pk, true);   // as wx: sorted again each second
            if (!thread && pk.pid && pk.torder.count) {   // the first rows' locations, as wx's
                Job job = { .kind = WORK_LOCATE };
                for (int r = 0; r < pk.torder.count && job.ntids < LOCATE_MAX; r++)
                    job.tids[job.ntids++] = pk.threads.items[pk.torder.items[r]].tid;
                if (start_work(&work, &thread, &job) != OK)
                    log_line(STR(L"could not start the worker thread"));
            }
            ui_redraw(p);
        }
        if (update)
            ui_timer_start(p, id_update, UPDATE_MS);
        if (refresh) {
            ui_redraw(p);
            continue;
        }
        if (download && !busy && pk.pid) {
            buf_clear(&status);
            buf_put(&status, STR(L"Downloading symbols..."));
            permille = -1;
            if (start_work(&work, &thread, &(Job){ .kind = WORK_DOWNLOAD, .pid = pk.pid }) != OK)
                log_line(STR(L"could not start the worker thread"));
            ui_redraw(p);
        }

        Msg *m = NULL;
        bool act = all || selected || pe.activated >= 0 || te.activated >= 0;
        if (!act && ui_next(p, WANTS(wants), &m) != OK)
            return ERR_CANCELLED;
        if (m && m->msg == WM_CLOSE)
            return OK;
        if (m && m->msg == WM_APP_OPENED)
            return OK;   // a capture was opened from the main window
        if (m && m->msg == WM_COMMAND && m->wp == IDC_DIALOG_REFRESH) {
            refresh = !busy;   // F5, as wx's Tools > Refresh
            continue;
        }
        if (m && m->msg == WM_APP_WORK_PROGRESS) {
            (void)handover_take(&work.handover);
            const Report *r = &work.reports[work.handover.front];
            buf_clear(&status);
            buf_put(&status, buf_str(&r->message));
            permille = r->total > 0 ? (int)((long long)r->done * 1000 / r->total) : -1;
            continue;
        }
        if (m && m->msg == WM_APP_WORK_DONE) {
            WaitForSingleObject(thread, INFINITE);
            CloseHandle(thread);
            thread = NULL;
            if (work.job.kind == WORK_LOCATE) {
                if (work.err != SLEEPY_OK)
                    log_line(buf_str(&work.error));
                if (work.next.kind == WORK_NONE)
                    load_threads(&pk, true);
                else if (start_work(&work, &thread, &work.next) != OK)   // it supersedes the locate's rows
                    log_line(STR(L"could not start the worker thread"));
                continue;
            }
            buf_clear(&status);
            if (work.err != SLEEPY_OK) {
                buf_put(&status, buf_str(&work.error));
                log_line(buf_str(&work.error));
            } else if (work.job.kind == WORK_DOWNLOAD) {
                buf_put(&status, STR(L"Symbols downloaded."));
            }
            if (work.job.kind == WORK_DOWNLOAD)
                load_threads(&pk, true);   // as wx: the thread list again after a download
            if (work.job.kind == WORK_REFRESH) {
                // The lists were empty while it ran; the picker kept the selection if the process is still there.
                pk.procs = (SleepyProcesses){ 0 };
                if (work.err == SLEEPY_OK && sleepy_picker_processes(sp, &pk.procs) != SLEEPY_OK)
                    log_line(sleepy_last_error());
                sort_procs(&pk);
                unsigned pid = row_of(&pk, pk.pid) >= 0 ? pk.pid : 0;
                for (int r = 0; first_refresh && !pid && g_settings.prev_process.len && r < pk.porder.count; r++)
                    if (str_eq_nocase(pk.procs.items[pk.porder.items[r]].name, g_settings.prev_process))
                        pid = pk.procs.items[pk.porder.items[r]].pid;
                first_refresh = false;
                select_process(&pk, pid);
                if (pk.pid) {
                    buf_put(&status, STR(L"Loading symbols..."));
                    if (start_work(&work, &thread, &(Job){ .kind = WORK_SYMBOLS }) != OK)
                        log_line(STR(L"could not start the worker thread"));
                }
                ui_timer_start(p, id_update, UPDATE_MS);
                g_picker_refreshes++;
            }
            continue;
        }
        if (!act && !m)
            continue;

        // Profile: All (and Enter), or Selected (and a double click).
        int limit = -1;
        if (timed && (str_to_int(str_trim(buf_str(&seconds)), &limit) != OK || limit < 1)) {
            buf_clear(&status);
            buf_put(&status, STR(L"The time to profile must be a whole number of seconds, at least 1."));
            ui_redraw(p);
            continue;
        }
        if (!timed)
            limit = -1;
        rq->time_limit_s = limit;
        if (!can_profile)
            continue;
        int row = row_of(&pk, pk.pid);
        if (row < 0)
            continue;
        rq->kind = REQ_ATTACH;
        rq->pid = pk.pid;
        rq->follow = !selected && pe.activated < 0 && te.activated < 0;
        rq->ntids = 0;
        if (!rq->follow) {
            unsigned *tids = ARENA_NEW(arena, unsigned, pk.torder.count + 1);
            if (!tids)
                return ERR_FULL;
            int n = 0;
            for (int r = 0; r < pk.torder.count; r++)
                if (ui_list_selected(p, id_threads, r))
                    tids[n++] = pk.threads.items[pk.torder.items[r]].tid;
            rq->tids = tids;
            rq->ntids = n;   // none selected: all of them
        }
        if (str_copy(&g_settings_arena, pk.procs.items[pk.porder.items[row]].name, &g_settings.prev_process) != OK)
            log_line(STR(L"could not keep the process name"));
        return OK;
    }
}

// ---- Capture window ------------------------------------------------------------------------

// ctx is the capture window: the last notification can come after the window and this fiber's
// frame are gone, and a post to a window that is gone is dropped.
static void session_notify(void *ctx)
{
    PostMessageW((HWND)ctx, WM_APP_SESSION, 0, 0);
}

// *done: the finished session, the caller's; NULL when it failed (*failed) or was aborted.
static Err capture(const Request *rq, SleepySession **done, bool *failed)
{
    *done = NULL;
    *failed = false;
    Dialog d DEFER(defer_dialog) = { 0 };
    Err e = dialog_open(g_main, STR(L"" APPNAME L" - profiling"), 440, 110, true, &d);
    if (e != OK)
        return e;
    SleepySession *s = NULL;
    SleepyErr se = rq->kind == REQ_LAUNCH
        ? sleepy_session_launch(&(SleepyLaunchOptions){ rq->command, rq->cwd, rq->delay_s, rq->time_limit_s },
                                session_notify, d.hwnd, &s)
        : sleepy_session_attach(&(SleepyAttachOptions){ rq->pid, rq->follow, rq->delay_s, rq->time_limit_s, rq->ntids,
                                                        rq->tids }, session_notify, d.hwnd, &s);
    if (se != SLEEPY_OK) {
        dialog_close(&d);
        d.hwnd = NULL;
        log_line(sleepy_last_error());
        if (!rq->console)
            popup(POPUP_ERROR, STR(L"" APPNAME), STR(L""), sleepy_last_error());
        else if (!g_cmdline.quiet)
            out_line(sleepy_last_error());
        g_sessions_done++;
        *failed = true;
        return OK;
    }
    const UiId id_text = ui_id(STR(L"text")), id_bar = ui_id(STR(L"bar")), id_pause = ui_id(STR(L"pause")),
               id_gap = ui_id(STR(L"gap")), id_skip = ui_id(STR(L"skip")), id_stop = ui_id(STR(L"stop")),
               id_abort = ui_id(STR(L"abort"));
    bool skipped = false;
    const Want wants[] = {
        { d.hwnd, WM_APP_SESSION, WM_APP_SESSION, 0 },
        { d.hwnd, WM_CLOSE, WM_CLOSE, 0 },
        { d.hwnd, WM_COMMAND, WM_COMMAND, IDOK },
    };
    UiPane *p = d.pane;
    bool shown_paused = false;
    SleepyStatus st;
    for (;;) {
        sleepy_session_status(s, &st);
        g_session_state = st.state;
        if (st.state == SLEEPY_DONE || st.state == SLEEPY_FAILED || st.state == SLEEPY_CANCELLED)
            break;
        BUF(text, 256);   // cut when too long
        if (st.text.len)
            buf_put(&text, st.text);
        else if (st.state == SLEEPY_STARTING)
            buf_put(&text, STR(L"Waiting..."));
        else if (st.time_limit_s < 0)
            buf_printf(&text, "%d samples, %.1fs elapsed, %d threads running", st.samples, st.elapsed_s,
                       st.threads_running);
        else
            buf_printf(&text, "%d samples, %.1fs/%ds elapsed, %d threads running", st.samples, st.elapsed_s,
                       st.time_limit_s, st.threads_running);
        int permille = st.state == SLEEPY_SAVING ? st.progress_permille
                     : st.state == SLEEPY_SAMPLING && st.time_limit_s > 0 ? (int)(st.elapsed_s * 1000 / st.time_limit_s)
                     : st.paused ? 0 : -1;
        ui_begin(p);
        ui_row(p, UI_FIT, UI_PAD);
        ui_width(p, UI_GROW);
        ui_label(p, id_text, buf_str(&text));
        ui_row(p, UI_PX(28), UI_PAD);
        ui_progress(p, id_bar, permille);
        ui_row(p, UI_FIT, UI_PAD);
        ui_enabled(p, st.state == SLEEPY_SAMPLING);
        ui_tip(p, st.paused ? STR(L"Resume") : STR(L"Pause"));
        ui_icon(p, st.paused ? PNG_GO : PNG_PAUSE, true);
        bool pause = ui_button(p, id_pause, st.paused ? STR(L"&Resume") : STR(L"&Pause"));
        ui_enabled(p, true);
        ui_width(p, UI_GROW);
        ui_label(p, id_gap, STR(L""));
        bool skip = false;
        if (rq->delay_s > 0 && st.state == SLEEPY_STARTING) {
            ui_enabled(p, !skipped);
            ui_tip(p, STR(L"Skip the delay and start profiling now."));
            skip = ui_button(p, id_skip, STR(L"S&kip"));
        }
        ui_enabled(p, st.state != SLEEPY_SAVING);
        ui_tip(p, STR(L"Stop profiling and display collected results."));
        bool stop = ui_button(p, id_stop, STR(L"&Stop"));
        ui_enabled(p, true);
        ui_tip(p, STR(L"Stop profiling, discard collected results, and exit."));
        bool abort = ui_button(p, id_abort, STR(L"&Abort"));
        ui_end(p);
        if (shown_paused != st.paused) {
            SetWindowTextW(d.hwnd, st.paused ? L"" APPNAME L" - paused" : L"" APPNAME L" - profiling");
            shown_paused = st.paused;
        }

        if (pause)
            sleepy_session_pause(s, !st.paused);
        if (skip) {
            sleepy_session_skip_delay(s);
            skipped = true;
        }
        if (stop)
            sleepy_session_stop(s);
        if (abort)
            sleepy_session_cancel(s);
        if (pause || skip || stop || abort)
            ui_redraw(p);
        Msg *m;
        if (ui_next(p, WANTS(wants), &m) != OK) {
            sleepy_session_free(s);
            return ERR_CANCELLED;
        }
        if (m && m->msg == WM_CLOSE)
            sleepy_session_cancel(s);
        else if (m && m->msg == WM_COMMAND)
            sleepy_session_stop(s);
    }
    dialog_close(&d);
    d.hwnd = NULL;
    g_sessions_done++;
    if (st.state == SLEEPY_DONE) {
        *done = s;
        return OK;
    }
    if (st.state == SLEEPY_FAILED) {
        *failed = true;
        BUF(reason, 1024);   // the text goes with the session
        buf_put(&reason, st.text.len ? st.text : STR(L"The capture failed."));
        log_line(buf_str(&reason));
        sleepy_session_free(s);
        if (!rq->console)
            popup(POPUP_ERROR, STR(L"" APPNAME), STR(L""), buf_str(&reason));
        else if (!g_cmdline.quiet)
            out_buf(&reason);
        return OK;
    }
    sleepy_session_free(s);
    return OK;
}

Err profile_fiber(void *arg)
{
    (void)arg;
    const Want wants[] = {
        { g_main, WM_APP_PICKER, WM_APP_PICKER, 0 },
        { g_main, WM_COMMAND, WM_COMMAND, IDM_ATTACH },
        { g_main, WM_COMMAND, WM_COMMAND, IDM_LAUNCH },
        { g_main, WM_COMMAND, WM_COMMAND, IDM_OPTIONS },
    };
    // /r or /a: that capture first, without the picker.
    bool from_cmdline = g_cmdline.run.len || g_cmdline.pid;
    for (;; from_cmdline = false) {
        int ask = IDM_ATTACH;   // the picker; IDM_LAUNCH: the launch dialog, also after a failed capture
        if (!from_cmdline) {
            Msg *m = ui_wait(WANTS(wants));
            if (!m)
                return OK;
            if (m->msg == WM_COMMAND) {
                ask = LOWORD(m->wp);
                menu_note(ask);
            }
            if (ask == IDM_OPTIONS) {
                if (options_dialog(g_main) == ERR_CANCELLED)
                    return OK;
                continue;
            }
        }
        for (bool again = true; again;) {
            Arena arena DEFER(defer_arena_release) = { 0 };
            if (arena_init(&arena, 1 << 20) != OK)
                break;
            Request rq = { 0 };
            Err e = OK;
            if (from_cmdline) {
                // As wx: no new threads followed; /thread names them, else the attach mode chooses.
                rq = (Request){ .kind = g_cmdline.run.len ? REQ_LAUNCH : REQ_ATTACH, .console = true,
                                .delay_s = g_cmdline.delay_s, .time_limit_s = g_cmdline.time_limit_s,
                                .pid = g_cmdline.pid, .ntids = g_cmdline.nthreads, .tids = g_cmdline.threads,
                                .command = g_cmdline.run, .cwd = STR(L"") };
            } else if (ask == IDM_LAUNCH) {
                rq.time_limit_s = -1;
                if (!launch_dialog(g_main, &arena, &rq, &e)) {
                    if (e == ERR_CANCELLED)
                        return OK;
                    break;
                }
            } else {
                e = picker(&arena, &rq);
                if (e == ERR_CANCELLED)
                    return OK;
                if (e != OK) {
                    log_line(STR(L"could not show the picker"));
                    break;
                }
                if (rq.kind == REQ_NONE) {
                    if (g_cmdline.save.len)
                        PostMessageW(g_main, WM_CLOSE, 0, 0);   // /o: nothing to save, and no window to stay in
                    break;
                }
            }
            SleepySession *s = NULL;
            bool failed;
            e = capture(&rq, &s, &failed);
            if (e == ERR_CANCELLED)
                return OK;
            if (e != OK) {
                log_line(STR(L"could not show the capture window"));
                break;
            }
            again = !s && !from_cmdline;
            if (s && g_cmdline.save.len) {
                // /o: saved, and the program ends without showing it; /flamegraph writes folded
                // stacks for flamegraph.pl instead of the profile file.
                SleepyErr se = SLEEPY_OK;
                if (g_cmdline.flamegraph) {
                    SleepyCapture *cap = NULL;
                    se = sleepy_session_open_result(s, g_settings.collapse_os != 0, NULL, NULL, &cap);
                    if (se == SLEEPY_OK)
                        se = sleepy_capture_export_flamegraph(cap, g_cmdline.save);
                    sleepy_capture_close(cap);
                } else {
                    se = sleepy_session_save_result(s, g_cmdline.save);
                }
                if (se != SLEEPY_OK) {
                    g_exit_code = 1;
                    log_line(sleepy_last_error());
                    if (!rq.console)
                        popup(POPUP_ERROR, STR(L"" APPNAME), STR(L""), sleepy_last_error());
                    else if (!g_cmdline.quiet)
                        out_line(sleepy_last_error());
                }
                sleepy_session_free(s);
                PostMessageW(g_main, WM_CLOSE, 0, 0);
                again = false;
            } else if (s) {
                PostMessageW(g_main, WM_APP_JOB_REQ, JOB_SESSION, (LPARAM)s);   // open.c opens it and frees the session
            } else if (from_cmdline) {
                // As wx: the program ends when the command line's capture does not finish.
                g_exit_code = failed;
                PostMessageW(g_main, WM_CLOSE, 0, 0);
            }
        }
    }
}
