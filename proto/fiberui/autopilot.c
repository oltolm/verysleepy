// --auto: screenshots, posted mouse input, the sync handshake and the scenario thread.
#include "autopilot.h"
#include "layout.h"
#include "menu.h"
#include "source.h"
#define COBJMACROS
#include <oleacc.h>
#include <uiautomationclient.h>

HANDLE g_sync;
volatile int g_synth_mods;
static DWORD ui_thread;

// from_screen: copy the window's screen area, so popup windows above it (the drop marker) show too.
static Err screenshot(HWND h, const char *path, int from_screen)
{
    RECT r;
    if (!GetWindowRect(h, &r))
        return ERR_WIN32;
    int w = r.right - r.left, ht = r.bottom - r.top;
    Err e = OK;
    HDC screen DEFER(defer_release_screen_dc) = GetDC(NULL);
    HDC dc DEFER(defer_delete_dc) = CreateCompatibleDC(screen);
    BITMAPINFO bi = { .bmiHeader = { sizeof bi.bmiHeader, w, -ht, 1, 32, BI_RGB } };
    void *bits;
    HBITMAP bmp DEFER(defer_delete_bitmap) = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!dc || !bmp)
        return ERR_WIN32;
    Selected sel DEFER(defer_deselect) = { dc, SelectObject(dc, bmp) };
    if (from_screen ? !BitBlt(dc, 0, 0, w, ht, screen, r.left, r.top, SRCCOPY | CAPTUREBLT)
                    : !PrintWindow(h, dc, PW_RENDERFULLCONTENT))
        e = ERR_WIN32;
    GdiFlush();
    if (e != OK)
        return e;

    FILE *f = fopen(path, "wb");
    if (!f)
        return ERR_IO;
    BITMAPFILEHEADER fh = { 0x4D42, (DWORD)(sizeof fh + sizeof bi.bmiHeader + w * ht * 4), 0, 0,
                            (DWORD)(sizeof fh + sizeof bi.bmiHeader) };
    if (fwrite(&fh, sizeof fh, 1, f) != 1 || fwrite(&bi.bmiHeader, sizeof bi.bmiHeader, 1, f) != 1 ||
        fwrite(bits, 4, (size_t)w * ht, f) != (size_t)w * ht)
        e = ERR_IO;
    if (fclose(f) != 0)
        e = ERR_IO;
    return e;
}

static void post_mouse(UINT msg, POINT p)
{
    PostMessageW(g_main, msg, MK_AUTOPILOT | (msg == WM_LBUTTONUP ? 0 : MK_LBUTTON), MAKELPARAM(p.x, p.y));
    Sleep(30);
}

// Returns once the UI thread has handled everything posted so far, so the
// layout rectangles read next are current.
static void sync_ui(void)
{
    PostMessageW(g_main, WM_APP_SYNC, 0, 0);
    if (WaitForSingleObject(g_sync, 5000) != WAIT_OBJECT_0)
        puts("[auto] UI did not answer within 5 s");
}

// shot: a file to save (from the screen, with the drop marker) just before the button comes up.
static void drag_path(POINT from, POINT to, const char *shot)
{
    for (int k = 1; k <= 6; k++)
        post_mouse(WM_MOUSEMOVE, (POINT){ from.x + (to.x - from.x) * k / 6, from.y + (to.y - from.y) * k / 6 });
    if (shot) {
        sync_ui();
        Sleep(100);
        if (screenshot(g_main, shot, 1) == OK)
            printf("[auto] saved %s\n", shot);
        else
            puts("[auto] screenshot failed");
    }
    post_mouse(WM_LBUTTONUP, to);
    sync_ui();
}

// Posts a key to the window that has the keyboard focus; the pump takes modifiers from mods.
static void post_key(UINT vk, int mods)
{
    GUITHREADINFO gi = { .cbSize = sizeof gi };
    HWND target = GetGUIThreadInfo(ui_thread, &gi) && gi.hwndFocus ? gi.hwndFocus : g_main;
    g_synth_mods = mods;
    PostMessageW(target, mods & KM_ALT ? WM_SYSKEYDOWN : WM_KEYDOWN, vk, mods & KM_ALT ? 1 << 29 : 0);
    sync_ui();   // the pump re-posts the key to the main window, hence twice
    sync_ui();
}

