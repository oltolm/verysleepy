// The file commands: dialogs, worker thread, progress and results.
#include <stdatomic.h>
#include "open.h"
#include "menu.h"
#include "statusbar.h"
#include "settings.h"
#include "filedlg.h"
#include "dialogs.h"
#include "logview.h"
#include "views.h"
#include "layout.h"
#include "appinfo.h"

Path g_job_path;
volatile int g_job_active, g_job_delay_ms, g_jobs_done, g_job_progress, g_job_ticks, g_job_result;

// A progress report, handed whole from the worker to the UI thread.
typedef struct {
    int done, total;
    Buf message;
} Report;

enum { REPORT_FRESH = 4 };   // with a report's index in Job.middle: the UI thread has not taken it

// reports: each is the worker's (back), the UI thread's (front) or on its way (middle). The worker
// fills back and exchanges it for middle, and posts WM_APP_JOB_PROGRESS if the UI thread had
// taken middle; one it had not is replaced, so the latest counts. The UI thread exchanges front
// for middle when the message comes. middle is the only word both touch.
// stage: the worker's, the last stage text, which every report repeats.
typedef struct {
    JobKind kind;
    Arena arena;                 // the job's texts below; released when the job ends
    Path path;
    bool collapse;
    Str name;                    // JOB_OS_FUNCTION / JOB_OS_MODULE: the name, collapsed or not
    bool flag;
    SleepyCapture *capture;      // the open one, for the jobs that work on it
    SleepySession *session;      // JOB_SESSION: the finished session
    SleepyCapture *result;       // JOB_OPEN: the new one
    SleepyErr err;
    Buf error;                   // sleepy_last_error() from the worker's thread
    Report reports[3];
    int back, front;
    volatile LONG middle;
    Buf stage;
    atomic_bool cancel;
} Job;

static inline void defer_job(Job *j) { arena_release(&j->arena); }
static inline void defer_free_session(SleepySession **s) { if (*s) sleepy_session_free(*s); }

static const FileDialog dialogs[] = {
    [JOB_OPEN] = { FD_OPEN, STR_INIT(L"Open File"), STR_INIT(L""), STR_INIT(L"sleepy"),
                   STR_INIT(L"" APPNAME L" Profiles (*.sleepy)"), STR_INIT(L"*.sleepy"), false },
    [JOB_SAVEAS] = { FD_SAVE, STR_INIT(L"Save File As"), STR_INIT(L"capture.sleepy"), STR_INIT(L"sleepy"),
                     STR_INIT(L"" APPNAME L" Profiles (*.sleepy)"), STR_INIT(L"*.sleepy"), false },
    [JOB_CSV] = { FD_SAVE, STR_INIT(L"Export File As"), STR_INIT(L"capture.csv"), STR_INIT(L"csv"),
                  STR_INIT(L"CSV Files (*.csv)"), STR_INIT(L"*.csv"), false },
    [JOB_CALLGRIND] = { FD_SAVE, STR_INIT(L"Export File As"), STR_INIT(L"callgrind.capture"), STR_INIT(L""),
                        STR_INIT(L"Callgrind Files (callgrind.*)"), STR_INIT(L"callgrind.*"), false },
    [JOB_SPEEDSCOPE] = { FD_SAVE, STR_INIT(L"Export File As"), STR_INIT(L"capture.json"), STR_INIT(L"json"),
                         STR_INIT(L"JSON Files (*.json)"), STR_INIT(L"*.json"), false },
    [JOB_FLAMEGRAPH] = { FD_SAVE, STR_INIT(L"Export File As"), STR_INIT(L"flamegraph.txt"), STR_INIT(L"txt"),
                         STR_INIT(L"Folded Stack Files (*.txt)"), STR_INIT(L"*.txt"), false },
};

static const Str verbs[] = {
    [JOB_OPEN] = STR_INIT(L"Opening"), [JOB_SAVEAS] = STR_INIT(L"Saving"),
    [JOB_CSV] = STR_INIT(L"Exporting"), [JOB_CALLGRIND] = STR_INIT(L"Exporting"),
    [JOB_SPEEDSCOPE] = STR_INIT(L"Exporting"), [JOB_FLAMEGRAPH] = STR_INIT(L"Exporting"),
    [JOB_MINIDUMP] = STR_INIT(L"Loading minidump symbols"), [JOB_COLLAPSE] = STR_INIT(L"Reloading"),
    [JOB_OS_FUNCTION] = STR_INIT(L"Reloading"), [JOB_OS_MODULE] = STR_INIT(L"Reloading"),
    [JOB_SESSION] = STR_INIT(L"Opening the capture"),
};

