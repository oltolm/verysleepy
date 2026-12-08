// The docking trees, their Clay layout, the layout string, and the drags.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#include "clay.h"
#pragma GCC diagnostic pop
#include "dock.h"
#include "theme.h"
#include "ui.h"

enum { MAX_NODES = 2 * DOCK_MAX_GROUPS - 1 };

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

// groups[0..ngroups) and nodes[0..nnodes) are in use; root -1: empty.
typedef struct {
    Group groups[DOCK_MAX_GROUPS];
    int ngroups;
    Node nodes[MAX_NODES];
    int nnodes, root;
} Tree;

struct Dock {
    HWND host;
    int npages;
    const Page *pages COUNTED_BY(npages);   // every dock's
    const DockSpec *spec;
    void (*relayout)(void);        // the outermost's
    Dock *top, *next;              // the outermost dock, and the next of top's, in the order made
    int page;                      // the page whose window is the host; -1 for the outermost
    Clay_Context *clay;            // its own, so a dock lays out whatever else is laid out
    HWND strips[DOCK_MAX_GROUPS];
    int hot[DOCK_MAX_GROUPS];      // the hot tab of each strip, for tab_proc; -1 for none
    Tree t;                        // shown: strips[i] has t.groups[i]
    Tree parsed;                   // dock_parse's, until the whole string is good
    bool stale;                    // the strips do not show the groups yet
    // From the last placement; a leaf's r_node and r_splitter are empty.
    RECT area, r_node[MAX_NODES], r_splitter[MAX_NODES], r_group[DOCK_MAX_GROUPS], r_tabs[DOCK_MAX_GROUPS],
        r_page[DOCK_MAX_GROUPS];
};

static void clay_error(Clay_ErrorData e)
{
    out_printf("clay (dock): %.*s", (int)e.errorText.length, e.errorText.chars);
}

// ---- The tree --------------------------------------------------------------

static int leaf_of(const Tree *t, int group)
{
    for (int n = 0; n < t->nnodes; n++)
        if (t->nodes[n].group == group)
            return n;
    return -1;
}

static int parent_of(const Tree *t, int node)
{
    for (int n = 0; n < t->nnodes; n++)
        if (t->nodes[n].group < 0 && (t->nodes[n].first == node || t->nodes[n].second == node))
            return n;
    return -1;
}

static int order_under(const Tree *t, int n, int order[DOCK_MAX_GROUPS], int k)
{
    if (t->nodes[n].group >= 0) {
        order[k] = t->nodes[n].group;
        return k + 1;
    }
    return order_under(t, t->nodes[n].second, order, order_under(t, t->nodes[n].first, order, k));
}

// The nearest split holding the group that splits that way, or -1.
static int split_around(const Tree *t, int group, int vertical)
{
    int n = parent_of(t, leaf_of(t, group));
    while (n >= 0 && t->nodes[n].vertical != vertical)
        n = parent_of(t, n);
    return n;
}

// The last node moves into the freed one, so nodes[0..nnodes) stay in use.
static void free_node(Tree *t, int n)
{
    int last = --t->nnodes;
    if (n == last)
        return;
    t->nodes[n] = t->nodes[last];
    for (int k = 0; k < t->nnodes; k++)
        if (t->nodes[k].group < 0) {
            if (t->nodes[k].first == last)
                t->nodes[k].first = n;
            if (t->nodes[k].second == last)
                t->nodes[k].second = n;
        }
    if (t->root == last)
        t->root = n;
}

// An empty group goes, and its split with it: the other side takes the split's place. The last
// group leaves the tree empty.
static void remove_group(Tree *t, int group)
{
    int leaf = leaf_of(t, group), parent = parent_of(t, leaf);
    if (parent < 0) {
        *t = (Tree){ .root = -1 };
        return;
    }
    int other = t->nodes[parent].first == leaf ? t->nodes[parent].second : t->nodes[parent].first;
    t->nodes[parent] = t->nodes[other];
    free_node(t, leaf > other ? leaf : other);
    free_node(t, leaf > other ? other : leaf);
    int last = --t->ngroups;
    if (group != last) {
        t->groups[group] = t->groups[last];
        t->nodes[leaf_of(t, last)].group = group;
    }
}

