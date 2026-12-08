// Immediate-mode widgets over native controls. Each pane keeps its controls in a table by id;
// a frame declares them in order, the layer applies only what differs from what it applied
// before, lays them out in rows with Clay, and turns the controls' notifications into events that wake the
// pane's fiber (WM_APP_UI) and are read by the next frame.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#include "clay.h"
#pragma GCC diagnostic pop
#include "ui.h"
#include "theme.h"

enum { CTL0 = 1000, MAX_EXTRA = 16, MAX_EVENTS = 64, SETTLE_MS = 100, UI_MAX_COLUMNS = 16,
       PANE_ARENA = 1 << 20, FRAME_ARENA = 4 << 20, UI_ARENA = 1 << 20, MAX_ELEMENTS = 256 };
enum { W_TIMER, W_LABEL, W_BUTTON, W_CHECK, W_EDIT, W_LIST, W_PROGRESS, W_RADIO, W_SLIDER };
enum { EV_NONE, EV_CLICK, EV_CHANGE, EV_SELECT, EV_SELECTION, EV_ACTIVATE, EV_SORT, EV_CONTEXT, EV_TIMER };

typedef struct {
    UiId id;
    int kind;
    int ctl;                        // control id and timer id: CTL0 + index in the pane's widgets
    HWND hwnd;                      // NULL for a timer
    unsigned frame;                 // the last frame that declared it
    bool shown, enabled, multi;
    bool blank;                     // a label without text: it keeps its place, its window hidden
    unsigned long long text_hash;   // of the text last applied
    unsigned long long tip_hash;    // of its tooltip's text
    int text_w;                     // its width in pixels; -1: measure again
    int icon, icon_dpi, icon_w;     // a button's: the resource applied, at which DPI, its width in pixels
    bool icon_only;
    HICON hicon;
    UiSize width;                   // as the last frame declared it
    RECT at;                        // where it was put last, in the pane
    // Lists: what was applied, and the callbacks of the last frame.
    int ncolumns;
    const UiColumn *columns COUNTED_BY(ncolumns);
    int rows;
    int select, reveal;             // as applied
    unsigned long long sel_hash;    // multi: of the selection applied
    unsigned long long cells_hash;  // of the visible rows, cells_top.. cells_n of them
    int cells_top, cells_n;
    unsigned gen;                   // bumped when the rows change under the user
    int value;                      // progress: the permille applied, -1 marquee
    int sort_col;
    bool sort_asc;
    void (*cell)(void *ctx, int row, int col, Buf *out);
    void (*style)(void *ctx, int row, UiRowStyle *out);
    void *ctx;
    Buf *column_state;
} Widget;

// index: the row (selection, activation, context) or the column (sort). gen: the list's when it
// was recorded; a list that changed since drops it, as the row may be another one now.
typedef struct { UiId id; int kind; int index; unsigned gen; POINT at; } Event;

// A frame's layout, in declaration order: a row (size: its height), a control, or a stack (size:
// its width) that the next END or row closes.
enum { ITEM_ROW, ITEM_WIDGET, ITEM_STACK, ITEM_END };
typedef struct { int kind; UiSize size; int flags; Widget *w; } Item;

struct UiPane {
    Link link;                  // in ui.panes
    HWND hwnd;
    Arena arena;                // the widgets, their table and the event queue: as long as the pane
    Arena frame;                // the last frame's declarations and the text it applied; reset by ui_begin
    Table ids;                  // UiId -> int, the index in widgets
    ARRAY(Widget *) widgets;    // in creation order
    DEQUE(Event) events;        // input no frame has read yet; the oldest goes when full
    Event event;                // the input this frame reads
    bool posted;                // a WM_APP_UI is on its way
    bool dirty;                 // ui_redraw asked for a frame
    bool in_frame;
    bool created;               // this frame created a control: the tab order is set again
    int applying;               // > 0: notifications are the layer's own doing
    unsigned frame_no;
    Err err;
    // The last frame's declarations, in frame; WM_SIZE lays them out again.
    ARRAY(Widget *) order;
    ARRAY(Item) items;
    Clay_Context *clay;         // its own, in clay_mem
    void *clay_mem;
    bool has_next_width;
    UiSize next_width;
    bool enabled;
    Str next_tip;               // ui_tip's, for the next control
    bool next_default;          // ui_default's, for the next button
    int next_icon;              // ui_icon's, for the next button
    bool next_icon_only;
    UiId default_id;            // the pane's default button; 0: none
    HWND tip;                   // the tooltip control, made for the first tip
};

static struct {
    HINSTANCE inst;
    ATOM atom;
    Arena arena;    // the panes
    Pool pool;
    Link panes;
    HFONT font;     // not ours
    HFONT bold;     // ours
} ui;

static void clay_error(Clay_ErrorData e)
{
    out_printf("clay (ui): %.*s", (int)e.errorText.length, e.errorText.chars);
}

static void note_err(UiPane *p, Err e)
{
    if (p->err == OK)
        p->err = e;
}

Err ui_err(UiPane *p)
{
    Err e = p->err;
    p->err = OK;
    return e;
}

// A terminated copy for a Win32 call, valid until the next ui_begin.
static const wchar_t *frame_cstr(UiPane *p, Str s)
{
    Buf b;
    if (buf_in_arena(&p->frame, s.len + 1, &b) != OK) {
        note_err(p, ERR_FULL);
        return L"";
    }
    buf_put(&b, s);
    return buf_cstr(&b);
}

static void post(UiPane *p)
{
    if (!p->posted)
        p->posted = PostMessageW(p->hwnd, WM_APP_UI, 0, 0) != 0;
}

static void push_event(UiPane *p, Event e)
{
    if (deque_push_back(&p->events, e) != OK) {
        note_err(p, ERR_FULL);
        return;
    }
    post(p);
}

static Widget *find(UiPane *p, UiId id)
{
    int *index = table_get(&p->ids, KEY_U(id));
    return index ? p->widgets.items[*index] : NULL;
}

static Widget *widget_of(UiPane *p, int ctl)
{
    int i = ctl - CTL0;
    return i >= 0 && i < p->widgets.count ? p->widgets.items[i] : NULL;
}

static UiPane *pane_of(HWND h)
{
    if (!h || GetClassLongPtrW(h, GCW_ATOM) != ui.atom)
        return NULL;
    return (UiPane *)GetWindowLongPtrW(h, GWLP_USERDATA);
}

// ---- Setup ---------------------------------------------------------------------------------

Err ui_init(HINSTANCE inst)
{
    ui.inst = inst;
    WNDCLASSW wc = { .lpfnWndProc = wndproc, .hInstance = inst, .hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW),
                     .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1), .lpszClassName = L"VerySleepyPane" };
    ui.atom = RegisterClassW(&wc);
    if (!ui.atom)
        return ERR_WIN32;
    Err e = arena_init(&ui.arena, UI_ARENA);
    if (e != OK)
        return e;
    pool_init(&ui.pool, &ui.arena, sizeof(UiPane));
    list_init(&ui.panes);
    return OK;
}

void ui_shutdown(void)
{
    LIST_FOR(it, &ui.panes)
        ui_pane_destroy(LIST_ENTRY(it, UiPane, link));
    if (ui.bold)
        DeleteObject(ui.bold);
    ui.bold = NULL;
    arena_release(&ui.arena);
}