// Keys go to the main window; an open menu's modal loop reads them from the thread's queue.
static void menu_key(UINT vk)
{
    PostMessageW(g_main, WM_KEYDOWN, vk, 0);
    Sleep(300);
}

static int in_menu_mode(void)
{
    GUITHREADINFO gi = { .cbSize = sizeof gi };
    return GetGUIThreadInfo(ui_thread, &gi) && (gi.flags & GUI_INMENUMODE);
}

static void menu_shot(const char *tag, const char *what)
{
    char path[96];
    snprintf(path, sizeof path, "menu-%s-%s.bmp", tag, what);
    printf("[auto] %s %s\n", screenshot(g_main, path, 1) == OK ? "saved" : "screenshot failed:", path);
}

// Opens the menu bar by keyboard, shots each stage, checks that sampling went on while it was
// open, chooses a command and checks it ran, then opens and cancels the Export submenu.
static void menu_test(void)
{
    const char *tag = g_dark ? "dark" : "light";
    int count = g_menu_count;
    int checked = (GetMenuState(g_menu, IDM_VIEW_SAMPLES, MF_BYCOMMAND) & MF_CHECKED) != 0;
    printf("[auto] menu test, %s\n", tag);    PostMessageW(g_main, WM_SYSCOMMAND, SC_KEYMENU, 0);   // like pressing and releasing Alt
    for (int i = 0; i < 100 && !in_menu_mode(); i++)
        Sleep(20);
    int opened = in_menu_mode();
    Sleep(300);
    menu_shot(tag, "1-bar");
    menu_key(VK_DOWN);
    menu_shot(tag, "2-file");
    int rows = g_rows;
    menu_key(VK_RIGHT);
    Sleep(300);
    menu_shot(tag, "3-view");
    int sampled = g_rows - rows;
    menu_key(VK_RETURN);
    for (int i = 0; i < 100 && in_menu_mode(); i++)
        Sleep(20);
    Sleep(300);
    int toggled = ((GetMenuState(g_menu, IDM_VIEW_SAMPLES, MF_BYCOMMAND) & MF_CHECKED) != 0) != checked;
    printf("[auto] menu %s: opened %d, sampled %d rows while open, command %d ran %d time(s), check toggled %d, closed %d\n",
           opened && sampled > 0 && g_menu_last == IDM_VIEW_SAMPLES && g_menu_count == count + 1 && toggled &&
           !in_menu_mode() ? "ok" : "FAILED", opened, sampled, g_menu_last, g_menu_count - count, toggled, !in_menu_mode());

    PostMessageW(g_main, WM_SYSCOMMAND, SC_KEYMENU, 'f');   // Alt+F
    Sleep(300);
    PostMessageW(g_main, WM_CHAR, 'e', 0);                   // the Export mnemonic opens the submenu
    Sleep(300);
    menu_shot(tag, "4-export");
    menu_key(VK_ESCAPE);
    menu_key(VK_ESCAPE);
    menu_key(VK_ESCAPE);
    for (int i = 0; i < 50 && in_menu_mode(); i++)
        Sleep(20);
    printf("[auto] menu %s: Escape closed it\n", in_menu_mode() ? "FAILED" : "ok");
}