static int build(Tree *t, const DockSpec *s)
{
    int n = t->nnodes++;
    if (!s->first) {
        Group *g = &t->groups[t->ngroups];
        *g = (Group){ .n = s->n };
        for (int j = 0; j < s->n; j++)
            g->page[j] = s->page[j];
        t->nodes[n] = (Node){ .group = t->ngroups++ };
        return n;
    }
    int first = build(t, s->first), second = build(t, s->second);
    t->nodes[n] = (Node){ -1, s->vertical, s->frac, first, second };
    return n;
}

// The dock showing page, or NULL.
static Dock *holder(Dock *top, int page)
{
    for (Dock *d = top; d; d = d->next)
        for (int i = 0; i < d->t.ngroups; i++)
            for (int j = 0; j < d->t.groups[i].n; j++)
                if (d->t.groups[i].page[j] == page)
                    return d;
    return NULL;
}

// The dock whose host is page's window, or NULL.
static Dock *held_in(Dock *top, int page)
{
    for (Dock *d = top->next; d; d = d->next)
        if (d->page == page)
            return d;
    return NULL;
}

void dock_reset(Dock *d)
{
    for (Dock *k = d->top; k; k = k->next) {
        k->t = (Tree){ .root = -1 };
        k->t.root = build(&k->t, k->spec);
        k->stale = true;
    }
}

// ---- Creation --------------------------------------------------------------

static Err make(HWND host, const Page *pages, int npages, const DockSpec *spec, Dock **out)
{
    if (npages > DOCK_MAX_PAGES)
        return ERR_FULL;
    // The dock and its Clay context's memory in one allocation. Without a current context, the
    // element count set is the default for the next context.
    Clay_Context *was = Clay_GetCurrentContext();
    Clay_SetCurrentContext(NULL);
    Clay_SetMaxElementCount(64);
    uint32_t need = Clay_MinMemorySize();
    size_t head = (sizeof(Dock) + 63) & ~(size_t)63;
    char *mem = VirtualAlloc(NULL, head + need, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    Dock *d = (Dock *)mem;
    if (mem) {
        *d = (Dock){ .host = host, .npages = npages, .pages = pages, .spec = spec, .page = -1 };
        d->clay = Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(need, mem + head), (Clay_Dimensions){ 0, 0 },
                                  (Clay_ErrorHandler){ clay_error, NULL });
    }
    Clay_SetCurrentContext(was);
    if (!mem || !d->clay)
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
    d->t = (Tree){ .root = -1 };
    d->t.root = build(&d->t, spec);
    d->stale = true;
    *out = d;
    return OK;
}

Err dock_create(HWND host, const Page *pages, int npages, const DockSpec *spec, void (*relayout)(void), Dock **out)
{
    Err e = make(host, pages, npages, spec, out);
    if (e != OK)
        return e;
    (*out)->top = *out;
    (*out)->relayout = relayout;
    return OK;
}

Err dock_nest(Dock *outer, int page, const DockSpec *spec, Dock **out)
{
    Dock *top = outer->top;
    Err e = make(top->pages[page].hwnd, top->pages, top->npages, spec, out);
    if (e != OK)
        return e;
    Dock *d = *out, *last = top;
    while (last->next)
        last = last->next;
    last->next = d;
    d->top = top;
    d->page = page;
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
        if (i >= d->t.ngroups)
            continue;
        for (int j = 0; j < d->t.groups[i].n; j++) {
            BUF(text, 64);
            buf_put(&text, d->pages[d->t.groups[i].page[j]].title);
            TCITEMW it = { .mask = TCIF_TEXT, .pszText = (wchar_t *)buf_cstr(&text) };
            TabCtrl_InsertItem(d->strips[i], j, &it);
        }
        TabCtrl_SetCurSel(d->strips[i], d->t.groups[i].active);
    }
    d->stale = false;
}

