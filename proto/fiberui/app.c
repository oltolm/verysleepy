// Application: state, common() queries, profile/idle fibers, About dialog, setup and main.
#include "app.h"
#include "fiber.h"
#include "layout.h"
#include "theme.h"
#include "menu.h"
#include "autopilot.h"
#include "source.h"

int g_dark = 1;
int g_mode_forced;
volatile int g_force_mode = -1;
HWND g_main, g_start, g_about, g_overlay;
HWND volatile g_dialog;
HWND g_tabs[2];
HFONT g_font;
int g_rows;
int g_ready;
int dpi = 96;

Page pages[NPAGES] = {
    { STR_INIT(L"Functions"), NULL }, { STR_INIT(L"Callers"), NULL }, { STR_INIT(L"Log"), NULL },
    { STR_INIT(L"Source"), NULL }
};

static int clicked(Msg *m, int id)
{
    return m->msg == WM_COMMAND && LOWORD(m->wp) == id && HIWORD(m->wp) == BN_CLICKED;
}

void log_line(Str s)
{
    wchar_t text[256];
    swprintf(text, COUNTOF(text), L"%.*ls\r\n", s.len, s.chars);
    HWND e = pages[2].hwnd;
    int n = GetWindowTextLengthW(e);
    SendMessageW(e, EM_SETSEL, n, n);
    SendMessageW(e, EM_REPLACESEL, FALSE, (LPARAM)text);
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
    HWND all[] = { g_start, g_about, g_tabs[0], g_tabs[1], pages[0].hwnd, pages[1].hwnd, pages[2].hwnd };
    for (int i = 0; i < (int)(sizeof all / sizeof *all); i++)
        SendMessageW(all[i], WM_SETFONT, (WPARAM)g_font, TRUE);
    if (old)
        DeleteObject(old);
    return OK;
}

