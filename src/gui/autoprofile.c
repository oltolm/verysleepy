// --auto: the capture flow. Attaches to a spinsleep process from the picker and launches one from
// the launch dialog; both captures must end up open in the main window.
#include "autopilot.h"
#include "dialogs.h"
#include "profile.h"
#include "open.h"
#include "options.h"
#include "settings.h"
#include "cmdline.h"
#include "appinfo.h"

// The newest pane dialog once its title is title, NULL after ms.
static HWND wait_pane_dialog(const wchar_t *title, int ms)
{
    for (int i = 0; i < ms / 10; i++, Sleep(10)) {
        HWND d = g_pane_dialog;
        BUF(text, 128);
        text_of(d, &text);
        if (d && str_eq(buf_str(&text), str_from_win32(title, 128)))
            return d;
    }
    return NULL;
}

static HWND pane_of_dialog(HWND d)
{
    return d ? GetDlgItem(d, IDC_DIALOG_PANE) : NULL;
}

// A click as the button reports it; the checkbox is set first, as a click would.
static bool click(HWND pane, const wchar_t *text)
{
    HWND b = pane ? FindWindowExW(pane, NULL, WC_BUTTONW, text) : NULL;
    if (!b)
        return false;
    if ((GetWindowLongPtrW(b, GWL_STYLE) & BS_TYPEMASK) == BS_AUTOCHECKBOX)
        SendMessageW(b, BM_SETCHECK, SendMessageW(b, BM_GETCHECK, 0, 0) == BST_CHECKED ? BST_UNCHECKED : BST_CHECKED, 0);
    PostMessageW(pane, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(b), BN_CLICKED), (LPARAM)b);
    sync_ui();
    return true;
}

// The row whose column col reads text, -1 for none.
static int row_with(HWND list, int col, Str text)
{
    int n = ListView_GetItemCount(list);
    for (int r = 0; r < n; r++) {
        BUF(cell, 64);
        ListView_GetItemText(list, r, col, cell.chars, cell.cap);
        if (str_eq(str_from_win32(cell.chars, cell.cap), text))
            return r;
    }
    return -1;
}

static void spin_path(Path *out)
{
    Path exe;
    exe.len = (int)GetModuleFileNameW(NULL, exe.chars, PATH_CAP);
    Str dir = str_sub(path_str(&exe), 0, str_rfind_char(path_str(&exe), L'\\'));
    BUF(p, PATH_CAP);
    buf_printf(&p, "%.*ls\\tests\\spinsleep.exe", STR_ARG(dir));
    if (path_set(out, buf_str(&p)) != OK)
        out->len = 0;
}

