// Application: state, the messages no fiber waits for, the docking fiber, setup and main.
#include "app.h"
#include "fiber.h"
#include "layout.h"
#include "theme.h"
#include "menu.h"
#include "statusbar.h"
#include "settings.h"
#include "logview.h"
#include "dialogs.h"
#include "open.h"
#include "views.h"
#include "source.h"
#include "autopilot.h"
#include "appinfo.h"
#include "ui.h"
#include "profile.h"
#include "cmdline.h"

int g_dark = 1;
int g_mode_forced, g_mode_cmdline;
volatile int g_force_mode = -1;
HWND g_main, g_status, g_overlay;
HWND volatile g_dialog;
HWND g_tabs[MAX_GROUPS];
HFONT g_font;
int g_ticks;
int g_ready;
int dpi = 96;
SleepyCapture *g_capture;
int g_exit_code;

Page pages[NPAGES] = {
    { STR_INIT(L"Functions"), NULL, PK_PANE }, { STR_INIT(L"Callers"), NULL, PK_LIST },
    { STR_INIT(L"Callees"), NULL, PK_LIST }, { STR_INIT(L"Per Thread Samples"), NULL, PK_LIST },
    { STR_INIT(L"Call Stacks"), NULL, PK_PANE }, { STR_INIT(L"Filters"), NULL, PK_PANE }, { STR_INIT(L"Source"), NULL, PK_SOURCE },
    { STR_INIT(L"Log"), NULL, PK_TEXT },
};

static inline void defer_free_argv(wchar_t ***p) { if (*p) LocalFree(*p); }

void open_url(Str url)
{
    BUF(link, 2100);
    buf_put(&link, url);
    if (g_synthetic)
        log_line(url);   // a browser would take over the desktop
    else if (buf_err(&link) != OK || (INT_PTR)ShellExecuteW(g_main, L"open", buf_cstr(&link), NULL, NULL, SW_SHOWNORMAL) <= 32)
        log_line(STR(L"could not open the link"));
}

void set_title(Str path)
{
    BUF(title, PATH_CAP + 32);   // cut when too long
    if (path.len)
        buf_printf(&title, APPNAME " - %.*ls", STR_ARG(path));
    else
        buf_printf(&title, APPNAME);
    SetWindowTextW(g_main, buf_cstr(&title));
}

void show_capture(void)
{
    SleepyStats st;
    if (!g_capture || sleepy_capture_statistics(g_capture, &st) != SLEEPY_OK) {
        set_title(STR(L""));
        status_set(STR(L"Ready"));
        status_detail(STR(L""));
        return;
    }
    BUF(detail, 64);
    buf_printf(&detail, "Duration %.1f s", st.duration_s);
    set_title(st.path);
    status_set(st.path);
    status_detail(buf_str(&detail));
}

// Keeps the current font when the new one cannot be made.
static Err set_fonts(void)
{
    NONCLIENTMETRICSW ncm = { .cbSize = sizeof ncm };
    if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0, dpi))
        return ERR_WIN32;
    HFONT font = CreateFontIndirectW(&ncm.lfMessageFont);
    if (!font)
        return ERR_WIN32;
    HFONT old = g_font;
    g_font = font;
    SendMessageW(g_status, WM_SETFONT, (WPARAM)g_font, TRUE);
    SendMessageW(GetDlgItem(g_status, IDC_PROGRESS), WM_SETFONT, (WPARAM)g_font, TRUE);
    for (int i = 0; i < 2; i++)
        SendMessageW(g_tabs[i], WM_SETFONT, (WPARAM)g_font, TRUE);
    if (views_set_fonts(g_font) != OK)
        return ERR_WIN32;
    if (old)
        DeleteObject(old);
    return OK;
}