// Messages no fiber waits for. Runs on whichever fiber is current, so it only
// answers from state and never waits.
int common(Msg *m)
{
    if (menu_common(m))   // the UAH menu bar painting and the line under it: paint-like, never deferred
        return 1;
    if (source_common(m))   // Scintilla's notifications are sent, not posted: answered here, never deferred
        return 1;
    switch (m->msg) {
    case WM_APP_FOCUS:
        SetFocus((HWND)m->wp);
        ui_reply(m, 0);
        return 1;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORBTN:
        return theme_ctlcolor(m);
    case WM_SIZE:
        if (m->hwnd == g_main)
            layout();
        return 1;
    case WM_NOTIFY: {
        NMHDR *nh = (NMHDR *)m->lp;
        if (nh->code == LVN_GETDISPINFOW && (nh->idFrom == IDC_FUNCS || nh->idFrom == IDC_CALLERS)) {
            NMLVDISPINFOW *di = (NMLVDISPINFOW *)m->lp;
            int i = di->item.iItem;
            if (di->item.mask & LVIF_TEXT) {
                if (di->item.iSubItem == 0)
                    swprintf(di->item.pszText, di->item.cchTextMax,
                             nh->idFrom == IDC_FUNCS ? L"func_%d" : L"caller_%d", i);
                else
                    swprintf(di->item.pszText, di->item.cchTextMax, L"%u", (unsigned)(i * 2654435761u) % 1000);
            }
            ui_reply(m, 0);
            return 1;
        }
        return 0;
    }
    case WM_SETCURSOR:
        if ((HWND)m->wp == g_main && LOWORD(m->lp) == HTCLIENT) {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(g_main, &p);
            if (PtInRect(&r_splitter, p)) {
                SetCursor(LoadCursorW(NULL, split_vertical ? IDC_SIZENS : IDC_SIZEWE));
                ui_reply(m, TRUE);
                return 1;
            }
        }
        return 0;
    case WM_DPICHANGED: {
        if (m->hwnd != g_main)   // the About dialog handles its own
            return 0;
        RECT *r = (RECT *)m->lp;
        dpi = HIWORD(m->wp);
        if (set_fonts() != OK)
            printf("-- keeping the old font, error %lu\n", GetLastError());
        source_theme(g_dark);   // margin widths follow the font, which follows the DPI
        SetWindowPos(g_main, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        ui_reply(m, 0);
        return 1;
    }
    case WM_SETTINGCHANGE:
        if (m->hwnd == g_main && m->lp && wcscmp((const wchar_t *)m->lp, L"ImmersiveColorSet") == 0) {
            int dark;
            if (g_synthetic && g_force_mode >= 0)
                dark = g_force_mode;
            else if (g_mode_forced)
                return 1;
            else
                dark = theme_system_dark();
            if (dark != g_dark && theme_apply(dark) != OK)
                printf("-- theme switch failed, error %lu\n", GetLastError());
        }
        return 1;
    case WM_APP_SYNC:
        SetEvent(g_sync);
        return 1;
    case WM_APP_RELAYOUT:
        sync_tabs();
        layout();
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

// Fiber: sample until Stop is clicked.
static void run_profile(void *arg)
{
    (void)arg;
    puts("-- run started");
    log_line(STR(L"run started"));
    SetWindowTextW(g_start, L"Stop");
    SetTimer(g_main, TIMER_SAMPLE, 50, NULL);
    const Want wants[] = {
        { g_main, WM_TIMER, WM_TIMER, TIMER_SAMPLE },
        { g_main, WM_COMMAND, WM_COMMAND, IDC_START },
    };
    for (;;) {
        Msg *m = ui_wait(WANTS(wants));
        if (clicked(m, IDC_START))
            break;
        if (m->msg == WM_TIMER) {
            g_rows += 25;
            ListView_SetItemCountEx(pages[0].hwnd, g_rows, LVSICF_NOSCROLL);
            ListView_SetItemCountEx(pages[1].hwnd, g_rows / 5, LVSICF_NOSCROLL);
        }
    }
    KillTimer(g_main, TIMER_SAMPLE);
    SetWindowTextW(g_start, L"Start");
    log_line(STR(L"run stopped"));
    printf("-- run stopped, %d rows\n", g_rows);
}

// Runs on the idle fiber: a popup window, no nested modal loop.
static void about(void)
{
    int rows = g_rows;
    puts("-- About dialog (a popup driven by the idle fiber)");
    HINSTANCE inst = GetModuleHandleW(NULL);
    Str text = STR(L"No modal loop is running; the idle fiber waits for this dialog's messages.");
    wchar_t buf[128];
    swprintf(buf, COUNTOF(buf), L"%.*ls", text.len, text.chars);

    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    RECT r = { 0, 0, S(320), S(130) };
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    int w = r.right - r.left, h = r.bottom - r.top;
    RECT mr;
    GetWindowRect(g_main, &mr);
    HWND dlg = CreateWindowExW(0, L"FiberUIDialog", L"About", style,
                               (mr.left + mr.right - w) / 2, (mr.top + mr.bottom - h) / 2, w, h,
                               g_main, NULL, inst, NULL);
    // The controls are placed and given their font by the loop below, at the dialog's own DPI.
    HWND label = CreateWindowExW(0, WC_STATICW, buf, WS_CHILD | WS_VISIBLE,
                                 0, 0, 0, 0, dlg, (HMENU)-1, inst, NULL);
    HWND ok = CreateWindowExW(0, WC_BUTTONW, L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                              0, 0, 0, 0, dlg, (HMENU)IDOK, inst, NULL);
    if (!dlg || !label || !ok) {
        if (dlg)
            DestroyWindow(dlg);
        log_line(STR(L"could not create the About dialog"));
        return;
    }
    EnableWindow(g_main, FALSE);
    g_dialog = dlg;
    if (theme_apply(g_dark) != OK)
        log_line(STR(L"could not theme the About dialog"));
    ShowWindow(dlg, SW_SHOW);

    const Want wants[] = {
        { dlg, WM_COMMAND, WM_COMMAND, IDOK },
        { dlg, WM_COMMAND, WM_COMMAND, IDCANCEL },
        { dlg, WM_CLOSE, WM_CLOSE, 0 },
        { dlg, WM_DPICHANGED, WM_DPICHANGED, 0 },
    };
    HFONT font DEFER(defer_delete_font) = NULL;
    int ddpi = GetDpiForWindow(dlg);
    Msg *m;
    for (;;) {
        // Font and layout for ddpi; the old font goes once the controls have the new one.
        NONCLIENTMETRICSW ncm = { .cbSize = sizeof ncm };
        HFONT nf = NULL;
        if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0, ddpi))
            nf = CreateFontIndirectW(&ncm.lfMessageFont);
        if (nf) {
            SendMessageW(label, WM_SETFONT, (WPARAM)nf, TRUE);
            SendMessageW(ok, WM_SETFONT, (WPARAM)nf, TRUE);
            if (font)
                DeleteObject(font);
            font = nf;
        } else {
            log_line(STR(L"could not make the About dialog font"));
        }
        if (!SetWindowPos(label, NULL, MulDiv(16, ddpi, 96), MulDiv(16, ddpi, 96), MulDiv(288, ddpi, 96),
                          MulDiv(60, ddpi, 96), SWP_NOZORDER | SWP_NOACTIVATE) ||
            !SetWindowPos(ok, NULL, MulDiv(224, ddpi, 96), MulDiv(88, ddpi, 96), MulDiv(80, ddpi, 96),
                          MulDiv(28, ddpi, 96), SWP_NOZORDER | SWP_NOACTIVATE))
            log_line(STR(L"could not lay out the About dialog"));
        printf("-- About dialog at %d dpi\n", ddpi);

        m = ui_wait(WANTS(wants));
        if (m->msg != WM_DPICHANGED)
            break;
        ddpi = HIWORD(m->wp);
        const RECT *nr = (const RECT *)m->lp;
        if (!SetWindowPos(dlg, NULL, nr->left, nr->top, nr->right - nr->left, nr->bottom - nr->top,
                          SWP_NOZORDER | SWP_NOACTIVATE))
            log_line(STR(L"could not resize the About dialog"));
        ui_reply(m, 0);
    }
    if (m->msg == WM_CLOSE)
        ui_reply(m, 0);
    EnableWindow(g_main, TRUE);
    DestroyWindow(dlg);
    g_dialog = NULL;
    printf("-- About dialog closed, rows sampled meanwhile: %d\n", g_rows - rows);
}

// Fiber: buttons, tab selection, and the presses that start drags.
static void idle(void *arg)
{
    (void)arg;
    const Want wants[] = {
        { g_main, WM_COMMAND, WM_COMMAND, IDC_START },
        { g_main, WM_COMMAND, WM_COMMAND, IDC_ABOUT },
        { g_main, WM_COMMAND, WM_COMMAND, IDM_ABOUT_CMD },
        { g_main, WM_NOTIFY, WM_NOTIFY, IDC_TABS },
        { g_main, WM_NOTIFY, WM_NOTIFY, IDC_TABS + 1 },
        { g_main, WM_PARENTNOTIFY, WM_PARENTNOTIFY, 0 },
        { g_main, WM_APP_TABPRESS, WM_APP_TABPRESS, 0 },
        { g_main, WM_LBUTTONDOWN, WM_LBUTTONDOWN, 0 },
        { g_main, WM_APP_DOCKKEY, WM_APP_DOCKKEY, 0 },
    };
    for (;;) {
        Msg *m = ui_wait(WANTS(wants));
        POINT p = { GET_X_LPARAM(m->lp), GET_Y_LPARAM(m->lp) };
        switch (m->msg) {
        case WM_APP_DOCKKEY: {
            // F6 / Shift+F6 cycle the focus between the groups' active pages;
            // Ctrl+Alt+arrow along the split moves the splitter by 5% of the dock.
            int vk = (int)m->wp, back = (int)m->lp & KM_SHIFT;
            if (ngroups < 2 || GetCapture())
                break;
            if (vk == VK_F6) {
                HWND focus = GetFocus();
                int cur = -1;
                for (int i = 0; i < ngroups; i++) {
                    HWND pg = pages[groups[i].page[groups[i].active]].hwnd;
                    if (focus == g_tabs[i] || focus == pg || IsChild(pg, focus))
                        cur = i;
                }
                int next = cur < 0 ? (back ? ngroups - 1 : 0) : (cur + (back ? ngroups - 1 : 1)) % ngroups;
                SetFocus(pages[groups[next].page[groups[next].active]].hwnd);
                printf("-- F6: focus to group %d\n", next);
            } else if (split_vertical ? (vk == VK_UP || vk == VK_DOWN) : (vk == VK_LEFT || vk == VK_RIGHT)) {
                float f = split_frac + (vk == VK_LEFT || vk == VK_UP ? -0.05f : 0.05f);
                split_frac = f < 0.1f ? 0.1f : f > 0.9f ? 0.9f : f;
                layout();
                printf("-- splitter at %.2f (keyboard)\n", split_frac);
            }
            break;
        }
        case WM_COMMAND:
            if (clicked(m, IDC_START) && ui_spawn("profile", run_profile, NULL) != OK)
                log_line(STR(L"could not start sampling"));
            if (clicked(m, IDC_ABOUT) || LOWORD(m->wp) == IDM_ABOUT_CMD)
                about();
            break;
        case WM_NOTIFY: {
            NMHDR *nh = (NMHDR *)m->lp;
            for (int i = 0; i < ngroups; i++)
                if (nh->hwndFrom == g_tabs[i] && nh->code == TCN_SELCHANGE) {
                    groups[i].active = TabCtrl_GetCurSel(g_tabs[i]);
                    layout();
                }
            break;
        }
        case WM_PARENTNOTIFY:
            // The tab control has not seen the press yet; start the drag after it has.
            if (LOWORD(m->wp) != WM_LBUTTONDOWN)
                break;
            for (int i = 0; i < ngroups; i++)
                if (PtInRect(&r_tabs[i], p)) {
                    TCHITTESTINFO ht = { { p.x - r_tabs[i].left, p.y - r_tabs[i].top }, 0 };
                    int idx = TabCtrl_HitTest(g_tabs[i], &ht);
                    if (idx >= 0)
                        PostMessageW(g_main, WM_APP_TABPRESS, MAKEWPARAM(i, idx), m->lp);
                }
            break;
        case WM_APP_TABPRESS:
            if (g_synthetic || (GetKeyState(VK_LBUTTON) & 0x8000)) {
                g_press = (TabPress){ LOWORD(m->wp), HIWORD(m->wp), p };
                if (ui_spawn("drag-tab", drag_tab, &g_press) != OK)
                    log_line(STR(L"could not start the tab drag"));
            }
            break;
        case WM_LBUTTONDOWN:
            if (PtInRect(&r_splitter, p) && ui_spawn("drag-splitter", drag_splitter, NULL) != OK)
                log_line(STR(L"could not start the splitter drag"));
            break;
        }
    }
}

// ---- Setup -----------------------------------------------------------------

static HWND make_list(int id, Str first, HINSTANCE inst)
{
    HWND h = CreateWindowExW(0, WC_LISTVIEWW, L"",
                             WS_CHILD | LVS_REPORT | LVS_OWNERDATA,
                             0, 0, 0, 0, g_main, (HMENU)(INT_PTR)id, inst, NULL);
    ListView_SetExtendedListViewStyle(h, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    wchar_t text[64];
    swprintf(text, COUNTOF(text), L"%.*ls", first.len, first.chars);
    LVCOLUMNW col = { .mask = LVCF_TEXT | LVCF_WIDTH, .cx = S(240), .pszText = text };
    ListView_InsertColumn(h, 0, &col);
    col.cx = S(80);
    col.pszText = L"Samples";
    ListView_InsertColumn(h, 1, &col);
    return h;
}

// On failure the caller exits; what was already created is left to the process exit.
static Err create_ui(int autorun)
{
    HINSTANCE inst = GetModuleHandleW(NULL);

    Err e = layout_init();
    if (e != OK)
        return e;

    g_main = CreateWindowExW(0, L"FiberUI", L"Fiber UI prototype", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                             CW_USEDEFAULT, CW_USEDEFAULT, 800, 560, NULL, NULL, inst, NULL);
    if (!g_main)
        return ERR_WIN32;
    e = menu_create();
    if (e != OK || !SetMenu(g_main, g_menu))
        return e != OK ? e : ERR_WIN32;
    dpi = GetDpiForWindow(g_main);
    SetWindowPos(g_main, NULL, 0, 0, S(800), S(560), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    g_start = CreateWindowExW(0, WC_BUTTONW, L"Start", WS_CHILD | BS_PUSHBUTTON,
                              0, 0, 0, 0, g_main, (HMENU)IDC_START, inst, NULL);
    g_about = CreateWindowExW(0, WC_BUTTONW, L"About", WS_CHILD | BS_PUSHBUTTON,
                              0, 0, 0, 0, g_main, (HMENU)IDC_ABOUT, inst, NULL);
    if (!g_start || !g_about)
        return ERR_WIN32;
    for (int i = 0; i < 2; i++) {
        g_tabs[i] = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_CLIPSIBLINGS,
                                    0, 0, 0, 0, g_main, (HMENU)(INT_PTR)(IDC_TABS + i), inst, NULL);
        if (!g_tabs[i])
            return ERR_WIN32;
    }
    pages[0].hwnd = make_list(IDC_FUNCS, STR(L"Function"), inst);
    pages[1].hwnd = make_list(IDC_CALLERS, STR(L"Caller"), inst);
    pages[2].hwnd = CreateWindowExW(0, WC_EDITW, L"",
                                    WS_CHILD | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                                    0, 0, 0, 0, g_main, (HMENU)IDC_LOG, inst, NULL);
    if (!pages[0].hwnd || !pages[1].hwnd || !pages[2].hwnd)
        return ERR_WIN32;
    e = source_create(g_main, IDC_SOURCE, &pages[PAGE_SOURCE].hwnd);
    if (e != OK)
        return e;
    Path sp;
    e = layout_path(&sp, L"app.c");   // the view shows this prototype's own source
    if (e == OK)
        e = source_load(&sp);
    if (e != OK)
        printf("-- could not load the source (error %d)\n", (int)e);
    g_overlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                L"FiberUIOverlay", L"", WS_POPUP, 0, 0, 0, 0, g_main, NULL, inst, NULL);
    if (!g_overlay || !SetLayeredWindowAttributes(g_overlay, 0, 96, LWA_ALPHA))
        return ERR_WIN32;
    e = set_fonts();
    if (e != OK)
        return e;
    // Under --auto the default layout is used so runs are reproducible.
    if (!autorun) {
        Path lp;
        e = layout_path(&lp, L"fiberui.layout");
        if (e == OK)
            e = layout_restore(&lp);
        if (e != OK)
            printf("-- no usable saved layout (error %d), using the default\n", (int)e);
    }
    sync_tabs();
    e = theme_apply(g_dark);
    if (e != OK)
        return e;
    g_ready = 1;
    layout();
    ShowWindow(g_main, SW_SHOW);
    return OK;
}

int main(int argc, char **argv)
{
    int autorun = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--auto") == 0)
            autorun = 1;
        if (strcmp(argv[i], "--light") == 0) {
            g_dark = 0;
            g_mode_forced = 1;
        }
        if (strcmp(argv[i], "--dark") == 0) {
            g_dark = 1;
            g_mode_forced = 1;
        }
        if (strcmp(argv[i], "-v") == 0)
            verbose = 1;
    }
    if (!g_mode_forced)
        g_dark = theme_system_dark();
    setvbuf(stdout, NULL, _IONBF, 0);

    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    g_br_main = CreateSolidBrush(CLR_MAIN);
    g_br_edit = CreateSolidBrush(CLR_EDIT);
    g_br_border = CreateSolidBrush(CLR_BORDER);
    g_br_accent = CreateSolidBrush(CLR_ACCENT);
    g_br_hot = CreateSolidBrush(CLR_TAB_HOT);
    if (!g_br_main || !g_br_edit || !g_br_border || !g_br_accent || !g_br_hot) {
        printf("startup failed: brushes, Win32 error %lu\n", GetLastError());
        return 1;
    }
    WNDCLASSW wc = { .lpfnWndProc = wndproc, .hInstance = GetModuleHandleW(NULL),
                     .hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW),
                     .hbrBackground = g_dark ? g_br_main : (HBRUSH)(COLOR_BTNFACE + 1),
                     .lpszClassName = L"FiberUI" };
    RegisterClassW(&wc);
    WNDCLASSW dc = wc;
    dc.hbrBackground = g_dark ? g_br_edit : (HBRUSH)(COLOR_BTNFACE + 1);
    dc.lpszClassName = L"FiberUIDialog";
    RegisterClassW(&dc);
    WNDCLASSW oc = { .lpfnWndProc = DefWindowProcW, .hInstance = GetModuleHandleW(NULL),
                     .hbrBackground = g_dark ? g_br_accent : GetSysColorBrush(COLOR_HIGHLIGHT), .lpszClassName = L"FiberUIOverlay" };
    RegisterClassW(&oc);

    if (!ConvertThreadToFiber(NULL)) {
        printf("cannot become a fiber, error %lu\n", GetLastError());
        return 1;
    }
    Err e = create_ui(autorun);
    if (e == OK)
        e = ui_spawn("idle", idle, NULL);
    if (e == OK)
        e = ui_spawn("menu", menu_fiber, NULL);
    if (e != OK) {
        printf("startup failed: error %d, Win32 error %lu\n", (int)e, GetLastError());
        return 1;
    }
    start_pending();

    if (autorun) {
        g_synthetic = 1;
        g_sync = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (!g_sync) {
            printf("cannot create the sync event, error %lu\n", GetLastError());
            return 1;
        }
        CloseHandle(CreateThread(NULL, 0, autopilot, (void *)(UINT_PTR)GetCurrentThreadId(), 0, NULL));
    }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (g_dialog && IsDialogMessageW(g_dialog, &msg))
            continue;
        // Keys go to the focused child, so the docking keys are caught here and handed to the idle fiber.
        if ((msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) && IsWindowEnabled(g_main) &&
            (msg.hwnd == g_main || IsChild(g_main, msg.hwnd))) {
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

    if (!autorun) {
        Path lp;
        if (layout_path(&lp, L"fiberui.layout") != OK || layout_save(&lp) != OK)
            printf("-- could not save the layout\n");
    }

    fibers_shutdown();
    return 0;
}
