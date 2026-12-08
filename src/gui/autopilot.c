// --auto: screenshots, posted mouse input, the sync handshake and the scenario thread.
#define COBJMACROS
#include "autopilot.h"
#include <oleacc.h>
#include "layout.h"
#include "menu.h"
#include "settings.h"
#include "open.h"
#include "statusbar.h"
#include "views.h"

HANDLE g_sync;
volatile int g_synth_mods;
volatile int g_auto_failures;
int g_views_only, g_source_only, g_profile_only;
Path g_auto_file;
DWORD ui_thread;

Err heartbeat_fiber(void *arg)
{
    (void)arg;
    SetTimer(g_main, TIMER_TICK, 50, NULL);
    const Want wants[] = { { g_main, WM_TIMER, WM_TIMER, TIMER_TICK } };
    while (ui_wait(WANTS(wants)))
        g_ticks++;
    KillTimer(g_main, TIMER_TICK);
    return OK;
}

void check_(bool ok, const wchar_t *fmt, ...)
{
    BUF(line, 512);
    buf_printf(&line, "[auto] ");
    va_list ap;
    va_start(ap, fmt);
    buf_vprintf_(&line, fmt, ap);
    va_end(ap);
    buf_printf(&line, "%s", ok ? ": ok" : ": FAILED");
    out_buf(&line);
    if (!ok)
        g_auto_failures++;
}

// from_screen: copy the window's screen area, so popup windows above it (the drop marker) show too.
static Err screenshot(HWND h, const wchar_t *path, int from_screen)
{
    RECT r;
    if (!GetWindowRect(h, &r))
        return ERR_WIN32;
    int w = r.right - r.left, ht = r.bottom - r.top;
    WindowDC screen DEFER(defer_release_dc) = { NULL, GetDC(NULL) };
    HDC dc DEFER(defer_delete_dc) = CreateCompatibleDC(screen.dc);
    BITMAPINFO bi = { .bmiHeader = { sizeof bi.bmiHeader, w, -ht, 1, 32, BI_RGB } };
    void *bits;
    HBITMAP bmp DEFER(defer_delete_object) = CreateDIBSection(screen.dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!dc || !bmp)
        return ERR_WIN32;
    Selected sel DEFER(defer_deselect) = { dc, SelectObject(dc, bmp) };
    if (from_screen ? !BitBlt(dc, 0, 0, w, ht, screen.dc, r.left, r.top, SRCCOPY | CAPTUREBLT)
                    : !PrintWindow(h, dc, PW_RENDERFULLCONTENT))
        return ERR_WIN32;
    GdiFlush();

    HANDLE f DEFER(defer_close_handle) = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return ERR_IO;
    DWORD pixels = (DWORD)w * (DWORD)ht * 4, wrote = 0;
    BITMAPFILEHEADER fh = { 0x4D42, (DWORD)(sizeof fh + sizeof bi.bmiHeader) + pixels, 0, 0,
                            (DWORD)(sizeof fh + sizeof bi.bmiHeader) };
    bool ok = WriteFile(f, &fh, sizeof fh, &wrote, NULL) && wrote == sizeof fh &&
              WriteFile(f, &bi.bmiHeader, sizeof bi.bmiHeader, &wrote, NULL) && wrote == sizeof bi.bmiHeader &&
              WriteFile(f, bits, pixels, &wrote, NULL) && wrote == pixels;
    return ok ? OK : ERR_IO;
}

// Names the file <what>-<dark|light>.bmp.
void shot(HWND h, Str what, int from_screen)
{
    BUF(path, 96);
    buf_printf(&path, "%.*ls-%s.bmp", STR_ARG(what), g_dark ? "dark" : "light");
    if (buf_err(&path) != OK)
        say("screenshot name too long: %.*ls", STR_ARG(what));
    else if (screenshot(h, buf_cstr(&path), from_screen) == OK)
        say("saved %.*ls", STR_ARG(buf_str(&path)));
    else
        say("screenshot failed: %.*ls", STR_ARG(buf_str(&path)));
}

void post_mouse(UINT msg, POINT p)
{
    PostMessageW(g_main, msg, MK_AUTOPILOT | (msg == WM_LBUTTONUP ? 0 : MK_LBUTTON), MAKELPARAM(p.x, p.y));
    Sleep(30);
}

// Returns once the UI thread has handled everything posted so far, so the
// layout rectangles read next are current.
void sync_ui(void)
{
    PostMessageW(g_main, WM_APP_SYNC, 0, 0);
    if (WaitForSingleObject(g_sync, 5000) != WAIT_OBJECT_0)
        say("UI did not answer within 5 s");
}

static void drag_path(POINT from, POINT to, Str what)
{
    for (int k = 1; k <= 6; k++)
        post_mouse(WM_MOUSEMOVE, (POINT){ from.x + (to.x - from.x) * k / 6, from.y + (to.y - from.y) * k / 6 });
    if (what.len) {
        sync_ui();
        Sleep(100);
        shot(g_main, what, 1);
    }
    post_mouse(WM_LBUTTONUP, to);
    sync_ui();
}