// A node and what is under it, sized by its split.
static void declare(const Tree *t, int n, Clay_Sizing sizing)
{
    const Node *nd = &t->nodes[n];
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
        declare(t, nd->first, first);
        CLAY({ .id = CLAY_IDI("splitter", n), .layout = { .sizing = bar } }) {}
        declare(t, nd->second, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) });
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
    const Tree *t = &d->t;
    d->area = area;
    if (d->stale)
        sync_strips(d);
    Clay_Context *was = Clay_GetCurrentContext();
    Clay_SetCurrentContext(d->clay);
    Clay_SetLayoutDimensions((Clay_Dimensions){ (float)(area.right - area.left), (float)(area.bottom - area.top) });
    Clay_BeginLayout();
    if (t->root >= 0)
        declare(t, t->root, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) });
    Clay_EndLayout();
    for (int n = 0; n < MAX_NODES; n++) {
        bool split = n < t->nnodes && t->nodes[n].group < 0;
        d->r_node[n] = split ? rect_of(CLAY_IDI("node", n), area) : (RECT){ 0, 0, 0, 0 };
        d->r_splitter[n] = split ? rect_of(CLAY_IDI("splitter", n), area) : (RECT){ 0, 0, 0, 0 };
    }
    for (int i = 0; i < DOCK_MAX_GROUPS; i++) {
        bool used = i < t->ngroups;
        d->r_group[i] = used ? rect_of(CLAY_IDI("group", i), area) : (RECT){ 0, 0, 0, 0 };
        d->r_tabs[i] = used ? rect_of(CLAY_IDI("tabs", i), area) : (RECT){ 0, 0, 0, 0 };
        d->r_page[i] = used ? rect_of(CLAY_IDI("page", i), area) : (RECT){ 0, 0, 0, 0 };
    }
    Clay_SetCurrentContext(was);
    // A page that came from another dock moves to this host first.
    for (int i = 0; i < t->ngroups; i++)
        for (int j = 0; j < t->groups[i].n; j++) {
            HWND h = d->pages[t->groups[i].page[j]].hwnd;
            if (GetParent(h) != d->host)
                SetParent(h, d->host);
        }
    HDWP dw = BeginDeferWindowPos(DOCK_MAX_GROUPS + d->npages);
    for (int i = 0; i < DOCK_MAX_GROUPS; i++) {
        RECT r = d->r_tabs[i];
        dw = i < t->ngroups ? DeferWindowPos(dw, d->strips[i], NULL, r.left, r.top, r.right - r.left, r.bottom - r.top,
                                             SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW)
                            : DeferWindowPos(dw, d->strips[i], NULL, 0, 0, 0, 0,
                                             SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_HIDEWINDOW);
    }
    for (int i = 0; i < t->ngroups; i++)
        for (int j = 0; j < t->groups[i].n; j++) {
            RECT r = d->r_page[i];
            bool front = j == t->groups[i].active;
            dw = DeferWindowPos(dw, d->pages[t->groups[i].page[j]].hwnd, NULL, r.left, r.top, r.right - r.left,
                                r.bottom - r.top,
                                SWP_NOZORDER | SWP_NOACTIVATE | (front ? SWP_SHOWWINDOW : SWP_NOMOVE | SWP_NOSIZE | SWP_HIDEWINDOW));
        }
    EndDeferWindowPos(dw);
}

void dock_relayout(Dock *d)
{
    d->top->relayout();
    for (Dock *k = d->top->next; k; k = k->next) {
        RECT rc;
        GetClientRect(k->host, &rc);
        dock_place(k, rc);
    }
}

