// Menu bar, accelerators, dark menu bar and popups, menu help.
#include "menu.h"
#include "theme.h"
#include "statusbar.h"
#include "settings.h"
#include "open.h"
#include "logview.h"
#include "dialogs.h"
#include "views.h"
#include "appinfo.h"

HMENU g_menu;
HACCEL g_accel;
volatile int g_menu_last;
volatile int g_menu_count;

static HMENU file_menu, recent_menu;
enum { RECENT_POS = 11 };   // the Recent files item's position in the File menu

// Undocumented: sent to the window that owns a menu bar (layouts as in Notepad++ and win32-darkmode).
enum { WM_UAHDRAWMENU = 0x0091, WM_UAHDRAWMENUITEM = 0x0092 };
typedef struct { HMENU hmenu; HDC hdc; DWORD dwFlags; } UAHMENU;
typedef struct { DWORD cx, cy; } UAHSIZE;
typedef struct { UAHSIZE rgsizePopup[4]; } UAHMENUITEMMETRICS;   // a union with rgsizeBar[2]; only the size matters
typedef struct { DWORD rgcx[4]; DWORD fUpdateMaxWidths : 2; } UAHMENUPOPUPMETRICS;
typedef struct { int iPosition; UAHMENUITEMMETRICS umim; UAHMENUPOPUPMETRICS umpm; } UAHMENUITEM;
typedef struct { DRAWITEMSTRUCT dis; UAHMENU um; UAHMENUITEM umi; } UAHDRAWMENUITEM;

// Dark Modern: the bar is titleBar.activeBackground (CLR_MAIN), hot is button.secondaryHoverBackground
// (CLR_BORDER), pushed is menu.selectionBackground (CLR_ACCENT), text is menu.foreground (CLR_FG),
// disabled is activityBar.inactiveForeground (CLR_DISABLED).

// The help texts the wx window shows in its status bar.
static const struct { int id; Str help; } helps[] = {
    { IDM_NEW, STR_INIT(L"Starts a new profile") },
    { IDM_ATTACH, STR_INIT(L"Profiles a running process in this window") },
    { IDM_LAUNCH, STR_INIT(L"Launches an executable and profiles it in this window") },
    { IDM_OPTIONS, STR_INIT(L"Symbol, sampling and appearance settings") },
    { IDM_OPEN, STR_INIT(L"Opens an existing profile") },
    { IDM_SAVEAS, STR_INIT(L"Saves the profile data to a file") },
    { IDM_EXP_CSV, STR_INIT(L"Export the profile data to a CSV file") },
    { IDM_EXP_CALLGRIND, STR_INIT(L"Export the profile data to a Callgrind file") },
    { IDM_EXP_SPEEDSCOPE, STR_INIT(L"Export the profile data to a speedscope file") },
    { IDM_EXP_FLAMEGRAPH, STR_INIT(L"Export the profile data to a folded stack file for flamegraph.pl or flamelens") },
    { IDM_MINIDUMP, STR_INIT(L"Loads symbols for modules recorded in the minidump included with this capture.") },
    { IDM_EXIT, STR_INIT(L"Quit this program") },
    { IDM_BACK, STR_INIT(L"Go back to the previously-visited symbol") },
    { IDM_FORWARD, STR_INIT(L"Go forward in history (undo \"Back\")") },
    { IDM_STATS, STR_INIT(L"Shows any extra information logged while profiling") },
    { IDM_COLLAPSE, STR_INIT(L"Hide functions nested inside system calls") },
    { IDM_SETROOT, STR_INIT(L"Ignore all CPU samples except for functions called by the focused function") },
    { IDM_RESETROOT, STR_INIT(L"Resets the root so that the entire profile is shown") },
    { IDM_RESETLAYOUT, STR_INIT(L"Restores the default pane arrangement") },
    { IDM_RESETFILTERS, STR_INIT(L"Resets all the view filters") },
    { IDM_DOCS, STR_INIT(L"Visit the on-line documentation wiki on GitHub") },
    { IDM_SUPPORT, STR_INIT(L"Visit the on-line issue list on GitHub") },
    { IDM_ABOUT, STR_INIT(L"Show about dialog") },
    { IDM_CTX_COPY, STR_INIT(L"Copy the selected row to the clipboard") },
    { IDM_CTX_COLLAPSE_FUNC, STR_INIT(L"Present all CPU time in functions called by this function as if inside this function") },
    { IDM_CTX_COLLAPSE_MOD, STR_INIT(L"Present all CPU time in functions called by functions in this module as if inside functions in this module") },
    { IDM_CTX_SET_ROOT, STR_INIT(L"Ignore all CPU samples except for functions called by this function") },
    { IDM_CTX_FILTER_FUNC, STR_INIT(L"Ignore all CPU samples except inside this function") },
    { IDM_CTX_FILTER_MODULE, STR_INIT(L"Ignore all CPU samples except inside this module") },
    { IDM_CTX_FILTER_SOURCE, STR_INIT(L"Ignore all CPU samples except inside this source file") },
};

