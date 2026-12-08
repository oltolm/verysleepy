// Popup windows: About and messages.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#include "clay.h"
#pragma GCC diagnostic pop
#include "dialogs.h"
#include "theme.h"
#include "menu.h"
#include "logview.h"
#include "appinfo.h"
#include "version.h"
#include "cmdline.h"

HWND volatile g_pane_dialog;
static Link dialogs = { &dialogs, &dialogs };

#ifndef LM_GETIDEALSIZE
#define LM_GETIDEALSIZE LM_GETIDEALHEIGHT
#endif

static void clay_error(Clay_ErrorData e)
{
    out_printf("clay (popup): %.*s", (int)e.errorText.length, e.errorText.chars);
}

// An element's box, in the popup's client coordinates.
static RECT box_of(Clay_ElementId id)
{
    Clay_BoundingBox b = Clay_GetElementData(id).boundingBox;
    return (RECT){ (LONG)b.x, (LONG)b.y, (LONG)(b.x + b.width), (LONG)(b.y + b.height) };
}

void popup(int kind, Str title, Str heading, Str body)
{
    if (kind == POPUP_ERROR && g_cmdline.quiet)   // /q: no error messages
        return;
    HINSTANCE inst = GetModuleHandleW(NULL);
    bool about = kind == POPUP_ABOUT;
    // Terminated copies for the windows; on the fiber's stack, as the popup waits. Cut when too long.
    BUF(text, 4096);
    BUF(wtitle, 128);
    BUF(wheading, 128);
    buf_put(&text, body);
    buf_put(&wtitle, title);
    buf_put(&wheading, heading);

    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    HWND owner = g_pane_dialog ? g_pane_dialog : g_main;
    RECT mr;
    GetWindowRect(owner, &mr);
    HWND dlg = CreateWindowExW(0, L"VerySleepyDialog", buf_cstr(&wtitle), style, mr.left + 40, mr.top + 40, 100, 100,
                               owner, NULL, inst, NULL);
    // Sizes, fonts and positions are set by the loop below, at the popup's own DPI.
    HWND icon = CreateWindowExW(0, WC_STATICW, L"", WS_CHILD | (kind != POPUP_INFO ? WS_VISIBLE : 0) | SS_ICON, 0, 0, 0, 0, dlg,
                                (HMENU)(INT_PTR)IDC_POPUP_ICON, inst, NULL);
    HWND head = CreateWindowExW(0, WC_STATICW, buf_cstr(&wheading), WS_CHILD | (about ? WS_VISIBLE : 0) | SS_NOPREFIX,
                                0, 0, 0, 0, dlg, (HMENU)(INT_PTR)IDC_POPUP_TITLE, inst, NULL);
    HWND label = CreateWindowExW(0, about ? WC_LINK : WC_STATICW, buf_cstr(&text),
                                 WS_CHILD | WS_VISIBLE | (about ? WS_TABSTOP : SS_NOPREFIX), 0, 0, 0, 0, dlg,
                                 (HMENU)(INT_PTR)IDC_POPUP_TEXT, inst, NULL);
    HWND ok = CreateWindowExW(0, WC_BUTTONW, L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                              0, 0, 0, 0, dlg, (HMENU)IDOK, inst, NULL);
    if (icon)
        ui_acc_name(icon, about ? STR(L"" APPNAME) : STR(L"Error"));
    if (!dlg || !icon || !head || !label || !ok) {
        if (dlg)
            DestroyWindow(dlg);
        log_line(STR(L"could not create the popup"));
        return;
    }
    // The popups' Clay context, made for the first; one popup is open at a time. Without a current
    // context, the element count set is the default for the next context.
    static Clay_Context *clay;
    if (!clay) {
        Clay_Context *was = Clay_GetCurrentContext();
        Clay_SetCurrentContext(NULL);
        Clay_SetMaxElementCount(16);
        uint32_t need = Clay_MinMemorySize();
        void *mem = VirtualAlloc(NULL, need, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (mem)
            clay = Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(need, mem), (Clay_Dimensions){ 0, 0 },
                                   (Clay_ErrorHandler){ clay_error, NULL });
        Clay_SetCurrentContext(was);
        if (!clay) {
            DestroyWindow(dlg);
            log_line(STR(L"could not lay the popup out"));
            return;
        }
    }
    EnableWindow(owner, FALSE);
    g_dialog = dlg;
    if (theme_apply(g_dark) != OK)
        log_line(STR(L"could not theme the popup"));
    ShowWindow(dlg, SW_SHOW);

    const Want wants[] = {
        { dlg, WM_COMMAND, WM_COMMAND, IDOK },
        { dlg, WM_COMMAND, WM_COMMAND, IDCANCEL },
        { dlg, WM_CLOSE, WM_CLOSE, 0 },
        { dlg, WM_APP_POPUP_DPI, WM_APP_POPUP_DPI, 0 },
    };
    HFONT font DEFER(defer_delete_object) = NULL, bold DEFER(defer_delete_object) = NULL;
    HICON app_icon = NULL;
    int ddpi = GetDpiForWindow(dlg);
    Msg *m;
    for (;;) {
        // Fonts for ddpi; the old ones go once the controls have the new ones.
        NONCLIENTMETRICSW ncm = { .cbSize = sizeof ncm };
        HFONT nf = NULL, nb = NULL;
        if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0, ddpi)) {
            nf = CreateFontIndirectW(&ncm.lfMessageFont);
            ncm.lfMessageFont.lfWeight = FW_BOLD;
            ncm.lfMessageFont.lfHeight = ncm.lfMessageFont.lfHeight * 13 / 10;
            nb = CreateFontIndirectW(&ncm.lfMessageFont);
        }
        if (nf && nb) {
            SendMessageW(label, WM_SETFONT, (WPARAM)nf, TRUE);
            SendMessageW(ok, WM_SETFONT, (WPARAM)nf, TRUE);
            SendMessageW(head, WM_SETFONT, (WPARAM)nb, TRUE);
            if (font)
                DeleteObject(font);
            if (bold)
                DeleteObject(bold);
            font = nf;
            bold = nb;
        } else {
            log_line(STR(L"could not make the popup fonts"));
            if (nf)
                DeleteObject(nf);
            if (nb)
                DeleteObject(nb);
        }

        int margin = MulDiv(16, ddpi, 96), gap = MulDiv(12, ddpi, 96), isz = MulDiv(32, ddpi, 96);
        bool has_icon = about || kind == POPUP_ERROR;
        int tw = MulDiv(about ? 380 : 420, ddpi, 96);
        if (about) {
            HICON ni = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, isz, isz, LR_DEFAULTCOLOR);
            SendMessageW(icon, STM_SETICON, (WPARAM)ni, 0);
            if (app_icon)
                DestroyIcon(app_icon);
            app_icon = ni;
        } else if (kind == POPUP_ERROR) {
            SendMessageW(icon, STM_SETICON, (WPARAM)LoadIconW(NULL, IDI_ERROR), 0);
        }

        // Heights from the fonts: the heading and the text wrapped to tw.
        int hh = 0, th = 0;
        WindowDC wd DEFER(defer_release_dc) = { dlg, GetDC(dlg) };
        if (wd.dc && font && bold) {
            Selected sel DEFER(defer_deselect) = { wd.dc, SelectObject(wd.dc, bold) };
            RECT r = { 0, 0, tw, 0 };
            DrawTextW(wd.dc, wheading.chars, wheading.len, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
            hh = about ? r.bottom : 0;
            SelectObject(wd.dc, font);
            r = (RECT){ 0, 0, tw, 0 };
            DrawTextW(wd.dc, text.chars, text.len, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
            th = r.bottom;
        }
        if (about) {
            SIZE sz = { 0, 0 };
            if (SendMessageW(label, LM_GETIDEALSIZE, tw, (LPARAM)&sz))   // MinGW lacks the second name
                th = sz.cy;
        }
        // The icon beside the heading and the text, OK under them at the right; the popup fits them.
        int bw = MulDiv(80, ddpi, 96), bh = MulDiv(26, ddpi, 96);
        Clay_Context *was = Clay_GetCurrentContext();
        Clay_SetCurrentContext(clay);
        Clay_SetLayoutDimensions((Clay_Dimensions){ 100000, 100000 });
        Clay_BeginLayout();
        Clay_Sizing icon_size = { CLAY_SIZING_FIXED((float)isz), CLAY_SIZING_FIXED((float)isz) };
        Clay_Sizing head_size = { CLAY_SIZING_FIXED((float)tw), CLAY_SIZING_FIXED((float)hh) };
        Clay_Sizing text_size = { CLAY_SIZING_FIXED((float)tw), CLAY_SIZING_FIXED((float)th) };
        Clay_Sizing ok_size = { CLAY_SIZING_FIXED((float)bw), CLAY_SIZING_FIXED((float)bh) };
        CLAY({ .id = CLAY_ID("popup"), .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                                   .padding = CLAY_PADDING_ALL((uint16_t)margin),
                                                   .childGap = (uint16_t)(gap * 3 / 2) } }) {
            CLAY({ .layout = { .childGap = (uint16_t)gap } }) {
                if (has_icon)
                    CLAY({ .id = CLAY_ID("icon"), .layout = { .sizing = icon_size } }) {}
                CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)gap } }) {
                    if (about)
                        CLAY({ .id = CLAY_ID("heading"), .layout = { .sizing = head_size } }) {}
                    CLAY({ .id = CLAY_ID("text"), .layout = { .sizing = text_size } }) {}
                }
            }
            CLAY({ .layout = { .sizing = { .width = CLAY_SIZING_GROW(0) }, .childAlignment = { .x = CLAY_ALIGN_X_RIGHT } } }) {
                CLAY({ .id = CLAY_ID("ok"), .layout = { .sizing = ok_size } }) {}
            }
        }
        Clay_EndLayout();
        RECT client = box_of(CLAY_ID("popup")), ri = box_of(CLAY_ID("icon")), rh = box_of(CLAY_ID("heading")),
             rt = box_of(CLAY_ID("text")), rk = box_of(CLAY_ID("ok"));
        Clay_SetCurrentContext(was);
        if (has_icon)
            SetWindowPos(icon, NULL, ri.left, ri.top, ri.right - ri.left, ri.bottom - ri.top, SWP_NOZORDER | SWP_NOACTIVATE);
        if (about)
            SetWindowPos(head, NULL, rh.left, rh.top, rh.right - rh.left, rh.bottom - rh.top, SWP_NOZORDER | SWP_NOACTIVATE);
        SetWindowPos(label, NULL, rt.left, rt.top, rt.right - rt.left, rt.bottom - rt.top, SWP_NOZORDER | SWP_NOACTIVATE);
        SetWindowPos(ok, NULL, rk.left, rk.top, rk.right - rk.left, rk.bottom - rk.top, SWP_NOZORDER | SWP_NOACTIVATE);
        RECT wr = { 0, 0, client.right - client.left, client.bottom - client.top };
        AdjustWindowRectExForDpi(&wr, style, FALSE, 0, ddpi);
        RECT cur;
        GetWindowRect(dlg, &cur);
        RECT mrect;
        GetWindowRect(owner, &mrect);
        int w = wr.right - wr.left, h = wr.bottom - wr.top;
        if (!SetWindowPos(dlg, NULL, (mrect.left + mrect.right - w) / 2, (mrect.top + mrect.bottom - h) / 2, w, h,
                          SWP_NOZORDER | SWP_NOACTIVATE))
            log_line(STR(L"could not size the popup"));

        m = ui_wait(WANTS(wants));
        if (!m || m->msg != WM_APP_POPUP_DPI)
            break;
        ddpi = HIWORD(m->wp);
    }
    EnableWindow(owner, TRUE);
    DestroyWindow(dlg);
    g_dialog = NULL;
    if (app_icon)
        DestroyIcon(app_icon);
}