void dock_show_page(Dock *d, int page, bool force)
{
    Dock *k = holder(d->top, page);
    if (!k)
        return;
    if (k->page >= 0)
        dock_show_page(d, k->page, force);   // the page holding its dock first
    Tree *t = &k->t;
    for (int i = 0; i < t->ngroups; i++)
        for (int j = 0; j < t->groups[i].n; j++) {
            if (t->groups[i].page[j] != page || t->groups[i].active == j)
                continue;
            HWND front = k->pages[t->groups[i].page[t->groups[i].active]].hwnd, focus = GetFocus();
            if (!force && focus && (focus == front || IsChild(front, focus)))
                return;
            t->groups[i].active = j;
            TabCtrl_SetCurSel(k->strips[i], j);
            dock_relayout(d);
            return;
        }
}

// ---- Layout string ---------------------------------------------------------

static void format_node(const Dock *d, Buf *out, int n)
{
    const Node *nd = &d->t.nodes[n];
    if (nd->group < 0) {
        int hund = (int)(nd->frac * 100 + 0.5f);
        buf_printf(out, "%c%d.%02d(", nd->vertical ? 'V' : 'H', hund / 100, hund % 100);
        format_node(d, out, nd->first);
        buf_putc(out, L'|');
        format_node(d, out, nd->second);
        buf_putc(out, L')');
        return;
    }
    const Group *g = &d->t.groups[nd->group];
    for (int j = 0; j < g->n; j++) {
        if (j)
            buf_putc(out, L',');
        buf_put(out, d->pages[g->page[j]].title);
        if (j == g->active)
            buf_putc(out, L'*');
        const Dock *in = held_in(d->top, g->page[j]);
        if (in) {
            buf_putc(out, L'[');
            if (in->t.root >= 0)
                format_node(in, out, in->t.root);
            buf_putc(out, L']');
        }
    }
}

Err dock_format(const Dock *d, Buf *out)
{
    buf_clear(out);
    format_node(d->top, out, d->top->t.root);
    return buf_err(out);
}

// Every page once, so a dock's arrangement can only be reached through the page holding it.
typedef struct {
    Str s;
    int at;
    int seen[DOCK_MAX_PAGES];
    bool given[DOCK_MAX_PAGES];   // the dock held in that page has its arrangement
} Parse;

static bool digit(wchar_t c)
{
    return c >= L'0' && c <= L'9';
}

// The node at p->at, added to d->parsed; -1 when the string is not one.
static int parse_node(Parse *p, Dock *d)
{
    Str s = p->s;
    Tree *t = &d->parsed;
    int i = p->at;
    if (t->nnodes == MAX_NODES)
        return -1;
    if (i + 6 <= s.len && (s.chars[i] == L'H' || s.chars[i] == L'V') && digit(s.chars[i + 1]) &&
        s.chars[i + 2] == L'.' && digit(s.chars[i + 3]) && digit(s.chars[i + 4]) && s.chars[i + 5] == L'(') {
        int hund = (s.chars[i + 1] - L'0') * 100 + (s.chars[i + 3] - L'0') * 10 + (s.chars[i + 4] - L'0');
        if (hund < 10 || hund > 90)
            return -1;
        int n = t->nnodes++;
        p->at = i + 6;
        int first = parse_node(p, d);
        if (first < 0 || p->at >= s.len || s.chars[p->at] != L'|')
            return -1;
        p->at++;
        int second = parse_node(p, d);
        if (second < 0 || p->at >= s.len || s.chars[p->at] != L')')
            return -1;
        p->at++;
        t->nodes[n] = (Node){ -1, s.chars[i] == L'V', hund / 100.0f, first, second };
        return n;
    }
    if (t->ngroups == DOCK_MAX_GROUPS)
        return -1;
    Group *g = &t->groups[t->ngroups];
    *g = (Group){ { 0 }, 0, -1 };
    for (;;) {
        int start = i;
        while (i < s.len && s.chars[i] != L',' && s.chars[i] != L'|' && s.chars[i] != L'*' && s.chars[i] != L'(' &&
               s.chars[i] != L')' && s.chars[i] != L'[' && s.chars[i] != L']')
            i++;
        Str name = str_sub(s, start, i - start);
        int page = 0;
        while (page < d->npages && !str_eq(d->pages[page].title, name))
            page++;
        if (page == d->npages || p->seen[page]++)
            return -1;
        if (i < s.len && s.chars[i] == L'*') {
            if (g->active >= 0)
                return -1;
            g->active = g->n;
            i++;
        }
        g->page[g->n++] = page;
        Dock *in = held_in(d->top, page);   // never d: its page would be seen twice
        if (in) {
            if (i >= s.len || s.chars[i] != L'[')
                return -1;
            p->at = i + 1;
            if (p->at < s.len && s.chars[p->at] != L']' && parse_node(p, in) != 0)
                return -1;
            if (p->at >= s.len || s.chars[p->at] != L']')
                return -1;
            i = p->at + 1;
            p->given[page] = true;
        }
        if (i < s.len && s.chars[i] == L',') {
            i++;
            continue;
        }
        break;
    }
    if (g->active < 0)
        return -1;
    p->at = i;
    int n = t->nnodes++;
    t->nodes[n] = (Node){ .group = t->ngroups++ };
    return n;
}