// Window placement and the layout go to the registry with the other settings; the window is
// still there to ask.
static void save_settings(void)
{
    WINDOWPLACEMENT wp = { .length = sizeof wp };
    if (GetWindowPlacement(g_main, &wp)) {
        RECT r;
        bool maximized = wp.showCmd == SW_SHOWMAXIMIZED || (wp.flags & WPF_RESTORETOMAXIMIZED);
        if (maximized || wp.showCmd == SW_SHOWMINIMIZED) {
            // The restored rectangle is in work-area coordinates.
            MONITORINFO mi = { .cbSize = sizeof mi };
            GetMonitorInfoW(MonitorFromWindow(g_main, MONITOR_DEFAULTTONEAREST), &mi);
            r = wp.rcNormalPosition;
            OffsetRect(&r, mi.rcWork.left - mi.rcMonitor.left, mi.rcWork.top - mi.rcMonitor.top);
        } else {
            GetWindowRect(g_main, &r);
        }
        g_settings.maximized = maximized;
        g_settings.x = r.left;
        g_settings.y = r.top;
        g_settings.w = r.right - r.left;
        g_settings.h = r.bottom - r.top;
    }
    // Its own storage: the settings arena is reset around test loads.
    static BUF(layout_text, LAYOUT_MAX);
    buf_clear(&layout_text);
    g_settings.layout = layout_format(&layout_text) == OK ? buf_str(&layout_text) : STR(L"");
    if (settings_save(&g_settings, g_settings_test) != OK)
        out_line(STR(L"-- could not write the settings"));
}