// Posts a key to the window that has the keyboard focus; the pump takes modifiers from mods.
void post_key(UINT vk, int mods)
{
    GUITHREADINFO gi = { .cbSize = sizeof gi };
    HWND target = GetGUIThreadInfo(ui_thread, &gi) && gi.hwndFocus ? gi.hwndFocus : g_main;
    g_synth_mods = mods;
    PostMessageW(target, mods & KM_ALT ? WM_SYSKEYDOWN : WM_KEYDOWN, vk, mods & KM_ALT ? 1 << 29 : 0);
    sync_ui();   // the pump re-posts the key to the main window, hence twice
    sync_ui();
}

// Keys go to the main window; an open menu's modal loop reads them from the thread's queue.
void menu_key(UINT vk)
{
    PostMessageW(g_main, WM_KEYDOWN, vk, 0);
    Sleep(300);
}

int in_menu_mode(void)
{
    GUITHREADINFO gi = { .cbSize = sizeof gi };
    return GetGUIThreadInfo(ui_thread, &gi) && (gi.flags & GUI_INMENUMODE);
}

// Waits until the counter reaches n, at most ms.
int wait_for(volatile int *counter, int n, int ms)
{
    for (int i = 0; i < ms / 10 && *counter < n; i++)
        Sleep(10);
    return *counter >= n;
}

typedef struct { int unnamed, total; } A11yCount;

static BOOL CALLBACK a11y_one(HWND h, LPARAM lp)
{
    A11yCount *c = (A11yCount *)lp;
    BUF(cls, 32);
    buf_wrote(&cls, GetClassNameW(h, buf_room(&cls), buf_room_len(&cls)));
    if (!IsWindowVisible(h) || str_eq(buf_str(&cls), STR(L"SysHeader32")))
        return TRUE;   // hidden, or a list's own header, which names its columns
    c->total++;
    IAccessible *acc = NULL;
    BSTR name = NULL;
    VARIANT self = { .vt = VT_I4, .lVal = CHILDID_SELF };
    bool named = SUCCEEDED(AccessibleObjectFromWindow(h, OBJID_CLIENT, &IID_IAccessible, (void **)&acc)) && acc &&
                 IAccessible_get_accName(acc, self, &name) == S_OK && name && SysStringLen(name) > 0;
    if (!named) {
        c->unnamed++;
        say("a11y: no name for a %.*ls, id %d", STR_ARG(buf_str(&cls)), GetDlgCtrlID(h));
    }
    SysFreeString(name);
    if (acc)
        IAccessible_Release(acc);
    return TRUE;
}

void a11y_check(HWND root, const char *what)
{
    HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    A11yCount c = { 0, 0 };
    if (root) {
        a11y_one(root, (LPARAM)&c);
        EnumChildWindows(root, a11y_one, (LPARAM)&c);
    }
    if (SUCCEEDED(com))
        CoUninitialize();
    check(root && c.unnamed == 0, "a11y: every visible window of the %s has a name (%d of %d)", what,
          c.total - c.unnamed, c.total);
}

static int wait_dialog(int open, int ms)
{
    for (int i = 0; i < ms / 10 && (g_dialog != NULL) != open; i++)
        Sleep(10);
    return (g_dialog != NULL) == open;
}

// Text of a window of the UI thread (sent, so the UI thread answers).
void text_of(HWND h, Buf *out)
{
    buf_clear(out);
    if (h)
        buf_wrote(out, (int)SendMessageW(h, WM_GETTEXT, (WPARAM)buf_room_len(out), (LPARAM)buf_room(out)));
}

static LRESULT copy_status(void *arg)
{
    Buf *out = arg;
    buf_clear(out);
    buf_put(out, status_text());
    return 0;
}

void status_of(Buf *out)
{
    SendMessageW(g_main, WM_APP_CALL, (WPARAM)out, (LPARAM)(void *)copy_status);
}