Err dock_parse(Dock *d, Str s)
{
    Dock *top = d->top;
    Parse p = { .s = s };
    for (Dock *k = top; k; k = k->next)
        k->parsed = (Tree){ .root = -1 };
    if (parse_node(&p, top) != 0 || p.at != s.len)
        return ERR_FORMAT;
    for (int page = 0; page < top->npages; page++)
        if (!p.seen[page])
            return ERR_FORMAT;
    for (Dock *k = top->next; k; k = k->next)
        if (!p.given[k->page])
            return ERR_FORMAT;
    for (Dock *k = top; k; k = k->next) {
        k->t = k->parsed;
        k->t.root = k->t.nnodes ? 0 : -1;
        k->stale = true;
    }
    return OK;
}

// ---- Docking ---------------------------------------------------------------

enum { DROP_NONE, DROP_INTO, DROP_SPLIT, DROP_REORDER, DROP_FIRST };
enum { EDGE_LEFT, EDGE_RIGHT, EDGE_TOP, EDGE_BOTTOM };

// REORDER: insert before tab pos of group slot; r is the insertion marker. SPLIT: a new group
// at that edge of group slot. FIRST: the only group of an empty dock. All in dock.
typedef struct {
    int kind, slot, edge, pos;
    RECT r;
    Dock *dock;
} Drop;

// Where tab idx of group src of dock from would land at p, in from's host's client coordinates:
// in the innermost dock shown there, unless that is in the page moving.
static Drop drop_at(Dock *from, int src, int idx, POINT p)
{
    POINT screen = p;
    ClientToScreen(from->host, &screen);
    HWND moving = from->pages[from->t.groups[src].page[idx]].hwnd;
    Dock *d = from->top;
    for (Dock *k = from->top->next; k; k = k->next) {
        RECT r;
        if (IsWindowVisible(k->host) && GetWindowRect(k->host, &r) && PtInRect(&r, screen) &&
            IsChild(d->host, k->host) && k->host != moving && !IsChild(moving, k->host))
            d = k;
    }
    Drop drop = { DROP_NONE, 0, 0, 0, { 0, 0, 0, 0 }, d };
    ScreenToClient(d->host, &screen);
    p = screen;
    const Tree *t = &d->t;
    if (d != from)
        src = -1;
    if (t->root < 0) {
        if (PtInRect(&d->area, p)) {
            drop.kind = DROP_FIRST;
            drop.r = d->area;
        }
        return drop;
    }
    for (int i = 0; i < t->ngroups; i++) {
        RECT r = d->r_tabs[i];
        if (!PtInRect(&r, p))
            continue;
        int pos = t->groups[i].n, x = 0;
        for (int j = 0; j < t->groups[i].n; j++) {
            RECT ir;
            if (!TabCtrl_GetItemRect(d->strips[i], j, &ir))
                return drop;
            x = ir.right;
            if (p.x - r.left < (ir.left + ir.right) / 2) {
                pos = j;
                x = ir.left;
                break;
            }
        }
        int left = r.left + x - S(1);
        drop.kind = DROP_REORDER;
        drop.slot = i;
        drop.pos = pos;
        drop.r = (RECT){ left < r.left ? r.left : left, r.top, 0, r.bottom };
        drop.r.right = drop.r.left + S(2);
        return drop;
    }
    for (int i = 0; i < t->ngroups; i++) {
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
        if (t->ngroups < DOCK_MAX_GROUPS && (i != src || t->groups[src].n > 1))
            drop.kind = DROP_SPLIT;
        return drop;
    }
    return drop;
}