int popup_common(Msg *m)
{
    if (!g_dialog || m->hwnd != g_dialog)
        return 0;
    if (m->msg == WM_DPICHANGED) {
        PostMessageW(g_dialog, WM_APP_POPUP_DPI, m->wp, 0);   // it centres itself: the rect is not used
        ui_reply(m, 0);
        return 1;
    }
    if (m->msg != WM_NOTIFY || ((NMHDR *)m->lp)->idFrom != IDC_POPUP_TEXT)
        return 0;
    NMLINK *nl = (NMLINK *)m->lp;
    if (nl->hdr.code == NM_CLICK || nl->hdr.code == NM_RETURN)
        open_url(str_from_win32(nl->item.szUrl, COUNTOF(nl->item.szUrl)));
    ui_reply(m, 0);
    return 1;
}

Err dialog_open(HWND owner, Str title, int w, int h, bool modal, Dialog *out)
{
    BUF(wtitle, 128);   // cut when too long
    buf_put(&wtitle, title);
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN;
    RECT r = { 0, 0, S(w), S(h) }, or;
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    GetWindowRect(owner, &or);
    int cx = r.right - r.left, cy = r.bottom - r.top;
    HWND hwnd = CreateWindowExW(0, L"VerySleepyDialog", buf_cstr(&wtitle), style, (or.left + or.right - cx) / 2,
                                (or.top + or.bottom - cy) / 2, cx, cy, owner, NULL, GetModuleHandleW(NULL), NULL);
    if (!hwnd)
        return ERR_WIN32;
    UiPane *pane;
    Err e = ui_pane_create(hwnd, IDC_DIALOG_PANE, title, &pane);
    if (e != OK) {
        DestroyWindow(hwnd);
        return e;
    }
    *out = (Dialog){ .hwnd = hwnd, .owner = owner, .pane = pane, .modal = modal };
    list_push_back(&dialogs, &out->link);
    g_pane_dialog = hwnd;
    BOOL on = g_dark;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &on, sizeof on);
    RECT client;
    GetClientRect(hwnd, &client);
    SetWindowPos(ui_pane_hwnd(pane), NULL, 0, 0, client.right, client.bottom, SWP_NOZORDER | SWP_SHOWWINDOW);
    if (modal)
        EnableWindow(owner, FALSE);
    ShowWindow(hwnd, SW_SHOW);   // painted once the fiber's first frame is declared and it waits
    return OK;
}

