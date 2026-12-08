// The docking tree, its Clay layout, layout strings, and the drags.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#include "clay.h"
#pragma GCC diagnostic pop
#include "dock.h"
#include "theme.h"
#include "autopilot.h"
#include "ui.h"

enum { MAX_NODES = 2 * DOCK_MAX_GROUPS - 1, MAX_DOCKS = 2 };

typedef struct {
    int page[DOCK_MAX_PAGES];
    int n, active;
} Group;

// A leaf shows a tab group; a split shows its two nodes side by side or stacked, with a splitter
// between, the first taking frac of the length (0.10-0.90).
typedef struct {
    int group;          // a leaf: groups[group]; -1 for a split
    int vertical;       // a split: stacked rather than side by side
    float frac;
    int first, second;  // a split: its nodes
} Node;

struct Dock {
    HWND host;
    int npages;
    const Page *pages COUNTED_BY(npages);
    const DockSpec *spec;
    void (*relayout)(void);
    Clay_Context *clay;            // its own, so a dock lays out whatever else is laid out
    HWND strips[DOCK_MAX_GROUPS];
    int hot[DOCK_MAX_GROUPS];      // the hot tab of each strip, for tab_proc; -1 for none
    // groups[0..ngroups) and nodes[0..nnodes) are in use; strips[i] shows groups[i].
    Group groups[DOCK_MAX_GROUPS];
    int ngroups;
    Node nodes[MAX_NODES];
    int nnodes, root;
    bool stale;                    // the strips do not show the groups yet
    // From the last placement; a leaf's r_node and r_splitter are empty.
    RECT area, r_node[MAX_NODES], r_splitter[MAX_NODES], r_group[DOCK_MAX_GROUPS], r_tabs[DOCK_MAX_GROUPS],
        r_page[DOCK_MAX_GROUPS];
};

static Dock docks[MAX_DOCKS];
static int ndocks;

static void clay_error(Clay_ErrorData e)
{
    out_printf("clay (dock): %.*s", (int)e.errorText.length, e.errorText.chars);
}

Err dock_create(HWND host, const Page *pages, int npages, const DockSpec *spec, void (*relayout)(void), Dock **out)
{
    if (ndocks == MAX_DOCKS || npages > DOCK_MAX_PAGES)
        return ERR_FULL;
    Dock *d = &docks[ndocks];
    *d = (Dock){ .host = host, .npages = npages, .pages = pages, .spec = spec, .relayout = relayout };
    // Without a current context the element count is the default for the next one.
    Clay_Context *was = Clay_GetCurrentContext();
    Clay_SetCurrentContext(NULL);
    Clay_SetMaxElementCount(64);
    uint32_t need = Clay_MinMemorySize();
    void *mem = VirtualAlloc(NULL, need, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    d->clay = mem ? Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(need, mem), (Clay_Dimensions){ 0, 0 },
                                    (Clay_ErrorHandler){ clay_error, NULL })
                  : NULL;
    Clay_SetCurrentContext(was);
    if (!d->clay)
        return ERR_WIN32;
    for (int i = 0; i < DOCK_MAX_GROUPS; i++) {
        d->hot[i] = -1;
        d->strips[i] = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 0, 0, host,
                                       (HMENU)(INT_PTR)(IDC_TABS + i), GetModuleHandleW(NULL), NULL);
        if (!d->strips[i] || !SetWindowSubclass(d->strips[i], tab_proc, 1, (DWORD_PTR)&d->hot[i]))
            return ERR_WIN32;
        BUF(name, 16);
        buf_printf(&name, "Tab group %d", i + 1);
        ui_acc_name(d->strips[i], buf_str(&name));
    }
    ndocks++;
    dock_reset(d);
    *out = d;
    return OK;
}

void dock_set_font(Dock *d, HFONT font)
{
    for (int i = 0; i < DOCK_MAX_GROUPS; i++)
        SendMessageW(d->strips[i], WM_SETFONT, (WPARAM)font, TRUE);
}

