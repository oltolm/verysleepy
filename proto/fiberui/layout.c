// Clay layout of the main window, the two-group docking state, and the drag fibers.
#include "layout.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#define CLAY_IMPLEMENTATION
#include "../../thirdparty/clay/clay.h"
#pragma GCC diagnostic pop

Group groups[2] = { { { 0, 1, 2, 3 }, 4, 0 } };
int ngroups = 1;
int split_vertical;
float split_frac = 0.5f;

RECT r_dock, r_splitter, r_group[2], r_tabs[2];

TabPress g_press;

static void clay_error(Clay_ErrorData e)
{
    printf("clay: %.*s\n", (int)e.errorText.length, e.errorText.chars);
}

Err layout_init(void)
{
    Clay_SetMaxElementCount(64);
    uint32_t need = Clay_MinMemorySize();
    void *mem = VirtualAlloc(NULL, need, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mem)
        return ERR_WIN32;
    Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(need, mem), (Clay_Dimensions){ 800, 560 },
                    (Clay_ErrorHandler){ clay_error, NULL });
    return OK;
}

void sync_tabs(void)
{
    for (int i = 0; i < 2; i++) {
        TabCtrl_DeleteAllItems(g_tabs[i]);
        if (i >= ngroups)
            continue;
        for (int j = 0; j < groups[i].n; j++) {
            Str t = pages[groups[i].page[j]].title;
            wchar_t text[64];
            swprintf(text, COUNTOF(text), L"%.*ls", t.len, t.chars);
            TCITEMW it = { .mask = TCIF_TEXT, .pszText = text };
            TabCtrl_InsertItem(g_tabs[i], j, &it);
        }
        TabCtrl_SetCurSel(g_tabs[i], groups[i].active);
    }
}

static RECT rect_of(Clay_ElementId id)
{
    Clay_BoundingBox b = Clay_GetElementData(id).boundingBox;
    return (RECT){ (LONG)b.x, (LONG)b.y, (LONG)(b.x + b.width), (LONG)(b.y + b.height) };
}

static HDWP place(HDWP dw, HWND h, RECT r)
{
    return DeferWindowPos(dw, h, NULL, r.left, r.top, r.right - r.left, r.bottom - r.top,
                          SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static HDWP hide(HDWP dw, HWND h)
{
    return DeferWindowPos(dw, h, NULL, 0, 0, 0, 0,
                          SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_HIDEWINDOW);
}

// The whole layout is declared again from state; native windows follow it.
void layout(void)
{
    if (!g_ready)
        return;
    RECT rc;
    GetClientRect(g_main, &rc);
    Clay_SetLayoutDimensions((Clay_Dimensions){ (float)rc.right, (float)rc.bottom });
    Clay_BeginLayout();
    CLAY({ .id = CLAY_ID("root"),
           .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM,
                       .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) },
                       .padding = CLAY_PADDING_ALL(S(8)), .childGap = S(8) } }) {
        CLAY({ .id = CLAY_ID("toolbar"),
               .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) }, .childGap = S(8) } }) {
            CLAY({ .id = CLAY_ID("start"),
                   .layout = { .sizing = { CLAY_SIZING_FIXED(S(100)), CLAY_SIZING_FIXED(S(28)) } } }) {}
            CLAY({ .id = CLAY_ID("about"),
                   .layout = { .sizing = { CLAY_SIZING_FIXED(S(100)), CLAY_SIZING_FIXED(S(28)) } } }) {}
        }
        CLAY({ .id = CLAY_ID("dock"),
               .layout = { .layoutDirection = split_vertical ? CLAY_TOP_TO_BOTTOM : CLAY_LEFT_TO_RIGHT,
                           .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } } }) {
            for (int i = 0; i < ngroups; i++) {
                Clay_SizingAxis along = ngroups == 2 && i == 0 ? CLAY_SIZING_PERCENT(split_frac) : CLAY_SIZING_GROW(0);
                Clay_Sizing bar = { CLAY_SIZING_FIXED(S(6)), CLAY_SIZING_GROW(0) };
                Clay_Sizing grp = { along, CLAY_SIZING_GROW(0) };
                if (split_vertical) {
                    bar = (Clay_Sizing){ bar.height, bar.width };
                    grp = (Clay_Sizing){ grp.height, grp.width };
                }
                if (i == 1)
                    CLAY({ .id = CLAY_ID("splitter"), .layout = { .sizing = bar } }) {}
                CLAY({ .id = CLAY_IDI("group", i),
                       .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = grp } }) {
                    CLAY({ .id = CLAY_IDI("tabs", i),
                           .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(S(26)) } } }) {}
                    CLAY({ .id = CLAY_IDI("page", i),
                           .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } } }) {}
                }
            }
        }
    }
    Clay_EndLayout();

    r_dock = rect_of(CLAY_ID("dock"));
    r_splitter = ngroups == 2 ? rect_of(CLAY_ID("splitter")) : (RECT){ 0, 0, 0, 0 };
    HDWP dw = BeginDeferWindowPos(16);
    dw = place(dw, g_start, rect_of(CLAY_ID("start")));
    dw = place(dw, g_about, rect_of(CLAY_ID("about")));
    for (int i = 0; i < 2; i++) {
        if (i < ngroups) {
            r_group[i] = rect_of(CLAY_IDI("group", i));
            r_tabs[i] = rect_of(CLAY_IDI("tabs", i));
            dw = place(dw, g_tabs[i], r_tabs[i]);
        } else {
            r_group[i] = r_tabs[i] = (RECT){ 0, 0, 0, 0 };
            dw = hide(dw, g_tabs[i]);
        }
    }
    for (int p = 0; p < NPAGES; p++) {
        int slot = -1;
        for (int i = 0; i < ngroups; i++)
            if (groups[i].page[groups[i].active] == p)
                slot = i;
        dw = slot >= 0 ? place(dw, pages[p].hwnd, rect_of(CLAY_IDI("page", slot))) : hide(dw, pages[p].hwnd);
    }
    EndDeferWindowPos(dw);
}

