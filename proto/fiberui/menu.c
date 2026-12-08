// Menu bar, accelerators, dark menu bar and popups.
#include "menu.h"
#include "theme.h"

HMENU g_menu;
HACCEL g_accel;
volatile int g_menu_last;
volatile int g_menu_count;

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

static const struct { int id; Str name; } commands[] = {
    { IDM_OPEN, STR_INIT(L"Open") }, { IDM_SAVEAS, STR_INIT(L"Save As") },
    { IDM_EXP_CSV, STR_INIT(L"Export CSV") }, { IDM_EXP_CALLGRIND, STR_INIT(L"Export Callgrind") },
    { IDM_EXP_SPEEDSCOPE, STR_INIT(L"Export speedscope") }, { IDM_EXP_FLAMEGRAPH, STR_INIT(L"Export flamegraph") },
    { IDM_RECENT1, STR_INIT(L"Recent 1") }, { IDM_RECENT2, STR_INIT(L"Recent 2") }, { IDM_EXIT, STR_INIT(L"Exit") },
    { IDM_VIEW_SAMPLES, STR_INIT(L"View sample counts") }, { IDM_VIEW_GRID, STR_INIT(L"View grid lines") },
};

Err menu_create(void)
{
    HMENU bar = CreateMenu(), file = CreatePopupMenu(), exp = CreatePopupMenu(), view = CreatePopupMenu(),
          help = CreatePopupMenu();
    if (!bar || !file || !exp || !view || !help)
        return ERR_WIN32;
    BOOL ok = TRUE;
    ok &= AppendMenuW(exp, MF_STRING, IDM_EXP_CSV, L"&CSV");
    ok &= AppendMenuW(exp, MF_STRING, IDM_EXP_CALLGRIND, L"C&allgrind");
    ok &= AppendMenuW(exp, MF_STRING, IDM_EXP_SPEEDSCOPE, L"&speedscope");
    ok &= AppendMenuW(exp, MF_STRING, IDM_EXP_FLAMEGRAPH, L"&Flamegraph");
    ok &= AppendMenuW(file, MF_STRING, IDM_OPEN, L"&Open...\tCtrl+O");
    ok &= AppendMenuW(file, MF_STRING, IDM_SAVEAS, L"&Save As...\tCtrl+S");
    ok &= AppendMenuW(file, MF_POPUP, (UINT_PTR)exp, L"&Export");
    ok &= AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    ok &= AppendMenuW(file, MF_STRING, IDM_RECENT1, L"&1 C:\\captures\\first.sleepy");
    ok &= AppendMenuW(file, MF_STRING, IDM_RECENT2, L"&2 C:\\captures\\second.sleepy");
    ok &= AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    ok &= AppendMenuW(file, MF_STRING, IDM_EXIT, L"E&xit\tAlt+F4");
    ok &= AppendMenuW(view, MF_STRING | MF_CHECKED, IDM_VIEW_SAMPLES, L"&Sample counts");
    ok &= AppendMenuW(view, MF_STRING, IDM_VIEW_GRID, L"&Grid lines");
    ok &= AppendMenuW(help, MF_STRING, IDM_ABOUT_CMD, L"&About\tF1");
    ok &= AppendMenuW(bar, MF_POPUP, (UINT_PTR)file, L"&File");
    ok &= AppendMenuW(bar, MF_POPUP, (UINT_PTR)view, L"&View");
    ok &= AppendMenuW(bar, MF_POPUP, (UINT_PTR)help, L"&Help");
    if (!ok)
        return ERR_WIN32;
    g_menu = bar;
    ACCEL keys[] = {
        { FVIRTKEY | FCONTROL, 'O', IDM_OPEN }, { FVIRTKEY | FCONTROL, 'S', IDM_SAVEAS },
        { FVIRTKEY, VK_F1, IDM_ABOUT_CMD },
    };
    g_accel = CreateAcceleratorTableW(keys, COUNTOF(keys));
    return g_accel ? OK : ERR_WIN32;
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
            printf("-- uxtheme dark menu ordinals missing: 135 %d, 136 %d, 133 %d\n", set_mode != NULL, flush != NULL, allow != NULL);
    }
    if (set_mode)
        set_mode(dark ? 2 : 3);
    if (allow)
        allow(g_main, dark);
    if (flush)
        flush();
    DrawMenuBar(g_main);
}

typedef struct { HWND hwnd; HDC dc; } WindowDC;
static inline void defer_release_window_dc(WindowDC *p) { if (p->dc) ReleaseDC(p->hwnd, p->dc); }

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
        wchar_t text[64];
        MENUITEMINFOW mii = { .cbSize = sizeof mii, .fMask = MIIM_STRING, .dwTypeData = text, .cch = COUNTOF(text) };
        if (!GetMenuItemInfoW(u->um.hmenu, u->umi.iPosition, TRUE, &mii))
            return 0;
        DWORD st = u->dis.itemState;
        FillRect(u->um.hdc, &u->dis.rcItem, st & (ODS_SELECTED | ODS_HOTLIGHT) ? (st & ODS_SELECTED ? g_br_accent : g_br_border) : g_br_main);
        SetBkMode(u->um.hdc, TRANSPARENT);
        SetTextColor(u->um.hdc, st & (ODS_DISABLED | ODS_GRAYED) ? CLR_DISABLED : st & ODS_SELECTED ? CLR_TAB_ON : CLR_FG);
        DrawTextW(u->um.hdc, text, (int)mii.cch, &u->dis.rcItem,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | (st & ODS_NOACCEL ? DT_HIDEPREFIX : 0));
        ui_reply(m, 1);
        return 1;
    }
    case WM_NCPAINT:
    case WM_NCACTIVATE: {
        // Windows draws a light 1-px line under the bar after the default frame; cover it.
        LRESULT r = DefWindowProcW(m->hwnd, m->msg, m->wp, m->lp);
        RECT wr, cr;
        WindowDC wdc DEFER(defer_release_window_dc) = { g_main, GetWindowDC(g_main) };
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

void menu_fiber(void *arg)
{
    (void)arg;
    Want wants[COUNTOF(commands)];
    for (int i = 0; i < COUNTOF(commands); i++)
        wants[i] = (Want){ g_main, WM_COMMAND, WM_COMMAND, (UINT_PTR)commands[i].id };
    for (;;) {
        Msg *m = ui_wait(WANTS(wants));
        int id = LOWORD(m->wp);
        if (id == IDM_EXIT) {
            PostMessageW(g_main, WM_CLOSE, 0, 0);
            continue;
        }
        if (id == IDM_VIEW_SAMPLES || id == IDM_VIEW_GRID) {
            UINT st = GetMenuState(g_menu, id, MF_BYCOMMAND);
            CheckMenuItem(g_menu, id, MF_BYCOMMAND | (st & MF_CHECKED ? MF_UNCHECKED : MF_CHECKED));
        }
        for (int i = 0; i < COUNTOF(commands); i++)
            if (commands[i].id == id) {
                wchar_t line[64];
                swprintf(line, COUNTOF(line), L"menu: %.*ls", commands[i].name.len, commands[i].name.chars);
                log_line((Str){ (int)wcslen(line), line });
                printf("-- menu command %d: %ls\n", id, line);
            }
        g_menu_last = id;
        g_menu_count++;
    }
}