// Opens the menu bar by keyboard, shots each stage, checks that the fibers went on while it was
// open, chooses a command by its mnemonic and checks it ran, then opens the Recent files submenu.
static void menu_test(void)
{
    int count = g_menu_count;
    int checked = (GetMenuState(g_menu, IDM_COLLAPSE, MF_BYCOMMAND) & MF_CHECKED) != 0;
    say("menu test, %s", g_dark ? "dark" : "light");
    PostMessageW(g_main, WM_SYSCOMMAND, SC_KEYMENU, 0);   // like pressing and releasing Alt
    for (int i = 0; i < 150 && !in_menu_mode(); i++)
        Sleep(20);
    int opened = in_menu_mode();
    Sleep(300);
    shot(g_main, STR(L"menu-1-bar"), 1);
    int ticks = g_ticks;
    menu_key(VK_DOWN);
    shot(g_main, STR(L"menu-2-file"), 1);
    menu_key(VK_RIGHT);
    Sleep(300);
    shot(g_main, STR(L"menu-3-view"), 1);
    int ticked = g_ticks - ticks;
    menu_key(VK_ESCAPE);
    menu_key(VK_ESCAPE);
    for (int i = 0; i < 50 && in_menu_mode(); i++)
        Sleep(20);

    // Alt+V, then the mnemonic of Hide Collapsed Functions.
    PostMessageW(g_main, WM_SYSCOMMAND, SC_KEYMENU, 'v');
    for (int i = 0; i < 100 && !in_menu_mode(); i++)
        Sleep(20);
    Sleep(300);
    PostMessageW(g_main, WM_CHAR, 'h', 0);
    for (int i = 0; i < 100 && in_menu_mode(); i++)
        Sleep(20);
    Sleep(300);
    int toggled = ((GetMenuState(g_menu, IDM_COLLAPSE, MF_BYCOMMAND) & MF_CHECKED) != 0) != checked;
    say("menu: opened %d, %d ticks while open, command %d ran %d time(s), check toggled %d, closed %d",
        opened, ticked, g_menu_last, g_menu_count - count, toggled, !in_menu_mode());
    check(opened && ticked > 0 && g_menu_last == IDM_COLLAPSE && g_menu_count == count + 1 && toggled &&
          !in_menu_mode(), "menu opens by keyboard, fibers keep running, mnemonic runs the command");
    PostMessageW(g_main, WM_COMMAND, IDM_COLLAPSE, 0);    // back to how it was
    sync_ui();

    PostMessageW(g_main, WM_SYSCOMMAND, SC_KEYMENU, 'f');   // Alt+F
    Sleep(300);
    PostMessageW(g_main, WM_CHAR, 'r', 0);                   // the Recent files mnemonic opens the submenu
    Sleep(300);
    shot(g_main, STR(L"menu-4-recent"), 1);
    menu_key(VK_ESCAPE);
    menu_key(VK_ESCAPE);
    menu_key(VK_ESCAPE);
    for (int i = 0; i < 50 && in_menu_mode(); i++)
        Sleep(20);
    check(!in_menu_mode(), "Escape closes the menu");
}

static BOOL CALLBACK find_edit(HWND h, LPARAM out)
{
    BUF(cls, 16);
    buf_wrote(&cls, GetClassNameW(h, buf_room(&cls), buf_room_len(&cls)));
    if (str_eq(buf_str(&cls), STR(L"Edit")) && IsWindowVisible(h)) {
        *(HWND *)out = h;
        return FALSE;
    }
    return TRUE;
}

static POINT center(RECT r)
{
    return (POINT){ (r.left + r.right) / 2, (r.top + r.bottom) / 2 };
}

static void synth_drag_tab(int slot, int idx, POINT to, Str what)
{
    RECT ir;
    TabCtrl_GetItemRect(dock_strip(g_dock, slot), idx, &ir);
    RECT t = dock_strip_rect(g_dock, slot);
    POINT p = { t.left + (ir.left + ir.right) / 2, t.top + (ir.top + ir.bottom) / 2 };
    say("drag tab %d of group %d", idx, slot);
    PostMessageW(g_main, WM_APP_TABPRESS, MAKEWPARAM(slot, idx), MAKELPARAM(p.x, p.y));
    drag_path(p, to, what);
}