// ---- Saved layout ----------------------------------------------------------

// Layout string: <H|V><d.dd>|<group>[|<group>] where H is side by side, V stacked, d.dd the
// split fraction (0.10-0.90), and a group is page titles separated by commas, the active one
// followed by '*'. Example: H0.50|Functions,Log*|Callers. Every page appears exactly once.
// The file holds one such string in UTF-8; it is written on exit, so no write ever delays the UI.

void layout_reset(void)
{
    groups[0] = (Group){ { 0, 1, 2, 3 }, 4, 0 };
    groups[1] = (Group){ { 0 }, 0, 0 };
    ngroups = 1;
    split_vertical = 0;
    split_frac = 0.5f;
}

Err layout_format(LayoutBuf *out)
{
    int hund = (int)(split_frac * 100 + 0.5f);
    int n = swprintf(out->chars, LAYOUT_MAX, L"%ls%d.%02d", split_vertical ? L"V" : L"H", hund / 100, hund % 100);
    if (n < 0)
        return ERR_FORMAT;
    for (int i = 0; i < ngroups; i++)
        for (int j = 0; j < groups[i].n; j++) {
            Str t = pages[groups[i].page[j]].title;
            int k = swprintf(out->chars + n, LAYOUT_MAX - n, L"%ls%.*ls%ls", j == 0 ? L"|" : L",",
                             t.len, t.chars, j == groups[i].active ? L"*" : L"");
            if (k < 0)
                return ERR_FORMAT;
            n += k;
        }
    out->len = n;
    return OK;
}

