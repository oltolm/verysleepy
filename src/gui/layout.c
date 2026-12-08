// Clay layout of the main window, the docking tree, and the drag fibers.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#define CLAY_IMPLEMENTATION
#include "clay.h"
#pragma GCC diagnostic pop
#include "layout.h"
#include "statusbar.h"
#include "source.h"

Group groups[MAX_GROUPS];
int ngroups;
Node nodes[MAX_NODES];
int nnodes, root;

RECT r_dock, r_node[MAX_NODES], r_splitter[MAX_NODES], r_group[MAX_GROUPS], r_tabs[MAX_GROUPS];


static void clay_error(Clay_ErrorData e)
{
    out_printf("clay: %.*s", (int)e.errorText.length, e.errorText.chars);
}

Err layout_init(void)
{
    layout_reset();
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
    for (int i = 0; i < MAX_GROUPS; i++) {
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

// A node and what is under it, sized by its split.
static void declare(int n, Clay_Sizing sizing)
{
    const Node *nd = &nodes[n];
    if (nd->group >= 0) {
        int i = nd->group;
        CLAY({ .id = CLAY_IDI("group", i), .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = sizing } }) {
            CLAY({ .id = CLAY_IDI("tabs", i),
                   .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(S(26)) } } }) {}
            CLAY({ .id = CLAY_IDI("page", i),
                   .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } } }) {}
        }
        return;
    }
    Clay_Sizing first = { CLAY_SIZING_PERCENT(nd->frac), CLAY_SIZING_GROW(0) };
    Clay_Sizing bar = { CLAY_SIZING_FIXED(S(6)), CLAY_SIZING_GROW(0) };
    if (nd->vertical) {
        first = (Clay_Sizing){ first.height, first.width };
        bar = (Clay_Sizing){ bar.height, bar.width };
    }
    CLAY({ .id = CLAY_IDI("node", n),
           .layout = { .layoutDirection = nd->vertical ? CLAY_TOP_TO_BOTTOM : CLAY_LEFT_TO_RIGHT, .sizing = sizing } }) {
        declare(nd->first, first);
        CLAY({ .id = CLAY_IDI("splitter", n), .layout = { .sizing = bar } }) {}
        declare(nd->second, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) });
    }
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
        CLAY({ .id = CLAY_ID("dock"), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } } }) {
            declare(root, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) });
        }
        CLAY({ .id = CLAY_ID("status"),
               .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(S(24)) } } }) {}
    }
    Clay_EndLayout();

    r_dock = rect_of(CLAY_ID("dock"));
    for (int n = 0; n < MAX_NODES; n++) {
        bool split = n < nnodes && nodes[n].group < 0;
        r_node[n] = split ? rect_of(CLAY_IDI("node", n)) : (RECT){ 0, 0, 0, 0 };
        r_splitter[n] = split ? rect_of(CLAY_IDI("splitter", n)) : (RECT){ 0, 0, 0, 0 };
    }
    HDWP dw = BeginDeferWindowPos(16);
    dw = place(dw, g_status, rect_of(CLAY_ID("status")));
    for (int i = 0; i < MAX_GROUPS; i++) {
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

// ---- The tree --------------------------------------------------------------

static int leaf_of(int group)
{
    for (int n = 0; n < nnodes; n++)
        if (nodes[n].group == group)
            return n;
    return -1;
}

static int parent_of(int node)
{
    for (int n = 0; n < nnodes; n++)
        if (nodes[n].group < 0 && (nodes[n].first == node || nodes[n].second == node))
            return n;
    return -1;
}

static int order_under(int n, int order[MAX_GROUPS], int k)
{
    if (nodes[n].group >= 0) {
        order[k] = nodes[n].group;
        return k + 1;
    }
    return order_under(nodes[n].second, order, order_under(nodes[n].first, order, k));
}

int layout_order(int order[MAX_GROUPS])
{
    return order_under(root, order, 0);
}

int splitter_at(POINT p)
{
    for (int n = 0; n < nnodes; n++)
        if (nodes[n].group < 0 && PtInRect(&r_splitter[n], p))
            return n;
    return -1;
}

int split_around(int group, int vertical)
{
    int n = parent_of(leaf_of(group));
    while (n >= 0 && nodes[n].vertical != vertical)
        n = parent_of(n);
    return n;
}

// The last node moves into the freed one, so nodes[0..nnodes) stay in use.
static void free_node(int n)
{
    int last = --nnodes;
    if (n == last)
        return;
    nodes[n] = nodes[last];
    for (int k = 0; k < nnodes; k++)
        if (nodes[k].group < 0) {
            if (nodes[k].first == last)
                nodes[k].first = n;
            if (nodes[k].second == last)
                nodes[k].second = n;
        }
    if (root == last)
        root = n;
}

// An empty group goes, and its split with it: the other side takes the split's place.
static void remove_group(int group)
{
    int leaf = leaf_of(group), parent = parent_of(leaf);
    int other = nodes[parent].first == leaf ? nodes[parent].second : nodes[parent].first;
    nodes[parent] = nodes[other];
    free_node(leaf > other ? leaf : other);
    free_node(leaf > other ? other : leaf);
    int last = --ngroups;
    if (group != last) {
        groups[group] = groups[last];
        nodes[leaf_of(last)].group = group;
    }
}

// ---- Layout string ---------------------------------------------------------

// Layout string: a node, which is a split <H|V><d.dd>(<node>|<node>), H side by side and V
// stacked, d.dd the first node's share (0.10-0.90); or a group, page titles separated by commas,
// the active one followed by '*'. Example: V0.67(H0.67(Functions*|Callers*,Callees)|Source*,Log).
// Every page appears exactly once. It is stored in the registry (settings.c) under its own value,
// written on exit.

static void format_node(Buf *out, int n)
{
    const Node *nd = &nodes[n];
    if (nd->group < 0) {
        int hund = (int)(nd->frac * 100 + 0.5f);
        buf_printf(out, "%c%d.%02d(", nd->vertical ? 'V' : 'H', hund / 100, hund % 100);
        format_node(out, nd->first);
        buf_putc(out, L'|');
        format_node(out, nd->second);
        buf_putc(out, L')');
        return;
    }
    const Group *g = &groups[nd->group];
    for (int j = 0; j < g->n; j++) {
        if (j)
            buf_putc(out, L',');
        buf_put(out, pages[g->page[j]].title);
        if (j == g->active)
            buf_putc(out, L'*');
    }
}

Err layout_format(Buf *out)
{
    buf_clear(out);
    format_node(out, root);
    return buf_err(out);
}

typedef struct {
    Str s;
    int at;
    Group groups[MAX_GROUPS];
    Node nodes[MAX_NODES];
    int ngroups, nnodes, seen[NPAGES];
} Parse;

static bool digit(wchar_t c)
{
    return c >= L'0' && c <= L'9';
}

// The node at p->at, added to p; -1 when the string is not one.
static int parse_node(Parse *p)
{
    Str s = p->s;
    int i = p->at;
    if (p->nnodes == MAX_NODES)
        return -1;
    if (i + 6 <= s.len && (s.chars[i] == L'H' || s.chars[i] == L'V') && digit(s.chars[i + 1]) &&
        s.chars[i + 2] == L'.' && digit(s.chars[i + 3]) && digit(s.chars[i + 4]) && s.chars[i + 5] == L'(') {
        int hund = (s.chars[i + 1] - L'0') * 100 + (s.chars[i + 3] - L'0') * 10 + (s.chars[i + 4] - L'0');
        if (hund < 10 || hund > 90)
            return -1;
        int n = p->nnodes++;
        p->at = i + 6;
        int first = parse_node(p);
        if (first < 0 || p->at >= s.len || s.chars[p->at] != L'|')
            return -1;
        p->at++;
        int second = parse_node(p);
        if (second < 0 || p->at >= s.len || s.chars[p->at] != L')')
            return -1;
        p->at++;
        p->nodes[n] = (Node){ -1, s.chars[i] == L'V', hund / 100.0f, first, second };
        return n;
    }
    if (p->ngroups == MAX_GROUPS)
        return -1;
    Group *g = &p->groups[p->ngroups];
    *g = (Group){ { 0 }, 0, -1 };
    for (;;) {
        int start = i;
        while (i < s.len && s.chars[i] != L',' && s.chars[i] != L'|' && s.chars[i] != L'*' && s.chars[i] != L'(' &&
               s.chars[i] != L')')
            i++;
        Str name = str_sub(s, start, i - start);
        int page = 0;
        while (page < NPAGES && !str_eq(pages[page].title, name))
            page++;
        if (page == NPAGES || p->seen[page]++)
            return -1;
        if (i < s.len && s.chars[i] == L'*') {
            if (g->active >= 0)
                return -1;
            g->active = g->n;
            i++;
        }
        g->page[g->n++] = page;
        if (i < s.len && s.chars[i] == L',') {
            i++;
            continue;
        }
        break;
    }
    if (g->active < 0)
        return -1;
    p->at = i;
    int n = p->nnodes++;
    p->nodes[n] = (Node){ .group = p->ngroups++ };
    return n;
}

Err layout_parse(Str s)
{
    Parse p = { .s = s };
    if (parse_node(&p) != 0 || p.at != s.len)
        return ERR_FORMAT;
    for (int page = 0; page < NPAGES; page++)
        if (!p.seen[page])
            return ERR_FORMAT;
    mem_copy(groups, p.groups, sizeof groups);
    mem_copy(nodes, p.nodes, sizeof nodes);
    ngroups = p.ngroups;
    nnodes = p.nnodes;
    root = 0;
    return OK;
}

// A layout as code: TABS a group of pages, the first in front; BESIDE and STACKED two nodes,
// the first taking frac of the length.
typedef struct Dock {
    int vertical;
    float frac;
    const struct Dock *first, *second;
    int page[NPAGES], n;
} Dock;
#define TABS(...) (&(const Dock){ .page = { __VA_ARGS__ }, .n = sizeof((int[]){ __VA_ARGS__ }) / sizeof(int) })
#define BESIDE(f, a, b) (&(const Dock){ .frac = (f), .first = (a), .second = (b) })
#define STACKED(f, a, b) (&(const Dock){ .vertical = 1, .frac = (f), .first = (a), .second = (b) })

// wx's: Functions beside the details, over Source and Log.
static const Dock *const default_layout =
    STACKED(0.67f, BESIDE(0.67f, TABS(PAGE_FUNCTIONS), TABS(PAGE_CALLERS, PAGE_CALLEES, PAGE_SAMPLES, PAGE_CALLSTACKS, PAGE_FILTERS)),
            TABS(PAGE_SOURCE, PAGE_LOG));

static int build(const Dock *d)
{
    int n = nnodes++;
    if (!d->first) {
        Group *g = &groups[ngroups];
        *g = (Group){ .n = d->n };
        for (int j = 0; j < d->n; j++)
            g->page[j] = d->page[j];
        nodes[n] = (Node){ .group = ngroups++ };
        return n;
    }
    int first = build(d->first), second = build(d->second);
    nodes[n] = (Node){ -1, d->vertical, d->frac, first, second };
    return n;
}

void layout_reset(void)
{
    ngroups = nnodes = 0;
    root = build(default_layout);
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

// REORDER: insert before tab pos of group slot; r is the insertion marker. SPLIT: a new group
// at that edge of group slot.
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
        int w = g.right - g.left, h = g.bottom - g.top;
        d.r = g;
        d.slot = i;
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
            // The middle: into the group, unless it is the one the tab comes from.
            d.r = g;
            if (i != src)
                d.kind = DROP_INTO;
            return d;
        }
        // An edge: a new group there, if there is room for one and the tab leaves one behind.
        if (ngroups < MAX_GROUPS && (i != src || groups[src].n > 1))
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
        // The target's leaf becomes a split of it and the new group.
        int leaf = leaf_of(d.slot), fresh = ngroups++;
        int kept = nnodes++, added = nnodes++;
        bool before = d.edge == EDGE_LEFT || d.edge == EDGE_TOP;
        groups[fresh] = (Group){ { page }, 1, 0 };
        nodes[kept] = nodes[leaf];
        nodes[added] = (Node){ .group = fresh };
        nodes[leaf] = (Node){ -1, d.edge == EDGE_TOP || d.edge == EDGE_BOTTOM, 0.5f, before ? added : kept,
                              before ? kept : added };
    }
    if (groups[src].n == 0)
        remove_group(src);
    sync_tabs();
    layout();
}

// Hold a tab, drag past the threshold, show where it would land, then drop it there or cancel.
void drag_tab(const TabPress *p)
{
    TabPress press = *p;
    if (press.slot < 0 || press.slot >= ngroups || press.idx < 0 || press.idx >= groups[press.slot].n)
        return;   // the tabs changed since the press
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
}

// Move a split's splitter with the mouse until the button comes up.
void drag_splitter(int split)
{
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
        Node *nd = &nodes[split];
        RECT r = r_node[split];
        float len = nd->vertical ? r.bottom - r.top : r.right - r.left;
        float at = nd->vertical ? p.y - r.top : p.x - r.left;
        nd->frac = at / len < 0.1f ? 0.1f : at / len > 0.9f ? 0.9f : at / len;
        SetCursor(LoadCursorW(NULL, nd->vertical ? IDC_SIZENS : IDC_SIZEWE));
        layout();
    }
    if (GetCapture() == g_main)
        ReleaseCapture();
}