static void docking_test(void)
{
    // The default layout, then one group so the drags below start from the same state as the prototype's.
    BUF(lb, DOCK_TEXT_MAX);
    static const Str want = STR_INIT(L"V0.67(H0.67(Functions*|Averages*[V0.33(Called From*|V0.50(Child Calls*|Per Thread Samples*))],Call Stacks,Filters)|Source*,Log)");
    int same = dock_format(g_dock, &lb) == OK && str_eq(buf_str(&lb), want);
    say("default layout %.*ls", STR_ARG(buf_str(&lb)));
    check(same, "the default layout is wx's: Functions beside the details, over Source/Log");
    shot(g_main, STR(L"shot-default"), 0);

    // A fixed, valid string: it parses.
    (void)dock_parse(g_dock, STR(L"Functions*,Averages[V0.33(Called From*|V0.50(Child Calls*|Per Thread Samples*))],Call Stacks,Filters,Source,Log"));
    SendMessageW(g_main, WM_APP_RELAYOUT, 0, 0);
    sync_ui();
    synth_drag_tab(0, 1, (POINT){ dock_group_rect(g_dock, 0).right - S(10), center(dock_group_rect(g_dock, 0)).y }, STR(L""));
    synth_drag_tab(0, 1, center(dock_group_rect(g_dock, 1)), STR(L""));

    say("drag splitter");
    POINT s = center(dock_splitter_rect(g_dock));
    RECT area = dock_area(g_dock);
    post_mouse(WM_LBUTTONDOWN, s);
    drag_path(s, (POINT){ area.left + (area.right - area.left) * 3 / 10, s.y }, STR(L""));
    shot(g_main, STR(L"shot-dispatch"), 0);

    for (int slot = 0; slot < dock_groups(g_dock); slot++) {
        HWND strip = dock_strip(g_dock, slot);
        int sel = TabCtrl_GetCurSel(strip);
        if (TabCtrl_GetItemCount(strip) < 2)
            continue;
        RECT ir;
        TabCtrl_GetItemRect(strip, sel == 0 ? 1 : 0, &ir);
        SendMessageW(strip, WM_MOUSEMOVE, MK_AUTOPILOT, MAKELPARAM((ir.left + ir.right) / 2, (ir.top + ir.bottom) / 2));
        say("hover a tab");
        break;
    }
    shot(g_main, STR(L"shot-hover"), 0);

    // Reorder inside group 1, insert into group 0 at a position, then to the end of group 0.
    RECT ir;
    RECT t = dock_strip_rect(g_dock, 1);
    TabCtrl_GetItemRect(dock_strip(g_dock, 1), 0, &ir);
    synth_drag_tab(1, 1, (POINT){ t.left + ir.left + S(3), center(t).y }, STR(L"shot-reorder"));
    t = dock_strip_rect(g_dock, 0);
    TabCtrl_GetItemRect(dock_strip(g_dock, 0), 0, &ir);
    synth_drag_tab(1, 0, (POINT){ t.left + ir.left + S(3), center(t).y }, STR(L""));
    t = dock_strip_rect(g_dock, 0);
    synth_drag_tab(0, 0, (POINT){ t.right - S(10), center(t).y }, STR(L""));
    check(dock_groups(g_dock) == 2, "tabs dock, split, reorder and move between groups");

    // Keys: F6 and Shift+F6 between the groups, Ctrl+Alt+arrows for the splitter.
    say("F6, F6, Shift+F6");
    post_key(VK_F6, 0);
    post_key(VK_F6, 0);
    post_key(VK_F6, KM_SHIFT);
    float before = dock_frac(g_dock);
    say("Ctrl+Alt+Right, Up (wrong axis), Left");
    post_key(VK_RIGHT, KM_CTRL | KM_ALT);
    float moved = dock_frac(g_dock);
    post_key(VK_UP, KM_CTRL | KM_ALT);
    post_key(VK_LEFT, KM_CTRL | KM_ALT);
    check(moved > before + 0.04f && dock_frac(g_dock) < moved - 0.04f && dock_frac(g_dock) < before + 0.001f,
          "the keyboard moves the splitter along the split only");
    GUITHREADINFO gi = { .cbSize = sizeof gi };
    if (GetGUIThreadInfo(ui_thread, &gi))
        for (int p = 0; p < NPAGES; p++)
            if (gi.hwndFocus == pages[p].hwnd || IsChild(pages[p].hwnd, gi.hwndFocus))
                say("keyboard focus is on %.*ls", STR_ARG(pages[p].title));
}