// Shows the Source page and checks the Scintilla view with messages sent from this thread (the UI
// thread owns the view). Always: theme colours and a screenshot. full: also the contents, read-only,
// jumping, and scrolling while the sampling fiber runs.
static void source_test(int full)
{
    const char *tag = g_dark ? "dark" : "light";
    HWND sci = pages[PAGE_SOURCE].hwnd;
    for (int i = 0; i < ngroups; i++)
        for (int j = 0; j < groups[i].n; j++)
            if (groups[i].page[j] == PAGE_SOURCE)
                groups[i].active = j;
    SendMessageW(g_main, WM_APP_RELAYOUT, 0, 0);
    sync_ui();
    Sleep(200);

    COLORREF back = (COLORREF)SendMessageW(sci, SCI_STYLEGETBACK, STYLE_DEFAULT, 0);
    COLORREF comment = (COLORREF)SendMessageW(sci, SCI_STYLEGETFORE, SCE_C_COMMENTLINE, 0);
    int themed = back == (g_dark ? RGB(0x1F, 0x1F, 0x1F) : RGB(0xFF, 0xFF, 0xFF)) &&
                 comment == (g_dark ? RGB(0x6A, 0x99, 0x55) : RGB(0x00, 0x80, 0x00));
    printf("[auto] source %s: page visible %d, theme %s (background %06lX, comment %06lX)\n", tag,
           IsWindowVisible(sci), themed ? "ok" : "FAILED", (unsigned long)back, (unsigned long)comment);

    if (full) {
        char lexer[32] = "";
        SendMessageW(sci, SCI_GETLEXERLANGUAGE, 0, (LPARAM)lexer);
        int lines = (int)SendMessageW(sci, SCI_GETLINECOUNT, 0, 0);
        // Styles by position: line 1 is a comment, line 2 is #include.
        int s_comment = (int)SendMessageW(sci, SCI_GETSTYLEAT, 0, 0);
        int s_prep = (int)SendMessageW(sci, SCI_GETSTYLEAT, SendMessageW(sci, SCI_POSITIONFROMLINE, 1, 0), 0);
        printf("[auto] source: lexer \"%s\", %d lines, style of line 1 %d (want %d), line 2 %d (want %d): %s\n",
               lexer, lines, s_comment, SCE_C_COMMENTLINE, s_prep, SCE_C_PREPROCESSOR,
               strcmp(lexer, "cpp") == 0 && s_comment == SCE_C_COMMENTLINE && s_prep == SCE_C_PREPROCESSOR ? "ok" : "FAILED");

        // Margin text and markers on every line against the fake counts.
        int bad = 0, hot1 = 0, hot2 = 0;
        for (int i = 0; i < lines; i++) {
            int n = source_fake_count(i + 1);
            char want[16] = "", got[16] = "";
            if (n)
                snprintf(want, sizeof want, "%d", n);
            if (SendMessageW(sci, SCI_MARGINGETTEXT, i, 0) < (int)sizeof got)
                SendMessageW(sci, SCI_MARGINGETTEXT, i, (LPARAM)got);
            int marks = (int)SendMessageW(sci, SCI_MARKERGET, i, 0);
            int want_marks = n >= HOT2 ? 2 : n >= HOT1 ? 1 : 0;
            hot1 += n >= HOT1 && n < HOT2;
            hot2 += n >= HOT2;
            bad += strcmp(want, got) != 0 || marks != want_marks;
        }
        printf("[auto] source: margin text and markers on %d lines, %d level-1 and %d level-2 hot lines, %d wrong: %s\n",
               lines, hot1, hot2, bad, bad == 0 && hot1 && hot2 ? "ok" : "FAILED");

        // Jump to a line that has a hot count and check it is centred.
        int target = 300;
        while (source_fake_count(target) < HOT2)
            target++;
        SendMessageW(g_main, WM_APP_GOTO, (WPARAM)target, 0);
        int first = (int)SendMessageW(sci, SCI_GETFIRSTVISIBLELINE, 0, 0);
        int onscreen = (int)SendMessageW(sci, SCI_LINESONSCREEN, 0, 0);
        int caret = (int)SendMessageW(sci, SCI_LINEFROMPOSITION, SendMessageW(sci, SCI_GETCURRENTPOS, 0, 0), 0) + 1;
        char text[16] = "";
        SendMessageW(sci, SCI_MARGINGETTEXT, target - 1, (LPARAM)text);
        int mid = first + onscreen / 2 + 1;
        printf("[auto] source: goto line %d (count %s, marker mask %d): caret line %d, first visible %d of %d on screen, centred %s\n",
               target, text, (int)SendMessageW(sci, SCI_MARKERGET, target - 1, 0), caret, first + 1, onscreen,
               caret == target && abs(mid - target) <= 1 ? "ok" : "FAILED");

        // Read-only: an insert and typing change nothing.
        int len = (int)SendMessageW(sci, SCI_GETLENGTH, 0, 0);
        SendMessageW(sci, SCI_INSERTTEXT, 0, (LPARAM)"X");
        SendMessageW(sci, WM_CHAR, 'x', 0);
        SendMessageW(sci, SCI_REPLACESEL, 0, (LPARAM)"Y");
        int after = (int)SendMessageW(sci, SCI_GETLENGTH, 0, 0);
        printf("[auto] source: read-only %d, length %d before and %d after the insert attempts: %s\n",
               (int)SendMessageW(sci, SCI_GETREADONLY, 0, 0), len, after,
               SendMessageW(sci, SCI_GETREADONLY, 0, 0) && len == after ? "ok" : "FAILED");
    }

    char path[64];
    snprintf(path, sizeof path, "shot-source-%s.bmp", tag);
    printf("[auto] %s %s\n", screenshot(g_main, path, 0) == OK ? "saved" : "screenshot failed:", path);

    if (full) {
        // Scroll by message, by scroll bar message and by wheel while the profile fiber samples on its timer.
        HWND sci = pages[PAGE_SOURCE].hwnd;
        RECT wr;
        GetWindowRect(sci, &wr);
        int rows = g_rows, notes = g_source_notes, first = (int)SendMessageW(sci, SCI_GETFIRSTVISIBLELINE, 0, 0);
        for (int i = 0; i < 20; i++) {
            SendMessageW(sci, SCI_LINESCROLL, 0, 4);
            Sleep(30);
        }
        for (int i = 0; i < 6; i++) {
            SendMessageW(sci, WM_VSCROLL, SB_PAGEDOWN, 0);
            Sleep(30);
        }
        for (int i = 0; i < 10; i++) {
            SendMessageW(sci, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)(short)-WHEEL_DELTA), MAKELPARAM(wr.left + 100, wr.top + 100));
            Sleep(30);
        }
        int moved = (int)SendMessageW(sci, SCI_GETFIRSTVISIBLELINE, 0, 0) - first;
        printf("[auto] source: scrolled %d lines, %d notifications answered, %d rows sampled meanwhile: %s\n",
               moved, g_source_notes - notes, g_rows - rows,
               moved != 0 && g_source_notes > notes && g_rows - rows >= 4 ? "ok" : "FAILED");
        SendMessageW(g_main, WM_APP_GOTO, 300, 0);
    }
}