void ui_acc_name(HWND h, Str name)
{
    // IAccPropServices::SetHwndPropStr, through the vtable.
    typedef struct {
        HRESULT (STDMETHODCALLTYPE *QueryInterface)(void *, const GUID *, void **);
        ULONG (STDMETHODCALLTYPE *AddRef)(void *);
        ULONG (STDMETHODCALLTYPE *Release)(void *);
        void *SetPropValue, *SetPropServer, *ClearProps, *SetHwndProp;
        HRESULT (STDMETHODCALLTYPE *SetHwndPropStr)(void *, HWND, DWORD, DWORD, GUID, LPCWSTR);
    } AccProps;
    static const GUID clsid = { 0xb5f8350b, 0x0548, 0x48b1, { 0xa6, 0xee, 0x88, 0xbd, 0x00, 0xb4, 0xa5, 0xe7 } };
    static const GUID iid = { 0x6e26e776, 0x04f0, 0x495d, { 0x80, 0xe4, 0x33, 0x30, 0x35, 0x2e, 0x31, 0x69 } };
    static const GUID prop_name = { 0x608d3df8, 0x8128, 0x4aa7, { 0xa4, 0x28, 0xf5, 0x5e, 0x49, 0x26, 0x72, 0x91 } };
    BUF(text, 256);   // a longer name is cut
    buf_put(&text, name);
    struct { const AccProps *vtbl; } *svc = NULL;
    if (FAILED(CoCreateInstance(&clsid, NULL, CLSCTX_INPROC_SERVER, &iid, (void **)&svc)) || !svc)
        return;
    svc->vtbl->SetHwndPropStr(svc, h, OBJID_CLIENT, CHILDID_SELF, prop_name, buf_cstr(&text));
    svc->vtbl->Release(svc);
}

Err ui_pane_create(HWND parent, int ctl, Str name, UiPane **out)
{
    UiPane *p = pool_get(&ui.pool);
    if (!p)
        return ERR_FULL;
    list_init(&p->link);
    Err e = arena_init(&p->arena, PANE_ARENA);
    if (e == OK)
        e = arena_init(&p->frame, FRAME_ARENA);
    if (e != OK) {
        ui_pane_destroy(p);
        return e;
    }
    table_init(&p->ids, &p->arena, KEY_U64, sizeof(int));
    array_init(&p->widgets, &p->arena);
    deque_init(&p->events, &p->arena, MAX_EVENTS);
    array_init(&p->order, &p->frame);
    array_init(&p->items, &p->frame);
    p->enabled = true;
    // Without a current context, the element count set is the default for the next context.
    Clay_Context *was = Clay_GetCurrentContext();
    Clay_SetCurrentContext(NULL);
    Clay_SetMaxElementCount(MAX_ELEMENTS);
    uint32_t need = Clay_MinMemorySize();
    p->clay_mem = VirtualAlloc(NULL, need, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (p->clay_mem)
        p->clay = Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(need, p->clay_mem), (Clay_Dimensions){ 0, 0 },
                                  (Clay_ErrorHandler){ clay_error, NULL });
    Clay_SetCurrentContext(was);
    if (!p->clay) {
        ui_pane_destroy(p);
        return ERR_WIN32;
    }
    p->hwnd = CreateWindowExW(0, L"VerySleepyPane", frame_cstr(p, name), WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0,
                              parent, (HMENU)(INT_PTR)ctl, ui.inst, NULL);
    if (!p->hwnd) {
        ui_pane_destroy(p);
        return ERR_WIN32;
    }
    SetWindowLongPtrW(p->hwnd, GWLP_USERDATA, (LONG_PTR)p);
    list_push_back(&ui.panes, &p->link);
    ui_acc_name(p->hwnd, name);
    *out = p;
    return OK;
}

void ui_pane_destroy(UiPane *p)
{
    for (int i = 0; i < p->widgets.count; i++)
        if (p->widgets.items[i]->hicon)
            DestroyIcon(p->widgets.items[i]->hicon);
    if (p->tip)
        DestroyWindow(p->tip);
    if (p->hwnd) {
        SetWindowLongPtrW(p->hwnd, GWLP_USERDATA, 0);
        DestroyWindow(p->hwnd);
    }
    list_remove(&p->link);
    arena_release(&p->frame);
    arena_release(&p->arena);
    if (p->clay_mem)
        VirtualFree(p->clay_mem, 0, MEM_RELEASE);
    pool_put(&ui.pool, p);
}

HWND ui_pane_hwnd(const UiPane *p)
{
    return p->hwnd;
}

// ---- Controls: creation, theme, text -------------------------------------------------------

static Err theme_widget(Widget *w, int dark)
{
    HWND h = w->hwnd;
    switch (w->kind) {
    case W_LIST: {
        SetWindowTheme(h, dark ? L"DarkMode_ItemsView" : L"Explorer", NULL);   // ItemsView: Explorer's dark lists; DarkMode_Explorer's unfocused selection is near black
        SetWindowTheme(ListView_GetHeader(h), dark ? L"DarkMode_ItemsView" : NULL, NULL);
        COLORREF back = dark ? CLR_EDIT : GetSysColor(COLOR_WINDOW);
        ListView_SetBkColor(h, back);
        ListView_SetTextBkColor(h, back);
        ListView_SetTextColor(h, dark ? CLR_FG : GetSysColor(COLOR_WINDOWTEXT));
        if (!SetWindowSubclass(h, list_proc, 1, 0))
            return ERR_WIN32;
        LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
        SetWindowLongPtrW(h, GWL_EXSTYLE, dark ? ex & ~WS_EX_CLIENTEDGE : ex | WS_EX_CLIENTEDGE);
        if (!SetWindowPos(h, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED))
            return ERR_WIN32;
        return OK;
    }
    case W_EDIT:
        SetWindowTheme(h, dark ? L"DarkMode_CFD" : NULL, NULL);
        return OK;
    case W_BUTTON:
    case W_CHECK:
    case W_SLIDER:
        SetWindowTheme(h, dark ? L"DarkMode_Explorer" : NULL, NULL);
        return OK;
    case W_RADIO:
        SetWindowTheme(h, dark ? L"DarkMode_DarkTheme" : NULL, NULL);
        return OK;
    case W_PROGRESS:
        if (!SetWindowSubclass(h, progress_proc, 1, 0))
            return ERR_WIN32;
        InvalidateRect(h, NULL, TRUE);
        return OK;
    default:
        return OK;
    }
}

static Err create(UiPane *p, Widget *w, DWORD style)
{
    static const struct { const wchar_t *cls; DWORD style, ex; } kinds[] = {
        [W_LABEL] = { L"STATIC", SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, 0 },
        [W_BUTTON] = { L"BUTTON", WS_TABSTOP | BS_PUSHBUTTON | BS_NOTIFY, 0 },   // BS_NOTIFY: its focus
        [W_CHECK] = { L"BUTTON", WS_TABSTOP | BS_AUTOCHECKBOX, 0 },
        [W_EDIT] = { WC_EDITW, WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE },
        [W_LIST] = { WC_LISTVIEWW, WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS | LVS_SHAREIMAGELISTS, 0 },
        [W_PROGRESS] = { PROGRESS_CLASSW, PBS_SMOOTH, 0 },
        [W_RADIO] = { L"BUTTON", WS_TABSTOP | BS_RADIOBUTTON, 0 },
        [W_SLIDER] = { TRACKBAR_CLASSW, WS_TABSTOP | TBS_HORZ | TBS_AUTOTICKS, 0 },
    };
    HWND h = CreateWindowExW(kinds[w->kind].ex, kinds[w->kind].cls, L"", WS_CHILD | kinds[w->kind].style | style,
                             0, 0, 0, 0, p->hwnd, (HMENU)(INT_PTR)w->ctl, ui.inst, NULL);
    if (!h)
        return ERR_WIN32;
    w->hwnd = h;
    if (ui.font)
        SendMessageW(h, WM_SETFONT, (WPARAM)ui.font, FALSE);
    if (w->kind == W_LIST)
        ListView_SetExtendedListViewStyle(h, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP | LVS_EX_HEADERDRAGDROP);
    return theme_widget(w, g_dark);
}