// Writes the settings to the test key, reads them back, and sees the corrupt layout fall back.
static void settings_test(void)
{
    BUF(before, DOCK_TEXT_MAX);
    if (dock_format(g_dock, &before) != OK) {
        check(false, "format the layout");
        return;
    }
    // The loads below go into the settings arena and are dropped when the test ends.
    ARENA_SCOPE(scope, &g_settings_arena);
    g_settings.throttle = 77;
    g_settings.search_path = STR(L"X");
    recent_add(&g_settings, STR(L"C:\\auto\\one.sleepy"));
    recent_add(&g_settings, STR(L"C:\\auto\\two & three.sleepy"));
    Str cols = STR(L"170,70,270,40,100;4,0,1,2,3");
    if (g_settings.columns) {
        buf_clear(&g_settings.columns[COLS_STACK]);
        buf_put(&g_settings.columns[COLS_STACK], cols);
    }
    SendMessageW(g_main, WM_APP_SAVE_SETTINGS, 0, 0);

    Settings back;
    settings_defaults(&back);
    bool ok = settings_load(&back, true) == OK;
    RECT wr;
    GetWindowRect(g_main, &wr);
    Str first = back.nrecent ? path_str(&back.recent[0]) : STR(L"-");
    say("settings read back: throttle %d, symbol path %.*ls, %d recent files (%.*ls), window %dx%d at %d,%d, "
        "maximized %d, appearance %d, collapse %d",
        back.throttle, STR_ARG(back.search_path), back.nrecent, STR_ARG(first), back.w, back.h, back.x, back.y,
        back.maximized, back.appearance, back.collapse_os);
    check(ok && back.throttle == 77 && str_eq(back.search_path, STR(L"X")) &&
          back.nrecent == g_settings.nrecent &&
          str_eq(path_str(&back.recent[0]), path_str(&g_settings.recent[0])) &&
          back.w == wr.right - wr.left && back.h == wr.bottom - wr.top && back.x == wr.left && back.y == wr.top &&
          back.collapse_os == g_settings.collapse_os && str_eq(back.layout, buf_str(&before)) &&
          back.columns && str_eq(buf_str(&back.columns[COLS_STACK]), cols),
          "settings round trip on the test key (values, recent files, placement, layout, columns)");
    menu_recent_rebuild();
    menu_update();
    check(GetMenuItemCount(GetSubMenu(GetSubMenu(g_menu, 0), 11)) == g_settings.nrecent,
          "the Recent files submenu follows the list");

    // A layout that does not parse falls back to the default.
    Settings bad = g_settings;
    bad.layout = STR(L"H0.95(Functions*,Averages[V0.33(Called From*|V0.50(Child Calls*|Per Thread Samples*))],Call Stacks,Filters|Source*,Log)");
    Settings loaded;
    settings_defaults(&loaded);
    ok = settings_save(&bad, true) == OK && settings_load(&loaded, true) == OK;
    Err e = dock_parse(g_dock, loaded.layout);
    if (e != OK)
        dock_reset(g_dock);
    BUF(after, DOCK_TEXT_MAX);
    bool is_default = dock_format(g_dock, &after) == OK && str_eq(buf_str(&after), STR(L"V0.67(H0.67(Functions*|Averages*[V0.33(Called From*|V0.50(Child Calls*|Per Thread Samples*))],Call Stacks,Filters)|Source*,Log)"));
    say("corrupt layout value: error %d, now %.*ls", e, STR_ARG(buf_str(&after)));
    check(ok && e == ERR_FORMAT && is_default, "a corrupt saved layout falls back to the default");
    SendMessageW(g_main, WM_APP_RELAYOUT, 0, 0);

    static const Str bads[] = {
        STR_INIT(L"H0.95(Functions*,Averages[V0.33(Called From*|V0.50(Child Calls*|Per Thread Samples*))],Call Stacks,Filters|Source*,Log)"),   // fraction out of range
        STR_INIT(L"H0.50(Functions*,Functions,Call Stacks,Filters|Source*,Log)"),  // a page twice
        STR_INIT(L"H0.50(Functions*,Averages[V0.33(Called From*|V0.50(Child Calls*|Per Thread Samples*))],Call Stacks,Filters|Source*)"),       // a page missing
        STR_INIT(L"H0.50(Functions,Averages[V0.33(Called From*|V0.50(Child Calls*|Per Thread Samples*))],Call Stacks,Filters|Source*,Log)"),    // no active tab
        STR_INIT(L"V0.50(Functions*|Averages*[V0.33(Called From*|V0.50(Child Calls*|Per Thread Samples*))]|Call Stacks*,Filters,Source,Log)"),  // three nodes in a split
        STR_INIT(L"H0.50(Functions*,Nope,Call Stacks,Filters|Source*,Log)"),       // unknown page
        STR_INIT(L"H0.50(Functions*,Averages[V0.33(Called From*|V0.50(Child Calls*|Per Thread Samples*))],Call Stacks,Filters|Source*,Log"),    // unclosed split
        STR_INIT(L"V0.62|Functions*,Averages[V0.33(Called From*|V0.50(Child Calls*|Per Thread Samples*))],Call Stacks,Filters|Source*,Log"),    // the old two-group form
        STR_INIT(L"H0.50(Functions*|H0.50(Averages*[V0.33(Called From*|V0.50(Child Calls*|Per Thread Samples*))]|H0.50(Call Stacks*|H0.50(Filters*|Source*,Log))))"), // five groups
    };
    int rejected = 0;
    for (int i = 0; i < COUNTOF(bads); i++)
        rejected += dock_parse(g_dock, bads[i]) == ERR_FORMAT;
    check(rejected == COUNTOF(bads), "malformed layout strings are rejected");

    // Put the settings and the state back as they were for the rest of the run.
    // before came from dock_format, so it parses.
    (void)dock_parse(g_dock, buf_str(&before));
    SendMessageW(g_main, WM_APP_RELAYOUT, 0, 0);
    g_settings.search_path = STR(L"");
    g_settings.throttle = 100;
    sync_ui();
}

// Opens through the file dialog: finds it, types the path, accepts. Returns whether it appeared.
static int dialog_test(int command, const wchar_t *title, const Path *path)
{
    HWND d = NULL;
    PostMessageW(g_main, WM_COMMAND, command, 0);
    for (int i = 0; i < 300 && !d; i++) {
        d = FindWindowW(L"#32770", title);
        Sleep(25);
    }
    if (!d)
        return 0;
    for (int i = 0; i < 200 && !IsWindowVisible(d); i++)   // the dialog can take a while to show
        Sleep(25);
    Sleep(600);
    shot(d, STR(L"shot-filedialog"), 1);
    HWND edit = NULL;
    EnumChildWindows(d, find_edit, (LPARAM)&edit);
    if (path && edit) {
        Path typed = *path;
        SendMessageW(edit, WM_SETTEXT, 0, (LPARAM)path_cstr(&typed));
        Sleep(100);
        PostMessageW(d, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), (LPARAM)GetDlgItem(d, IDOK));
    } else {
        PostMessageW(d, WM_CLOSE, 0, 0);
    }
    for (int i = 0; i < 200 && IsWindow(d); i++)
        Sleep(25);
    return 1;
}

static void full_path(const wchar_t *name, Path *out)
{
    DWORD n = GetFullPathNameW(name, PATH_CAP, out->chars, NULL);
    out->len = n < PATH_CAP ? (int)n : 0;
}

