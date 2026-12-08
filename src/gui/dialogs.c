// Popup windows: About and messages.
#include "dialogs.h"
#include "theme.h"
#include "menu.h"
#include "logview.h"
#include "appinfo.h"
#include "version.h"

#ifndef LM_GETIDEALSIZE
#define LM_GETIDEALSIZE LM_GETIDEALHEIGHT
#endif

void popup(int kind, Str title, Str heading, Str body)
{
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
    RECT mr;
    GetWindowRect(g_main, &mr);
    HWND dlg = CreateWindowExW(0, L"VerySleepyDialog", buf_cstr(&wtitle), style, mr.left + 40, mr.top + 40, 100, 100,
                               g_main, NULL, inst, NULL);
    // Sizes, fonts and positions are set by the loop below, at the popup's own DPI.
    HWND icon = CreateWindowExW(0, WC_STATICW, L"", WS_CHILD | WS_VISIBLE | SS_ICON, 0, 0, 0, 0, dlg,
                                (HMENU)(INT_PTR)IDC_POPUP_ICON, inst, NULL);
    HWND head = CreateWindowExW(0, WC_STATICW, buf_cstr(&wheading), WS_CHILD | (about ? WS_VISIBLE : 0) | SS_NOPREFIX,
                                0, 0, 0, 0, dlg, (HMENU)(INT_PTR)IDC_POPUP_TITLE, inst, NULL);
    HWND label = CreateWindowExW(0, about ? WC_LINK : WC_STATICW, buf_cstr(&text),
                                 WS_CHILD | WS_VISIBLE | (about ? WS_TABSTOP : SS_NOPREFIX), 0, 0, 0, 0, dlg,
                                 (HMENU)(INT_PTR)IDC_POPUP_TEXT, inst, NULL);
    HWND ok = CreateWindowExW(0, WC_BUTTONW, L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                              0, 0, 0, 0, dlg, (HMENU)IDOK, inst, NULL);
    if (!dlg || !icon || !head || !label || !ok) {
        if (dlg)
            DestroyWindow(dlg);
        log_line(STR(L"could not create the popup"));
        return;
    }
    EnableWindow(g_main, FALSE);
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
        int tx = margin + (has_icon ? isz + gap : 0), tw = MulDiv(about ? 380 : 420, ddpi, 96);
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
        int y = margin, hh = 0, th = 0;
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
        SetWindowPos(icon, NULL, margin, margin, isz, isz, SWP_NOZORDER | SWP_NOACTIVATE);
        if (about) {
            SetWindowPos(head, NULL, tx, y, tw, hh, SWP_NOZORDER | SWP_NOACTIVATE);
            y += hh + gap;
        }
        SetWindowPos(label, NULL, tx, y, tw, th, SWP_NOZORDER | SWP_NOACTIVATE);
        y += th + gap * 3 / 2;
        if (!about && has_icon && y < margin + isz + gap)
            y = margin + isz + gap;
        int bw = MulDiv(80, ddpi, 96), bh = MulDiv(26, ddpi, 96);
        int cw = tx + tw + margin;
        SetWindowPos(ok, NULL, cw - margin - bw, y, bw, bh, SWP_NOZORDER | SWP_NOACTIVATE);
        RECT wr = { 0, 0, cw, y + bh + margin };
        AdjustWindowRectExForDpi(&wr, style, FALSE, 0, ddpi);
        RECT cur;
        GetWindowRect(dlg, &cur);
        RECT mrect;
        GetWindowRect(g_main, &mrect);
        int w = wr.right - wr.left, h = wr.bottom - wr.top;
        if (!SetWindowPos(dlg, NULL, (mrect.left + mrect.right - w) / 2, (mrect.top + mrect.bottom - h) / 2, w, h,
                          SWP_NOZORDER | SWP_NOACTIVATE))
            log_line(STR(L"could not size the popup"));
        out_printf("-- popup at %d dpi", ddpi);

        m = ui_wait(WANTS(wants));
        if (!m || m->msg != WM_APP_POPUP_DPI)
            break;
        ddpi = HIWORD(m->wp);
    }
    EnableWindow(g_main, TRUE);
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
