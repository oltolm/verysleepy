// Dark mode: brushes, the painted tab strip, list header text, WM_CTLCOLOR* answers, theme switching.
#include "theme.h"
#include "menu.h"
#include "statusbar.h"
#include "views.h"
#include "source.h"
#include "dialogs.h"

HBRUSH g_br_main, g_br_edit, g_br_border, g_br_accent, g_br_hot;

int theme_system_dark(void)
{
    DWORD light = 1, size = sizeof light;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light, &size) != ERROR_SUCCESS)
        return 0;
    return light == 0;
}

// Dark tab strip: the native control, painted by us into a memory bitmap.
LRESULT CALLBACK tab_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ref)
{
    if (!g_dark)
        return DefSubclassProc(h, m, w, l);
    int *hot = (int *)ref;
    switch (m) {
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE: {
        TCHITTESTINFO ht = { { GET_X_LPARAM(l), GET_Y_LPARAM(l) }, 0 };
        int i = TabCtrl_HitTest(h, &ht);
        if (i != *hot) {
            *hot = i;
            InvalidateRect(h, NULL, FALSE);
        }
        TRACKMOUSEEVENT te = { sizeof te, TME_LEAVE, h, 0 };
        TrackMouseEvent(&te);
        return DefSubclassProc(h, m, w, l);
    }
    case WM_MOUSELEAVE:
        // --auto fakes the mouse position, so the real "left" is not meaningful.
        if (*hot != -1 && !g_synthetic) {
            *hot = -1;
            InvalidateRect(h, NULL, FALSE);
        }
        return DefSubclassProc(h, m, w, l);
    case WM_PAINT:
    case WM_PRINTCLIENT:
        break;
    default:
        return DefSubclassProc(h, m, w, l);
    }
    Paint paint DEFER(defer_end_paint) = {};
    HDC target = (HDC)w;
    if (m == WM_PAINT) {
        paint.hwnd = h;
        target = BeginPaint(h, &paint.ps);
    }
    RECT rc;
    GetClientRect(h, &rc);
    // Falls back to painting straight onto the target when the bitmap cannot be made.
    HDC mem DEFER(defer_delete_dc) = CreateCompatibleDC(target);
    HBITMAP bmp DEFER(defer_delete_object) = mem ? CreateCompatibleBitmap(target, rc.right, rc.bottom) : NULL;
    Selected sel_bmp DEFER(defer_deselect) = { mem, bmp ? SelectObject(mem, bmp) : NULL };
    HDC dc = bmp ? mem : target;
    FillRect(dc, &rc, g_br_main);
    Selected sel_font DEFER(defer_deselect) = { dc, SelectObject(dc, (HFONT)SendMessageW(h, WM_GETFONT, 0, 0)) };
    SetBkMode(dc, TRANSPARENT);
    int sel = TabCtrl_GetCurSel(h);
    for (int i = 0, n = TabCtrl_GetItemCount(h); i < n; i++) {
        RECT r;
        wchar_t text[64];
        TCITEMW it = { .mask = TCIF_TEXT, .pszText = text, .cchTextMax = COUNTOF(text) };
        if (!TabCtrl_GetItemRect(h, i, &r) || !TabCtrl_GetItem(h, i, &it))
            continue;
        Str title = str_from_win32(text, COUNTOF(text));
        r.top = 0;
        r.bottom = rc.bottom - 1;
        RECT edge = { r.right - 1, 0, r.right, r.bottom };
        FillRect(dc, &edge, g_br_border);
        if (i == sel) {
            FillRect(dc, &r, g_br_edit);
            RECT top = { r.left, 0, r.right, S(2) };
            FillRect(dc, &top, g_br_accent);
        } else if (i == *hot) {
            FillRect(dc, &r, g_br_hot);
        }
        SetTextColor(dc, i == sel ? CLR_TAB_ON : CLR_TAB_OFF);
        DrawTextW(dc, title.chars, title.len, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    RECT line = { 0, rc.bottom - 1, rc.right, rc.bottom };
    FillRect(dc, &line, g_br_border);
    if (bmp)
        BitBlt(target, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    return 0;
}

// Light header text on the dark list view.
LRESULT CALLBACK list_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR)
{
    NMCUSTOMDRAW *cd = (NMCUSTOMDRAW *)l;
    if (g_dark && m == WM_NOTIFY && cd->hdr.code == NM_CUSTOMDRAW && cd->hdr.hwndFrom == ListView_GetHeader(h)) {
        if (cd->dwDrawStage == CDDS_PREPAINT)
            return CDRF_NOTIFYITEMDRAW;
        if (cd->dwDrawStage == CDDS_ITEMPREPAINT) {
            SetTextColor(cd->hdc, CLR_FG);
            return CDRF_DODEFAULT;
        }
    }
    return DefSubclassProc(h, m, w, l);
}

// Dark progress bar, flat: the accent on the border colour; a marquee is a block running across.
// The themed one ignores colours, and the classic one has a 3D edge.
LRESULT CALLBACK progress_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR)
{
    if (!g_dark)
        return DefSubclassProc(h, m, w, l);
    switch (m) {
    case WM_ERASEBKGND:
        return 1;
    case WM_TIMER:   // the marquee's step: the block moves by the clock
        InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_PAINT:
    case WM_PRINTCLIENT:
        break;
    default:
        return DefSubclassProc(h, m, w, l);
    }
    Paint paint DEFER(defer_end_paint) = {};
    HDC dc = (HDC)w;
    if (m == WM_PAINT) {
        paint.hwnd = h;
        dc = BeginPaint(h, &paint.ps);
    }
    RECT rc;
    GetClientRect(h, &rc);
    FillRect(dc, &rc, g_br_border);
    int width = rc.right - rc.left;
    if (width <= 0)
        return 0;
    RECT bar = rc;
    if (GetWindowLongPtrW(h, GWL_STYLE) & PBS_MARQUEE) {
        int block = width / 4 + 1;
        bar.left = rc.left + (int)(GetTickCount64() * (ULONGLONG)S(1) / 4 % (ULONGLONG)(width + block)) - block;
        bar.right = bar.left + block;
    } else {
        PBRANGE range;
        SendMessageW(h, PBM_GETRANGE, TRUE, (LPARAM)&range);
        int pos = (int)SendMessageW(h, PBM_GETPOS, 0, 0);
        bar.right = range.iHigh > range.iLow ? rc.left + MulDiv(width, pos - range.iLow, range.iHigh - range.iLow) : rc.left;
    }
    FillRect(dc, &bar, g_br_accent);
    return 0;
}

int theme_ctlcolor(Msg *m)
{
    if (!g_dark)
        return 0;
    SetTextColor((HDC)m->wp, CLR_FG);
    SetBkColor((HDC)m->wp, m->msg == WM_CTLCOLORBTN && m->hwnd == g_main ? CLR_MAIN : CLR_EDIT);
    ui_reply(m, (LRESULT)(m->msg == WM_CTLCOLORBTN && m->hwnd == g_main ? g_br_main : g_br_edit));
    return 1;
}

// DarkMode_ItemsView has no ScrollBar class. comctl32 opens scroll bar themes with uxtheme's
// OpenNcThemeData (ordinal 49); its delay import is pointed here, as Notepad++ does.
static HTHEME (WINAPI *open_nc)(HWND, LPCWSTR);

static HTHEME WINAPI dark_nc(HWND h, LPCWSTR cls)
{
    if (g_dark && str_eq(str_from_win32(cls, 16), STR(L"ScrollBar")))
        return open_nc(NULL, L"DarkMode_Explorer::ScrollBar");
    return open_nc(h, cls);
}

static void hook_scroll_bars(void)
{
    HMODULE cc = NULL;   // the comctl32 whose window procedure the lists run
    WNDCLASSEXW wc = { .cbSize = sizeof wc };
    if (GetClassInfoExW(NULL, WC_LISTVIEWW, &wc))
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)(void *)wc.lpfnWndProc, &cc);
    BYTE *base = (BYTE *)cc;
    HMODULE ux = GetModuleHandleW(L"uxtheme.dll");
    open_nc = ux ? (HTHEME (WINAPI *)(HWND, LPCWSTR))(void *)GetProcAddress(ux, MAKEINTRESOURCEA(49)) : NULL;
    if (!base || !open_nc) {
        out_line(STR(L"-- light list scroll bars: comctl32 or uxtheme ordinal 49 missing"));
        return;
    }
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
    for (IMAGE_DELAYLOAD_DESCRIPTOR *d = (IMAGE_DELAYLOAD_DESCRIPTOR *)(base + dir.VirtualAddress);
         dir.VirtualAddress && d->DllNameRVA; d++) {
        if (lstrcmpiA((const char *)(base + d->DllNameRVA), "uxtheme.dll") != 0)
            continue;
        IMAGE_THUNK_DATA *name = (IMAGE_THUNK_DATA *)(base + d->ImportNameTableRVA);
        IMAGE_THUNK_DATA *slot = (IMAGE_THUNK_DATA *)(base + d->ImportAddressTableRVA);
        for (; name->u1.Ordinal; name++, slot++) {
            if (!IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal) || IMAGE_ORDINAL(name->u1.Ordinal) != 49)
                continue;
            DWORD was;
            if (VirtualProtect(&slot->u1.Function, sizeof slot->u1.Function, PAGE_READWRITE, &was)) {
                slot->u1.Function = (ULONG_PTR)dark_nc;
                VirtualProtect(&slot->u1.Function, sizeof slot->u1.Function, was, &was);
            }
            return;
        }
    }
    out_line(STR(L"-- light list scroll bars: comctl32 imports no OpenNcThemeData"));
}