static void open_test(void)
{
    BUF(buf, 4096);
    Path abs_saved, abs_csv;
    full_path(L"auto-saved.sleepy", &abs_saved);
    full_path(L"auto-export.csv", &abs_csv);
    DeleteFileW(path_cstr(&abs_saved));
    DeleteFileW(path_cstr(&abs_csv));

    // The capture given on the command line opens by itself at startup.
    Str base = STR(L"");
    bool has_base = g_auto_file.len > 0;
    if (has_base) {
        base = str_sub(path_str(&g_auto_file), str_rfind_char(path_str(&g_auto_file), L'\\') + 1, -1);
        check(wait_for(&g_jobs_done, 1, 30000) && g_job_result == SLEEPY_OK && g_capture,
              "the capture on the command line opens at startup");
    }

    // A missing file: the error popup shows the core's message, the old state stays.
    SleepyCapture *had = g_capture;
    int done = g_jobs_done;
    (void)path_set(&g_job_path, STR(L"C:\\no\\such\\file.sleepy"));   // a short literal always fits
    PostMessageW(g_main, WM_APP_JOB_REQ, JOB_OPEN, 0);
    int popup = wait_dialog(1, 20000);
    Sleep(300);
    BUF(msg, 600);
    text_of(g_dialog ? GetDlgItem(g_dialog, IDC_POPUP_TEXT) : NULL, &msg);
    say("error popup: %.*ls", STR_ARG(buf_str(&msg)));
    if (g_dialog)
        shot(g_dialog, STR(L"shot-error"), 0);
    if (g_dialog)
        PostMessageW(g_dialog, WM_CLOSE, 0, 0);
    wait_dialog(0, 5000);
    wait_for(&g_jobs_done, done + 1, 5000);
    check(popup && msg.len && g_job_result == SLEEPY_ERR_FAILED && g_capture == had,
          "opening a missing file shows the core's error and keeps what was open");
    status_of(&buf);
    check(has_base ? str_find(buf_str(&buf), base) >= 0 : str_eq(buf_str(&buf), STR(L"Ready")),
          "the status bar shows the capture's path again, or Ready");

    if (!has_base) {
        say("no capture file on the command line; the open tests that need one are skipped");
        return;
    }

    // Open it with a slow progress callback, so the load lasts long enough to see the UI live.
    done = g_jobs_done;
    int progress = g_job_progress;
    g_job_delay_ms = 150;
    g_job_path = g_auto_file;
    PostMessageW(g_main, WM_APP_JOB_REQ, JOB_OPEN, 0);
    int answered = 0, polls = 0;
    for (int i = 0; i < 500 && !g_job_active; i++)
        Sleep(10);
    shot(g_main, STR(L"shot-loading"), 0);
    while (g_job_active && polls < 400) {
        DWORD_PTR r;
        polls++;
        answered += SendMessageTimeoutW(g_main, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 500, &r) != 0;
        Sleep(10);
    }
    wait_for(&g_jobs_done, done + 1, 30000);
    g_job_delay_ms = 0;
    say("load: result %d, %d ticks and %d progress messages during it, UI answered %d of %d probes",
        g_job_result, g_job_ticks, g_job_progress - progress, answered, polls);
    check(g_job_result == SLEEPY_OK && g_capture, "the capture opens on the worker thread");
    check(g_job_ticks >= 2 && g_job_progress - progress >= 1 && answered == polls && polls > 0,
          "the UI kept dispatching during the load (heartbeat, progress messages, probes)");
    text_of(g_main, &buf);
    check(str_find(buf_str(&buf), base) >= 0, "the title shows the capture's path");
    status_of(&buf);
    check(str_find(buf_str(&buf), base) >= 0, "the status bar shows the capture's path");
    static BUF(log, 1 << 16);
    text_of(pages[PAGE_LOG].hwnd, &log);
    SleepyStats st = { 0 };
    bool have = g_capture && sleepy_capture_statistics(g_capture, &st) == SLEEPY_OK;
    bool lines = have;   // the statistics lines are on the Log page
    for (int i = 0; have && i < st.line_count; i++)
        lines &= str_find(buf_str(&log), st.lines[i]) >= 0;
    say("statistics: %d lines on the Log page", have ? st.line_count : -1);
    check(have && st.line_count > 0 && lines, "the capture's statistics appear on the Log page");
    check(g_settings.nrecent >= 1 && str_eq_nocase(path_str(&g_settings.recent[0]), path_str(&g_auto_file)),
          "the recent files list has the capture first");
    check((GetMenuState(g_menu, IDM_SAVEAS, MF_BYCOMMAND) & MF_GRAYED) == 0, "Save As is enabled with a capture open");
    shot(g_main, STR(L"shot-opened"), 0);

    // A load that is cancelled with Esc leaves the open capture as it was.
    SleepyCapture *before = g_capture;
    done = g_jobs_done;
    g_job_delay_ms = 300;
    g_job_path = g_auto_file;
    PostMessageW(g_main, WM_APP_JOB_REQ, JOB_OPEN, 0);
    for (int i = 0; i < 500 && !g_job_active; i++)
        Sleep(10);
    Sleep(150);
    post_key(VK_ESCAPE, 0);
    wait_for(&g_jobs_done, done + 1, 30000);
    g_job_delay_ms = 0;
    check(g_job_result == SLEEPY_ERR_CANCELLED && g_capture == before, "Esc cancels a load and keeps the open capture");
    status_of(&buf);
    check(str_find(buf_str(&buf), base) >= 0, "the status bar returns to the capture's path after a cancel");

    // Save As and an export through the same worker; the title follows Save As.
    done = g_jobs_done;
    g_job_path = abs_saved;
    PostMessageW(g_main, WM_APP_JOB_REQ, JOB_SAVEAS, 0);
    wait_for(&g_jobs_done, done + 1, 30000);
    bool saved = g_job_result == SLEEPY_OK && GetFileAttributesW(path_cstr(&abs_saved)) != INVALID_FILE_ATTRIBUTES;
    text_of(g_main, &buf);
    check(saved && str_find(buf_str(&buf), STR(L"auto-saved.sleepy")) >= 0, "Save As writes the file and the title follows");
    done = g_jobs_done;
    g_job_path = abs_csv;
    PostMessageW(g_main, WM_APP_JOB_REQ, JOB_CSV, 0);
    wait_for(&g_jobs_done, done + 1, 30000);
    WIN32_FILE_ATTRIBUTE_DATA fa = { 0 };
    bool exported = g_job_result == SLEEPY_OK && GetFileAttributesExW(path_cstr(&abs_csv), GetFileExInfoStandard, &fa) &&
                    (fa.nFileSizeLow || fa.nFileSizeHigh);
    check(exported, "Export as CSV writes a file");
    DeleteFileW(path_cstr(&abs_saved));
    DeleteFileW(path_cstr(&abs_csv));

    // The Save As dialog cancelled, then the Open dialog accepting the capture's path.
    done = g_jobs_done;
    int shown = dialog_test(IDM_SAVEAS, L"Save File As", NULL);
    sync_ui();
    check(shown && g_jobs_done == done && !g_job_active, "cancelling the Save As dialog does nothing");
    done = g_jobs_done;
    shown = dialog_test(IDM_OPEN, L"Open File", &g_auto_file);
    bool opened = shown && wait_for(&g_jobs_done, done + 1, 30000);
    check(opened && g_job_result == SLEEPY_OK && g_capture != before, "File > Open through the dialog opens the capture");

    // The statistics popup from the View menu.
    PostMessageW(g_main, WM_COMMAND, IDM_STATS, 0);
    int up = wait_dialog(1, 5000);
    Sleep(300);
    if (g_dialog)
        shot(g_dialog, STR(L"shot-stats"), 0);
    if (g_dialog)
        PostMessageW(g_dialog, WM_CLOSE, 0, 0);
    check(up && wait_dialog(0, 5000), "Show Profiling Statistics opens a popup and it closes");
}

