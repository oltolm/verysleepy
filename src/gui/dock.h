// Docking: pages in tab groups, arranged as a tree of splits over an area of a host window. Tabs
// are dragged within and between groups, or to a group's edge to split it; splitters are dragged;
// F6 and Ctrl+Alt+arrows work from the keyboard. A dock can live in a page of another: together
// they hold every page once, and tabs move between them; an empty one stays, a place to drop
// tabs. The arrangement is saved as one string.
#pragma once
#include "fiber.h"

typedef struct Dock Dock;

enum { DOCK_MAX_GROUPS = 4, DOCK_MAX_PAGES = 12, DOCK_TEXT_MAX = 256 };   // DOCK_TEXT_MAX: the Buf for dock_format

// A default arrangement as code: TABS a group of pages, the first in front; BESIDE and STACKED
// two arrangements, the first taking frac of the length.
typedef struct DockSpec {
    int vertical;
    float frac;
    const struct DockSpec *first, *second;
    int page[DOCK_MAX_PAGES], n;
} DockSpec;
#define TABS(...) (&(const DockSpec){ .page = { __VA_ARGS__ }, .n = sizeof((int[]){ __VA_ARGS__ }) / sizeof(int) })
#define BESIDE(f, a, b) (&(const DockSpec){ .frac = (f), .first = (a), .second = (b) })
#define STACKED(f, a, b) (&(const DockSpec){ .vertical = 1, .frac = (f), .first = (a), .second = (b) })

// The outermost dock, over host. pages are every dock's; their windows move to the host of the
// dock that shows them. relayout is called when the docks change themselves (a tab, a drag, a
// key), so the owner lays out around this dock and calls dock_place.
[[nodiscard]] Err dock_create(HWND host, const Page *pages, int npages, const DockSpec *spec, void (*relayout)(void),
                              Dock **out);
// A dock filling page's window, which is its host, following its size. Its spec's pages are not
// in any other dock's.
[[nodiscard]] Err dock_nest(Dock *outer, int page, const DockSpec *spec, Dock **out);
void dock_place(Dock *d, RECT area);   // the outermost dock, in its host's client coordinates
void dock_relayout(Dock *d);           // every dock d is with; after dock_reset or dock_parse
void dock_set_font(Dock *d, HFONT font);

// Layout string: a split <H|V><d.dd>(<node>|<node>), H side by side and V stacked, d.dd the first
// node's share (0.10-0.90); or a group, page titles separated by commas, the active one followed
// by '*', a page holding a dock by its arrangement in brackets ([] when empty). Every page appears
// once. Example: V0.67(H0.67(Functions*|Averages*[V0.50(Called From*|Child Calls*)])|Source*,Log).
// These are for every dock d is with.
void dock_reset(Dock *d);
[[nodiscard]] Err dock_format(const Dock *d, Buf *out);
[[nodiscard]] Err dock_parse(Dock *d, Str s);      // changes the docks only on OK

// To the front of its group, and the pages holding its dock to theirs, unless that hides the page
// with the keyboard focus (force: even then). Whichever dock with d has it.
void dock_show_page(Dock *d, int page, bool force);
// From common(): the cursor over a splitter, tab changes, tab presses, the host's size. Never waits.
int dock_common(Dock *d, Msg *m);
// Fiber, arg the dock: the drags started on its host.
Err dock_fiber(void *arg);
// F6 / Shift+F6 to the next group, Ctrl+Alt+arrow to move a splitter, from the group with the
// keyboard focus; false when that is not in the dock or nothing moves.
bool dock_key(Dock *d, int vk, bool back);

// For the tests, and the first focus. Groups are in no particular order.
int dock_groups(const Dock *d);
int dock_front(const Dock *d, int group);           // the page in front
HWND dock_strip(const Dock *d, int group);          // its tab control
RECT dock_strip_rect(const Dock *d, int group);
RECT dock_group_rect(const Dock *d, int group);
RECT dock_area(const Dock *d);
RECT dock_splitter_rect(const Dock *d);             // the outermost split's; empty without one
float dock_frac(const Dock *d);                     // the outermost split's share
