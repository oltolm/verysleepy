// Popup windows driven by the calling fiber (no nested modal loop): the About box and messages,
// and resizable dialogs holding one ui pane (the picker, launch and capture windows).
#pragma once
#include "fiber.h"
#include "ui.h"

enum { POPUP_ABOUT, POPUP_INFO, POPUP_ERROR };

// Shows a popup over the newest pane dialog, else the main window, and waits until it is closed. About: heading is the bold
// line and body is SysLink markup. The others: body is plain text, lines separated by \r\n. /q: no
// POPUP_ERROR.
void popup(int kind, Str title, Str heading, Str body);
// Fiber: the About command.
Err about_fiber(void *arg);
int popup_common(Msg *m);   // the popup's link clicks and its DPI change

// A dialog holding one pane, which the calling fiber drives with ui frames. Its window gets
// WM_CLOSE (the caption's X, Esc), WM_COMMAND IDOK (Enter outside a list or button) and IDC_DIALOG_REFRESH (F5) for the
// fiber to want; nobody else closes it. modal: the owner is disabled while it is open.
typedef struct {
    Link link;          // in the open dialogs
    HWND hwnd, owner;
    UiPane *pane;
    bool modal;
} Dialog;

extern HWND volatile g_pane_dialog;   // the newest open one, NULL for none
// Opens and shows it at w x h DIPs, centred on the owner.
[[nodiscard]] Err dialog_open(HWND owner, Str title, int w, int h, bool modal, Dialog *out);
void dialog_close(Dialog *d);
int dialog_common(Msg *m);       // sizing, focus and DPI of the dialogs; never waits
void dialog_theme(int dark);     // the captions
// From the message pump: Tab, Esc and Enter in a dialog; true when the key was used.
bool dialog_key(MSG *msg);
