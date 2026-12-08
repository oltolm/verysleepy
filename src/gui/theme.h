// Dark Modern colours, brushes, and the subclass procs that paint the tabs and list headers.
#pragma once
#include "fiber.h"

// VS Code "Dark Modern" colours.
#define CLR_EDIT      RGB(0x1F, 0x1F, 0x1F)   // editor.background
#define CLR_MAIN      RGB(0x18, 0x18, 0x18)   // sideBar.background, tab.inactiveBackground
#define CLR_BORDER    RGB(0x2B, 0x2B, 0x2B)   // tab.border
#define CLR_FG        RGB(0xCC, 0xCC, 0xCC)   // foreground
#define CLR_TAB_ON    RGB(0xFF, 0xFF, 0xFF)   // tab.activeForeground
#define CLR_TAB_OFF   RGB(0x9D, 0x9D, 0x9D)   // tab.inactiveForeground
#define CLR_ACCENT    RGB(0x00, 0x78, 0xD4)   // tab.activeBorderTop

#define CLR_DISABLED  RGB(0x86, 0x86, 0x86)   // activityBar.inactiveForeground
#define CLR_TAB_HOT  RGB(0x1F, 0x1F, 0x1F)   // tab.hoverBackground
#define CLR_LINK      RGB(0x4D, 0xAA, 0xFC)   // textLink.foreground

// List rows the views colour themselves, dark and light (the wx palette's values).
#define CLR_COLLAPSED_DARK   RGB(0x85, 0xB6, 0xFF)   // chat.slashCommandForeground
#define CLR_COLLAPSED_LIGHT  RGB(0x26, 0x56, 0x9E)
#define CLR_DIMMED_DARK      RGB(0x9D, 0x9D, 0x9D)   // tab.inactiveForeground
#define CLR_DIMMED_LIGHT     RGB(0x86, 0x86, 0x86)   // descriptionForeground
#define CLR_HIGHLIGHT_DARK   RGB(0x5D, 0x46, 0x16)   // peekViewResult.matchHighlightBackground, on editor.background
#define CLR_HIGHLIGHT_LIGHT  RGB(0xE4, 0xCC, 0x9D)

// Light mode uses the system colours and the native controls; nothing is painted by us there
// (Light Modern's matching keys would be editor.background #FFFFFF, foreground #3B3B3B,
// tab.activeBorderTop #005FB8).

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

extern HBRUSH g_br_main, g_br_edit, g_br_border, g_br_accent, g_br_hot;

// AppsUseLightTheme from the registry: 1 for dark, 0 for light or missing.
int theme_system_dark(void);
// Sets g_dark and themes (or unthemes) every control, the class brushes and the open popup.
Err theme_apply(int dark);

LRESULT CALLBACK tab_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR);
LRESULT CALLBACK list_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR);
LRESULT CALLBACK progress_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR);

// WM_CTLCOLOR*: answers (returns 1) only in dark mode.
int theme_ctlcolor(Msg *m);