// Messages no fiber waits for. Runs on whichever fiber is current, so it only
// answers from state and never waits.
int common(Msg *m)
{
    if (menu_common(m))   // the UAH menu bar painting and the line under it: paint-like, never deferred
        return 1;
    if (ui_common(m))   // the panes: list rows and colours, sizing, input as events
        return 1;
    if (logview_common(m))   // the core's log messages come from any thread
        return 1;
    if (source_common(m))   // Scintilla's notifications and the source reader's answer
        return 1;
    if (popup_common(m))   // the popup's links and DPI
        return 1;
    if (dialog_common(m))   // the pane dialogs' sizing, focus and DPI
        return 1;
    switch (m->msg) {
    case WM_MENUSELECT:
        if (m->hwnd == g_main)
            menu_select(m);
        return 1;
    case WM_APP_FOCUS:
        SetFocus((HWND)m->wp);
        ui_reply(m, 0);
        return 1;
    case WM_APP_CALL:
        ui_reply(m, ((LRESULT (*)(void *))(void *)m->lp)((void *)m->wp));
        return 1;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORBTN:
        return theme_ctlcolor(m);
    case WM_SIZE:
        if (m->hwnd == g_main)
            layout();
        return 1;
    case WM_SETCURSOR:
        if ((HWND)m->wp == g_main && LOWORD(m->lp) == HTCLIENT) {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(g_main, &p);
            int split = splitter_at(p);
            if (split >= 0) {
                SetCursor(LoadCursorW(NULL, nodes[split].vertical ? IDC_SIZENS : IDC_SIZEWE));
                ui_reply(m, TRUE);
                return 1;
            }
        }
        return 0;
    case WM_DPICHANGED: {
        if (m->hwnd != g_main)
            return 0;
        RECT *r = (RECT *)m->lp;
        int from = dpi;
        dpi = HIWORD(m->wp);
        ui_dpi(from, dpi);
        if (set_fonts() != OK)
            out_printf("-- keeping the old font, error %lu", GetLastError());
        source_dpi();
        SetWindowPos(g_main, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        ui_reply(m, 0);
        return 1;
    }
    case WM_SETTINGCHANGE:
        if (m->hwnd == g_main && str_eq(str_from_win32((const wchar_t *)m->lp, 64), STR(L"ImmersiveColorSet"))) {
            int dark;
            if (g_synthetic && g_force_mode >= 0)
                dark = g_force_mode;
            else if (g_mode_forced)
                return 1;
            else
                dark = theme_system_dark();
            if (dark != g_dark && theme_apply(dark) != OK)
                out_printf("-- theme switch failed, error %lu", GetLastError());
        }
        return 1;
    case WM_APP_SYNC:
        // Once the fibers have had what came before it.
        if (fibers_pending())
            PostMessageW(g_main, WM_APP_SYNC, 0, 0);
        else
            SetEvent(g_sync);
        return 1;
    case WM_NOTIFY: {
        NMHDR *nh = (NMHDR *)m->lp;
        if (m->hwnd != g_main || nh->code != TCN_SELCHANGE)
            return 0;
        for (int i = 0; i < ngroups; i++)
            if (nh->hwndFrom == g_tabs[i]) {
                groups[i].active = TabCtrl_GetCurSel(g_tabs[i]);
                layout();
            }
        return 1;
    }
    case WM_PARENTNOTIFY: {
        // The tab control has not seen the press yet; the drag starts after it has.
        if (m->hwnd != g_main || LOWORD(m->wp) != WM_LBUTTONDOWN)
            return 0;
        POINT p = { GET_X_LPARAM(m->lp), GET_Y_LPARAM(m->lp) };
        for (int i = 0; i < ngroups; i++)
            if (PtInRect(&r_tabs[i], p)) {
                TCHITTESTINFO ht = { { p.x - r_tabs[i].left, p.y - r_tabs[i].top }, 0 };
                int idx = TabCtrl_HitTest(g_tabs[i], &ht);
                if (idx >= 0)
                    PostMessageW(g_main, WM_APP_TABPRESS, MAKEWPARAM(i, idx), m->lp);
            }
        return 1;
    }
    case WM_APPCOMMAND: {
        // The mouse's Back and Forward buttons, as the menu's commands.
        int cmd = GET_APPCOMMAND_LPARAM(m->lp);
        if (m->hwnd != g_main || (cmd != APPCOMMAND_BROWSER_BACKWARD && cmd != APPCOMMAND_BROWSER_FORWARD))
            return 0;
        PostMessageW(g_main, WM_COMMAND, cmd == APPCOMMAND_BROWSER_BACKWARD ? IDM_BACK : IDM_FORWARD, 0);
        ui_reply(m, TRUE);
        return 1;
    }
    case WM_APP_RELAYOUT:
        sync_tabs();
        layout();
        return 1;
    case WM_APP_SAVE_SETTINGS:
        save_settings();
        return 1;
    case WM_CLOSE:
        if (m->hwnd != g_main)
            return 0;
        save_settings();
        DestroyWindow(g_main);
        ui_reply(m, 0);
        return 1;
    case WM_DESTROY:
        if (m->hwnd == g_main) {
            quit = 1;
            PostQuitMessage(0);
        }
        return 1;
    }
    return 0;
}

// ---- Application fibers ----------------------------------------------------

// Fiber: the presses that start drags, and the docking keys.
static Err idle(void *arg)
{
    (void)arg;
    const Want wants[] = {
        { g_main, WM_APP_TABPRESS, WM_APP_TABPRESS, 0 },
        { g_main, WM_LBUTTONDOWN, WM_LBUTTONDOWN, 0 },
        { g_main, WM_APP_DOCKKEY, WM_APP_DOCKKEY, 0 },
    };
    for (;;) {
        Msg *m = ui_wait(WANTS(wants));
        if (!m)
            return OK;
        POINT p = { GET_X_LPARAM(m->lp), GET_Y_LPARAM(m->lp) };
        switch (m->msg) {
        case WM_APP_DOCKKEY: {
            // F6 / Shift+F6 cycle the focus between the groups' active pages, as the dock shows
            // them; Ctrl+Alt+arrow moves the splitter of the nearest split around the focused
            // group that splits along the arrow by 5% of that split.
            int vk = (int)m->wp, back = (int)m->lp & KM_SHIFT;
            if (ngroups < 2 || GetCapture())
                break;
            int order[MAX_GROUPS], n = layout_order(order), cur = -1;
            HWND focus = GetFocus();
            for (int k = 0; k < n; k++) {
                int i = order[k];
                HWND pg = pages[groups[i].page[groups[i].active]].hwnd;
                if (focus == g_tabs[i] || focus == pg || IsChild(pg, focus))
                    cur = k;
            }
            if (vk == VK_F6) {
                int next = order[cur < 0 ? (back ? n - 1 : 0) : (cur + (back ? n - 1 : 1)) % n];
                SetFocus(pages[groups[next].page[groups[next].active]].hwnd);
                break;
            }
            int split = split_around(order[cur < 0 ? 0 : cur], vk == VK_UP || vk == VK_DOWN);
            if (split >= 0) {
                float f = nodes[split].frac + (vk == VK_LEFT || vk == VK_UP ? -0.05f : 0.05f);
                nodes[split].frac = f < 0.1f ? 0.1f : f > 0.9f ? 0.9f : f;
                layout();
            }
            break;
        }
        case WM_APP_TABPRESS:
            if (g_synthetic || (GetKeyState(VK_LBUTTON) & 0x8000))
                drag_tab(&(TabPress){ LOWORD(m->wp), HIWORD(m->wp), p });   // m is not used after this
            break;
        case WM_LBUTTONDOWN: {
            int split = splitter_at(p);
            if (split >= 0)
                drag_splitter(split);
            break;
        }
        }
    }
}

// ---- Setup -----------------------------------------------------------------

// On failure the caller exits; what was already created is left to the process exit.
static Err create_ui(int autorun)
{
    HINSTANCE inst = GetModuleHandleW(NULL);

    Err e = layout_init();
    if (e != OK)
        return e;

    // Placement like the wx window: 75% of the screen, 12.5% in, or what was saved if it is on a monitor.
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    RECT want = { sw / 8, sh / 8, sw / 8 + sw * 3 / 4, sh / 8 + sh * 3 / 4 };
    if (g_settings.w >= 200 && g_settings.h >= 150) {
        RECT saved = { g_settings.x, g_settings.y, g_settings.x + g_settings.w, g_settings.y + g_settings.h };
        if (MonitorFromRect(&saved, MONITOR_DEFAULTTONULL))
            want = saved;
    }
    g_main = CreateWindowExW(0, L"VerySleepy", L"" APPNAME, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                             want.left, want.top, want.right - want.left, want.bottom - want.top,
                             NULL, NULL, inst, NULL);
    if (!g_main)
        return ERR_WIN32;
    e = menu_create();
    if (e != OK || !SetMenu(g_main, g_menu))
        return e != OK ? e : ERR_WIN32;
    dpi = GetDpiForWindow(g_main);
    for (int i = 0; i < MAX_GROUPS; i++) {
        g_tabs[i] = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_CLIPSIBLINGS,
                                    0, 0, 0, 0, g_main, (HMENU)(INT_PTR)(IDC_TABS + i), inst, NULL);
        if (!g_tabs[i])
            return ERR_WIN32;
        BUF(name, 16);
        buf_printf(&name, "Tab group %d", i + 1);
        ui_acc_name(g_tabs[i], buf_str(&name));
    }
    e = views_create(inst);
    if (e != OK)
        return e;
    SendMessageW(pages[PAGE_LOG].hwnd, EM_SETLIMITTEXT, 0, 0);   // 0: as much as the control takes
    e = status_create();
    if (e != OK)
        return e;
    g_overlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                L"VerySleepyOverlay", L"", WS_POPUP, 0, 0, 0, 0, g_main, NULL, inst, NULL);
    if (!g_overlay || !SetLayeredWindowAttributes(g_overlay, 0, 96, LWA_ALPHA))
        return ERR_WIN32;
    e = set_fonts();
    if (e != OK)
        return e;
    if (g_settings.layout.len) {
        e = layout_restore(g_settings.layout);
        if (e != OK)
            out_printf("-- the saved layout is not usable (error %d), using the default", e);
    }
    sync_tabs();
    e = theme_apply(g_dark);
    if (e != OK)
        return e;
    g_ready = 1;
    menu_recent_rebuild();
    menu_update();
    show_capture();
    layout();
    if (!g_cmdline.save.len)   // /o: the capture is saved, never shown
        ShowWindow(g_main, g_settings.maximized && !autorun ? SW_SHOWMAXIMIZED : SW_SHOW);
    SetFocus(pages[groups[0].page[groups[0].active]].hwnd);
    return OK;
}