// What an accessibility client sees of the Scintilla window: MSAA (oleacc) and UI Automation.
static void a11y_test(void)
{
    HWND sci = pages[PAGE_SOURCE].hwnd;
    SendMessageW(g_main, WM_APP_FOCUS, (WPARAM)sci, 0);
    GUITHREADINFO gi = { .cbSize = sizeof gi };
    int has_caret = GetGUIThreadInfo(ui_thread, &gi) && gi.hwndCaret == sci;
    printf("[auto] a11y: SCI_GETACCESSIBILITY %d, WM_GETOBJECT(OBJID_CLIENT) %lld (0: not handled), system caret on the view %d (rect %ldx%ld at %ld,%ld)\n",
           (int)SendMessageW(sci, SCI_GETACCESSIBILITY, 0, 0), (long long)SendMessageW(sci, WM_GETOBJECT, 0, OBJID_CLIENT),
           has_caret, gi.rcCaret.right - gi.rcCaret.left, gi.rcCaret.bottom - gi.rcCaret.top, gi.rcCaret.left, gi.rcCaret.top);

    HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(com)) {
        puts("[auto] a11y: CoInitializeEx failed");
        return;
    }
    static const struct { long id; const char *name; } objects[] = { { OBJID_CLIENT, "client" }, { OBJID_VSCROLL, "vertical scroll bar" } };
    for (int i = 0; i < COUNTOF(objects); i++) {
        IAccessible *acc = NULL;
        HRESULT hr = AccessibleObjectFromWindow(sci, (DWORD)objects[i].id, &IID_IAccessible, (void **)&acc);
        if (FAILED(hr) || !acc) {
            printf("[auto] a11y MSAA %s: AccessibleObjectFromWindow failed 0x%08lX\n", objects[i].name, (unsigned long)hr);
            continue;
        }
        VARIANT self = { .vt = VT_I4, .lVal = CHILDID_SELF }, role = { .vt = VT_EMPTY };
        BSTR name = NULL, value = NULL;
        long children = -1;
        HRESULT hn = IAccessible_get_accName(acc, self, &name);
        HRESULT hv = IAccessible_get_accValue(acc, self, &value);
        HRESULT hr2 = IAccessible_get_accRole(acc, self, &role);
        IAccessible_get_accChildCount(acc, &children);
        wchar_t role_text[64] = L"";
        if (hr2 == S_OK && role.vt == VT_I4)
            GetRoleTextW(role.lVal, role_text, COUNTOF(role_text));
        printf("[auto] a11y MSAA %s: role %ls, name %u chars \"%.20ls\" (0x%lX), value %ls (0x%lX), %ld children\n",
               objects[i].name, role_text, name ? SysStringLen(name) : 0, name ? name : L"", (unsigned long)hn,
               value ? value : L"(none)", (unsigned long)hv, children);
        SysFreeString(name);
        SysFreeString(value);
        IAccessible_Release(acc);
    }

    IUIAutomation *ua = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER, &IID_IUIAutomation, (void **)&ua);
    IUIAutomationElement *el = NULL;
    if (SUCCEEDED(hr) && ua)
        hr = IUIAutomation_ElementFromHandle(ua, sci, &el);
    if (FAILED(hr) || !el) {
        printf("[auto] a11y UIA: ElementFromHandle failed 0x%08lX\n", (unsigned long)hr);
    } else {
        int type = 0, focusable = 0, focused = 0;
        BSTR name = NULL, cls = NULL, localized = NULL;
        IUIAutomationElement_get_CurrentControlType(el, &type);
        IUIAutomationElement_get_CurrentName(el, &name);
        IUIAutomationElement_get_CurrentClassName(el, &cls);
        IUIAutomationElement_get_CurrentLocalizedControlType(el, &localized);
        IUIAutomationElement_get_CurrentIsKeyboardFocusable(el, &focusable);
        IUIAutomationElement_get_CurrentHasKeyboardFocus(el, &focused);
        printf("[auto] a11y UIA: control type %d (%ls), class %ls, name %u chars \"%.20ls\", keyboard focusable %d, has focus %d\n",
               type, localized ? localized : L"?", cls ? cls : L"(none)", name ? SysStringLen(name) : 0,
               name ? name : L"", focusable, focused);
        static const struct { PATTERNID id; const char *name; } patterns[] = {
            { UIA_TextPatternId, "Text" }, { UIA_TextPattern2Id, "Text2" }, { UIA_ValuePatternId, "Value" },
            { UIA_ScrollPatternId, "Scroll" },
        };
        for (int i = 0; i < COUNTOF(patterns); i++) {
            IUnknown *pat = NULL;
            HRESULT hp = IUIAutomationElement_GetCurrentPattern(el, patterns[i].id, &pat);
            printf("[auto] a11y UIA: %s pattern %s\n", patterns[i].name, SUCCEEDED(hp) && pat ? "available" : "not available");
            if (pat)
                pat->lpVtbl->Release(pat);
        }
        SysFreeString(name);
        SysFreeString(cls);
        SysFreeString(localized);
        IUIAutomationElement_Release(el);
    }
    if (ua)
        IUIAutomation_Release(ua);
    CoUninitialize();
}

