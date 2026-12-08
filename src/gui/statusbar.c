// Status bar and its progress bar. The texts live here; the control gets copies for light mode
// and accessibility, and dark mode paints from here.
#include "statusbar.h"
#include "ui.h"
#include "theme.h"

static HWND progress;
static wchar_t permanent_mem[512], help_mem[512], detail_mem[128];
static Buf permanent = { 0, false, COUNTOF(permanent_mem), permanent_mem };   // part 0 without menu help
static Buf help = { 0, false, COUNTOF(help_mem), help_mem };                  // part 0 while a menu item is hot
static Buf detail = { 0, false, COUNTOF(detail_mem), detail_mem };            // part 1

Err status_create(void)
{
    HINSTANCE inst = GetModuleHandleW(NULL);
    g_status = CreateWindowExW(0, STATUSCLASSNAMEW, L"", WS_CHILD | CCS_NOPARENTALIGN | CCS_NORESIZE,
                               0, 0, 0, 0, g_main, (HMENU)(INT_PTR)IDC_STATUS, inst, NULL);
    if (!g_status)
        return ERR_WIN32;
    ui_acc_name(g_status, STR(L"Status"));
    progress = CreateWindowExW(0, PROGRESS_CLASSW, L"", WS_CHILD | PBS_SMOOTH,
                               0, 0, 0, 0, g_status, (HMENU)(INT_PTR)IDC_PROGRESS, inst, NULL);
    if (!progress)
        return ERR_WIN32;
    SendMessageW(g_status, SB_SIMPLE, FALSE, 0);
    return OK;
}

void status_layout(void)
{
    RECT rc;
    GetClientRect(g_status, &rc);
    int parts[2] = { rc.right - S(220), -1 };
    SendMessageW(g_status, SB_SETPARTS, 2, (LPARAM)parts);
    RECT pr;
    if (SendMessageW(g_status, SB_GETRECT, 1, (LPARAM)&pr)) {
        InflateRect(&pr, -S(4), -S(4));
        SetWindowPos(progress, NULL, pr.left, pr.top, pr.right - pr.left, pr.bottom - pr.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

static Buf *part0(void)
{
    return help.len ? &help : &permanent;
}

void status_set(Str text)
{
    buf_clear(&permanent);
    buf_put(&permanent, text);
    if (!help.len)
        SendMessageW(g_status, SB_SETTEXTW, 0, (LPARAM)buf_cstr(&permanent));
}

void status_help(Str text)
{
    buf_clear(&help);
    buf_put(&help, text);
    SendMessageW(g_status, SB_SETTEXTW, 0, (LPARAM)buf_cstr(part0()));
}

void status_detail(Str text)
{
    buf_clear(&detail);
    buf_put(&detail, text);
    SendMessageW(g_status, SB_SETTEXTW, 1, (LPARAM)buf_cstr(&detail));
}

Str status_text(void)
{
    return buf_str(part0());
}

void status_progress(bool show, int done, int total)
{
    if (!show) {
        ShowWindow(progress, SW_HIDE);
        SendMessageW(progress, PBM_SETMARQUEE, FALSE, 0);
        return;
    }
    LONG_PTR style = GetWindowLongPtrW(progress, GWL_STYLE);
    if (total > 0) {
        if (style & PBS_MARQUEE) {
            SendMessageW(progress, PBM_SETMARQUEE, FALSE, 0);
            SetWindowLongPtrW(progress, GWL_STYLE, style & ~PBS_MARQUEE);
        }
        SendMessageW(progress, PBM_SETRANGE32, 0, total);
        SendMessageW(progress, PBM_SETPOS, done, 0);
    } else if (!(style & PBS_MARQUEE)) {
        SetWindowLongPtrW(progress, GWL_STYLE, style | PBS_MARQUEE);
        SendMessageW(progress, PBM_SETMARQUEE, TRUE, 30);
    }
    ShowWindow(progress, SW_SHOWNA);
}

// Dark bar painted into a memory bitmap: text per part and a line above and between the parts.
static LRESULT CALLBACK status_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR)
{
    if (!g_dark)
        return DefSubclassProc(h, m, w, l);
    if (m == WM_ERASEBKGND)
        return 1;
    if (m != WM_PAINT && m != WM_PRINTCLIENT)
        return DefSubclassProc(h, m, w, l);
    Paint paint DEFER(defer_end_paint) = {};
    HDC target = (HDC)w;
    if (m == WM_PAINT) {
        paint.hwnd = h;
        target = BeginPaint(h, &paint.ps);
    }
    RECT rc;
    GetClientRect(h, &rc);
    HDC mem DEFER(defer_delete_dc) = CreateCompatibleDC(target);
    HBITMAP bmp DEFER(defer_delete_object) = mem ? CreateCompatibleBitmap(target, rc.right, rc.bottom) : NULL;
    Selected sel_bmp DEFER(defer_deselect) = { mem, bmp ? SelectObject(mem, bmp) : NULL };
    HDC dc = bmp ? mem : target;
    FillRect(dc, &rc, g_br_main);
    RECT top = { 0, 0, rc.right, 1 };
    FillRect(dc, &top, g_br_border);
    Selected sel_font DEFER(defer_deselect) = { dc, SelectObject(dc, (HFONT)SendMessageW(h, WM_GETFONT, 0, 0)) };
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, CLR_FG);
    for (int i = 0; i < 2; i++) {
        RECT r;
        if (!SendMessageW(h, SB_GETRECT, i, (LPARAM)&r))
            continue;
        Str text = i == 0 ? buf_str(part0()) : buf_str(&detail);
        RECT tr = { r.left + S(6), r.top, r.right - S(6), r.bottom };
        DrawTextW(dc, text.chars, text.len, &tr, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (i > 0) {
            RECT sep = { r.left - 1, r.top + S(4), r.left, r.bottom - S(4) };
            FillRect(dc, &sep, g_br_border);
        }
    }
    if (bmp)
        BitBlt(target, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    return 0;
}

Err status_theme(int dark)
{
    if (!SetWindowSubclass(g_status, status_proc, 1, 0))
        return ERR_WIN32;
    // The themed progress bar ignores colours, so dark mode uses the classic one.
    SetWindowTheme(progress, dark ? L"" : NULL, dark ? L"" : NULL);
    SendMessageW(progress, PBM_SETBARCOLOR, 0, dark ? CLR_ACCENT : CLR_DEFAULT);
    SendMessageW(progress, PBM_SETBKCOLOR, 0, dark ? CLR_BORDER : CLR_DEFAULT);
    InvalidateRect(g_status, NULL, TRUE);
    return OK;
}