Err layout_parse(Str s)
{
    if (s.len < 7 || (s.chars[0] != L'H' && s.chars[0] != L'V') || s.chars[2] != L'.' || s.chars[5] != L'|')
        return ERR_FORMAT;
    if (s.chars[1] < L'0' || s.chars[1] > L'9' || s.chars[3] < L'0' || s.chars[3] > L'9' ||
        s.chars[4] < L'0' || s.chars[4] > L'9')
        return ERR_FORMAT;
    int hund = (s.chars[1] - L'0') * 100 + (s.chars[3] - L'0') * 10 + (s.chars[4] - L'0');
    if (hund < 10 || hund > 90)
        return ERR_FORMAT;

    Group g[2] = { { { 0 }, 0, -1 }, { { 0 }, 0, -1 } };
    int ng = 0, seen[NPAGES] = { 0 };
    int i = 6;
    for (;;) {
        if (ng == 2)
            return ERR_FORMAT;
        for (;;) {
            int start = i;
            while (i < s.len && s.chars[i] != L',' && s.chars[i] != L'|' && s.chars[i] != L'*')
                i++;
            int p = 0;
            while (p < NPAGES && !(pages[p].title.len == i - start &&
                                   wmemcmp(pages[p].title.chars, s.chars + start, i - start) == 0))
                p++;
            if (p == NPAGES || seen[p]++)
                return ERR_FORMAT;
            if (i < s.len && s.chars[i] == L'*') {
                if (g[ng].active >= 0)
                    return ERR_FORMAT;
                g[ng].active = g[ng].n;
                i++;
            }
            g[ng].page[g[ng].n++] = p;
            if (i < s.len && s.chars[i] == L',') {
                i++;
                continue;
            }
            break;
        }
        if (g[ng++].active < 0)
            return ERR_FORMAT;
        if (i == s.len)
            break;
        if (s.chars[i] != L'|')
            return ERR_FORMAT;
        i++;
    }
    for (int p = 0; p < NPAGES; p++)
        if (!seen[p])
            return ERR_FORMAT;
    groups[0] = g[0];
    groups[1] = ng == 2 ? g[1] : (Group){ { 0 }, 0, 0 };
    ngroups = ng;
    split_vertical = s.chars[0] == L'V';
    split_frac = hund / 100.0f;
    return OK;
}

Err layout_path(Path *out, const wchar_t *name)
{
    DWORD n = GetModuleFileNameW(NULL, out->chars, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return ERR_WIN32;
    wchar_t *slash = wcsrchr(out->chars, L'\\');
    if (!slash)
        return ERR_WIN32;
    if (swprintf(slash + 1, MAX_PATH - (slash + 1 - out->chars), L"%ls", name) < 0)
        return ERR_FORMAT;
    return OK;
}

Err layout_save(const Path *p)
{
    LayoutBuf lb;
    Err e = layout_format(&lb);
    if (e != OK)
        return e;
    char utf8[LAYOUT_MAX * 4];
    int n = WideCharToMultiByte(CP_UTF8, 0, lb.chars, lb.len, utf8, (int)sizeof utf8 - 1, NULL, NULL);
    if (n == 0)
        return ERR_WIN32;
    utf8[n++] = '\n';
    FILE *f = _wfopen(p->chars, L"wb");
    if (!f)
        return ERR_IO;
    if (fwrite(utf8, 1, n, f) != (size_t)n)
        e = ERR_IO;
    if (fclose(f) != 0)
        e = ERR_IO;
    return e;
}

Err layout_restore(const Path *p)
{
    char utf8[LAYOUT_MAX * 4];
    wchar_t w[LAYOUT_MAX];
    Err e = OK;
    FILE *f = _wfopen(p->chars, L"rb");
    if (!f) {
        layout_reset();
        return ERR_IO;
    }
    size_t got = fread(utf8, 1, sizeof utf8, f);
    if (ferror(f))
        e = ERR_IO;
    if (fclose(f) != 0)
        e = ERR_IO;
    if (e == OK && got == sizeof utf8)
        e = ERR_FORMAT;
    while (e == OK && got > 0 && (utf8[got - 1] == '\n' || utf8[got - 1] == '\r' || utf8[got - 1] == ' '))
        got--;
    if (e == OK) {
        int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, (int)got, w, LAYOUT_MAX);
        e = n == 0 ? ERR_FORMAT : layout_parse((Str){ n, w });
    }
    if (e != OK)
        layout_reset();
    return e;
}

// ---- Docking ---------------------------------------------------------------

enum { DROP_NONE, DROP_INTO, DROP_SPLIT, DROP_REORDER };
enum { EDGE_LEFT, EDGE_RIGHT, EDGE_TOP, EDGE_BOTTOM };

// REORDER: insert before tab pos of group slot; r is the insertion marker.
typedef struct {
    int kind, slot, edge, pos;
    RECT r;
} Drop;