static void apply_drop(Dock *from, int src, int idx, Drop drop)
{
    Dock *to = drop.dock;
    if (drop.kind == DROP_REORDER && to == from && drop.slot == src && (drop.pos == idx || drop.pos == idx + 1))
        return;
    Group *g = &from->t.groups[src];
    int page = g->page[idx];
    mem_move(&g->page[idx], &g->page[idx + 1], (size_t)(g->n - idx - 1) * sizeof g->page[0]);
    g->n--;
    if (g->active > idx || g->active == g->n)
        g->active--;
    if (g->active < 0)
        g->active = 0;

    Tree *t = &to->t;
    if (drop.kind == DROP_INTO || drop.kind == DROP_REORDER) {
        Group *tg = &t->groups[drop.slot];
        int pos = drop.kind == DROP_INTO ? tg->n : drop.pos - (to == from && drop.slot == src && drop.pos > idx);
        mem_move(&tg->page[pos + 1], &tg->page[pos], (size_t)(tg->n - pos) * sizeof tg->page[0]);
        tg->page[pos] = page;
        tg->n++;
        tg->active = pos;
    } else if (drop.kind == DROP_FIRST) {
        *t = (Tree){ .ngroups = 1, .nnodes = 1, .root = 0 };
        t->groups[0] = (Group){ { page }, 1, 0 };
        t->nodes[0] = (Node){ .group = 0 };
    } else {
        // The target's leaf becomes a split of it and the new group.
        int leaf = leaf_of(t, drop.slot), fresh = t->ngroups++;
        int kept = t->nnodes++, added = t->nnodes++;
        bool before = drop.edge == EDGE_LEFT || drop.edge == EDGE_TOP;
        t->groups[fresh] = (Group){ { page }, 1, 0 };
        t->nodes[kept] = t->nodes[leaf];
        t->nodes[added] = (Node){ .group = fresh };
        t->nodes[leaf] = (Node){ -1, drop.edge == EDGE_TOP || drop.edge == EDGE_BOTTOM, 0.5f, before ? added : kept,
                                 before ? kept : added };
    }
    if (g->n == 0)
        remove_group(&from->t, src);
    from->stale = to->stale = true;
    dock_relayout(from);
}