// ---- Placement -------------------------------------------------------------

static void sync_strips(Dock *d)
{
    for (int i = 0; i < DOCK_MAX_GROUPS; i++) {
        TabCtrl_DeleteAllItems(d->strips[i]);
        if (i >= d->ngroups)
            continue;
        for (int j = 0; j < d->groups[i].n; j++) {
            BUF(text, 64);
            buf_put(&text, d->pages[d->groups[i].page[j]].title);
            TCITEMW it = { .mask = TCIF_TEXT, .pszText = (wchar_t *)buf_cstr(&text) };
            TabCtrl_InsertItem(d->strips[i], j, &it);
        }
        TabCtrl_SetCurSel(d->strips[i], d->groups[i].active);
    }
    d->stale = false;
}

// A node and what is under it, sized by its split.
static void declare(const Dock *d, int n, Clay_Sizing sizing)
{
    const Node *nd = &d->nodes[n];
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
        declare(d, nd->first, first);
        CLAY({ .id = CLAY_IDI("splitter", n), .layout = { .sizing = bar } }) {}
        declare(d, nd->second, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) });
    }
}

// An element's box, in the host's client coordinates.
static RECT rect_of(Clay_ElementId id, RECT area)
{
    Clay_BoundingBox b = Clay_GetElementData(id).boundingBox;
    return (RECT){ area.left + (LONG)b.x, area.top + (LONG)b.y, area.left + (LONG)(b.x + b.width),
                   area.top + (LONG)(b.y + b.height) };
}

void dock_place(Dock *d, RECT area)
{
    d->area = area;
    if (d->stale)
        sync_strips(d);
    Clay_Context *was = Clay_GetCurrentContext();
    Clay_SetCurrentContext(d->clay);
    Clay_SetLayoutDimensions((Clay_Dimensions){ (float)(area.right - area.left), (float)(area.bottom - area.top) });
    Clay_BeginLayout();
    declare(d, d->root, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) });
    Clay_EndLayout();
    for (int n = 0; n < MAX_NODES; n++) {
        bool split = n < d->nnodes && d->nodes[n].group < 0;
        d->r_node[n] = split ? rect_of(CLAY_IDI("node", n), area) : (RECT){ 0, 0, 0, 0 };
        d->r_splitter[n] = split ? rect_of(CLAY_IDI("splitter", n), area) : (RECT){ 0, 0, 0, 0 };
    }
    for (int i = 0; i < DOCK_MAX_GROUPS; i++) {
        bool used = i < d->ngroups;
        d->r_group[i] = used ? rect_of(CLAY_IDI("group", i), area) : (RECT){ 0, 0, 0, 0 };
        d->r_tabs[i] = used ? rect_of(CLAY_IDI("tabs", i), area) : (RECT){ 0, 0, 0, 0 };
        d->r_page[i] = used ? rect_of(CLAY_IDI("page", i), area) : (RECT){ 0, 0, 0, 0 };
    }
    Clay_SetCurrentContext(was);
    HDWP dw = BeginDeferWindowPos(DOCK_MAX_GROUPS + d->npages);
    for (int i = 0; i < DOCK_MAX_GROUPS; i++) {
        RECT r = d->r_tabs[i];
        dw = i < d->ngroups ? DeferWindowPos(dw, d->strips[i], NULL, r.left, r.top, r.right - r.left, r.bottom - r.top,
                                             SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW)
                            : DeferWindowPos(dw, d->strips[i], NULL, 0, 0, 0, 0,
                                             SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_HIDEWINDOW);
    }
    for (int p = 0; p < d->npages; p++) {
        int slot = -1;
        for (int i = 0; i < d->ngroups; i++)
            if (d->groups[i].page[d->groups[i].active] == p)
                slot = i;
        RECT r = slot >= 0 ? d->r_page[slot] : (RECT){ 0, 0, 0, 0 };
        dw = DeferWindowPos(dw, d->pages[p].hwnd, NULL, r.left, r.top, r.right - r.left, r.bottom - r.top,
                            SWP_NOZORDER | SWP_NOACTIVATE | (slot >= 0 ? SWP_SHOWWINDOW : SWP_NOMOVE | SWP_NOSIZE | SWP_HIDEWINDOW));
    }
    EndDeferWindowPos(dw);
}

