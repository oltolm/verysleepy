// Immediate-mode widgets over native controls.
//
// A pane is a child window holding controls; one fiber drives it by declaring them each frame:
//
//     for (;;) {
//         ui_begin(p);
//         ui_row(p, UI_PX(30), UI_PAD);
//         if (ui_edit(p, ui_id(STR(L"filter")), &filter, STR(L"Filter"), STR(L"")))
//             ...;
//         ui_row(p, UI_GROW, 0);
//         UiListEvent e = ui_list(p, ui_id(STR(L"functions")), &spec);
//         ...
//         ui_end(p);
//         ...                                   (modal work the frame asked for: menus, dialogs)
//         if (ui_next(p, UI_NO_WANTS, NULL) != OK)
//             return OK;                    (the fiber was cancelled)
//     }
//
// Controls persist between frames, keyed by id; a call creates its control the first time, and
// controls a frame does not declare are hidden. What a control shows comes in one of three ways:
//
// - Declared: each frame says it again (text, a check box's state, a list's rows). The layer
//   changes the control only where the declaration differs from what it applied last, never
//   because the control differs from it. Settings marked "fixed when made" count only the first
//   time.
// - The user's: what the user changes in a control stays as the user left it until a frame
//   returns it as that frame's event (one per frame), or the app asks (ui_list_selected). A value
//   both sides change (a check box, a slider, an edit) is written back to the app's variable in
//   that frame, and is the app's declaration from then on; a change still queued is never undone.
// - Commands: what the app did, or wants done once (ui_focus, ui_list_reselect, the timers), is
//   noted and applied by the next frame (the current one, for a command given during a frame,
//   except ui_list_reselect after its ui_list); the command asks for that frame.
//
// The layer answers the synchronous messages itself (list rows, colours, type-ahead, sizing)
// through a list's callbacks, and drops the notifications its own changes cause, so the
// application never sees them.
#pragma once
#include "fiber.h"

typedef struct UiPane UiPane;
typedef unsigned long long UiId;

typedef struct { int kind, value; } UiSize;
enum { UI_SIZE_FIT, UI_SIZE_PX, UI_SIZE_GROW, UI_SIZE_PCT };
#define UI_FIT ((UiSize){ UI_SIZE_FIT, 0 })          // the content's natural size
#define UI_PX(dip) ((UiSize){ UI_SIZE_PX, (dip) })    // fixed, in DIPs
#define UI_GROW ((UiSize){ UI_SIZE_GROW, 0 })         // what is left, shared evenly
#define UI_PCT(n) ((UiSize){ UI_SIZE_PCT, (n) })      // n percent of the row, less its padding and gaps
#define UI_NO_WANTS ((Wants){ 0, NULL })
enum { UI_PAD = 1 };   // ui_row: margins at the sides and gaps between the controls

// ---- Setup ---------------------------------------------------------------------------------

Err ui_init(HINSTANCE inst);
void ui_shutdown(void);
// A pane as a child of parent with the control id ctl; hidden until its parent's layout shows it.
Err ui_pane_create(HWND parent, int ctl, Str name, UiPane **out);
void ui_pane_destroy(UiPane *p);
HWND ui_pane_hwnd(const UiPane *p);

// Synchronous answers for the panes: list rows and colours, sizing, focus. From common(); never waits.
int ui_common(Msg *m);
// Tab and Shift+Tab between a pane's controls; true when the message was used.
bool ui_tab_message(MSG *msg);
// Themes (or unthemes) every pane and control; never waits.
Err ui_theme(int dark);
// The font of every control, and its bold variant for list rows that ask for it.
Err ui_set_font(HFONT font);
// A DPI change (dpi is already to): the lists' columns are scaled, keeping their DIP widths.
void ui_dpi(int from, int to);
// The MSAA name of a window whose text is not its name.
void ui_acc_name(HWND h, Str name);

// ---- Frames --------------------------------------------------------------------------------

UiId ui_id(Str name);

void ui_begin(UiPane *p);
// Lays out and shows the frame; its event is spent.
void ui_end(UiPane *p);
// Waits for the pane's next input, a ui_redraw, or a message matching extra (at most 16). NULL:
// the pane's own (the next frame reads it); otherwise the extra message, which the caller may
// ui_reply to.
// Waits for the next frame (its event, if any, is what the declarations return) or for one of
// extra, which is then in *out (NULL otherwise; out may be NULL without extra). ERR_CANCELLED
// once the fiber is cancelled.
[[nodiscard]] Err ui_next(UiPane *p, Wants extra, Msg **out);
// Asks for another frame (the state it shows changed). Never waits; any fiber may call it, but a
// frame must not call it unconditionally on its own pane.
void ui_redraw(UiPane *p);
// The first failure since the last call (a control could not be created, an arena is full).
Err ui_err(UiPane *p);