static void synth_drag_tab(int slot, int idx, POINT to, const char *shot)
{
    RECT ir;
    TabCtrl_GetItemRect(g_tabs[slot], idx, &ir);
    POINT p = { r_tabs[slot].left + (ir.left + ir.right) / 2, r_tabs[slot].top + (ir.top + ir.bottom) / 2 };
    printf("[auto] drag tab %d of group %d\n", idx, slot);
    PostMessageW(g_main, WM_APP_TABPRESS, MAKEWPARAM(slot, idx), MAKELPARAM(p.x, p.y));
    drag_path(p, to, shot);
}

static POINT center(RECT r)
{
    return (POINT){ (r.left + r.right) / 2, (r.top + r.bottom) / 2 };
}

DWORD WINAPI autopilot(void *arg)
{
    ui_thread = (DWORD)(UINT_PTR)arg;
    while (!g_ready || !IsWindowVisible(g_main))
        Sleep(10);
    Sleep(300);
    puts("[auto] click Start");
    PostMessageW(g_start, BM_CLICK, 0, 0);
    Sleep(400);
    sync_ui();

    synth_drag_tab(0, 1, (POINT){ r_group[0].right - S(10), center(r_group[0]).y }, NULL);
    synth_drag_tab(0, 1, center(r_group[1]), NULL);

    puts("[auto] drag splitter");
    POINT s = center(r_splitter);
    post_mouse(WM_LBUTTONDOWN, s);
    drag_path(s, (POINT){ r_dock.left + (r_dock.right - r_dock.left) * 3 / 10, s.y }, NULL);
    if (screenshot(g_main, "shot-dispatch.bmp", 0) == OK)
        puts("[auto] saved shot-dispatch.bmp");
    else
        puts("[auto] screenshot failed");

    for (int slot = 0; slot < ngroups; slot++) {
        int sel = TabCtrl_GetCurSel(g_tabs[slot]);
        if (TabCtrl_GetItemCount(g_tabs[slot]) < 2)
            continue;
        RECT ir;
        TabCtrl_GetItemRect(g_tabs[slot], sel == 0 ? 1 : 0, &ir);
        SendMessageW(g_tabs[slot], WM_MOUSEMOVE, MK_AUTOPILOT, MAKELPARAM((ir.left + ir.right) / 2, (ir.top + ir.bottom) / 2));
        puts("[auto] hover a tab");
        break;
    }
    if (screenshot(g_main, "shot-hover.bmp", 0) == OK)
        puts("[auto] saved shot-hover.bmp");
    else
        puts("[auto] screenshot failed");

    // Reorder inside group 1, insert into group 0 at a position, then to the end of group 0.
    RECT ir;
    TabCtrl_GetItemRect(g_tabs[1], 0, &ir);
    synth_drag_tab(1, 1, (POINT){ r_tabs[1].left + ir.left + S(3), center(r_tabs[1]).y }, "shot-reorder.bmp");
    TabCtrl_GetItemRect(g_tabs[0], 0, &ir);
    synth_drag_tab(1, 0, (POINT){ r_tabs[0].left + ir.left + S(3), center(r_tabs[0]).y }, NULL);
    synth_drag_tab(0, 0, (POINT){ r_tabs[0].right - S(10), center(r_tabs[0]).y }, NULL);

    // Keys: F6 and Shift+F6 between the groups, Ctrl+Alt+arrows for the splitter.
    puts("[auto] F6, F6, Shift+F6");
    post_key(VK_F6, 0);
    post_key(VK_F6, 0);
    post_key(VK_F6, KM_SHIFT);
    puts("[auto] Ctrl+Alt+Right, Up (wrong axis), Left");
    post_key(VK_RIGHT, KM_CTRL | KM_ALT);
    post_key(VK_UP, KM_CTRL | KM_ALT);
    post_key(VK_LEFT, KM_CTRL | KM_ALT);
    GUITHREADINFO gi = { .cbSize = sizeof gi };
    if (GetGUIThreadInfo(ui_thread, &gi))
        for (int p = 0; p < NPAGES; p++)
            if (gi.hwndFocus == pages[p].hwnd)
                printf("[auto] keyboard focus is on %.*ls\n", pages[p].title.len, pages[p].title.chars);

    // Save, reset, load and compare; then corrupted strings must be rejected or fall back to the default.
    LayoutBuf before, after;
    Path tp;
    if (layout_path(&tp, L"fiberui-test.layout") != OK || layout_format(&before) != OK || layout_save(&tp) != OK) {
        puts("[auto] layout save failed");
    } else {
        layout_reset();
        Err e = layout_restore(&tp);
        int same = e == OK && layout_format(&after) == OK && before.len == after.len &&
                   wmemcmp(before.chars, after.chars, before.len) == 0;
        printf("[auto] layout round trip %s: %.*ls\n", same ? "ok" : "FAILED", before.len, before.chars);
        SendMessageW(g_main, WM_APP_RELAYOUT, 0, 0);
    }
    static const Str bad[] = {
        STR_INIT(L"H0.95|Functions*,Callers,Log,Source"),  // fraction out of range
        STR_INIT(L"H0.50|Functions*,Functions,Log,Source"), // a page twice
        STR_INIT(L"H0.50|Functions*,Callers,Log"),         // a page missing
        STR_INIT(L"H0.50|Functions,Callers,Log,Source"),   // no active tab
        STR_INIT(L"V0.50|Functions*|Callers*|Log*,Source"), // three groups
        STR_INIT(L"H0.50|Functions*,Nope,Log,Source"),     // unknown page
    };
    int rejected = 0;
    for (int i = 0; i < COUNTOF(bad); i++)
        rejected += layout_parse(bad[i]) == ERR_FORMAT;
    printf("[auto] corrupted layout strings rejected: %d of %d\n", rejected, COUNTOF(bad));
    FILE *bf = _wfopen(tp.chars, L"wb");
    if (bf) {
        fputs("H0.95|Functions*,Callers,Log,Source\n", bf);
        fclose(bf);
    }
    Err be = layout_restore(&tp);
    if (layout_format(&after) == OK)
        printf("[auto] corrupted layout file: error %d, now %.*ls\n", (int)be, after.len, after.chars);
    SendMessageW(g_main, WM_APP_RELAYOUT, 0, 0);
    DeleteFileW(tp.chars);
    sync_ui();

    source_test(1);
    a11y_test();

    puts("[auto] click About");
    PostMessageW(g_about, BM_CLICK, 0, 0);
    while (!g_dialog)
        Sleep(10);
    Sleep(500);
    HWND dlg = g_dialog;
    if (screenshot(dlg, "shot-about.bmp", 0) == OK)
        puts("[auto] saved shot-about.bmp");
    else
        puts("[auto] screenshot failed");

    // Synthetic DPI changes: 1.5x the size at 144 dpi, then back to 96.
    for (int k = 0; k < 2; k++) {
        RECT dr, nr;
        GetWindowRect(dlg, &dr);
        nr = (RECT){ dr.left, dr.top, dr.left + (dr.right - dr.left) * (k == 0 ? 3 : 2) / (k == 0 ? 2 : 3),
                     dr.top + (dr.bottom - dr.top) * (k == 0 ? 3 : 2) / (k == 0 ? 2 : 3) };
        UINT d = k == 0 ? 144 : 96;
        printf("[auto] WM_DPICHANGED to %u dpi\n", d);
        SendMessageW(dlg, WM_DPICHANGED, MAKEWPARAM(d, d), (LPARAM)&nr);
        Sleep(300);
        if (screenshot(dlg, k == 0 ? "shot-about-144.bmp" : "shot-about-96.bmp", 0) == OK)
            puts("[auto] saved the About screenshot");
        else
            puts("[auto] screenshot failed");
    }
    puts("[auto] close About dialog");
    PostMessageW(dlg, WM_CLOSE, 0, 0);
    while (g_dialog)
        Sleep(10);
    Sleep(200);

    menu_test();
    puts("[auto] F1 (accelerator for About)");
    post_key(VK_F1, 0);
    for (int i = 0; i < 100 && !g_dialog; i++)
        Sleep(10);
    printf("[auto] F1 opened About: %s\n", g_dialog ? "ok" : "FAILED");
    if (g_dialog) {
        PostMessageW(g_dialog, WM_CLOSE, 0, 0);
        while (g_dialog)
            Sleep(10);
    }

    // Fake system theme changes: the other mode, then back.
    for (int k = 0; k < 2; k++) {
        g_force_mode = !g_dark;
        printf("[auto] setting change to %s\n", g_force_mode ? "dark" : "light");
        SendMessageW(g_main, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet");
        sync_ui();
        Sleep(200);
        if (screenshot(g_main, k == 0 ? "shot-switched.bmp" : "shot-restored.bmp", 0) == OK)
            puts("[auto] saved the screenshot");
        else
            puts("[auto] screenshot failed");
        source_test(0);
        if (k == 0)
            menu_test();
    }
    g_force_mode = -1;

    puts("[auto] click Stop");
    PostMessageW(g_start, BM_CLICK, 0, 0);
    Sleep(200);
    puts("[auto] close main window");
    PostMessageW(g_main, WM_CLOSE, 0, 0);
    return 0;
}