Err menu_create(void)
{
    HMENU bar = CreateMenu(), file = CreatePopupMenu(), recent = CreatePopupMenu(), view = CreatePopupMenu(),
          tools = CreatePopupMenu(), help = CreatePopupMenu();
    if (!bar || !file || !recent || !view || !tools || !help)
        return ERR_WIN32;
    BOOL ok = TRUE;
    ok &= AppendMenuW(file, MF_STRING, IDM_NEW, L"&New\tCtrl+N");
    ok &= AppendMenuW(file, MF_STRING, IDM_ATTACH, L"A&ttach to Process...");
    ok &= AppendMenuW(file, MF_STRING, IDM_LAUNCH, L"&Launch...\tCtrl+L");
    ok &= AppendMenuW(file, MF_STRING, IDM_OPEN, L"&Open...\tCtrl+O");
    ok &= AppendMenuW(file, MF_STRING, IDM_SAVEAS, L"Save &As...\tCtrl+S");
    ok &= AppendMenuW(file, MF_STRING, IDM_EXP_CSV, L"&Export as CSV...");
    ok &= AppendMenuW(file, MF_STRING, IDM_EXP_CALLGRIND, L"&Export as Callgrind...");
    ok &= AppendMenuW(file, MF_STRING, IDM_EXP_SPEEDSCOPE, L"&Export as speedscope...");
    ok &= AppendMenuW(file, MF_STRING, IDM_EXP_FLAMEGRAPH, L"&Export as Flamegraph...");
    ok &= AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    ok &= AppendMenuW(file, MF_STRING, IDM_MINIDUMP, L"Load symbols from &minidump");
    ok &= AppendMenuW(file, MF_POPUP, (UINT_PTR)recent, L"&Recent files");
    ok &= AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    ok &= AppendMenuW(file, MF_STRING, IDM_EXIT, L"E&xit\tAlt+X");
    ok &= AppendMenuW(view, MF_STRING, IDM_BACK, L"Back\tAlt+Left");
    ok &= AppendMenuW(view, MF_STRING, IDM_FORWARD, L"Forward\tAlt+Right");
    ok &= AppendMenuW(view, MF_SEPARATOR, 0, NULL);
    ok &= AppendMenuW(view, MF_STRING, IDM_STATS, L"Show Profiling Statistics");
    ok &= AppendMenuW(view, MF_STRING, IDM_COLLAPSE, L"&Hide Collapsed Functions");
    ok &= AppendMenuW(view, MF_STRING, IDM_SETROOT, L"Set Profile Root to F&ocused Function");
    ok &= AppendMenuW(view, MF_STRING, IDM_RESETROOT, L"Reset Profile &Root");
    ok &= AppendMenuW(view, MF_STRING, IDM_RESETLAYOUT, L"Reset Window Layout");
    ok &= AppendMenuW(view, MF_STRING, IDM_RESETFILTERS, L"Reset Filters");
    ok &= AppendMenuW(tools, MF_STRING, IDM_OPTIONS, L"&Options...");
    ok &= AppendMenuW(help, MF_STRING, IDM_DOCS, L"&Documentation\tF1");
    ok &= AppendMenuW(help, MF_STRING, IDM_SUPPORT, L"&Support");
    ok &= AppendMenuW(help, MF_SEPARATOR, 0, NULL);
    ok &= AppendMenuW(help, MF_STRING, IDM_ABOUT, L"&About...");
    ok &= AppendMenuW(bar, MF_POPUP, (UINT_PTR)file, L"&File");
    ok &= AppendMenuW(bar, MF_POPUP, (UINT_PTR)view, L"&View");
    ok &= AppendMenuW(bar, MF_POPUP, (UINT_PTR)tools, L"&Tools");
    ok &= AppendMenuW(bar, MF_POPUP, (UINT_PTR)help, L"&Help");
    if (!ok)
        return ERR_WIN32;
    g_menu = bar;
    file_menu = file;
    recent_menu = recent;
    ACCEL keys[] = {
        { FVIRTKEY | FCONTROL, 'N', IDM_NEW }, { FVIRTKEY | FCONTROL, 'L', IDM_LAUNCH },
        { FVIRTKEY | FCONTROL, 'O', IDM_OPEN },
        { FVIRTKEY | FCONTROL, 'S', IDM_SAVEAS }, { FVIRTKEY | FALT, 'X', IDM_EXIT },
        { FVIRTKEY | FALT, VK_LEFT, IDM_BACK }, { FVIRTKEY | FALT, VK_RIGHT, IDM_FORWARD },
        { FVIRTKEY, VK_F1, IDM_DOCS },
    };
    g_accel = CreateAcceleratorTableW(keys, COUNTOF(keys));
    return g_accel ? OK : ERR_WIN32;
}