void dock_relayout(Dock *d)
{
    if (d->relayout)
        d->relayout();
    else
        dock_place(d, d->area);
}

void dock_show_page(Dock *d, int page, bool force)
{
    for (int i = 0; i < d->ngroups; i++)
        for (int j = 0; j < d->groups[i].n; j++) {
            if (d->groups[i].page[j] != page || d->groups[i].active == j)
                continue;
            HWND front = d->pages[d->groups[i].page[d->groups[i].active]].hwnd, focus = GetFocus();
            if (!force && focus && (focus == front || IsChild(front, focus)))
                return;
            d->groups[i].active = j;
            TabCtrl_SetCurSel(d->strips[i], j);
            dock_relayout(d);
            return;
        }
}

// ---- The tree --------------------------------------------------------------

static int leaf_of(const Dock *d, int group)
{
    for (int n = 0; n < d->nnodes; n++)
        if (d->nodes[n].group == group)
            return n;
    return -1;
}

static int parent_of(const Dock *d, int node)
{
    for (int n = 0; n < d->nnodes; n++)
        if (d->nodes[n].group < 0 && (d->nodes[n].first == node || d->nodes[n].second == node))
            return n;
    return -1;
}

static int order_under(const Dock *d, int n, int order[DOCK_MAX_GROUPS], int k)
{
    if (d->nodes[n].group >= 0) {
        order[k] = d->nodes[n].group;
        return k + 1;
    }
    return order_under(d, d->nodes[n].second, order, order_under(d, d->nodes[n].first, order, k));
}

static int splitter_at(const Dock *d, POINT p)
{
    for (int n = 0; n < d->nnodes; n++)
        if (d->nodes[n].group < 0 && PtInRect(&d->r_splitter[n], p))
            return n;
    return -1;
}

// The nearest split holding the group that splits that way, or -1.
static int split_around(const Dock *d, int group, int vertical)
{
    int n = parent_of(d, leaf_of(d, group));
    while (n >= 0 && d->nodes[n].vertical != vertical)
        n = parent_of(d, n);
    return n;
}

// The last node moves into the freed one, so nodes[0..nnodes) stay in use.
static void free_node(Dock *d, int n)
{
    int last = --d->nnodes;
    if (n == last)
        return;
    d->nodes[n] = d->nodes[last];
    for (int k = 0; k < d->nnodes; k++)
        if (d->nodes[k].group < 0) {
            if (d->nodes[k].first == last)
                d->nodes[k].first = n;
            if (d->nodes[k].second == last)
                d->nodes[k].second = n;
        }
    if (d->root == last)
        d->root = n;
}

// An empty group goes, and its split with it: the other side takes the split's place.
static void remove_group(Dock *d, int group)
{
    int leaf = leaf_of(d, group), parent = parent_of(d, leaf);
    int other = d->nodes[parent].first == leaf ? d->nodes[parent].second : d->nodes[parent].first;
    d->nodes[parent] = d->nodes[other];
    free_node(d, leaf > other ? leaf : other);
    free_node(d, leaf > other ? other : leaf);
    int last = --d->ngroups;
    if (group != last) {
        d->groups[group] = d->groups[last];
        d->nodes[leaf_of(d, last)].group = group;
    }
}