// The control with this id, created the first time, and placed in the frame's current row.
// fresh: it was created now. NULL on failure (noted in the pane).
static Widget *declare(UiPane *p, UiId id, int kind, DWORD style, bool *fresh)
{
    *fresh = false;
    Widget *w = find(p, id);
    if (w && w->kind != kind) {
        note_err(p, ERR_FORMAT);   // one id used for two kinds of control
        return NULL;
    }
    if (!w) {
        void *slot;
        w = ARENA_NEW(&p->arena, Widget, 1);
        if (!w || array_push(&p->widgets, w) != OK || table_put(&p->ids, KEY_U(id), &slot) != OK) {
            note_err(p, ERR_FULL);
            return NULL;
        }
        *(int *)slot = p->widgets.count - 1;
        *w = (Widget){ .id = id, .kind = kind, .ctl = CTL0 + p->widgets.count - 1, .enabled = true,
                       .multi = !(style & LVS_SINGLESEL), .text_hash = str_hash(STR(L"")),
                       .tip_hash = str_hash(STR(L"")), .text_w = -1,
                       .sort_col = -1, .value = 0 };
    }
    if (kind == W_TIMER)
        return w;
    if (!w->hwnd) {
        Err e = create(p, w, style);
        if (!w->hwnd) {
            note_err(p, e);
            return NULL;
        }
        if (e != OK)
            note_err(p, e);   // created, but not themed
        *fresh = true;
        p->created = true;
    }
    if (!p->items.count)
        ui_row(p, UI_FIT, UI_PAD);
    if (array_push(&p->order, w) != OK || array_push(&p->items, ((Item){ ITEM_WIDGET, UI_FIT, 0, w })) != OK) {
        note_err(p, ERR_FULL);
        return NULL;
    }
    w->frame = p->frame_no;
    w->width = p->has_next_width ? p->next_width : kind == W_EDIT || kind == W_LIST || kind == W_PROGRESS || kind == W_SLIDER ? UI_GROW : UI_FIT;
    p->has_next_width = false;
    if (w->enabled != p->enabled) {
        EnableWindow(w->hwnd, p->enabled);
        w->enabled = p->enabled;
    }
    unsigned long long tip = str_hash(p->next_tip), none = str_hash(STR(L""));
    if (tip != w->tip_hash && !p->tip && p->next_tip.len) {
        p->tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                 CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, p->hwnd, NULL, ui.inst, NULL);
        if (!p->tip)
            note_err(p, ERR_WIN32);
        SendMessageW(p->tip, TTM_SETMAXTIPWIDTH, 0, S(420));   // and '\n' breaks a line
        SetWindowTheme(p->tip, g_dark ? L"DarkMode_Explorer" : NULL, NULL);
    }
    if (tip != w->tip_hash && p->tip) {
        TTTOOLINFOW ti = { .cbSize = sizeof ti, .uFlags = TTF_IDISHWND | TTF_SUBCLASS, .hwnd = p->hwnd,
                           .uId = (UINT_PTR)w->hwnd, .lpszText = (wchar_t *)frame_cstr(p, p->next_tip) };
        UINT msg = tip == none ? TTM_DELTOOLW : w->tip_hash == none ? TTM_ADDTOOLW : TTM_UPDATETIPTEXTW;
        SendMessageW(p->tip, msg, 0, (LPARAM)&ti);
        w->tip_hash = tip;
    }
    p->next_tip = STR(L"");
    return w;
}

static void apply_text(UiPane *p, Widget *w, Str text)
{
    unsigned long long h = str_hash(text);
    if (h == w->text_hash)
        return;
    p->applying++;
    SetWindowTextW(w->hwnd, frame_cstr(p, text));
    p->applying--;
    w->text_hash = h;
    w->text_w = -1;
}

// ---- Layout --------------------------------------------------------------------------------

static int text_width(UiPane *p, Widget *w)
{
    if (w->text_w >= 0)
        return w->text_w;
    ARENA_SCOPE(scope, &p->frame);
    Buf text;
    if (buf_in_arena(&p->frame, GetWindowTextLengthW(w->hwnd) + 1, &text) != OK)
        return 0;
    buf_wrote(&text, GetWindowTextW(w->hwnd, buf_room(&text), buf_room_len(&text)));
    WindowDC dc DEFER(defer_release_dc) = { p->hwnd, GetDC(p->hwnd) };
    if (!dc.dc)
        return 0;
    Selected font DEFER(defer_deselect) = { dc.dc, ui.font ? SelectObject(dc.dc, ui.font) : NULL };
    SIZE size = { 0, 0 };
    if (!GetTextExtentPoint32W(dc.dc, text.chars, text.len, &size))
        return 0;
    w->text_w = size.cx;
    return size.cx;
}

// 0: as tall as its row.
static int natural_height(const Widget *w)
{
    switch (w->kind) {
    case W_LABEL: return S(18);
    case W_CHECK:
    case W_RADIO: return S(20);
    case W_SLIDER: return S(30);
    case W_EDIT: return S(22);
    case W_BUTTON: return S(24);
    case W_PROGRESS: return S(16);
    default: return 0;
    }
}

static int natural_width(UiPane *p, Widget *w)
{
    switch (w->kind) {
    case W_LABEL: return text_width(p, w) + S(2);
    case W_CHECK:
    case W_RADIO: return text_width(p, w) + S(24);
    case W_BUTTON: {
        if (w->hicon && w->icon_only)
            return w->icon_w + S(12);
        int width = text_width(p, w) + S(24) + (w->hicon ? w->icon_w + S(4) : 0);
        return width > S(75) ? width : S(75);
    }
    default: return S(100);
    }
}

// A size as Clay's; fit < 0: Clay fits the content.
static Clay_SizingAxis sizing(UiSize s, int fit)
{
    switch (s.kind) {
    case UI_SIZE_PX: return CLAY_SIZING_FIXED((float)S(s.value));
    case UI_SIZE_PCT: return CLAY_SIZING_PERCENT((float)s.value / 100.0f);
    case UI_SIZE_GROW: return CLAY_SIZING_GROW(0);
    default: return fit < 0 ? CLAY_SIZING_FIT(0) : CLAY_SIZING_FIXED((float)fit);
    }
}