// Never waits, so it can run from common().
Err theme_apply(int dark)
{
    static bool hooked;
    if (!hooked) {
        hooked = true;
        hook_scroll_bars();
    }
    g_dark = dark;
    BOOL on = dark;
    HWND dlg = g_dialog;
    const wchar_t *ctl = dark ? L"DarkMode_Explorer" : NULL;

    DwmSetWindowAttribute(g_main, DWMWA_USE_IMMERSIVE_DARK_MODE, &on, sizeof on);
    menu_theme(dark);
    SetClassLongPtrW(g_main, GCLP_HBRBACKGROUND, (LONG_PTR)(dark ? g_br_main : (HBRUSH)(COLOR_BTNFACE + 1)));
    SetClassLongPtrW(g_overlay, GCLP_HBRBACKGROUND, (LONG_PTR)(dark ? g_br_accent : GetSysColorBrush(COLOR_HIGHLIGHT)));
    Err e = status_theme();
    if (e != OK)
        return e;

    // The lists, buttons and edit of the views theme themselves; the pages here are the text ones.
    for (int i = 0; i < NPAGES; i++)
        if (pages[i].kind == PK_TEXT) {
            HWND v = pages[i].hwnd;
            SetWindowTheme(v, ctl, NULL);
            // The dark views have no client edge.
            LONG_PTR ex = GetWindowLongPtrW(v, GWL_EXSTYLE);
            SetWindowLongPtrW(v, GWL_EXSTYLE, dark ? ex & ~WS_EX_CLIENTEDGE : ex | WS_EX_CLIENTEDGE);
            if (!SetWindowPos(v, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED))
                return ERR_WIN32;
        }
    if (ui_theme(dark) != OK)
        return ERR_WIN32;
    source_theme(dark);
    dialog_theme(dark);

    if (dlg) {
        DwmSetWindowAttribute(dlg, DWMWA_USE_IMMERSIVE_DARK_MODE, &on, sizeof on);
        SetClassLongPtrW(dlg, GCLP_HBRBACKGROUND, (LONG_PTR)(dark ? g_br_edit : (HBRUSH)(COLOR_BTNFACE + 1)));
        for (HWND c = GetWindow(dlg, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT))
            SetWindowTheme(c, ctl, NULL);
        RedrawWindow(dlg, NULL, NULL, RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
    }
    RedrawWindow(g_main, NULL, NULL, RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
    return OK;
}