// Hold a tab, drag past the threshold, show where it would land, then drop it there or cancel.
static void drag_tab(Dock *d, int slot, int idx, POINT start)
{
    if (slot < 0 || slot >= d->t.ngroups || idx < 0 || idx >= d->t.groups[slot].n)
        return;   // the tabs changed since the press
    HWND focus = GetFocus();
    SetCapture(d->host);
    SetFocus(d->host);
    int dragging = 0;
    Drop drop = { DROP_NONE, 0, 0, 0, { 0, 0, 0, 0 }, d };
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
            Drop nd = drop_at(d, slot, idx, p);
            if (nd.kind != drop.kind || nd.dock != drop.dock || !EqualRect(&nd.r, &drop.r)) {
                if (nd.kind) {
                    RECT s = nd.r;
                    MapWindowPoints(nd.dock->host, NULL, (POINT *)&s, 2);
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

static int splitter_at(const Dock *d, POINT p)
{
    for (int n = 0; n < d->t.nnodes; n++)
        if (d->t.nodes[n].group < 0 && PtInRect(&d->r_splitter[n], p))
            return n;
    return -1;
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
        Node *nd = &d->t.nodes[split];
        RECT r = d->r_node[split];
        float len = nd->vertical ? r.bottom - r.top : r.right - r.left;
        float at = nd->vertical ? p.y - r.top : p.x - r.left;
        nd->frac = at / len < 0.1f ? 0.1f : at / len > 0.9f ? 0.9f : at / len;
        SetCursor(LoadCursorW(NULL, nd->vertical ? IDC_SIZENS : IDC_SIZEWE));
        // Only this dock changes; paint now, or the mouse moves starve WM_PAINT and leave trails.
        dock_place(d, d->area);
        RedrawWindow(d->host, NULL, NULL, RDW_UPDATENOW | RDW_ALLCHILDREN);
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
    case WM_SIZE: {
        if (m->hwnd != d->host || d->page < 0)
            return 0;
        RECT rc;
        GetClientRect(d->host, &rc);
        dock_place(d, rc);
        return 1;
    }
    case WM_SETCURSOR: {
        if ((HWND)m->wp != d->host || LOWORD(m->lp) != HTCLIENT)
            return 0;
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(d->host, &p);
        int split = splitter_at(d, p);
        if (split < 0)
            return 0;
        SetCursor(LoadCursorW(NULL, d->t.nodes[split].vertical ? IDC_SIZENS : IDC_SIZEWE));
        ui_reply(m, TRUE);
        return 1;
    }
    case WM_NOTIFY: {
        NMHDR *nh = (NMHDR *)m->lp;
        if (m->hwnd != d->host || nh->code != TCN_SELCHANGE)
            return 0;
        for (int i = 0; i < d->t.ngroups; i++)
            if (nh->hwndFrom == d->strips[i]) {
                d->t.groups[i].active = TabCtrl_GetCurSel(d->strips[i]);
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
        for (int i = 0; i < d->t.ngroups; i++)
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
    Tree *t = &d->t;
    HWND focus = GetFocus();
    if (t->ngroups < 2 || GetCapture() || !focus || (focus != d->host && !IsChild(d->host, focus)))
        return false;
    int order[DOCK_MAX_GROUPS], n = order_under(t, t->root, order, 0), cur = -1;
    for (int k = 0; k < n; k++) {
        int i = order[k];
        HWND pg = d->pages[t->groups[i].page[t->groups[i].active]].hwnd;
        if (focus == d->strips[i] || focus == pg || IsChild(pg, focus))
            cur = k;
    }
    if (vk == VK_F6) {
        int next = order[cur < 0 ? (back ? n - 1 : 0) : (cur + (back ? n - 1 : 1)) % n];
        SetFocus(d->pages[t->groups[next].page[t->groups[next].active]].hwnd);
        return true;
    }
    int split = split_around(t, order[cur < 0 ? 0 : cur], vk == VK_UP || vk == VK_DOWN);
    if (split < 0)
        return false;
    float f = t->nodes[split].frac + (vk == VK_LEFT || vk == VK_UP ? -0.05f : 0.05f);
    t->nodes[split].frac = f < 0.1f ? 0.1f : f > 0.9f ? 0.9f : f;
    dock_relayout(d);
    return true;
}

// ---- For the tests ---------------------------------------------------------

int dock_groups(const Dock *d)
{
    return d->t.ngroups;
}

int dock_front(const Dock *d, int group)
{
    return d->t.groups[group].page[d->t.groups[group].active];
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
    return d->t.root >= 0 ? d->r_splitter[d->t.root] : (RECT){ 0, 0, 0, 0 };
}

float dock_frac(const Dock *d)
{
    return d->t.root >= 0 ? d->t.nodes[d->t.root].frac : 0;
}