static Drop drop_at(POINT p, int src)
{
    Drop d = { DROP_NONE, 0, 0, 0, { 0, 0, 0, 0 } };
    for (int i = 0; i < ngroups; i++) {
        if (!PtInRect(&r_tabs[i], p))
            continue;
        int pos = groups[i].n, x = 0;
        for (int j = 0; j < groups[i].n; j++) {
            RECT ir;
            if (!TabCtrl_GetItemRect(g_tabs[i], j, &ir))
                return d;
            x = ir.right;
            if (p.x - r_tabs[i].left < (ir.left + ir.right) / 2) {
                pos = j;
                x = ir.left;
                break;
            }
        }
        int left = r_tabs[i].left + x - S(1);
        d.kind = DROP_REORDER;
        d.slot = i;
        d.pos = pos;
        d.r = (RECT){ left < r_tabs[i].left ? r_tabs[i].left : left, r_tabs[i].top, 0, r_tabs[i].bottom };
        d.r.right = d.r.left + S(2);
        return d;
    }
    for (int i = 0; i < ngroups; i++) {
        RECT g = r_group[i];
        if (!PtInRect(&g, p))
            continue;
        if (ngroups == 2) {
            if (i != src) {
                d.kind = DROP_INTO;
                d.slot = i;
                d.r = g;
            }
            return d;
        }
        if (groups[src].n < 2)
            return d;
        int w = g.right - g.left, h = g.bottom - g.top;
        d.r = g;
        if (p.x < g.left + w / 4) {
            d.edge = EDGE_LEFT;
            d.r.right = g.left + w / 2;
        } else if (p.x >= g.right - w / 4) {
            d.edge = EDGE_RIGHT;
            d.r.left = g.left + w / 2;
        } else if (p.y < g.top + h / 4) {
            d.edge = EDGE_TOP;
            d.r.bottom = g.top + h / 2;
        } else if (p.y >= g.bottom - h / 4) {
            d.edge = EDGE_BOTTOM;
            d.r.top = g.top + h / 2;
        } else {
            return d;
        }
        d.kind = DROP_SPLIT;
        return d;
    }
    return d;
}

static void apply_drop(int src, int idx, Drop d)
{
    if (d.kind == DROP_REORDER && d.slot == src && (d.pos == idx || d.pos == idx + 1))
        return;
    Group *g = &groups[src];
    int page = g->page[idx];
    memmove(&g->page[idx], &g->page[idx + 1], (g->n - idx - 1) * sizeof g->page[0]);
    g->n--;
    if (g->active > idx || g->active == g->n)
        g->active--;
    if (g->active < 0)
        g->active = 0;

    if (d.kind == DROP_INTO || d.kind == DROP_REORDER) {
        Group *t = &groups[d.slot];
        int pos = d.kind == DROP_INTO ? t->n : d.pos - (d.slot == src && d.pos > idx);
        memmove(&t->page[pos + 1], &t->page[pos], (t->n - pos) * sizeof t->page[0]);
        t->page[pos] = page;
        t->n++;
        t->active = pos;
    } else {
        Group fresh = { { page }, 1, 0 };
        split_vertical = d.edge == EDGE_TOP || d.edge == EDGE_BOTTOM;
        split_frac = 0.5f;
        if (d.edge == EDGE_LEFT || d.edge == EDGE_TOP) {
            groups[1] = groups[0];
            groups[0] = fresh;
        } else {
            groups[1] = fresh;
        }
        ngroups = 2;
    }
    if (groups[0].n == 0) {
        groups[0] = groups[1];
        ngroups = 1;
    } else if (ngroups == 2 && groups[1].n == 0) {
        ngroups = 1;
    }
    sync_tabs();
    layout();

    wchar_t line[96];
    static const Str edges[] = { STR_INIT(L"left"), STR_INIT(L"right"), STR_INIT(L"top"), STR_INIT(L"bottom") };
    Str t = pages[page].title;
    int n = d.kind == DROP_INTO
          ? swprintf(line, COUNTOF(line), L"moved %.*ls into group %d", t.len, t.chars, d.slot)
          : d.kind == DROP_REORDER
          ? swprintf(line, COUNTOF(line), L"moved %.*ls to position %d of group %d", t.len, t.chars, d.pos, d.slot)
          : swprintf(line, COUNTOF(line), L"split %.*ls to the %.*ls", t.len, t.chars,
                     edges[d.edge].len, edges[d.edge].chars);
    log_line((Str){ n, line });
    LayoutBuf lb;
    Str ls = layout_format(&lb) == OK ? (Str){ lb.len, lb.chars } : STR(L"?");
    printf("-- %.*ls; groups: %d, layout %.*ls\n", n, line, ngroups, ls.len, ls.chars);
}