static int build(Dock *d, const DockSpec *s)
{
    int n = d->nnodes++;
    if (!s->first) {
        Group *g = &d->groups[d->ngroups];
        *g = (Group){ .n = s->n };
        for (int j = 0; j < s->n; j++)
            g->page[j] = s->page[j];
        d->nodes[n] = (Node){ .group = d->ngroups++ };
        return n;
    }
    int first = build(d, s->first), second = build(d, s->second);
    d->nodes[n] = (Node){ -1, s->vertical, s->frac, first, second };
    return n;
}

void dock_reset(Dock *d)
{
    d->ngroups = d->nnodes = 0;
    d->root = build(d, d->spec);
    d->stale = true;
}

// ---- Layout string ---------------------------------------------------------

static void format_node(const Dock *d, Buf *out, int n)
{
    const Node *nd = &d->nodes[n];
    if (nd->group < 0) {
        int hund = (int)(nd->frac * 100 + 0.5f);
        buf_printf(out, "%c%d.%02d(", nd->vertical ? 'V' : 'H', hund / 100, hund % 100);
        format_node(d, out, nd->first);
        buf_putc(out, L'|');
        format_node(d, out, nd->second);
        buf_putc(out, L')');
        return;
    }
    const Group *g = &d->groups[nd->group];
    for (int j = 0; j < g->n; j++) {
        if (j)
            buf_putc(out, L',');
        buf_put(out, d->pages[g->page[j]].title);
        if (j == g->active)
            buf_putc(out, L'*');
    }
}

Err dock_format(const Dock *d, Buf *out)
{
    buf_clear(out);
    format_node(d, out, d->root);
    return buf_err(out);
}