// Called on the worker thread.
static bool job_progress(void *ctx, SleepyStr message, int done, int total)
{
    Job *j = ctx;
    if (g_job_delay_ms)
        Sleep(g_job_delay_ms);
    if (message.len) {
        buf_clear(&j->stage);
        buf_put(&j->stage, message);   // a long stage text is shown cut off
    }
    Report *r = &j->reports[j->back];
    buf_clear(&r->message);
    buf_put(&r->message, buf_str(&j->stage));
    r->done = done;
    r->total = total;
    LONG was = InterlockedExchange(&j->middle, j->back | REPORT_FRESH);
    j->back = was & 3;
    if (!(was & REPORT_FRESH))
        PostMessageW(g_main, WM_APP_JOB_PROGRESS, 0, (LPARAM)j);
    return !atomic_load(&j->cancel);
}

static DWORD WINAPI job_thread(void *p)
{
    Job *j = p;
    Str path = path_str(&j->path);
    switch (j->kind) {
    case JOB_OPEN:
        j->err = sleepy_capture_open(path, j->collapse, job_progress, j, &j->result);
        break;
    case JOB_SAVEAS:
        j->err = sleepy_capture_save_as(j->capture, path);
        break;
    case JOB_CSV:
        j->err = sleepy_capture_export_csv(j->capture, path);
        break;
    case JOB_CALLGRIND:
        j->err = sleepy_capture_export_callgrind(j->capture, path, job_progress, j);
        break;
    case JOB_SPEEDSCOPE:
        j->err = sleepy_capture_export_speedscope(j->capture, path);
        break;
    case JOB_FLAMEGRAPH:
        j->err = sleepy_capture_export_flamegraph(j->capture, path);
        break;
    case JOB_MINIDUMP:
        j->err = sleepy_capture_load_minidump(j->capture, job_progress, j);
        break;
    case JOB_COLLAPSE:
        j->err = sleepy_capture_set_collapse_os(j->capture, j->collapse, job_progress, j);
        break;
    case JOB_OS_FUNCTION:
        j->err = sleepy_capture_set_os_function(j->capture, j->name, j->flag, job_progress, j);
        break;
    case JOB_OS_MODULE:
        j->err = sleepy_capture_set_os_module(j->capture, j->name, j->flag, job_progress, j);
        break;
    case JOB_SESSION:
        j->err = sleepy_session_open_result(j->session, j->collapse, job_progress, j, &j->result);
        break;
    }
    if (j->err != SLEEPY_OK) {
        buf_put(&j->error, sleepy_last_error());   // a long message is shown cut off
    }
    PostMessageW(g_main, WM_APP_JOB_DONE, 0, (LPARAM)j);
    return 0;
}