// Fiber: hold a tab, drag past the threshold, show where it would land, then
// drop it there or cancel.
void drag_tab(void *arg)
{
    TabPress press = *(TabPress *)arg;
    int rows = g_rows;
    HWND focus = GetFocus();
    SetCapture(g_main);
    SetFocus(g_main);
    int dragging = 0;
    Drop d = { DROP_NONE, 0, 0, 0, { 0, 0, 0, 0 } };
    const Want wants[] = {
        { g_main, WM_MOUSEMOVE, WM_MOUSEMOVE, 0 },
        { g_main, WM_LBUTTONUP, WM_LBUTTONUP, 0 },
        { g_main, WM_CAPTURECHANGED, WM_CAPTURECHANGED, 0 },
        { g_main, WM_KEYDOWN, WM_KEYDOWN, VK_ESCAPE },
    };
    for (;;) {
        Msg *m = ui_wait(WANTS(wants));
        if (m->msg == WM_MOUSEMOVE) {
            POINT p = { GET_X_LPARAM(m->lp), GET_Y_LPARAM(m->lp) };
            if (!dragging && abs(p.x - press.start.x) < GetSystemMetrics(SM_CXDRAG) &&
                abs(p.y - press.start.y) < GetSystemMetrics(SM_CYDRAG))
                continue;
            dragging = 1;
            Drop nd = drop_at(p, press.slot);
            if (nd.kind != d.kind || !EqualRect(&nd.r, &d.r)) {
                if (nd.kind) {
                    RECT s = nd.r;
                    MapWindowPoints(g_main, NULL, (POINT *)&s, 2);
                    SetLayeredWindowAttributes(g_overlay, 0, nd.kind == DROP_REORDER ? 255 : 96, LWA_ALPHA);
                    SetWindowPos(g_overlay, HWND_TOP, s.left, s.top, s.right - s.left, s.bottom - s.top,
                                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
                } else {
                    ShowWindow(g_overlay, SW_HIDE);
                }
            }
            d = nd;
            continue;
        }
        if (m->msg == WM_LBUTTONUP && dragging && d.kind)
            apply_drop(press.slot, press.idx, d);
        break;
    }
    ShowWindow(g_overlay, SW_HIDE);
    if (GetCapture() == g_main)
        ReleaseCapture();
    if (focus)
        SetFocus(focus);
    printf("-- rows sampled during the tab drag: %d\n", g_rows - rows);
}

// Fiber: move the splitter with the mouse until the button comes up.
void drag_splitter(void *arg)
{
    (void)arg;
    int rows = g_rows;
    SetCapture(g_main);
    const Want wants[] = {
        { g_main, WM_MOUSEMOVE, WM_MOUSEMOVE, 0 },
        { g_main, WM_LBUTTONUP, WM_LBUTTONUP, 0 },
        { g_main, WM_CAPTURECHANGED, WM_CAPTURECHANGED, 0 },
    };
    for (;;) {
        Msg *m = ui_wait(WANTS(wants));
        if (m->msg != WM_MOUSEMOVE)
            break;
        POINT p = { GET_X_LPARAM(m->lp), GET_Y_LPARAM(m->lp) };
        float len = split_vertical ? r_dock.bottom - r_dock.top : r_dock.right - r_dock.left;
        float at = split_vertical ? p.y - r_dock.top : p.x - r_dock.left;
        split_frac = at / len < 0.1f ? 0.1f : at / len > 0.9f ? 0.9f : at / len;
        SetCursor(LoadCursorW(NULL, split_vertical ? IDC_SIZENS : IDC_SIZEWE));
        layout();
    }
    if (GetCapture() == g_main)
        ReleaseCapture();
    printf("-- splitter at %.2f, rows sampled during the drag: %d\n", split_frac, g_rows - rows);
}
