// Native menu bar mirroring the wx window's, accelerators, the dark menu bar (undocumented
// WM_UAH* messages), dark popups (uxtheme ordinals) and the menu help in the status bar.
#pragma once
#include "fiber.h"

enum {
    IDM_NEW = 200, IDM_OPEN, IDM_SAVEAS, IDM_EXP_CSV, IDM_EXP_CALLGRIND, IDM_EXP_SPEEDSCOPE,
    IDM_EXP_FLAMEGRAPH, IDM_MINIDUMP, IDM_EXIT,
    IDM_BACK, IDM_FORWARD, IDM_STATS, IDM_COLLAPSE, IDM_RESETROOT, IDM_RESETLAYOUT, IDM_RESETFILTERS,
    IDM_DOCS, IDM_SUPPORT, IDM_ABOUT, IDM_SETROOT, IDM_ATTACH, IDM_LAUNCH, IDM_OPTIONS,
    IDM_RECENT1 = 240, IDM_RECENT9 = IDM_RECENT1 + 8
};

extern HMENU g_menu;
extern HACCEL g_accel;
extern volatile int g_menu_last;    // id of the last command a fiber ran, 0 for none
extern volatile int g_menu_count;   // how many commands they ran

// The menu bar (not yet set on a window) and the accelerator table.
Err menu_create(void);
// Enables, disables and checks items from the application state (capture, job, recent files).
void menu_update(void);
// Fills the Recent files submenu from the settings.
void menu_recent_rebuild(void);
// A fiber calls this for each command it ran (test bookkeeping).
void menu_note(int id);
// Popup menus follow the mode (uxtheme ordinals 135, 136, 133); the bar is redrawn.
void menu_theme(int dark);
// WM_UAHDRAWMENU, WM_UAHDRAWMENUITEM, and the line under the bar after WM_NCPAINT / WM_NCACTIVATE.
// Answers (returns 1) only in dark mode; never waits, so common() can call it.
int menu_common(Msg *m);
// WM_MENUSELECT: the item's help text in the status bar. Never waits.
void menu_select(Msg *m);
// Fiber: the commands that need no file or capture work (About and the file commands have their own).
Err menu_fiber(void *arg);