int main(void)
{
    if (GetEnvironmentVariableW(L"SLEEPY_SILENT_CRASH", NULL, 0))   // as wx: no crash or error boxes, for scripts
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    bool console = out_init();   // the console or pipe the program was started from, if any

    int argc;
    wchar_t **argv DEFER(defer_free_argv) = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv)
        return 1;
    Arena cmdline_arena DEFER(defer_arena_release) = { 0 };   // the command line's texts, for the whole run
    if (arena_init(&cmdline_arena, 1 << 20) != OK)
        return 1;
    BUF(error, 512);
    Err pe = cmdline_parse(argc, argv, &cmdline_arena, &g_cmdline, &error);
    if (pe == ERR_FULL)
        buf_put(&error, STR(L"The command line is too long."));
    if (pe != OK || g_cmdline.help) {
        // As wx: on the console, else in a message box; /q keeps the errors quiet.
        BUF(text, 8192);
        if (pe != OK)
            buf_printf(&text, "%.*ls\r\n\r\n", STR_ARG(buf_str(&error)));
        cmdline_usage(&text);
        if (pe == OK || !g_cmdline.quiet) {
            if (console)
                out_buf(&text);
            else
                MessageBoxW(NULL, buf_cstr(&text), L"" APPNAME, pe == OK ? MB_ICONINFORMATION : MB_ICONERROR);
        }
        return pe == OK ? 0 : 255;
    }
    if (g_cmdline.load.len && g_cmdline.save.len) {
        // /i and /o: a copy, and no window.
        Path from, to;
        if (path_set(&from, g_cmdline.load) == OK && path_set(&to, g_cmdline.save) == OK &&
            CopyFileW(path_cstr(&from), path_cstr(&to), FALSE))
            return 0;
        BUF(text, 2 * PATH_CAP + 64);
        buf_printf(&text, "Saving profile data: could not copy %.*ls to %.*ls (error %lu).",
                   STR_ARG(g_cmdline.load), STR_ARG(g_cmdline.save), GetLastError());
        if (!g_cmdline.quiet && console)
            out_buf(&text);
        else if (!g_cmdline.quiet)
            MessageBoxW(NULL, buf_cstr(&text), L"" APPNAME, MB_ICONERROR);
        return 1;
    }
    int autorun = g_cmdline.autorun, forced_mode = g_cmdline.mode >= 0;
    if (forced_mode)
        g_dark = g_cmdline.mode;
    g_views_only = g_cmdline.views_only;
    g_profile_only = g_cmdline.profile_only;
    g_source_only = g_cmdline.source_only;
    verbose = g_cmdline.verbose;
    Path file = { 0 };
    if (path_set(&file, g_cmdline.load) != OK)
        file.len = 0;   // cannot happen: it is a full path shorter than PATH_CAP

    // Under --auto and --test-settings a separate key is used and removed again; the user's own is not touched.
    g_settings_test = autorun || g_cmdline.test_settings;
    FILETIME real_before = { 0 };
    bool real_existed = autorun && settings_key_time(false, &real_before) == OK;
    if (settings_init() != OK || fibers_init() != OK || logview_init() != OK) {
        out_line(STR(L"startup failed: memory"));
        return 1;
    }
    if (g_settings_test && !settings_delete_test())
        out_line(STR(L"-- could not clear the test key"));
    settings_defaults(&g_settings);
    if (settings_load(&g_settings, g_settings_test) != OK)
        out_line(STR(L"-- could not read the settings"));
    if (autorun)
        g_settings.use_server = 0;   // tests must not reach for the network
    g_mode_forced = g_mode_cmdline = forced_mode;
    if (!forced_mode && g_settings.appearance != APPEAR_SYSTEM) {
        g_dark = g_settings.appearance == APPEAR_DARK;
        g_mode_forced = 1;
    }
    if (!g_mode_forced)
        g_dark = theme_system_dark();

    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) {
        out_line(STR(L"startup failed: COM"));
        return 1;
    }
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES | ICC_STANDARD_CLASSES |
                                             ICC_BAR_CLASSES | ICC_PROGRESS_CLASS | ICC_LINK_CLASS };
    InitCommonControlsEx(&icc);
    g_br_main = CreateSolidBrush(CLR_MAIN);
    g_br_edit = CreateSolidBrush(CLR_EDIT);
    g_br_border = CreateSolidBrush(CLR_BORDER);
    g_br_accent = CreateSolidBrush(CLR_ACCENT);
    g_br_hot = CreateSolidBrush(CLR_TAB_HOT);
    HINSTANCE inst = GetModuleHandleW(NULL);
    if (!g_br_main || !g_br_edit || !g_br_border || !g_br_accent || !g_br_hot || ui_init(inst) != OK) {
        out_printf("startup failed: brushes or panes, Win32 error %lu", GetLastError());
        return 1;
    }
    WNDCLASSW wc = { .lpfnWndProc = wndproc, .hInstance = inst,
                     .hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1)),
                     .hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW),
                     .hbrBackground = g_dark ? g_br_main : (HBRUSH)(COLOR_BTNFACE + 1),
                     .lpszClassName = L"VerySleepy" };
    RegisterClassW(&wc);
    WNDCLASSW dc = wc;
    dc.hbrBackground = g_dark ? g_br_edit : (HBRUSH)(COLOR_BTNFACE + 1);
    dc.lpszClassName = L"VerySleepyDialog";
    RegisterClassW(&dc);
    WNDCLASSW oc = { .lpfnWndProc = DefWindowProcW, .hInstance = inst,
                     .hbrBackground = g_dark ? g_br_accent : GetSysColorBrush(COLOR_HIGHLIGHT),
                     .lpszClassName = L"VerySleepyOverlay" };
    RegisterClassW(&oc);

    if (!ConvertThreadToFiber(NULL)) {
        out_printf("cannot become a fiber, error %lu", GetLastError());
        return 1;
    }
    Err e = create_ui(autorun);
    if (e == OK) {
        // The core's messages go to the Log page from here on, then the settings reach it.
        sleepy_set_log(log_from_core, NULL);
        if (settings_apply(&g_settings) != OK) {
            log_line(sleepy_last_error());
            status_set(STR(L"The profiler core could not start; see the Log"));
        }
    }
    if (e == OK)
        e = scope_spawn(ui_root(), STR(L"idle"), idle, NULL);
    if (e == OK)
        e = scope_spawn(ui_root(), STR(L"menu"), menu_fiber, NULL);
    if (e == OK)
        e = scope_spawn(ui_root(), STR(L"about"), about_fiber, NULL);
    if (e == OK)
        e = scope_spawn(ui_root(), STR(L"open"), open_fiber, NULL);
    if (e == OK)
        e = views_start();
    if (e == OK)
        e = scope_spawn(ui_root(), STR(L"profile"), profile_fiber, NULL);
    if (e == OK && autorun)
        e = scope_spawn(ui_root(), STR(L"heartbeat"), heartbeat_fiber, NULL);
    if (e != OK) {
        out_printf("startup failed: error %d, Win32 error %lu", e, GetLastError());
        return 1;
    }
    start_pending();

    if (file.len) {
        g_job_path = file;
        PostMessageW(g_main, WM_APP_JOB_REQ, JOB_OPEN, 0);
    } else if (!autorun && !g_cmdline.run.len && !g_cmdline.pid) {   // /r and /a: the profile fiber starts it
        PostMessageW(g_main, WM_APP_PICKER, 0, 0);
    }
    if (autorun) {
        g_auto_file = file;
        g_synthetic = 1;
        g_sync = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (!g_sync) {
            out_line(STR(L"cannot create the sync event"));
            return 1;
        }
        CloseHandle(CreateThread(NULL, 0, autopilot, (void *)(UINT_PTR)GetCurrentThreadId(), 0, NULL));
    }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (g_dialog && IsDialogMessageW(g_dialog, &msg))
            continue;
        if (dialog_key(&msg))
            continue;
        // Keys go to the focused child, so the accelerators and the docking keys are caught here.
        if ((msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) && IsWindowEnabled(g_main) &&
            (msg.hwnd == g_main || IsChild(g_main, msg.hwnd))) {
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE && g_job_active) {
                PostMessageW(g_main, WM_APP_JOB_CANCEL, 0, 0);
                continue;
            }
            if (ui_tab_message(&msg))
                continue;
            if (TranslateAcceleratorW(g_main, g_accel, &msg))
                continue;
            int mods = g_synthetic ? g_synth_mods
                     : (GetKeyState(VK_SHIFT) < 0 ? KM_SHIFT : 0) | (GetKeyState(VK_CONTROL) < 0 ? KM_CTRL : 0) |
                       (GetKeyState(VK_MENU) < 0 ? KM_ALT : 0);
            if (msg.wParam == VK_F6 || ((mods & (KM_CTRL | KM_ALT)) == (KM_CTRL | KM_ALT) &&
                                        msg.wParam >= VK_LEFT && msg.wParam <= VK_DOWN)) {
                PostMessageW(g_main, WM_APP_DOCKKEY, msg.wParam, mods);
                continue;
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    sleepy_set_log(NULL, NULL);
    if (g_capture)
        sleepy_capture_close(g_capture);
    fibers_shutdown();
    if (autorun) {
        FILETIME real_after = { 0 };
        bool same = real_existed ? settings_key_time(false, &real_after) == OK &&
                                   CompareFileTime(&real_before, &real_after) == 0
                                 : settings_key_time(false, &real_after) != OK;
        out_line(same ? STR(L"[auto] the real settings key was not written: ok")
                      : STR(L"[auto] the real settings key was not written: FAILED"));
        bool gone = settings_delete_test();
        out_line(gone ? STR(L"[auto] the test key is gone: ok") : STR(L"[auto] the test key is gone: FAILED"));
        if (!same || !gone)
            g_auto_failures++;
        out_printf("[auto] %d check(s) failed", g_auto_failures);
    } else if (g_settings_test && !settings_delete_test()) {
        out_line(STR(L"-- could not remove the test key"));
    }
    ui_shutdown();
    CoUninitialize();
    return autorun ? g_auto_failures != 0 : g_exit_code;
}