// Starts a row; the controls declared next go into it, left to right.
void ui_row(UiPane *p, UiSize height, int flags);
// A column in the row, width wide (UI_FIT: its widest control): the controls declared next go
// into it, top to bottom from its top, until ui_stack_end or the next row.
void ui_stack_begin(UiPane *p, UiSize width);
void ui_stack_end(UiPane *p);
// The width of the next control (default: text controls UI_FIT, edits and lists UI_GROW).
void ui_width(UiPane *p, UiSize width);
// Whether the controls declared next are enabled; ui_begin sets it to true.
void ui_enabled(UiPane *p, bool on);
// The tooltip of the control declared next ('\n' breaks a line); a control declared without one has none.
void ui_tip(UiPane *p, Str text);
// The icon of the button declared next: a PNG in the resources (RCDATA), scaled for the DPI. only:
// the icon alone, the text staying the button's name for screen readers; give it a tooltip.
void ui_icon(UiPane *p, int icon, bool only);
// The button declared next is the pane's default, drawn so while no other button has the focus.
void ui_default(UiPane *p);
// Gives the control the keyboard focus at the end of the frame, if that frame declares it.
void ui_focus(UiPane *p, UiId id);

// ---- Controls ------------------------------------------------------------------------------

void ui_label(UiPane *p, UiId id, Str text);
bool ui_button(UiPane *p, UiId id, Str text);               // true: clicked
bool ui_check(UiPane *p, UiId id, Str text, bool *on);      // true: the user toggled it; *on is the new state
// A radio button; the caller keeps the group's choice. true: the user chose this one (it was not on).
bool ui_radio(UiPane *p, UiId id, Str text, bool on);
// A horizontal slider over lo..hi. true: the user moved it; *value is the new position. lo, hi
// and name are fixed when made.
bool ui_slider(UiPane *p, UiId id, int *value, int lo, int hi, Str name);
// One line of text. The control shows *text and holds at most text->cap - 1 characters. true:
// the user changed it, and *text is what it holds now. name: for screen readers; cue: shown while
// empty. text->cap, name and cue are fixed when made.
bool ui_edit(UiPane *p, UiId id, Buf *text, Str name, Str cue);

// width in DIPs, 0 for the last column: it fills the list; right: numbers
typedef struct { Str title; int width; bool right; } UiColumn;

enum { UI_TONE_NORMAL, UI_TONE_ACCENT, UI_TONE_DIM };
typedef struct { int tone; bool highlight; bool bold; } UiRowStyle;

// An owner-data report list: the rows stay with the application, which the layer asks through
// cell and style while painting. Both are called from common(): they must not wait, and ctx
// must stay valid while the list exists.
typedef struct {
    Str name;                                      // for screen readers; fixed when made
    int ncolumns;
    const UiColumn *columns COUNTED_BY(ncolumns);  // compared by address: keep them in static tables
    bool multi;                                    // several rows can be selected; fixed when made
    int rows;
    // The native list selects on the user's input itself, and an owner-data list cannot be stopped
    // (it sends no LVN_ITEMCHANGING). So it keeps the user's selection and scroll, and applies the
    // selection below and reveal only when it is made, when rows changes, or after ui_list_reselect.
    int select;                                    // single: the row to select, -1 for none
    bool (*selected)(void *ctx, int row);          // multi: whether the row is selected
    int reveal;                                    // the row to scroll to and mark focused, -1 for none
    int sort_col;                                  // the header arrow, -1 for none
    bool sort_asc;
    void (*cell)(void *ctx, int row, int col, Buf *out);
    void (*style)(void *ctx, int row, UiRowStyle *out);   // NULL: plain rows
    void *ctx;
    // The column widths (DIPs) and order as text, "w,w,...;c,c,..." (c: the column shown at each place):
    // applied when the columns are made, rewritten whenever the user resizes or moves one. NULL: not kept.
    Buf *column_state;
} UiList;

typedef struct {
    int selected;       // single: the row the user selected, -1 for none
    bool selection;     // multi: the user changed the selection and it settled; see ui_list_selected
    int activated;      // double click or Enter on a row, -1 for none
    int sort;           // the header column clicked, -1 for none
    int context;        // a context menu asked for on this row, -1 for none
    POINT context_at;   // where to show it, in screen coordinates
} UiListEvent;

UiListEvent ui_list(UiPane *p, UiId id, const UiList *spec);
bool ui_list_selected(UiPane *p, UiId id, int row);
// The app moved the selection: the next frame's ui_list applies its select (or selected) and reveal.
void ui_list_reselect(UiPane *p, UiId id);

// A progress bar: permille 0..1000, or -1 for one that moves without a known end.
void ui_progress(UiPane *p, UiId id, int permille);

// One-shot timers on the pane, started and stopped when the frame ends (the last command counts);
// one being stopped fires no more. ui_timer is true in the frame after it fired.
void ui_timer_start(UiPane *p, UiId id, int ms);
void ui_timer_stop(UiPane *p, UiId id);
bool ui_timer(UiPane *p, UiId id);

// The control's window, for the tests and for native messages the layer does not offer (an
// edit's selection, autocompletion); NULL before its first frame.
HWND ui_hwnd(UiPane *p, UiId id);