// Rows top to bottom, controls left to right, a stack's top to bottom; each control at its
// natural height, centred in its row. Controls the last frame did not declare are hidden.
static void place(UiPane *p)
{
    RECT rc;
    if (!GetClientRect(p->hwnd, &rc))
        return;
    Clay_Context *was = Clay_GetCurrentContext();
    Clay_SetCurrentContext(p->clay);
    Clay_SetLayoutDimensions((Clay_Dimensions){ (float)rc.right, (float)rc.bottom });
    Clay_BeginLayout();
    CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) } } }) {
        for (int i = 0; i < p->items.count;) {
            const Item *row = &p->items.items[i++];   // a frame's items start with a row
            uint16_t side = row->flags & UI_PAD ? (uint16_t)S(6) : 0, gap = row->flags & UI_PAD ? (uint16_t)S(4) : 0;
            uint16_t ends = row->size.kind == UI_SIZE_FIT ? (uint16_t)S(4) : 0;
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), sizing(row->size, -1) }, .padding = { side, side, ends, ends },
                               .childGap = gap, .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                bool stacked = false;
                for (; i < p->items.count && p->items.items[i].kind != ITEM_ROW; i++) {
                    const Item *it = &p->items.items[i];
                    if (stacked && it->kind != ITEM_WIDGET) {
                        Clay__CloseElement();
                        stacked = false;
                    }
                    if (it->kind == ITEM_STACK) {
                        Clay__OpenElement();
                        Clay__ConfigureOpenElement((Clay_ElementDeclaration){
                            .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .sizing = { sizing(it->size, -1), CLAY_SIZING_GROW(0) },
                                        .childGap = gap } });
                        stacked = true;
                    }
                    if (it->kind != ITEM_WIDGET)
                        continue;
                    Widget *w = it->w;
                    int h = natural_height(w);
                    CLAY({ .id = CLAY_IDI("w", w->ctl),
                           .layout = { .sizing = { sizing(w->width, w->width.kind == UI_SIZE_FIT ? natural_width(p, w) : 0),
                                                   h ? CLAY_SIZING_FIXED((float)h) : CLAY_SIZING_GROW(0) } } }) {}
                }
                if (stacked)
                    Clay__CloseElement();
            }
        }
    }
    Clay_EndLayout();

    HDWP dw = BeginDeferWindowPos(p->widgets.count);
    HWND after = HWND_TOP;
    for (int i = 0; i < p->order.count; i++) {
        Widget *w = p->order.items[i];
        Clay_BoundingBox b = Clay_GetElementData(CLAY_IDI("w", w->ctl)).boundingBox;
        RECT at = { (LONG)(b.x + 0.5f), (LONG)(b.y + 0.5f), (LONG)(b.x + b.width + 0.5f), (LONG)(b.y + b.height + 0.5f) };
        if (w->blank) {   // a nameless window would only confuse a screen reader
            if (dw && w->shown)
                dw = DeferWindowPos(dw, w->hwnd, NULL, 0, 0, 0, 0,
                                    SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            w->shown = false;
            continue;
        }
        if (dw && (!w->shown || p->created || !EqualRect(&at, &w->at)))   // only what moved, appeared or reordered
            dw = DeferWindowPos(dw, w->hwnd, after, at.left, at.top, at.right - at.left, at.bottom - at.top,
                                SWP_NOACTIVATE | SWP_SHOWWINDOW | (p->created ? 0 : SWP_NOZORDER));
        w->at = at;
        w->shown = true;
        after = w->hwnd;
    }
    Clay_SetCurrentContext(was);
    for (int i = 0; i < p->widgets.count; i++) {
        Widget *w = p->widgets.items[i];
        if (w->hwnd && w->shown && w->frame != p->frame_no) {
            if (dw)
                dw = DeferWindowPos(dw, w->hwnd, NULL, 0, 0, 0, 0,
                                    SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            w->shown = false;
        }
    }
    if (!dw || !EndDeferWindowPos(dw))
        note_err(p, ERR_WIN32);
    for (int i = 0; i < p->widgets.count; i++) {
        Widget *w = p->widgets.items[i];
        if (w->hwnd && w->shown && w->kind == W_LIST && w->ncolumns && !w->columns[w->ncolumns - 1].width) {
            p->applying++;
            ListView_SetColumnWidth(w->hwnd, w->ncolumns - 1, LVSCW_AUTOSIZE_USEHEADER);   // fills the list
            p->applying--;
        }
    }
}

// ---- Frames --------------------------------------------------------------------------------

UiId ui_id(Str name)
{
    return str_hash(name);
}

void ui_begin(UiPane *p)
{
    p->frame_no++;
    arena_reset(&p->frame, 0);
    array_init(&p->order, &p->frame);
    array_init(&p->items, &p->frame);
    p->has_next_width = false;
    p->enabled = true;
    p->next_tip = STR(L"");
    p->next_default = false;
    p->next_icon = 0;
    p->next_icon_only = false;
    p->default_id = 0;
    p->created = false;
    p->in_frame = true;
}

void ui_end(UiPane *p)
{
    p->in_frame = false;
    p->event = (Event){ 0 };   // read by this frame only, even if the next comes without ui_next
    place(p);
    p->created = false;
    // As a dialog's: the focused button is drawn as the default, else the pane's default.
    HWND focus = GetFocus();
    bool on_button = false;
    for (int i = 0; i < p->order.count; i++)
        on_button |= p->order.items[i]->kind == W_BUTTON && p->order.items[i]->hwnd == focus;
    for (int i = 0; i < p->order.count; i++) {
        Widget *w = p->order.items[i];
        if (w->kind != W_BUTTON)
            continue;
        bool want = on_button ? w->hwnd == focus : w->id == p->default_id;
        DWORD style = (DWORD)GetWindowLongPtrW(w->hwnd, GWL_STYLE);
        if (((style & BS_TYPEMASK) == BS_DEFPUSHBUTTON) != want)
            SendMessageW(w->hwnd, BM_SETSTYLE, (style & 0xFFFF & ~BS_TYPEMASK) | (want ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON), TRUE);
    }
}

Err ui_next(UiPane *p, Wants extra, Msg **out)
{
    if (out)
        *out = NULL;
    if (p->dirty || p->events.count)
        post(p);   // a wake-up that came while the fiber waited elsewhere went to common()
    Want all[1 + MAX_EXTRA] = { { p->hwnd, WM_APP_UI, WM_APP_UI, 0 } };
    int n = 1;
    for (int i = 0; i < extra.n; i++) {
        if (n == COUNTOF(all)) {
            note_err(p, ERR_FULL);
            break;
        }
        all[n++] = extra.items[i];
    }
    Msg *m = ui_wait((Wants){ n, all });
    if (!m)
        return ERR_CANCELLED;
    if (m->hwnd != p->hwnd || m->msg != WM_APP_UI) {
        if (out)
            *out = m;
        return OK;
    }
    p->posted = p->dirty = false;
    if (p->events.count)
        p->event = deque_pop_front(&p->events);
    if (p->events.count)
        post(p);
    return OK;
}

void ui_redraw(UiPane *p)
{
    p->dirty = true;
    post(p);
}

void ui_row(UiPane *p, UiSize height, int flags)
{
    if (array_push(&p->items, ((Item){ ITEM_ROW, height, flags, NULL })) != OK)
        note_err(p, ERR_FULL);
}

void ui_stack_begin(UiPane *p, UiSize width)
{
    if (!p->items.count)
        ui_row(p, UI_FIT, UI_PAD);
    if (array_push(&p->items, ((Item){ ITEM_STACK, width, 0, NULL })) != OK)
        note_err(p, ERR_FULL);
}

void ui_stack_end(UiPane *p)
{
    if (array_push(&p->items, ((Item){ ITEM_END, UI_FIT, 0, NULL })) != OK)
        note_err(p, ERR_FULL);
}

void ui_width(UiPane *p, UiSize width)
{
    p->next_width = width;
    p->has_next_width = true;
}

void ui_enabled(UiPane *p, bool on)
{
    p->enabled = on;
}

void ui_tip(UiPane *p, Str text)
{
    p->next_tip = text;
}

void ui_icon(UiPane *p, int icon, bool only)
{
    p->next_icon = icon;
    p->next_icon_only = only;
}

void ui_default(UiPane *p)
{
    p->next_default = true;
}

void ui_focus(UiPane *p, UiId id)
{
    Widget *w = find(p, id);
    if (w && w->hwnd)
        SetFocus(w->hwnd);
}

HWND ui_hwnd(UiPane *p, UiId id)
{
    Widget *w = find(p, id);
    return w ? w->hwnd : NULL;
}

// ---- Controls ------------------------------------------------------------------------------

void ui_label(UiPane *p, UiId id, Str text)
{
    bool fresh;
    Widget *w = declare(p, id, W_LABEL, 0, &fresh);
    if (w) {
        apply_text(p, w, text);
        w->blank = text.len == 0;
    }
}

bool ui_button(UiPane *p, UiId id, Str text)
{
    bool fresh;
    Widget *w = declare(p, id, W_BUTTON, 0, &fresh);
    if (p->next_default)
        p->default_id = id;
    p->next_default = false;
    int icon = p->next_icon;
    bool only = p->next_icon_only;
    p->next_icon = 0;
    p->next_icon_only = false;
    if (!w)
        return false;
    apply_text(p, w, text);
    if (icon != w->icon || only != w->icon_only || (icon && w->icon_dpi != dpi)) {
        // The PNG at its size in DIPs; CreateIconFromResourceEx reads PNG data.
        HRSRC res = icon ? FindResourceW(NULL, MAKEINTRESOURCEW(icon), RT_RCDATA) : NULL;
        HGLOBAL loaded = res ? LoadResource(NULL, res) : NULL;
        const unsigned char *png = loaded ? LockResource(loaded) : NULL;
        DWORD size = res ? SizeofResource(NULL, res) : 0;
        HICON h = NULL;
        if (png && size > 24) {
            int pw = png[16] << 24 | png[17] << 16 | png[18] << 8 | png[19];
            int ph = png[20] << 24 | png[21] << 16 | png[22] << 8 | png[23];
            h = CreateIconFromResourceEx((PBYTE)png, size, TRUE, 0x00030000, S(pw), S(ph), LR_DEFAULTCOLOR);
            w->icon_w = h ? S(pw) : 0;
        }
        if (icon && !h)
            note_err(p, ERR_WIN32);
        LONG_PTR style = GetWindowLongPtrW(w->hwnd, GWL_STYLE);
        SetWindowLongPtrW(w->hwnd, GWL_STYLE, h && only ? style | BS_ICON : style & ~BS_ICON);
        p->applying++;
        SendMessageW(w->hwnd, BM_SETIMAGE, IMAGE_ICON, (LPARAM)h);
        p->applying--;
        if (w->hicon)
            DestroyIcon(w->hicon);
        w->hicon = h;
        w->icon = icon;
        w->icon_only = only;
        w->icon_dpi = dpi;
        InvalidateRect(w->hwnd, NULL, TRUE);
    }
    return p->event.kind == EV_CLICK && p->event.id == id;
}

bool ui_check(UiPane *p, UiId id, Str text, bool *on)
{
    bool fresh;
    Widget *w = declare(p, id, W_CHECK, 0, &fresh);
    if (!w)
        return false;
    apply_text(p, w, text);
    bool clicked = p->event.kind == EV_CLICK && p->event.id == id;
    bool shown = Button_GetCheck(w->hwnd) == BST_CHECKED;
    if (clicked) {
        *on = shown;
    } else if (shown != *on) {
        p->applying++;
        Button_SetCheck(w->hwnd, *on ? BST_CHECKED : BST_UNCHECKED);
        p->applying--;
    }
    return clicked;
}

bool ui_radio(UiPane *p, UiId id, Str text, bool on)
{
    bool fresh;
    Widget *w = declare(p, id, W_RADIO, 0, &fresh);
    if (!w)
        return false;
    apply_text(p, w, text);
    bool clicked = p->event.kind == EV_CLICK && p->event.id == id;
    if (clicked && !on)
        ui_redraw(p);   // the group's others were declared with the old choice
    if ((Button_GetCheck(w->hwnd) == BST_CHECKED) != (on || clicked)) {
        p->applying++;
        Button_SetCheck(w->hwnd, on || clicked ? BST_CHECKED : BST_UNCHECKED);
        p->applying--;
    }
    return clicked && !on;
}

bool ui_slider(UiPane *p, UiId id, int *value, int lo, int hi, Str name)
{
    bool fresh;
    Widget *w = declare(p, id, W_SLIDER, 0, &fresh);
    if (!w)
        return false;
    if (fresh) {
        p->applying++;
        SendMessageW(w->hwnd, TBM_SETRANGEMIN, FALSE, lo);
        SendMessageW(w->hwnd, TBM_SETRANGEMAX, FALSE, hi);
        SendMessageW(w->hwnd, TBM_SETTICFREQ, (hi - lo + 1) / 10 > 0 ? (hi - lo + 1) / 10 : 1, 0);
        p->applying--;
        ui_acc_name(w->hwnd, name);
    }
    int pos = (int)SendMessageW(w->hwnd, TBM_GETPOS, 0, 0);
    if (p->event.kind == EV_CHANGE && p->event.id == id && pos != *value) {
        *value = pos;
        return true;
    }
    if (pos != *value) {
        p->applying++;
        SendMessageW(w->hwnd, TBM_SETPOS, TRUE, *value);
        p->applying--;
    }
    return false;
}

bool ui_edit(UiPane *p, UiId id, Buf *text, Str name, Str cue)
{
    bool fresh;
    Widget *w = declare(p, id, W_EDIT, 0, &fresh);
    if (!w)
        return false;
    if (fresh) {
        SendMessageW(w->hwnd, EM_SETLIMITTEXT, (WPARAM)(text->cap > 1 ? text->cap - 1 : 0), 0);
        SendMessageW(w->hwnd, EM_SETCUEBANNER, TRUE, (LPARAM)frame_cstr(p, cue));
        ui_acc_name(w->hwnd, name);
    }
    if (p->event.kind != EV_CHANGE || p->event.id != id) {
        apply_text(p, w, buf_str(text));
        return false;
    }
    buf_clear(text);
    buf_wrote(text, GetWindowTextW(w->hwnd, buf_room(text), buf_room_len(text)));
    w->text_hash = str_hash(buf_str(text));
    w->text_w = -1;
    return true;
}

UiListEvent ui_list(UiPane *p, UiId id, const UiList *s)
{
    UiListEvent e = { .selected = -1, .activated = -1, .sort = -1, .context = -1 };
    bool fresh;
    Widget *w = declare(p, id, W_LIST, s->multi ? 0 : LVS_SINGLESEL, &fresh);
    if (!w)
        return e;
    HWND h = w->hwnd;
    w->cell = s->cell;
    w->style = s->style;
    w->ctx = s->ctx;
    w->column_state = s->column_state;
    if (fresh) {
        p->applying++;
        SetWindowTextW(h, frame_cstr(p, s->name));
        p->applying--;
        ui_acc_name(h, s->name);
    }

    p->applying++;
    if (w->columns != s->columns || w->ncolumns != s->ncolumns) {
        while (ListView_DeleteColumn(h, 0)) {
        }
        w->ncolumns = s->ncolumns;
        w->columns = s->columns;
        for (int i = 0; i < s->ncolumns; i++) {
            LVCOLUMNW col = { .mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT, .cx = S(s->columns[i].width),
                              .fmt = s->columns[i].right ? LVCFMT_RIGHT : LVCFMT_LEFT,
                              .pszText = (wchar_t *)frame_cstr(p, s->columns[i].title) };
            if (ListView_InsertColumn(h, i, &col) < 0) {
                note_err(p, ERR_WIN32);
                break;
            }
        }
        // The kept widths and order; anything that does not fit these columns is ignored.
        Str kept = s->column_state ? buf_str(s->column_state) : STR(L"");
        int at = str_find_char(kept, L';'), n = s->ncolumns, widths[UI_MAX_COLUMNS], order[UI_MAX_COLUMNS], nw = 0, no = 0;
        bool used[UI_MAX_COLUMNS] = { 0 }, good = at >= 0 && n <= UI_MAX_COLUMNS;
        for (Str rest = str_sub(kept, 0, at); good && rest.len;) {
            int comma = str_find_char(rest, L',');
            good = nw < n && str_to_int(str_sub(rest, 0, comma < 0 ? rest.len : comma), &widths[nw]) == OK &&
                   widths[nw] >= 0 && widths[nw] <= 4000;
            nw++;
            rest = comma < 0 ? STR(L"") : str_sub(rest, comma + 1, -1);
        }
        for (Str rest = good ? str_sub(kept, at + 1, -1) : STR(L""); good && rest.len;) {
            int comma = str_find_char(rest, L',');
            good = no < n && str_to_int(str_sub(rest, 0, comma < 0 ? rest.len : comma), &order[no]) == OK &&
                   order[no] >= 0 && order[no] < n && !used[order[no]];
            if (good)
                used[order[no]] = true;
            no++;
            rest = comma < 0 ? STR(L"") : str_sub(rest, comma + 1, -1);
        }
        if (good && nw == n && no == n) {
            for (int i = 0; i < n; i++)
                ListView_SetColumnWidth(h, i, S(widths[i]));
            ListView_SetColumnOrderArray(h, n, order);
        }
        w->sort_col = -2;   // the arrows again
    }
    if (w->sort_col != s->sort_col || w->sort_asc != s->sort_asc) {
        HWND header = ListView_GetHeader(h);
        for (int i = 0; i < s->ncolumns; i++) {
            HDITEMW hi = { .mask = HDI_FORMAT };
            if (!Header_GetItem(header, i, &hi))
                continue;
            hi.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
            if (i == s->sort_col)
                hi.fmt |= s->sort_asc ? HDF_SORTUP : HDF_SORTDOWN;
            Header_SetItem(header, i, &hi);
        }
        w->sort_col = s->sort_col;
        w->sort_asc = s->sort_asc;
    }
    bool resized = fresh || w->rows != s->rows;
    if (resized) {
        ListView_SetItemCountEx(h, s->rows, LVSICF_NOSCROLL);
        w->rows = s->rows;
    }
    // The visible rows as the application has them now.
    int top = ListView_GetTopIndex(h), n = ListView_GetCountPerPage(h) + 1;
    if (n > s->rows - top)
        n = s->rows - top;
    unsigned long long cells = 0xcbf29ce484222325ULL;
    for (int r = top; r < top + n; r++) {
        for (int c = 0; s->cell && c < s->ncolumns; c++) {
            wchar_t chars[512];
            Buf text = { 0, false, 512, chars };
            s->cell(s->ctx, r, c, &text);
            cells = (cells ^ str_hash(buf_str(&text))) * 0x100000001b3ULL;
        }
        UiRowStyle rs = { 0 };
        if (s->style)
            s->style(s->ctx, r, &rs);
        cells = (cells ^ (unsigned)(rs.tone << 2 | rs.highlight << 1 | rs.bold)) * 0x100000001b3ULL;
    }
    if (resized || (top == w->cells_top && n == w->cells_n && cells != w->cells_hash))
        w->gen++;
    if (resized || top != w->cells_top || n != w->cells_n || cells != w->cells_hash)
        InvalidateRect(h, NULL, FALSE);
    w->cells_hash = cells;
    w->cells_top = top;
    w->cells_n = n;
    // The selection, when the application's differs from what was applied last.
    if (w->multi) {
        unsigned long long sel = 0xcbf29ce484222325ULL;
        for (int i = 0; s->selected && i < s->rows; i++)
            if (s->selected(s->ctx, i))
                sel = (sel ^ (unsigned)i) * 0x100000001b3ULL;
        if (resized || sel != w->sel_hash) {
            ListView_SetItemState(h, -1, 0, LVIS_SELECTED);
            for (int i = 0; s->selected && i < s->rows; i++)
                if (s->selected(s->ctx, i))
                    ListView_SetItemState(h, i, LVIS_SELECTED, LVIS_SELECTED);
            w->sel_hash = sel;
        }
    } else if (resized || s->select != w->select) {
        ListView_SetItemState(h, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        if (s->select >= 0 && s->select < s->rows) {
            ListView_SetItemState(h, s->select, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(h, s->select, FALSE);
        }
        w->select = s->select;
    }
    if ((resized || s->reveal != w->reveal) && s->reveal >= 0 && s->reveal < s->rows) {
        ListView_SetItemState(h, s->reveal, LVIS_FOCUSED, LVIS_FOCUSED);
        ListView_EnsureVisible(h, s->reveal, FALSE);
    }
    w->reveal = s->reveal;
    p->applying--;

    // A row event recorded before the rows changed may name another row now.
    if (p->event.id != id || (p->event.kind != EV_SORT && p->event.gen != w->gen))
        return e;
    switch (p->event.kind) {
    case EV_SELECT: e.selected = p->event.index; break;
    case EV_SELECTION: e.selection = true; break;
    case EV_ACTIVATE: e.activated = p->event.index; break;
    case EV_SORT: e.sort = p->event.index; break;
    case EV_CONTEXT:
        e.context = p->event.index;
        e.context_at = p->event.at;
        break;
    }
    return e;
}

bool ui_list_selected(UiPane *p, UiId id, int row)
{
    Widget *w = find(p, id);
    return w && w->kind == W_LIST && w->hwnd && row >= 0 && row < w->rows &&
           (ListView_GetItemState(w->hwnd, row, LVIS_SELECTED) & LVIS_SELECTED);
}

void ui_progress(UiPane *p, UiId id, int permille)
{
    bool fresh;
    Widget *w = declare(p, id, W_PROGRESS, 0, &fresh);
    if (!w || (!fresh && w->value == permille))
        return;
    LONG_PTR style = GetWindowLongPtrW(w->hwnd, GWL_STYLE);
    if (permille < 0) {
        SetWindowLongPtrW(w->hwnd, GWL_STYLE, style | PBS_MARQUEE);
        SendMessageW(w->hwnd, PBM_SETMARQUEE, TRUE, 30);
    } else {
        if (style & PBS_MARQUEE) {
            SendMessageW(w->hwnd, PBM_SETMARQUEE, FALSE, 0);
            SetWindowLongPtrW(w->hwnd, GWL_STYLE, style & ~PBS_MARQUEE);
        }
        SendMessageW(w->hwnd, PBM_SETRANGE32, 0, 1000);
        SendMessageW(w->hwnd, PBM_SETPOS, permille > 1000 ? 1000 : permille, 0);
    }
    w->value = permille;
}

void ui_timer_start(UiPane *p, UiId id, int ms)
{
    bool fresh;
    Widget *w = declare(p, id, W_TIMER, 0, &fresh);
    if (w && !SetTimer(p->hwnd, (UINT_PTR)w->ctl, (UINT)ms, NULL))
        note_err(p, ERR_WIN32);
}

void ui_timer_stop(UiPane *p, UiId id)
{
    Widget *w = find(p, id);
    if (w && w->kind == W_TIMER)
        KillTimer(p->hwnd, (UINT_PTR)w->ctl);
}

bool ui_timer(UiPane *p, UiId id)
{
    return p->event.kind == EV_TIMER && p->event.id == id;
}

// ---- Synchronous answers -------------------------------------------------------------------

static int list_notify(UiPane *p, Msg *m)
{
    NMHDR *nh = (NMHDR *)m->lp;
    // A list passes its header's notifications on. The state is read once the header has settled.
    if (nh->code == HDN_ITEMCHANGEDW || nh->code == HDN_ENDDRAG || nh->code == HDN_ENDTRACKW) {
        HWND list = GetParent(nh->hwndFrom);
        Widget *lw = list ? widget_of(p, GetDlgCtrlID(list)) : NULL;
        if (!p->applying && lw && lw->kind == W_LIST && lw->hwnd == list && lw->column_state)
            PostMessageW(p->hwnd, WM_APP_COLUMNS, (WPARAM)lw->ctl, 0);
        return 0;
    }
    Widget *w = widget_of(p, (int)nh->idFrom);
    if (!w || w->kind != W_LIST || w->hwnd != nh->hwndFrom)
        return 0;
    switch (nh->code) {
    case LVN_GETDISPINFOW: {
        NMLVDISPINFOW *di = (NMLVDISPINFOW *)m->lp;
        if ((di->item.mask & LVIF_TEXT) && di->item.cchTextMax > 0) {
            Buf text = { 0, false, di->item.cchTextMax, di->item.pszText };
            if (w->cell && di->item.iItem >= 0 && di->item.iItem < w->rows && di->item.iSubItem >= 0 &&
                di->item.iSubItem < w->ncolumns)
                w->cell(w->ctx, di->item.iItem, di->item.iSubItem, &text);
            buf_cstr(&text);
        }
        ui_reply(m, 0);
        return 1;
    }
    case LVN_ODFINDITEMW: {
        // Type-ahead: the next row from iStart whose first column begins with the typed text.
        NMLVFINDITEMW *fi = (NMLVFINDITEMW *)m->lp;
        Str typed = fi->lvfi.flags & (LVFI_STRING | LVFI_PARTIAL) ? str_from_win32(fi->lvfi.psz, 256) : STR(L"");
        LRESULT found = -1;
        for (int k = 0; typed.len && w->cell && k < w->rows; k++) {
            BUF(text, 256);
            int row = (fi->iStart + k) % w->rows;
            w->cell(w->ctx, row, 0, &text);
            if (str_eq_nocase(str_sub(buf_str(&text), 0, typed.len), typed)) {
                found = row;
                break;
            }
        }
        ui_reply(m, found);
        return 1;
    }
    case NM_CUSTOMDRAW: {
        NMLVCUSTOMDRAW *cd = (NMLVCUSTOMDRAW *)m->lp;
        DWORD stage = cd->nmcd.dwDrawStage;
        if (stage == CDDS_PREPAINT) {
            ui_reply(m, w->style ? CDRF_NOTIFYITEMDRAW : CDRF_DODEFAULT);
            return 1;
        }
        int row = (int)cd->nmcd.dwItemSpec;
        bool sub = stage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM);
        if ((stage != CDDS_ITEMPREPAINT && !sub) || !w->style || row < 0 || row >= w->rows ||
            (ListView_GetItemState(w->hwnd, row, LVIS_SELECTED) & LVIS_SELECTED)) {
            ui_reply(m, CDRF_DODEFAULT);
            return 1;
        }
        UiRowStyle st = { 0 };
        w->style(w->ctx, row, &st);
        LRESULT r = CDRF_DODEFAULT;
        if (st.tone == UI_TONE_ACCENT || st.tone == UI_TONE_DIM) {
            cd->clrText = st.tone == UI_TONE_ACCENT ? (g_dark ? CLR_COLLAPSED_DARK : CLR_COLLAPSED_LIGHT)
                                                    : (g_dark ? CLR_DIMMED_DARK : CLR_DIMMED_LIGHT);
            r |= CDRF_NEWFONT;
        }
        if (st.highlight) {
            // The themed list fills only behind the text; each cell is filled here.
            cd->clrTextBk = g_dark ? CLR_HIGHLIGHT_DARK : CLR_HIGHLIGHT_LIGHT;
            r |= CDRF_NOTIFYSUBITEMDRAW | CDRF_NEWFONT;
            if (sub) {
                SetDCBrushColor(cd->nmcd.hdc, cd->clrTextBk);
                FillRect(cd->nmcd.hdc, &cd->nmcd.rc, (HBRUSH)GetStockObject(DC_BRUSH));
            }
        }
        if (st.bold && ui.bold) {
            SelectObject(cd->nmcd.hdc, ui.bold);
            r |= CDRF_NEWFONT;
        }
        ui_reply(m, r);
        return 1;
    }
    case LVN_ITEMCHANGED: {
        NMLISTVIEW *nl = (NMLISTVIEW *)m->lp;
        bool now = nl->uNewState & LVIS_SELECTED, before = nl->uOldState & LVIS_SELECTED;
        if (p->applying || !(nl->uChanged & LVIF_STATE) || now == before)
            break;
        if (w->multi)
            SetTimer(p->hwnd, (UINT_PTR)w->ctl, SETTLE_MS, NULL);   // a drag selects row by row
        else if (now)
            push_event(p, (Event){ w->id, EV_SELECT, nl->iItem, w->gen, { 0, 0 } });
        break;
    }
    case LVN_ODSTATECHANGED:
        if (!p->applying && w->multi)
            SetTimer(p->hwnd, (UINT_PTR)w->ctl, SETTLE_MS, NULL);
        break;
    case LVN_ITEMACTIVATE:
        if (!p->applying)
            push_event(p, (Event){ w->id, EV_ACTIVATE, ((NMITEMACTIVATE *)m->lp)->iItem, w->gen, { 0, 0 } });
        break;
    case LVN_COLUMNCLICK:
        if (!p->applying)
            push_event(p, (Event){ w->id, EV_SORT, ((NMLISTVIEW *)m->lp)->iSubItem, w->gen, { 0, 0 } });
        break;
    default:
        return 0;
    }
    ui_reply(m, 0);
    return 1;
}

int ui_common(Msg *m)
{
    UiPane *p = pane_of(m->hwnd);
    if (!p)
        return 0;
    switch (m->msg) {
    case WM_APP_UI:
        // Its fiber waits elsewhere (a popup, a dialog); ui_next posts again.
        p->posted = false;
        ui_reply(m, 0);
        return 1;
    case WM_APP_COLUMNS: {
        Widget *w = widget_of(p, (int)m->wp);
        if (w && w->kind == W_LIST && w->hwnd && w->column_state && w->ncolumns <= UI_MAX_COLUMNS) {
            int order[UI_MAX_COLUMNS];
            Buf *out = w->column_state;
            buf_clear(out);
            for (int i = 0; i < w->ncolumns; i++)
                buf_printf(out, "%ls%d", i ? L"," : L"", MulDiv(ListView_GetColumnWidth(w->hwnd, i), 96, dpi));
            buf_putc(out, L';');
            if (!ListView_GetColumnOrderArray(w->hwnd, w->ncolumns, order))
                for (int i = 0; i < w->ncolumns; i++)
                    order[i] = i;
            for (int i = 0; i < w->ncolumns; i++)
                buf_printf(out, "%ls%d", i ? L"," : L"", order[i]);
            if (out->over)
                buf_clear(out);   // a cut one would not be read back
        }
        ui_reply(m, 0);
        return 1;
    }
    case WM_TIMER: {
        KillTimer(p->hwnd, m->wp);
        Widget *w = widget_of(p, (int)m->wp);
        if (w)
            push_event(p, (Event){ w->id, w->kind == W_LIST ? EV_SELECTION : EV_TIMER, -1, w->gen, { 0, 0 } });
        ui_reply(m, 0);
        return 1;
    }
    case WM_SIZE:
        if (!p->in_frame)
            place(p);
        ui_reply(m, 0);
        return 1;
    case WM_SETFOCUS: {
        // To the first list, else the first control that takes the focus.
        Widget *to = NULL;
        for (int i = 0; i < p->order.count; i++) {
            Widget *w = p->order.items[i];
            if (w->kind == W_LIST) {
                to = w;
                break;
            }
            if (!to && w->enabled && w->kind != W_LABEL)
                to = w;
        }
        if (to)
            SetFocus(to->hwnd);
        ui_reply(m, 0);
        return 1;
    }
    case WM_COMMAND: {
        Widget *w = m->lp ? widget_of(p, LOWORD(m->wp)) : NULL;
        int code = HIWORD(m->wp);
        if (!w)
            return 0;
        if (!p->applying && (w->kind == W_BUTTON || w->kind == W_CHECK || w->kind == W_RADIO) && code == BN_CLICKED)
            push_event(p, (Event){ w->id, EV_CLICK, -1, 0, { 0, 0 } });
        else if (!p->applying && w->kind == W_EDIT && code == EN_CHANGE)
            push_event(p, (Event){ w->id, EV_CHANGE, -1, 0, { 0, 0 } });
        else if (w->kind == W_BUTTON && (code == BN_SETFOCUS || code == BN_KILLFOCUS))
            ui_redraw(p);   // which button is drawn as the default
        ui_reply(m, 0);
        return 1;
    }
    case WM_HSCROLL: {
        // From a slider: lp is its window.
        Widget *w = m->lp ? widget_of(p, GetDlgCtrlID((HWND)m->lp)) : NULL;
        if (!w || w->kind != W_SLIDER || w->hwnd != (HWND)m->lp)
            return 0;
        if (!p->applying)
            push_event(p, (Event){ w->id, EV_CHANGE, -1, 0, { 0, 0 } });
        ui_reply(m, 0);
        return 1;
    }
    case WM_NOTIFY:
        return list_notify(p, m);
    case WM_CONTEXTMENU: {
        // wp: the control; lp: the screen point, or -1 from the keyboard (then the focused row).
        HWND from = (HWND)m->wp;
        Widget *w = from ? widget_of(p, GetDlgCtrlID(from)) : NULL;
        if (!w || w->kind != W_LIST || w->hwnd != from)
            return 0;
        POINT at = { GET_X_LPARAM(m->lp), GET_Y_LPARAM(m->lp) };
        int row = -1;
        if ((int)m->lp == -1) {
            RECT ir;
            row = ListView_GetNextItem(from, -1, LVNI_FOCUSED);
            if (row >= 0 && ListView_GetItemRect(from, row, &ir, LVIR_LABEL)) {
                at = (POINT){ ir.left + S(8), (ir.top + ir.bottom) / 2 };
                ClientToScreen(from, &at);
            } else {
                row = -1;
            }
        } else {
            LVHITTESTINFO ht = { .pt = at };
            ScreenToClient(from, &ht.pt);
            row = ListView_HitTest(from, &ht) >= 0 ? ht.iItem : -1;
        }
        if (row >= 0)
            push_event(p, (Event){ w->id, EV_CONTEXT, row, w->gen, at });
        ui_reply(m, 0);
        return 1;
    }
    }
    return 0;
}

bool ui_tab_message(MSG *msg)
{
    if (msg->message != WM_KEYDOWN || msg->wParam != VK_TAB)
        return false;
    HWND parent = GetParent(msg->hwnd);
    return pane_of(parent) && IsDialogMessageW(parent, msg);
}

Err ui_theme(int dark)
{
    Err e = OK;
    if (!list_empty(&ui.panes))   // one class for every pane: its background
        SetClassLongPtrW(LIST_ENTRY(ui.panes.next, UiPane, link)->hwnd, GCLP_HBRBACKGROUND,
                         (LONG_PTR)(dark ? g_br_edit : (HBRUSH)(COLOR_BTNFACE + 1)));
    LIST_FOR(it, &ui.panes) {
        UiPane *p = LIST_ENTRY(it, UiPane, link);
        for (int i = 0; i < p->widgets.count; i++)
            if (p->widgets.items[i]->hwnd && theme_widget(p->widgets.items[i], dark) != OK)
                e = ERR_WIN32;
        if (p->tip)
            SetWindowTheme(p->tip, dark ? L"DarkMode_Explorer" : NULL, NULL);
        RedrawWindow(p->hwnd, NULL, NULL, RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
    }
    return e;
}

void ui_dpi(int from, int to)
{
    LIST_FOR(it, &ui.panes) {
        UiPane *p = LIST_ENTRY(it, UiPane, link);
        p->applying++;   // the columns' DIP widths do not change
        for (int i = 0; i < p->widgets.count; i++) {
            Widget *w = p->widgets.items[i];
            if (w->kind != W_LIST || !w->hwnd)
                continue;
            int n = Header_GetItemCount(ListView_GetHeader(w->hwnd));
            for (int c = 0; c < n; c++)
                ListView_SetColumnWidth(w->hwnd, c, MulDiv(ListView_GetColumnWidth(w->hwnd, c), to, from));
        }
        p->applying--;
        if (p->tip)
            SendMessageW(p->tip, TTM_SETMAXTIPWIDTH, 0, S(420));
    }
}

Err ui_set_font(HFONT font)
{
    LOGFONTW lf;
    if (!GetObjectW(font, sizeof lf, &lf))
        return ERR_WIN32;
    lf.lfWeight = FW_BOLD;
    HFONT bold = CreateFontIndirectW(&lf);
    if (!bold)
        return ERR_WIN32;
    if (ui.bold)
        DeleteObject(ui.bold);
    ui.font = font;
    ui.bold = bold;
    LIST_FOR(it, &ui.panes) {
        UiPane *p = LIST_ENTRY(it, UiPane, link);
        SendMessageW(p->hwnd, WM_SETFONT, (WPARAM)font, FALSE);
        for (int i = 0; i < p->widgets.count; i++) {
            Widget *w = p->widgets.items[i];
            w->text_w = -1;
            if (w->hwnd)
                SendMessageW(w->hwnd, WM_SETFONT, (WPARAM)font, TRUE);
        }
        if (!p->in_frame)
            place(p);
    }
    return OK;
}