DWORD WINAPI autopilot(void *arg)
{
    ui_thread = (DWORD)(UINT_PTR)arg;
    while (!g_ready || !IsWindowVisible(g_main))
        Sleep(10);
    Sleep(500);
    sync_ui();
    if (GetEnvironmentVariableW(L"SLEEPY_SILENT_CRASH", NULL, 0))
        check((GetErrorMode() & SEM_NOGPFAULTERRORBOX) != 0, "SLEEPY_SILENT_CRASH turns the crash boxes off");

    if (g_profile_only) {
        profile_autotest();
        PostMessageW(g_main, WM_CLOSE, 0, 0);
        return 0;
    }
    if (!g_views_only && !g_source_only) {
        docking_test();
        settings_test();
    }
    open_test();
    views_autotest();
    if (g_views_only || g_source_only) {
        PostMessageW(g_main, WM_CLOSE, 0, 0);
        return 0;
    }

    profile_autotest();

    say("About command");
    PostMessageW(g_main, WM_COMMAND, IDM_ABOUT, 0);
    check(wait_dialog(1, 5000), "About opens as a popup");
    Sleep(500);
    HWND dlg = g_dialog;
    shot(dlg, STR(L"shot-about"), 0);
    a11y_check(dlg, "About box");

    // Synthetic DPI changes: 1.5x the size at 144 dpi, then back to 96.
    for (int k = 0; k < 2; k++) {
        RECT dr, nr;
        GetWindowRect(dlg, &dr);
        nr = (RECT){ dr.left, dr.top, dr.left + (dr.right - dr.left) * (k == 0 ? 3 : 2) / (k == 0 ? 2 : 3),
                     dr.top + (dr.bottom - dr.top) * (k == 0 ? 3 : 2) / (k == 0 ? 2 : 3) };
        UINT d = k == 0 ? 144 : 96;
        say("WM_DPICHANGED to %u dpi", d);
        SendMessageW(dlg, WM_DPICHANGED, MAKEWPARAM(d, d), (LPARAM)&nr);
        Sleep(300);
        shot(dlg, k == 0 ? STR(L"shot-about-144") : STR(L"shot-about-96"), 0);
    }
    say("close About");
    PostMessageW(dlg, WM_CLOSE, 0, 0);
    check(wait_dialog(0, 5000), "About closes");
    Sleep(200);

    menu_test();
    int ran = g_menu_count;
    say("F1 (accelerator for Documentation)");
    post_key(VK_F1, 0);
    Sleep(200);
    check(g_menu_last == IDM_DOCS && g_menu_count == ran + 1, "F1 runs Documentation (the link is only logged under --auto)");

    // Fake system theme changes: the other mode, then back.
    int start_dark = g_dark, switched = 0;
    for (int k = 0; k < 2; k++) {
        g_force_mode = !g_dark;
        say("setting change to %s", g_force_mode ? "dark" : "light");
        SendMessageW(g_main, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet");
        sync_ui();
        Sleep(200);
        switched += g_dark == (k == 0 ? !start_dark : start_dark);
        shot(g_main, k == 0 ? STR(L"shot-switched") : STR(L"shot-restored"), 0);
        views_theme_test();
        if (k == 0)
            menu_test();
    }
    g_force_mode = -1;
    check(switched == 2, "the theme follows setting changes live, there and back");

    // A synthetic DPI change of the main window: 144 dpi, then 96 again. Sizes follow; DIPs stay.
    {
        HWND fl = views_control(0);
        int w0 = fl ? ListView_GetColumnWidth(fl, 0) : 0;
        RECT s0;
        GetWindowRect(g_status, &s0);
        LOGFONTW f0 = { 0 }, f1 = { 0 };
        GetObjectW(g_font, sizeof f0, &f0);
        BUF(cols, COLS_CAP);
        buf_put(&cols, buf_str(&g_settings.columns[COLS_FUNCTIONS]));
        for (int k = 0; k < 2; k++) {
            RECT mr, nr;
            GetWindowRect(g_main, &mr);
            nr = (RECT){ mr.left, mr.top, mr.left + (mr.right - mr.left) * (k == 0 ? 3 : 2) / (k == 0 ? 2 : 3),
                         mr.top + (mr.bottom - mr.top) * (k == 0 ? 3 : 2) / (k == 0 ? 2 : 3) };
            UINT d = k == 0 ? 144 : 96;
            say("main window WM_DPICHANGED to %u dpi", d);
            SendMessageW(g_main, WM_DPICHANGED, MAKEWPARAM(d, d), (LPARAM)&nr);
            sync_ui();
            Sleep(300);
            int w = fl ? ListView_GetColumnWidth(fl, 0) : 0;
            RECT s;
            GetWindowRect(g_status, &s);
            if (k == 0) {
                GetObjectW(g_font, sizeof f1, &f1);
                shot(g_main, STR(L"shot-main-144"), 0);
                check(abs(w - w0 * 3 / 2) <= 2 && s.bottom - s.top > s0.bottom - s0.top && abs(f1.lfHeight) > abs(f0.lfHeight),
                      "at 144 dpi the columns, the status bar and the font are larger (%d -> %d px)", w0, w);
            } else {
                GetObjectW(g_font, sizeof f1, &f1);
                check(abs(w - w0) <= 1 && s.bottom - s.top == s0.bottom - s0.top && f1.lfHeight == f0.lfHeight,
                      "back at 96 dpi the sizes are as before (%d px)", w);
            }
        }
        check(str_eq(buf_str(&g_settings.columns[COLS_FUNCTIONS]), buf_str(&cols)), "the kept column widths (DIPs) did not change");
    }

    // The user's own key is only read: the values must look like wx's (no write happens here).
    {
        ARENA_SCOPE(scope, &g_settings_arena);
        Settings real;
        settings_defaults(&real);
        check(settings_load(&real, false) == OK && real.appearance >= APPEAR_LIGHT &&
              real.appearance <= APPEAR_SYSTEM && real.throttle >= 1 && real.cache.len && real.server.len,
              "the real settings key reads (read only)");
        say("real key: appearance %d, throttle %d, collapse %d, %d recent files, window %dx%d at %d,%d%s, cache %.*ls",
            real.appearance, real.throttle, real.collapse_os, real.nrecent, real.w, real.h, real.x, real.y,
            real.maximized ? " (maximized)" : "", STR_ARG(real.cache));
    }

    // Closing while a load runs cancels it, waits for the worker, saves and exits.
    int done = g_jobs_done;
    g_job_delay_ms = 300;
    g_job_path = g_auto_file;
    if (g_auto_file.len) {
        PostMessageW(g_main, WM_APP_JOB_REQ, JOB_OPEN, 0);
        for (int i = 0; i < 500 && !g_job_active; i++)
            Sleep(10);
        Sleep(150);
    }
    say("close main window (while a load runs, if there is a capture)");
    PostMessageW(g_main, WM_CLOSE, 0, 0);
    if (g_auto_file.len)
        check(wait_for(&g_jobs_done, done + 1, 30000) && g_job_result == SLEEPY_ERR_CANCELLED,
              "closing the window cancels a running load");
    return 0;
}