Err open_fiber(void *arg)
{
    (void)arg;
    Want cmds[7 + MAX_RECENT + 1] = {
        { g_main, WM_COMMAND, WM_COMMAND, IDM_OPEN }, { g_main, WM_COMMAND, WM_COMMAND, IDM_SAVEAS },
        { g_main, WM_COMMAND, WM_COMMAND, IDM_EXP_CSV }, { g_main, WM_COMMAND, WM_COMMAND, IDM_EXP_CALLGRIND },
        { g_main, WM_COMMAND, WM_COMMAND, IDM_EXP_SPEEDSCOPE },
        { g_main, WM_COMMAND, WM_COMMAND, IDM_EXP_FLAMEGRAPH }, { g_main, WM_COMMAND, WM_COMMAND, IDM_MINIDUMP },
    };
    for (int i = 0; i < MAX_RECENT; i++)
        cmds[7 + i] = (Want){ g_main, WM_COMMAND, WM_COMMAND, IDM_RECENT1 + i };
    cmds[7 + MAX_RECENT] = (Want){ g_main, WM_APP_JOB_REQ, WM_APP_JOB_REQ, 0 };
    const Want job_wants[] = {
        { g_main, WM_APP_JOB_PROGRESS, WM_APP_JOB_CANCEL, 0 },   // progress, done, cancel
        { g_main, WM_CLOSE, WM_CLOSE, 0 },
    };

    for (;;) {
        Msg *m = ui_wait(WANTS(cmds));
        if (!m)
            return OK;
        JobKind kind = JOB_OPEN;
        Path path = { 0 };
        SleepySession *session = NULL;
        if (m->msg == WM_APP_JOB_REQ) {
            kind = (JobKind)m->wp;
            path = g_job_path;
            if (kind == JOB_SESSION) {
                session = (SleepySession *)m->lp;
                path = (Path){ 0 };
            } else if (kind != JOB_OPEN && !g_capture) {
                log_line(STR(L"no capture is open"));
                continue;
            }
        } else {
            int id = LOWORD(m->wp);
            menu_note(id);
            if (id >= IDM_RECENT1 && id <= IDM_RECENT9) {
                int i = id - IDM_RECENT1;
                if (i >= g_settings.nrecent)
                    continue;
                path = g_settings.recent[i];
                if (GetFileAttributesW(path_cstr(&path)) == INVALID_FILE_ATTRIBUTES) {
                    // Like wx: a recent file that is gone leaves the list.
                    log_line(STR(L"recent file not found, removed from the list"));
                    recent_remove(&g_settings, i);
                    menu_recent_rebuild();
                    menu_update();
                    continue;
                }
            } else {
                kind = id == IDM_OPEN ? JOB_OPEN : id == IDM_SAVEAS ? JOB_SAVEAS : id == IDM_EXP_CSV ? JOB_CSV
                     : id == IDM_EXP_CALLGRIND ? JOB_CALLGRIND : id == IDM_EXP_SPEEDSCOPE ? JOB_SPEEDSCOPE
                     : id == IDM_EXP_FLAMEGRAPH ? JOB_FLAMEGRAPH : JOB_MINIDUMP;
                if (kind != JOB_OPEN && !g_capture) {
                    log_line(STR(L"no capture is open"));
                    continue;
                }
                if (kind != JOB_MINIDUMP) {
                    Err e = filedlg_run(g_main, &dialogs[kind], &path);
                    if (e == ERR_CANCELLED)
                        continue;
                    if (e != OK) {
                        log_line(STR(L"the file dialog failed"));
                        continue;
                    }
                }
            }
        }
        if (g_job_active) {
            if (session)
                sleepy_session_free(session);
            continue;
        }
        SleepySession *owned DEFER(defer_free_session) = session;
        if (kind == JOB_MINIDUMP)
            dock_show_page(g_dock, PAGE_LOG, false);   // as wx: the symbol loading shows there

        // Run the job on a worker thread and stay on this fiber until it is done.
        bool reload = kind == JOB_MINIDUMP || kind == JOB_COLLAPSE || kind == JOB_OS_FUNCTION || kind == JOB_OS_MODULE;
        Job job DEFER(defer_job) = { .kind = kind, .collapse = g_settings.collapse_os != 0, .flag = g_job_flag != 0,
                                     .capture = g_capture, .session = session, .middle = 1, .back = 2 };
        if (arena_init(&job.arena, 256 << 10) != OK || str_copy(&job.arena, buf_str(&g_job_name), &job.name) != OK ||
            buf_in_arena(&job.arena, 512, &job.error) != OK || buf_in_arena(&job.arena, 160, &job.stage) != OK ||
            buf_in_arena(&job.arena, 160, &job.reports[0].message) != OK ||
            buf_in_arena(&job.arena, 160, &job.reports[1].message) != OK ||
            buf_in_arena(&job.arena, 160, &job.reports[2].message) != OK) {
            log_line(STR(L"could not allocate the job"));
            continue;
        }
        if (!reload)
            job.path = path;
        Str full = path_str(&job.path);
        Str name = str_sub(full, str_rfind_char(full, L'\\') + 1, -1);
        BUF(text, PATH_CAP + 160);   // status texts: cut when too long
        buf_printf(&text, "%.*ls %.*ls...  (Esc cancels)", STR_ARG(verbs[kind]), STR_ARG(name));
        status_set(buf_str(&text));
        status_detail(STR(L""));
        status_progress(true, 0, 0);
        g_job_active = 1;
        if (reload)
            views_detach();   // the worker owns the capture, and a reload replaces the strings the lists show
        menu_update();
        int ticks = g_ticks;
        HANDLE thread DEFER(defer_close_handle) = CreateThread(NULL, 0, job_thread, &job, 0, NULL);
        if (!thread) {
            g_job_active = 0;
            status_progress(false, 0, 0);
            log_line(STR(L"could not start the worker thread"));
            if (reload)
                views_after_job(kind, true);
            show_capture();
            menu_update();
            continue;
        }
        bool closing = false;
        for (;;) {
            Msg *w = ui_wait(WANTS(job_wants));
            if (!w) {
                // Cancelled: the worker stops at its next progress report; a capture it opened is dropped.
                atomic_store(&job.cancel, true);
                WaitForSingleObject(thread, INFINITE);
                g_job_active = 0;
                if (job.err == SLEEPY_OK && (kind == JOB_OPEN || kind == JOB_SESSION) && job.result)
                    sleepy_capture_close(job.result);
                return OK;
            }
            if (w->msg == WM_CLOSE) {
                closing = true;
                atomic_store(&job.cancel, true);
            } else if (w->msg == WM_APP_JOB_CANCEL) {
                atomic_store(&job.cancel, true);
            } else if (w->msg == WM_APP_JOB_PROGRESS) {
                job.front = InterlockedExchange(&job.middle, job.front) & 3;
                const Report *r = &job.reports[job.front];
                int done = r->done, total = r->total;
                buf_clear(&text);
                buf_printf(&text, "%.*ls %.*ls: %.*ls  %s", STR_ARG(verbs[kind]), STR_ARG(name),
                           STR_ARG(buf_str(&r->message)), atomic_load(&job.cancel) ? "(cancelling)" : "(Esc cancels)");
                status_set(buf_str(&text));
                if (total > 0) {
                    BUF(detail, 32);
                    buf_printf(&detail, "%d / %d", done < 0 ? total : done, total);
                    status_detail(buf_str(&detail));
                } else {
                    status_detail(STR(L""));
                }
                status_progress(true, done < 0 ? total : done, total);
                g_job_progress++;
            } else if (w->msg == WM_APP_JOB_DONE) {
                break;
            }
        }
        WaitForSingleObject(thread, INFINITE);
        g_job_active = 0;
        status_progress(false, 0, 0);
        g_job_ticks = g_ticks - ticks;
        g_job_result = (int)job.err;

        if (job.err == SLEEPY_OK) {
            Str p = path_str(&job.path);
            if (kind == JOB_OPEN || kind == JOB_SESSION) {
                views_detach();
                if (g_capture)
                    sleepy_capture_close(g_capture);
                g_capture = job.result;
                if (kind == JOB_OPEN) {
                    recent_add(&g_settings, p);
                    menu_recent_rebuild();
                }
                show_capture();
                PostMessageW(g_main, WM_APP_OPENED, 0, 0);
                SleepyStats st;
                if (sleepy_capture_statistics(g_capture, &st) == SLEEPY_OK) {
                    log_line(st.path);
                    for (int i = 0; i < st.line_count; i++)
                        log_line(st.lines[i]);
                }
            } else if (kind == JOB_SAVEAS) {
                set_title(p);
                status_set(p);
            } else if (reload) {
                show_capture();
                log_line(kind == JOB_MINIDUMP ? STR(L"minidump symbols loaded") : STR(L"capture reloaded"));
            } else {
                buf_clear(&text);
                buf_printf(&text, "Exported %.*ls", STR_ARG(p));
                status_set(buf_str(&text));
            }
            views_after_job(kind, true);
        } else if (job.err == SLEEPY_ERR_CANCELLED) {
            log_line(STR(L"cancelled"));
            views_after_job(kind, false);
            show_capture();
        } else {
            log_line(buf_str(&job.error));
            views_after_job(kind, false);
            show_capture();
            if (!closing)
                popup(POPUP_ERROR, STR(L"" APPNAME), STR(L""), buf_str(&job.error));
        }
        g_jobs_done++;
        menu_update();
        if (closing)
            PostMessageW(g_main, WM_CLOSE, 0, 0);
    }
}
