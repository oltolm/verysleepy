// Popup windows driven by the calling fiber (no nested modal loop): the About box and messages.
#pragma once
#include "fiber.h"

enum { POPUP_ABOUT, POPUP_INFO, POPUP_ERROR };

// Shows a popup over the main window and waits until it is closed. About: heading is the bold
// line and body is SysLink markup. The others: body is plain text, lines separated by \r\n.
void popup(int kind, Str title, Str heading, Str body);
// Fiber: the About command.
Err about_fiber(void *arg);
int popup_common(Msg *m);   // the popup's link clicks and its DPI change