void dialog_close(Dialog *d)
{
    if (d->modal)
        EnableWindow(d->owner, TRUE);   // before it goes, so the owner is activated
    list_remove(&d->link);
    g_pane_dialog = list_empty(&dialogs) ? NULL : LIST_ENTRY(dialogs.prev, Dialog, link)->hwnd;
    ui_pane_destroy(d->pane);
    DestroyWindow(d->hwnd);
}

static Dialog *dialog_of(HWND h)
{
    LIST_FOR(it, &dialogs) {
        Dialog *d = LIST_ENTRY(it, Dialog, link);
        if (d->hwnd == h)
            return d;
    }
    return NULL;
}

int dialog_common(Msg *m)
{
    Dialog *d = dialog_of(m->hwnd);
    if (!d)
        return 0;
    switch (m->msg) {
    case WM_SIZE:
        SetWindowPos(ui_pane_hwnd(d->pane), NULL, 0, 0, LOWORD(m->lp), HIWORD(m->lp), SWP_NOZORDER | SWP_NOACTIVATE);
        break;
    case WM_SETFOCUS:
        SetFocus(ui_pane_hwnd(d->pane));
        break;
    case WM_DPICHANGED: {
        RECT *r = (RECT *)m->lp;
        SetWindowPos(m->hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        break;
    }
    case WM_CLOSE:   // its fiber waits elsewhere: dropped, the fiber decides when it goes
        break;
    default:
        return 0;
    }
    ui_reply(m, 0);
    return 1;
}

void dialog_theme(int dark)
{
    BOOL on = dark;
    LIST_FOR(it, &dialogs) {
        Dialog *d = LIST_ENTRY(it, Dialog, link);
        DwmSetWindowAttribute(d->hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &on, sizeof on);
    }
}

bool dialog_key(MSG *msg)
{
    if (msg->message != WM_KEYDOWN)
        return false;
    HWND root = GetAncestor(msg->hwnd, GA_ROOT);
    if (!dialog_of(root))
        return false;
    if (ui_tab_message(msg))
        return true;
    if (msg->wParam == VK_ESCAPE) {
        PostMessageW(root, WM_CLOSE, 0, 0);
        return true;
    }
    if (msg->wParam == VK_F5) {
        PostMessageW(root, WM_COMMAND, IDC_DIALOG_REFRESH, 0);
        return true;
    }
    if (msg->wParam != VK_RETURN)
        return false;
    BUF(cls, 32);
    buf_wrote(&cls, GetClassNameW(msg->hwnd, buf_room(&cls), buf_room_len(&cls)));
    if (!cls.len || str_eq(buf_str(&cls), STR(WC_LISTVIEWW)))
        return false;   // the list activates the row
    if (str_eq(buf_str(&cls), STR(WC_BUTTONW)) &&
        (GetWindowLongPtrW(msg->hwnd, GWL_STYLE) & BS_TYPEMASK) <= BS_DEFPUSHBUTTON)
        SendMessageW(msg->hwnd, BM_CLICK, 0, 0);
    else
        PostMessageW(root, WM_COMMAND, IDOK, 0);
    return true;
}

Err about_fiber(void *arg)
{
    (void)arg;
    const Want wants[] = { { g_main, WM_COMMAND, WM_COMMAND, IDM_ABOUT } };
    for (;;) {
        if (!ui_wait(WANTS(wants)))
            return OK;
        menu_note(IDM_ABOUT);
        popup(POPUP_ABOUT, STR(L"About " L"" APPNAME), STR(APPNAME L" " L"" VERSION),
              STR(L"Open-source CPU profiler\n\n"
                  L"Very Sleepy:\n"
                  L"<a href=\"http://www.codersnotes.com/\">Richard Mitton</a>, maintainer\n"
                  L"<a href=\"http://thecybershadow.net/\">Vladimir Panteleev</a>, maintainer\n"
                  L"<a href=\"https://github.com/benjymous\">Richard Munn</a>, time limit, filters, highlights\n"
                  L"Michael Vance, callstack CSV export\n"
                  L"<a href=\"https://github.com/shashClp\">Bernat Muñoz Garcia</a>, Scintilla syntax highlighting\n"
                  L"Dan Engelbrecht, threading\n"
                  L"Johan Köhler, 64-bit\n"
                  L"... and many other kind people contributing patches.\n\n"
                  L"Sleepy:\n"
                  L"<a href=\"http://sleepy.sourceforge.net/\">Nicholas Chapman</a>, creator\n\n"
                  L"Copyright © authors and contributors.\n\n"
                  L"This program is released under the GNU Public License.\n"
                  L"See LICENSE.TXT for more information.\n\n"
                  L"<a href=\"" APPURL "\">" APPNAME L" web site</a>"));
    }
}
