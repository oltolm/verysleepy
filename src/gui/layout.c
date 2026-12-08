// Clay layout of the main window, the two-group docking state, and the drag fibers.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#define CLAY_IMPLEMENTATION
#include "clay.h"
#pragma GCC diagnostic pop
#include "layout.h"
#include "statusbar.h"
#include "source.h"

// Default: the lists on top, Source and Log below, as the wx window has them (Functions and
// the details beside each other there; two groups cannot show three areas).
Group groups[2] = { { { PAGE_FUNCTIONS, PAGE_CALLERS, PAGE_CALLEES, PAGE_CALLSTACKS, PAGE_THREADS }, 5, 0 },
                    { { PAGE_SOURCE, PAGE_LOG }, 2, 0 } };
int ngroups = 2;
int split_vertical = 1;
float split_frac = 0.62f;

RECT r_dock, r_splitter, r_group[2], r_tabs[2];


static void clay_error(Clay_ErrorData e)
{
    out_printf("clay: %.*s", (int)e.errorText.length, e.errorText.chars);
}

static void say_layout(Str what, Str page)
{
    BUF(ls, LAYOUT_MAX);
    if (layout_format(&ls) != OK)
        buf_clear(&ls);
    out_printf("-- %.*ls%.*ls; groups: %d, layout %.*ls", STR_ARG(what), STR_ARG(page), ngroups, STR_ARG(buf_str(&ls)));
}

static void say_ticks(Str what, int ticks)
{
    if (str_starts(what, STR(L"splitter")))
        out_printf("-- %.*ls%.2f, ticks during the drag: %d", STR_ARG(what), split_frac, ticks);
    else
        out_printf("-- %.*ls%d", STR_ARG(what), ticks);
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
            BUF(text, 64);
            buf_put(&text, pages[groups[i].page[j]].title);
            TCITEMW it = { .mask = TCIF_TEXT, .pszText = (wchar_t *)buf_cstr(&text) };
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
                       .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } } }) {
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
        CLAY({ .id = CLAY_ID("status"),
               .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(S(24)) } } }) {}
    }
    Clay_EndLayout();

    r_dock = rect_of(CLAY_ID("dock"));
    r_splitter = ngroups == 2 ? rect_of(CLAY_ID("splitter")) : (RECT){ 0, 0, 0, 0 };
    HDWP dw = BeginDeferWindowPos(16);
    dw = place(dw, g_status, rect_of(CLAY_ID("status")));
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
    source_layout();
    status_layout();
}

// Brings a page to the front of its group, unless that hides the page with the keyboard focus.
void layout_show_page(int page)
{
    for (int i = 0; i < ngroups; i++)
        for (int j = 0; j < groups[i].n; j++) {
            if (groups[i].page[j] != page || groups[i].active == j)
                continue;
            HWND front = pages[groups[i].page[groups[i].active]].hwnd, focus = GetFocus();
            if (focus && (focus == front || IsChild(front, focus)))
                return;
            groups[i].active = j;
            TabCtrl_SetCurSel(g_tabs[i], j);
            layout();
            return;
        }
}

// ---- Layout string ---------------------------------------------------------

// Layout string: <H|V><d.dd>|<group>[|<group>] where H is side by side, V stacked, d.dd the
// split fraction (0.10-0.90), and a group is page titles separated by commas, the active one
// followed by '*'. Example: V0.62|Functions,Callers*|Source,Log*. Every page appears exactly once.
// It is stored in the registry (settings.c) under its own value, written on exit.

void layout_reset(void)
{
    groups[0] = (Group){ { PAGE_FUNCTIONS, PAGE_CALLERS, PAGE_CALLEES, PAGE_CALLSTACKS, PAGE_THREADS }, 5, 0 };
    groups[1] = (Group){ { PAGE_SOURCE, PAGE_LOG }, 2, 0 };
    ngroups = 2;
    split_vertical = 1;
    split_frac = 0.62f;
}

Err layout_format(Buf *out)
{
    int hund = (int)(split_frac * 100 + 0.5f);
    buf_clear(out);
    buf_printf(out, "%c%d.%02d", split_vertical ? 'V' : 'H', hund / 100, hund % 100);
    for (int i = 0; i < ngroups; i++)
        for (int j = 0; j < groups[i].n; j++) {
            buf_putc(out, j == 0 ? L'|' : L',');
            buf_put(out, pages[groups[i].page[j]].title);
            if (j == groups[i].active)
                buf_putc(out, L'*');
        }
    return buf_err(out);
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
            Str name = str_sub(s, start, i - start);
            int p = 0;
            while (p < NPAGES && !str_eq(pages[p].title, name))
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

Err layout_restore(Str s)
{
    Err e = layout_parse(s);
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
    mem_move(&g->page[idx], &g->page[idx + 1], (size_t)(g->n - idx - 1) * sizeof g->page[0]);
    g->n--;
    if (g->active > idx || g->active == g->n)
        g->active--;
    if (g->active < 0)
        g->active = 0;

    if (d.kind == DROP_INTO || d.kind == DROP_REORDER) {
        Group *t = &groups[d.slot];
        int pos = d.kind == DROP_INTO ? t->n : d.pos - (d.slot == src && d.pos > idx);
        mem_move(&t->page[pos + 1], &t->page[pos], (size_t)(t->n - pos) * sizeof t->page[0]);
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
    say_layout(STR(L"moved "), pages[page].title);
}

// Hold a tab, drag past the threshold, show where it would land, then drop it there or cancel.
void drag_tab(const TabPress *p)
{
    TabPress press = *p;
    if (press.slot < 0 || press.slot >= ngroups || press.idx < 0 || press.idx >= groups[press.slot].n)
        return;   // the tabs changed since the press
    int ticks = g_ticks;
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
        if (!m)
            break;
        if (m->msg == WM_MOUSEMOVE) {
            POINT p = { GET_X_LPARAM(m->lp), GET_Y_LPARAM(m->lp) };
            if (!dragging && __builtin_abs(p.x - press.start.x) < GetSystemMetrics(SM_CXDRAG) &&
                __builtin_abs(p.y - press.start.y) < GetSystemMetrics(SM_CYDRAG))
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
    say_ticks(STR(L"ticks during the tab drag: "), g_ticks - ticks);
}

// Move the splitter with the mouse until the button comes up.
void drag_splitter(void)
{
    int ticks = g_ticks;
    SetCapture(g_main);
    const Want wants[] = {
        { g_main, WM_MOUSEMOVE, WM_MOUSEMOVE, 0 },
        { g_main, WM_LBUTTONUP, WM_LBUTTONUP, 0 },
        { g_main, WM_CAPTURECHANGED, WM_CAPTURECHANGED, 0 },
    };
    for (;;) {
        Msg *m = ui_wait(WANTS(wants));
        if (!m || m->msg != WM_MOUSEMOVE)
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
    say_ticks(STR(L"splitter at "), g_ticks - ticks);
}