typedef struct {
    const Dock *d;
    Str s;
    int at;
    Group groups[DOCK_MAX_GROUPS];
    Node nodes[MAX_NODES];
    int ngroups, nnodes, seen[DOCK_MAX_PAGES];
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
    if (p->ngroups == DOCK_MAX_GROUPS)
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
        while (page < p->d->npages && !str_eq(p->d->pages[page].title, name))
            page++;
        if (page == p->d->npages || p->seen[page]++)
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

Err dock_parse(Dock *d, Str s)
{
    Parse p = { .d = d, .s = s };
    if (parse_node(&p) != 0 || p.at != s.len)
        return ERR_FORMAT;
    for (int page = 0; page < d->npages; page++)
        if (!p.seen[page])
            return ERR_FORMAT;
    mem_copy(d->groups, p.groups, sizeof d->groups);
    mem_copy(d->nodes, p.nodes, sizeof d->nodes);
    d->ngroups = p.ngroups;
    d->nnodes = p.nnodes;
    d->root = 0;
    d->stale = true;
    return OK;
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

static Drop drop_at(const Dock *d, POINT p, int src)
{
    Drop drop = { DROP_NONE, 0, 0, 0, { 0, 0, 0, 0 } };
    for (int i = 0; i < d->ngroups; i++) {
        RECT t = d->r_tabs[i];
        if (!PtInRect(&t, p))
            continue;
        int pos = d->groups[i].n, x = 0;
        for (int j = 0; j < d->groups[i].n; j++) {
            RECT ir;
            if (!TabCtrl_GetItemRect(d->strips[i], j, &ir))
                return drop;
            x = ir.right;
            if (p.x - t.left < (ir.left + ir.right) / 2) {
                pos = j;
                x = ir.left;
                break;
            }
        }
        int left = t.left + x - S(1);
        drop.kind = DROP_REORDER;
        drop.slot = i;
        drop.pos = pos;
        drop.r = (RECT){ left < t.left ? t.left : left, t.top, 0, t.bottom };
        drop.r.right = drop.r.left + S(2);
        return drop;
    }
    for (int i = 0; i < d->ngroups; i++) {
        RECT g = d->r_group[i];
        if (!PtInRect(&g, p))
            continue;
        int w = g.right - g.left, h = g.bottom - g.top;
        drop.r = g;
        drop.slot = i;
        if (p.x < g.left + w / 4) {
            drop.edge = EDGE_LEFT;
            drop.r.right = g.left + w / 2;
        } else if (p.x >= g.right - w / 4) {
            drop.edge = EDGE_RIGHT;
            drop.r.left = g.left + w / 2;
        } else if (p.y < g.top + h / 4) {
            drop.edge = EDGE_TOP;
            drop.r.bottom = g.top + h / 2;
        } else if (p.y >= g.bottom - h / 4) {
            drop.edge = EDGE_BOTTOM;
            drop.r.top = g.top + h / 2;
        } else {
            // The middle: into the group, unless it is the one the tab comes from.
            drop.r = g;
            if (i != src)
                drop.kind = DROP_INTO;
            return drop;
        }
        // An edge: a new group there, if there is room for one and the tab leaves one behind.
        if (d->ngroups < DOCK_MAX_GROUPS && (i != src || d->groups[src].n > 1))
            drop.kind = DROP_SPLIT;
        return drop;
    }
    return drop;
}

static void apply_drop(Dock *d, int src, int idx, Drop drop)
{
    if (drop.kind == DROP_REORDER && drop.slot == src && (drop.pos == idx || drop.pos == idx + 1))
        return;
    Group *g = &d->groups[src];
    int page = g->page[idx];
    mem_move(&g->page[idx], &g->page[idx + 1], (size_t)(g->n - idx - 1) * sizeof g->page[0]);
    g->n--;
    if (g->active > idx || g->active == g->n)
        g->active--;
    if (g->active < 0)
        g->active = 0;

    if (drop.kind == DROP_INTO || drop.kind == DROP_REORDER) {
        Group *t = &d->groups[drop.slot];
        int pos = drop.kind == DROP_INTO ? t->n : drop.pos - (drop.slot == src && drop.pos > idx);
        mem_move(&t->page[pos + 1], &t->page[pos], (size_t)(t->n - pos) * sizeof t->page[0]);
        t->page[pos] = page;
        t->n++;
        t->active = pos;
    } else {
        // The target's leaf becomes a split of it and the new group.
        int leaf = leaf_of(d, drop.slot), fresh = d->ngroups++;
        int kept = d->nnodes++, added = d->nnodes++;
        bool before = drop.edge == EDGE_LEFT || drop.edge == EDGE_TOP;
        d->groups[fresh] = (Group){ { page }, 1, 0 };
        d->nodes[kept] = d->nodes[leaf];
        d->nodes[added] = (Node){ .group = fresh };
        d->nodes[leaf] = (Node){ -1, drop.edge == EDGE_TOP || drop.edge == EDGE_BOTTOM, 0.5f, before ? added : kept,
                                 before ? kept : added };
    }
    if (d->groups[src].n == 0)
        remove_group(d, src);
    d->stale = true;
    dock_relayout(d);
}

// Hold a tab, drag past the threshold, show where it would land, then drop it there or cancel.
static void drag_tab(Dock *d, int slot, int idx, POINT start)
{
    if (slot < 0 || slot >= d->ngroups || idx < 0 || idx >= d->groups[slot].n)
        return;   // the tabs changed since the press
    HWND focus = GetFocus();
    SetCapture(d->host);
    SetFocus(d->host);
    int dragging = 0;
    Drop drop = { DROP_NONE, 0, 0, 0, { 0, 0, 0, 0 } };
    const Want wants[] = {
        { d->host, WM_MOUSEMOVE, WM_MOUSEMOVE, 0 },
        { d->host, WM_LBUTTONUP, WM_LBUTTONUP, 0 },
        { d->host, WM_CAPTURECHANGED, WM_CAPTURECHANGED, 0 },
        { d->host, WM_KEYDOWN, WM_KEYDOWN, VK_ESCAPE },
    };
    for (;;) {
        Msg *m = ui_wait(WANTS(wants));
        if (!m)
            break;
        if (m->msg == WM_MOUSEMOVE) {
            POINT p = { GET_X_LPARAM(m->lp), GET_Y_LPARAM(m->lp) };
            if (!dragging && __builtin_abs(p.x - start.x) < GetSystemMetrics(SM_CXDRAG) &&
                __builtin_abs(p.y - start.y) < GetSystemMetrics(SM_CYDRAG))
                continue;
            dragging = 1;
            Drop nd = drop_at(d, p, slot);
            if (nd.kind != drop.kind || !EqualRect(&nd.r, &drop.r)) {
                if (nd.kind) {
                    RECT s = nd.r;
                    MapWindowPoints(d->host, NULL, (POINT *)&s, 2);
                    SetLayeredWindowAttributes(g_overlay, 0, nd.kind == DROP_REORDER ? 255 : 96, LWA_ALPHA);
                    SetWindowPos(g_overlay, HWND_TOP, s.left, s.top, s.right - s.left, s.bottom - s.top,
                                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
                } else {
                    ShowWindow(g_overlay, SW_HIDE);
                }
            }
            drop = nd;
            continue;
        }
        if (m->msg == WM_LBUTTONUP && dragging && drop.kind)
            apply_drop(d, slot, idx, drop);
        break;
    }
    ShowWindow(g_overlay, SW_HIDE);
    if (GetCapture() == d->host)
        ReleaseCapture();
    if (focus)
        SetFocus(focus);
}

// Move a split's splitter with the mouse until the button comes up.
static void drag_splitter(Dock *d, int split)
{
    SetCapture(d->host);
    const Want wants[] = {
        { d->host, WM_MOUSEMOVE, WM_MOUSEMOVE, 0 },
        { d->host, WM_LBUTTONUP, WM_LBUTTONUP, 0 },
        { d->host, WM_CAPTURECHANGED, WM_CAPTURECHANGED, 0 },
    };
    for (;;) {
        Msg *m = ui_wait(WANTS(wants));
        if (!m || m->msg != WM_MOUSEMOVE)
            break;
        POINT p = { GET_X_LPARAM(m->lp), GET_Y_LPARAM(m->lp) };
        Node *nd = &d->nodes[split];
        RECT r = d->r_node[split];
        float len = nd->vertical ? r.bottom - r.top : r.right - r.left;
        float at = nd->vertical ? p.y - r.top : p.x - r.left;
        nd->frac = at / len < 0.1f ? 0.1f : at / len > 0.9f ? 0.9f : at / len;
        SetCursor(LoadCursorW(NULL, nd->vertical ? IDC_SIZENS : IDC_SIZEWE));
        dock_relayout(d);
    }
    if (GetCapture() == d->host)
        ReleaseCapture();
}

Err dock_fiber(void *arg)
{
    Dock *d = arg;
    const Want wants[] = {
        { d->host, WM_APP_TABPRESS, WM_APP_TABPRESS, 0 },
        { d->host, WM_LBUTTONDOWN, WM_LBUTTONDOWN, 0 },
    };
    for (;;) {
        Msg *m = ui_wait(WANTS(wants));
        if (!m)
            return OK;
        POINT p = { GET_X_LPARAM(m->lp), GET_Y_LPARAM(m->lp) };
        if (m->msg == WM_APP_TABPRESS) {
            if (g_synthetic || (GetKeyState(VK_LBUTTON) & 0x8000))
                drag_tab(d, LOWORD(m->wp), HIWORD(m->wp), p);   // m is not used after this
        } else {
            int split = splitter_at(d, p);
            if (split >= 0)
                drag_splitter(d, split);
        }
    }
}

int dock_common(Dock *d, Msg *m)
{
    switch (m->msg) {
    case WM_SIZE:
        if (m->hwnd != d->host || d->relayout)
            return 0;
        RECT rc;
        GetClientRect(d->host, &rc);
        dock_place(d, rc);
        return 1;
    case WM_SETCURSOR: {
        if ((HWND)m->wp != d->host || LOWORD(m->lp) != HTCLIENT)
            return 0;
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(d->host, &p);
        int split = splitter_at(d, p);
        if (split < 0)
            return 0;
        SetCursor(LoadCursorW(NULL, d->nodes[split].vertical ? IDC_SIZENS : IDC_SIZEWE));
        ui_reply(m, TRUE);
        return 1;
    }
    case WM_NOTIFY: {
        NMHDR *nh = (NMHDR *)m->lp;
        if (m->hwnd != d->host || nh->code != TCN_SELCHANGE)
            return 0;
        for (int i = 0; i < d->ngroups; i++)
            if (nh->hwndFrom == d->strips[i]) {
                d->groups[i].active = TabCtrl_GetCurSel(d->strips[i]);
                dock_relayout(d);
                return 1;
            }
        return 0;
    }
    case WM_PARENTNOTIFY: {
        // The tab control has not seen the press yet; the drag starts after it has.
        if (m->hwnd != d->host || LOWORD(m->wp) != WM_LBUTTONDOWN)
            return 0;
        POINT p = { GET_X_LPARAM(m->lp), GET_Y_LPARAM(m->lp) };
        for (int i = 0; i < d->ngroups; i++)
            if (PtInRect(&d->r_tabs[i], p)) {
                TCHITTESTINFO ht = { { p.x - d->r_tabs[i].left, p.y - d->r_tabs[i].top }, 0 };
                int idx = TabCtrl_HitTest(d->strips[i], &ht);
                if (idx >= 0)
                    PostMessageW(d->host, WM_APP_TABPRESS, MAKEWPARAM(i, idx), m->lp);
            }
        return 1;
    }
    }
    return 0;
}

bool dock_key(Dock *d, int vk, bool back)
{
    if (d->ngroups < 2 || GetCapture())
        return false;
    int order[DOCK_MAX_GROUPS], n = order_under(d, d->root, order, 0), cur = -1;
    HWND focus = GetFocus();
    for (int k = 0; k < n; k++) {
        int i = order[k];
        HWND pg = d->pages[d->groups[i].page[d->groups[i].active]].hwnd;
        if (focus == d->strips[i] || focus == pg || IsChild(pg, focus))
            cur = k;
    }
    if (vk == VK_F6) {
        int next = order[cur < 0 ? (back ? n - 1 : 0) : (cur + (back ? n - 1 : 1)) % n];
        SetFocus(d->pages[d->groups[next].page[d->groups[next].active]].hwnd);
        return true;
    }
    if (cur < 0 && focus && focus != d->host && !IsChild(d->host, focus))
        return false;
    int split = split_around(d, order[cur < 0 ? 0 : cur], vk == VK_UP || vk == VK_DOWN);
    if (split < 0)
        return false;
    float f = d->nodes[split].frac + (vk == VK_LEFT || vk == VK_UP ? -0.05f : 0.05f);
    d->nodes[split].frac = f < 0.1f ? 0.1f : f > 0.9f ? 0.9f : f;
    dock_relayout(d);
    return true;
}

// ---- For the tests ---------------------------------------------------------

int dock_groups(const Dock *d)
{
    return d->ngroups;
}

int dock_front(const Dock *d, int group)
{
    return d->groups[group].page[d->groups[group].active];
}

HWND dock_strip(const Dock *d, int group)
{
    return d->strips[group];
}

RECT dock_strip_rect(const Dock *d, int group)
{
    return d->r_tabs[group];
}

RECT dock_group_rect(const Dock *d, int group)
{
    return d->r_group[group];
}

RECT dock_area(const Dock *d)
{
    return d->area;
}

RECT dock_splitter_rect(const Dock *d)
{
    return d->r_splitter[d->root];
}

float dock_frac(const Dock *d)
{
    return d->nodes[d->root].frac;
}