void menu_recent_rebuild(void)
{
    while (GetMenuItemCount(recent_menu) > 0)
        DeleteMenu(recent_menu, 0, MF_BYPOSITION);
    for (int i = 0; i < g_settings.nrecent; i++) {
        BUF(label, 2 * PATH_CAP + 8);
        buf_printf(&label, "&%d ", i + 1);
        Str path = path_str(&g_settings.recent[i]);
        for (int c = 0; c < path.len; c++) {
            buf_putc(&label, path.chars[c]);
            if (path.chars[c] == L'&')   // not a mnemonic
                buf_putc(&label, L'&');
        }
        AppendMenuW(recent_menu, MF_STRING, IDM_RECENT1 + i, buf_cstr(&label));
    }
}

void menu_update(void)
{
    bool has = g_capture != NULL, idle = !g_job_active;
    bool minidump = false;
    SleepyStats st;
    if (has && idle && sleepy_capture_statistics(g_capture, &st) == SLEEPY_OK)
        minidump = st.has_minidump;
    const struct { int id; bool on; } states[] = {
        { IDM_ATTACH, idle }, { IDM_LAUNCH, idle }, { IDM_OPEN, idle }, { IDM_SAVEAS, has && idle }, { IDM_EXP_CSV, has && idle },
        { IDM_EXP_CALLGRIND, has && idle }, { IDM_EXP_SPEEDSCOPE, has && idle },
        { IDM_EXP_FLAMEGRAPH, has && idle }, { IDM_MINIDUMP, minidump },
        { IDM_BACK, views_can_back() }, { IDM_FORWARD, views_can_forward() }, { IDM_STATS, has && idle },
        { IDM_COLLAPSE, idle }, { IDM_SETROOT, views_has_focus() }, { IDM_RESETROOT, views_has_root() },
        { IDM_RESETFILTERS, has && idle },
    };
    for (int i = 0; i < COUNTOF(states); i++)
        EnableMenuItem(g_menu, states[i].id, MF_BYCOMMAND | (states[i].on ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(file_menu, RECENT_POS, MF_BYPOSITION | (idle && g_settings.nrecent ? MF_ENABLED : MF_GRAYED));
    CheckMenuItem(g_menu, IDM_COLLAPSE, MF_BYCOMMAND | (g_settings.collapse_os ? MF_CHECKED : MF_UNCHECKED));
}

void menu_note(int id)
{
    g_menu_last = id;
    g_menu_count++;
}

void menu_theme(int dark)
{
    // Undocumented uxtheme exports, by ordinal; any that is missing is skipped.
    typedef int (WINAPI *SetPreferredAppMode_t)(int);       // 135: 0 default, 1 allow dark, 2 force dark, 3 force light
    typedef void (WINAPI *FlushMenuThemes_t)(void);         // 136
    typedef BOOL (WINAPI *AllowDarkModeForWindow_t)(HWND, BOOL);   // 133
    static SetPreferredAppMode_t set_mode;
    static FlushMenuThemes_t flush;
    static AllowDarkModeForWindow_t allow;
    static int loaded;
    if (!loaded) {
        loaded = 1;
        HMODULE ux = GetModuleHandleW(L"uxtheme.dll");
        if (!ux)
            ux = LoadLibraryW(L"uxtheme.dll");
        if (ux) {
            set_mode = (SetPreferredAppMode_t)(void *)GetProcAddress(ux, MAKEINTRESOURCEA(135));
            flush = (FlushMenuThemes_t)(void *)GetProcAddress(ux, MAKEINTRESOURCEA(136));
            allow = (AllowDarkModeForWindow_t)(void *)GetProcAddress(ux, MAKEINTRESOURCEA(133));
        }
        if (!set_mode || !flush || !allow)
            out_line(STR(L"-- uxtheme dark menu ordinals missing (135, 136 or 133)"));
    }
    if (set_mode)
        set_mode(dark ? 2 : 3);
    if (allow)
        allow(g_main, dark);
    if (flush)
        flush();
    DrawMenuBar(g_main);
}

int menu_common(Msg *m)
{
    if (!g_dark || m->hwnd != g_main)
        return 0;
    switch (m->msg) {
    case WM_UAHDRAWMENU: {
        UAHMENU *u = (UAHMENU *)m->lp;
        MENUBARINFO mbi = { .cbSize = sizeof mbi };
        RECT wr;
        if (!GetMenuBarInfo(g_main, OBJID_MENU, 0, &mbi) || !GetWindowRect(g_main, &wr))
            return 0;
        OffsetRect(&mbi.rcBar, -wr.left, -wr.top);
        FillRect(u->hdc, &mbi.rcBar, g_br_main);
        ui_reply(m, 1);
        return 1;
    }
    case WM_UAHDRAWMENUITEM: {
        UAHDRAWMENUITEM *u = (UAHDRAWMENUITEM *)m->lp;
        BUF(text, 64);
        MENUITEMINFOW mii = { .cbSize = sizeof mii, .fMask = MIIM_STRING, .dwTypeData = buf_room(&text),
                              .cch = (UINT)buf_room_len(&text) };
        if (!GetMenuItemInfoW(u->um.hmenu, u->umi.iPosition, TRUE, &mii))
            return 0;
        buf_wrote(&text, (int)mii.cch);
        DWORD st = u->dis.itemState;
        FillRect(u->um.hdc, &u->dis.rcItem, st & (ODS_SELECTED | ODS_HOTLIGHT) ? (st & ODS_SELECTED ? g_br_accent : g_br_border) : g_br_main);
        SetBkMode(u->um.hdc, TRANSPARENT);
        SetTextColor(u->um.hdc, st & (ODS_DISABLED | ODS_GRAYED) ? CLR_DISABLED : st & ODS_SELECTED ? CLR_TAB_ON : CLR_FG);
        DrawTextW(u->um.hdc, text.chars, text.len, &u->dis.rcItem,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | (st & ODS_NOACCEL ? DT_HIDEPREFIX : 0));
        ui_reply(m, 1);
        return 1;
    }
    case WM_NCPAINT:
    case WM_NCACTIVATE: {
        // Windows draws a light 1-px line under the bar after the default frame; cover it.
        LRESULT r = DefWindowProcW(m->hwnd, m->msg, m->wp, m->lp);
        RECT wr, cr;
        WindowDC wdc DEFER(defer_release_dc) = { g_main, GetWindowDC(g_main) };
        if (wdc.dc && GetWindowRect(g_main, &wr) && GetClientRect(g_main, &cr)) {
            MapWindowPoints(g_main, NULL, (POINT *)&cr, 2);
            OffsetRect(&cr, -wr.left, -wr.top);
            RECT line = { cr.left, cr.top - 1, cr.right, cr.top };
            FillRect(wdc.dc, &line, g_br_main);
        }
        ui_reply(m, r);
        return 1;
    }
    }
    return 0;
}

void menu_select(Msg *m)
{
    UINT id = LOWORD(m->wp), flags = HIWORD(m->wp);
    Str help = { 0, L"" };
    if (!(flags & (MF_POPUP | MF_SYSMENU)))
        for (int i = 0; i < COUNTOF(helps); i++)
            if (helps[i].id == (int)id)
                help = helps[i].help;
    status_help(help);
}

Err menu_fiber(void *arg)
{
    (void)arg;
    static const int ids[] = { IDM_NEW, IDM_EXIT, IDM_STATS, IDM_COLLAPSE, IDM_RESETLAYOUT, IDM_DOCS, IDM_SUPPORT };
    Want wants[COUNTOF(ids)];
    for (int i = 0; i < COUNTOF(ids); i++)
        wants[i] = (Want){ g_main, WM_COMMAND, WM_COMMAND, (UINT_PTR)ids[i] };
    for (;;) {
        Msg *m = ui_wait(WANTS(wants));
        if (!m)
            return OK;
        int id = LOWORD(m->wp);
        menu_note(id);
        switch (id) {
        case IDM_NEW: {
            // A second instance does the job; under --auto only say so.
            Path exe;
            exe.len = (int)GetModuleFileNameW(NULL, exe.chars, PATH_CAP);
            if (g_synthetic)
                log_line(STR(L"would start a new instance"));
            else if (exe.len > 0 && exe.len < PATH_CAP)
                ShellExecuteW(NULL, L"open", path_cstr(&exe), NULL, NULL, SW_SHOW);
            break;
        }
        case IDM_EXIT:
            PostMessageW(g_main, WM_CLOSE, 0, 0);
            break;
        case IDM_STATS:
            if (g_capture && !g_job_active) {
                SleepyStats st;
                if (sleepy_capture_statistics(g_capture, &st) != SLEEPY_OK)
                    break;
                BUF(text, 16384);   // on this fiber's stack: the popup waits, so no shared arena
                buf_printf(&text, "%.*ls\r\n\r\n", STR_ARG(st.path));
                for (int i = 0; i < st.line_count; i++)
                    buf_printf(&text, "%.*ls\r\n", STR_ARG(st.lines[i]));
                popup(POPUP_INFO, STR(L"Statistics"), STR(L""), buf_str(&text));
            }
            break;
        case IDM_COLLAPSE:
            g_settings.collapse_os = !g_settings.collapse_os;
            menu_update();
            if (g_capture && !g_job_active)
                PostMessageW(g_main, WM_APP_JOB_REQ, JOB_COLLAPSE, 0);
            break;
        case IDM_RESETLAYOUT:
            dock_reset(g_dock);
            dock_relayout(g_dock);
            SetFocus(pages[PAGE_FUNCTIONS].hwnd);
            break;
        case IDM_DOCS:
            open_url(STR(L"" GITURL L"/wiki"));
            break;
        case IDM_SUPPORT:
            open_url(STR(L"" GITURL L"/issues"));
            break;
        }
    }
}