void profile_autotest(void)
{
    Path spin;
    spin_path(&spin);
    check(spin.len && GetFileAttributesW(path_cstr(&spin)) != INVALID_FILE_ATTRIBUTES, "spinsleep.exe is there");
    STARTUPINFOW si = { .cb = sizeof si };
    PROCESS_INFORMATION pi = { 0 };
    BUF(cmd, PATH_CAP + 4);
    buf_printf(&cmd, "\"%.*ls\"", STR_ARG(path_str(&spin)));
    check(CreateProcessW(NULL, (wchar_t *)buf_cstr(&cmd), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi),
          "spinsleep starts");

    // Attach from the picker: select it, a time limit of 1 s, Profile All.
    say("picker");
    int refreshes = g_picker_refreshes;
    PostMessageW(g_main, WM_APP_PICKER, 0, 0);
    HWND dlg = wait_pane_dialog(L"" APPNAME L" - Profile", 5000);
    check(dlg != NULL, "the picker opens");
    check(wait_for(&g_picker_refreshes, refreshes + 1, 10000), "the picker reads the processes");
    sync_ui();
    HWND pane = pane_of_dialog(dlg);
    HWND procs = FindWindowExW(pane, NULL, WC_LISTVIEWW, L"Processes");
    HWND threads = FindWindowExW(pane, NULL, WC_LISTVIEWW, L"Threads");
    check(procs && ListView_GetItemCount(procs) > 10, "the picker lists the processes (%d)",
          procs ? ListView_GetItemCount(procs) : 0);
    BUF(pid, 16);
    buf_printf(&pid, "%lu", pi.dwProcessId);
    int row = procs ? row_with(procs, 4, buf_str(&pid)) : -1;
    check(row >= 0, "spinsleep is in the list");
    if (row >= 0) {
        ListView_SetItemState(procs, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_SetItemState(procs, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        sync_ui();
        sync_ui();
    }
    check(threads && ListView_GetItemCount(threads) >= 3, "its threads are listed (%d)",
          threads ? ListView_GetItemCount(threads) : 0);
    check(threads && row_with(threads, 4, STR(L"main")) >= 0, "the thread names show");
    int spun = -1;   // the symbols load, then a second's update locates the threads
    for (int i = 0; i < 100 && threads && spun < 0; i++) {
        Sleep(100);
        sync_ui();
        spun = row_with(threads, 0, STR(L"spin"));
    }
    if (spun < 0 && threads && ListView_GetItemCount(threads)) {
        BUF(loc, 64);
        ListView_GetItemText(threads, 0, 0, loc.chars, loc.cap);
        say("first row's location: %ls", loc.chars);
    }
    check(spun >= 0, "the spinning thread's location is spin");
    HWND sel = FindWindowExW(pane, NULL, WC_BUTTONW, L"Profile &Selected");
    check(sel && !IsWindowEnabled(sel), "Profile Selected waits for a selected thread");
    int mrow = threads ? row_with(threads, 4, STR(L"main")) : -1;
    if (mrow >= 0)
        ListView_SetItemState(threads, mrow, LVIS_SELECTED, LVIS_SELECTED);
    Sleep(300);   // the selection settles
    sync_ui();
    check(sel && IsWindowEnabled(sel), "a selected thread enables Profile Selected");
    if (threads)
        ListView_SetColumnWidth(threads, 3, S(123));   // the next picker has it again
    Sleep(1200);   // an update of the CPU figures, which sorts the threads again
    sync_ui();
    int still = threads ? ListView_GetNextItem(threads, -1, LVNI_SELECTED) : -1;
    check(ListView_GetSelectedCount(threads) == 1 && still >= 0 && row_with(threads, 4, STR(L"main")) == still,
          "the selected thread stays selected over the update");
    shot(dlg, STR(L"shot-picker"), 0);
    a11y_check(dlg, "picker");

    // Tooltips, as wx's: a button says what it does.
    HWND tip = NULL;
    for (HWND h = NULL; !tip && (h = FindWindowExW(NULL, h, TOOLTIPS_CLASSW, NULL));)
        if (GetWindow(h, GW_OWNER) == dlg)
            tip = h;
    BUF(tiptext, 128);
    TTTOOLINFOW ti = { .cbSize = sizeof ti, .hwnd = pane, .uId = (UINT_PTR)FindWindowExW(pane, NULL, WC_BUTTONW, L"Refresh"),
                       .lpszText = tiptext.chars };
    if (tip) {
        SendMessageW(tip, TTM_GETTEXTW, (WPARAM)tiptext.cap, (LPARAM)&ti);
        tiptext.len = str_from_win32(tiptext.chars, tiptext.cap).len;
    }
    check(str_eq(buf_str(&tiptext), STR(L"Refreshes the list of processes and threads.")),
          "the Refresh button has its tooltip (%.*ls)", STR_ARG(buf_str(&tiptext)));
    // The default button, as a dialog's: Profile All, unless another button has the focus.
    HWND all_btn = FindWindowExW(pane, NULL, WC_BUTTONW, L"Profile &All"), refresh_btn = FindWindowExW(pane, NULL, WC_BUTTONW, L"Refresh");
    SendMessageW(g_main, WM_APP_FOCUS, (WPARAM)threads, 0);
    sync_ui();
    check(all_btn && (GetWindowLongPtrW(all_btn, GWL_STYLE) & BS_TYPEMASK) == BS_DEFPUSHBUTTON, "Profile All is drawn as the default");
    SendMessageW(g_main, WM_APP_FOCUS, (WPARAM)refresh_btn, 0);
    sync_ui();
    check(all_btn && refresh_btn && (GetWindowLongPtrW(all_btn, GWL_STYLE) & BS_TYPEMASK) == BS_PUSHBUTTON &&
          (GetWindowLongPtrW(refresh_btn, GWL_STYLE) & BS_TYPEMASK) == BS_DEFPUSHBUTTON, "a focused button is drawn as the default instead");
    SendMessageW(g_main, WM_APP_FOCUS, (WPARAM)threads, 0);
    sync_ui();
    check(click(pane, L"Profile for set time (s)"), "the time limit check is there");
    HWND seconds = FindWindowExW(pane, NULL, WC_EDITW, NULL);
    if (seconds)
        SendMessageW(seconds, WM_SETTEXT, 0, (LPARAM)L"1");
    sync_ui();
    int sessions = g_sessions_done, jobs = g_jobs_done;
    check(click(pane, L"Profile &All"), "Profile All is there");
    HWND cap = wait_pane_dialog(L"" APPNAME L" - profiling", 5000);
    check(cap != NULL, "the capture window opens, the picker closed");
    check(!IsWindowEnabled(g_main), "the capture window is modal");
    Sleep(400);
    if (cap)
        shot(cap, STR(L"shot-capture"), 0);
    a11y_check(cap, "capture window");
    bool ended = wait_for(&g_sessions_done, sessions + 1, 30000);
    check(ended && g_session_state == SLEEPY_DONE, "the capture stops at the time limit (state %d)", g_session_state);
    check(wait_for(&g_jobs_done, jobs + 1, 30000) && g_job_result == SLEEPY_OK && g_capture,
          "the capture opens in the main window");
    sync_ui();
    check(g_pane_dialog == NULL && IsWindowEnabled(g_main), "no dialog is left open");

    // Launch: the dialog, then Stop in the capture window.
    say("launch");
    refreshes = g_picker_refreshes;
    PostMessageW(g_main, WM_APP_PICKER, 0, 0);
    dlg = wait_pane_dialog(L"" APPNAME L" - Profile", 5000);
    check(dlg && wait_for(&g_picker_refreshes, refreshes + 1, 10000), "the picker opens again");
    threads = FindWindowExW(pane_of_dialog(dlg), NULL, WC_LISTVIEWW, L"Threads");
    check(threads && ListView_GetColumnWidth(threads, 3) == S(123), "the picker's thread list has the width set last time");
    g_settings.prev_launch_path = STR(L"\"last.exe\" -x");   // shown selected
    check(click(pane_of_dialog(dlg), L"&Launch..."), "Launch is there");
    HWND launch = wait_pane_dialog(L"Launch an EXE", 5000);
    check(launch != NULL, "the launch dialog opens");
    check(!IsWindowEnabled(dlg), "it is modal over the picker");
    check(click(pane_of_dialog(launch), L"Cancel"), "the dialog's Cancel is there");
    check(wait_pane_dialog(L"" APPNAME L" - Profile", 5000) == dlg && !wait_pane_dialog(L"Launch an EXE", 500) &&
          IsWindowEnabled(dlg), "Cancel closes the launch dialog, and it stays closed");
    check(click(pane_of_dialog(dlg), L"&Launch..."), "Launch is there again");
    launch = wait_pane_dialog(L"Launch an EXE", 5000);
    check(launch != NULL, "the launch dialog opens again");
    HWND lpane = pane_of_dialog(launch);
    HWND command = FindWindowExW(lpane, NULL, WC_EDITW, NULL);
    sync_ui();
    DWORD csel = command ? (DWORD)SendMessageW(command, EM_GETSEL, 0, 0) : 0;
    int clen = command ? GetWindowTextLengthW(command) : -1;
    check(command && LOWORD(csel) == 0 && HIWORD(csel) == clen, "the last command is selected (%d of %d)", HIWORD(csel), clen);
    HWND launch_btn = FindWindowExW(lpane, NULL, WC_BUTTONW, L"&Launch");
    check(launch_btn && (GetWindowLongPtrW(launch_btn, GWL_STYLE) & BS_TYPEMASK) == BS_DEFPUSHBUTTON, "Launch is the default");
    if (command)
        SendMessageW(command, WM_SETTEXT, 0, (LPARAM)buf_cstr(&cmd));
    sync_ui();
    shot(launch, STR(L"shot-launch"), 0);
    a11y_check(launch, "launch dialog");
    sessions = g_sessions_done;
    jobs = g_jobs_done;
    g_cmdline.delay_s = 60;   // as /d:60, which a launch from the picker takes too
    check(click(lpane, L"&Launch"), "the dialog's Launch is there");
    cap = wait_pane_dialog(L"" APPNAME L" - profiling", 5000);
    check(cap != NULL, "the capture window opens");
    Sleep(500);
    check(g_session_state == SLEEPY_STARTING && click(pane_of_dialog(cap), L"S&kip"),
          "with a delay the capture waits, and Skip is there");
    for (int i = 0; i < 500 && g_session_state != SLEEPY_SAMPLING; i++)
        Sleep(10);
    check(g_session_state == SLEEPY_SAMPLING, "Skip starts sampling (state %d)", g_session_state);
    g_cmdline.delay_s = 0;
    Sleep(1500);
    check(click(pane_of_dialog(cap), L"&Stop"), "Stop is there");
    ended = wait_for(&g_sessions_done, sessions + 1, 30000);
    check(ended && g_session_state == SLEEPY_DONE, "Stop ends the capture (state %d)", g_session_state);
    check(wait_for(&g_jobs_done, jobs + 1, 30000) && g_job_result == SLEEPY_OK, "the launched capture opens");
    sync_ui();

    // Esc closes the picker without a capture.
    say("Esc");
    refreshes = g_picker_refreshes;
    PostMessageW(g_main, WM_APP_PICKER, 0, 0);
    dlg = wait_pane_dialog(L"" APPNAME L" - Profile", 5000);
    check(dlg && wait_for(&g_picker_refreshes, refreshes + 1, 10000), "the picker opens a third time");
    sync_ui();
    HWND rbtn = FindWindowExW(pane_of_dialog(dlg), NULL, WC_BUTTONW, L"Refresh");
    for (int i = 0; i < 300 && rbtn && !IsWindowEnabled(rbtn); i++)
        Sleep(100);   // as the button, F5 waits for the symbol load
    refreshes = g_picker_refreshes;
    PostMessageW(FindWindowExW(pane_of_dialog(dlg), NULL, WC_LISTVIEWW, L"Processes"), WM_KEYDOWN, VK_F5, 0);
    check(wait_for(&g_picker_refreshes, refreshes + 1, 10000), "F5 refreshes");
    sync_ui();

    // Options: OK keeps a slider and a radio change, Esc drops the next change.
    say("Options");
    bool wine = g_settings.use_wine;
    int done = g_options_done;
    HWND obtn = FindWindowExW(pane_of_dialog(dlg), NULL, WC_BUTTONW, L"&Options...");
    for (int i = 0; i < 300 && obtn && !IsWindowEnabled(obtn); i++)
        Sleep(100);   // the selected process's symbols load first
    check(click(pane_of_dialog(dlg), L"&Options..."), "Options is there");
    HWND opt = wait_pane_dialog(L"Options", 5000);
    check(opt && !IsWindowEnabled(dlg), "the Options dialog opens, modal over the picker");
    HWND opane = pane_of_dialog(opt);
    HWND slider = FindWindowExW(opane, NULL, TRACKBAR_CLASSW, NULL);
    check(slider != NULL, "the sample rate slider is there");
    check(slider && SendMessageW(slider, TBM_GETNUMTICS, 0, 0) == 11, "its ticks are every 10, as wx's");
    if (slider) {
        SendMessageW(slider, TBM_SETPOS, TRUE, 50);
        PostMessageW(opane, WM_HSCROLL, TB_ENDTRACK, (LPARAM)slider);
    }
    sync_ui();
    check(click(opane, wine ? L"Dr. MinGW" : L"Wine"), "the DbgHelp engine radios are there");
    shot(opt, STR(L"shot-options"), 0);
    a11y_check(opt, "Options dialog");
    check(click(opane, L"OK"), "OK is there");
    bool closed = wait_for(&g_options_done, done + 1, 5000);
    check(closed && g_settings.throttle == 50 && g_settings.use_wine == !wine, "OK keeps the changes (throttle %d)",
          g_settings.throttle);
    click(pane_of_dialog(dlg), L"&Options...");
    opt = wait_pane_dialog(L"Options", 5000);
    opane = pane_of_dialog(opt);
    slider = FindWindowExW(opane, NULL, TRACKBAR_CLASSW, NULL);
    check(slider && SendMessageW(slider, TBM_GETPOS, 0, 0) == 50, "the dialog shows the kept value");
    if (slider) {
        SendMessageW(slider, TBM_SETPOS, TRUE, 20);
        PostMessageW(opane, WM_HSCROLL, TB_ENDTRACK, (LPARAM)slider);
    }
    sync_ui();
    PostMessageW(slider, WM_KEYDOWN, VK_ESCAPE, 0);
    check(wait_for(&g_options_done, done + 2, 5000) && g_settings.throttle == 50, "Esc drops the change");
    check(wait_pane_dialog(L"" APPNAME L" - Profile", 5000) == dlg && IsWindowEnabled(dlg), "back in the picker");

    // A setting from the command line: disabled at its value, and OK leaves it out of the saved ones (as wx).
    g_cmdline.over.throttle = 30;
    g_cmdline.over.given |= OV_THROTTLE;
    click(pane_of_dialog(dlg), L"&Options...");
    opt = wait_pane_dialog(L"Options", 5000);
    opane = pane_of_dialog(opt);
    slider = FindWindowExW(opane, NULL, TRACKBAR_CLASSW, NULL);
    check(slider && !IsWindowEnabled(slider) && SendMessageW(slider, TBM_GETPOS, 0, 0) == 30,
          "an overridden setting shows disabled, at its value");
    click(opane, L"OK");
    check(wait_for(&g_options_done, done + 3, 5000) && g_settings.throttle == 50 && (g_cmdline.over.given & OV_THROTTLE),
          "OK keeps the override and the saved value (throttle %d)", g_settings.throttle);
    g_cmdline.over = (Overrides){ 0 };
    check(wait_pane_dialog(L"" APPNAME L" - Profile", 5000) == dlg && IsWindowEnabled(dlg), "back in the picker again");
    PostMessageW(FindWindowExW(pane_of_dialog(dlg), NULL, WC_LISTVIEWW, L"Processes"), WM_KEYDOWN, VK_ESCAPE, 0);
    for (int i = 0; i < 200 && g_pane_dialog; i++)
        Sleep(10);
    check(g_pane_dialog == NULL, "Esc closes the picker");

    TerminateProcess(pi.hProcess, 0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}
