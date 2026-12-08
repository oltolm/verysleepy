// File and folder dialogs on IFileDialog (COM called from C through the vtables).
#pragma once
#include "base.h"

enum { FD_OPEN, FD_SAVE, FD_FOLDER };

typedef struct {
    int kind;
    Str title;
    Str default_name;     // the name offered when saving
    Str default_ext;      // without the dot; added when the user types none
    Str filter_name;      // e.g. "Very Sleepy Profiles (*.sleepy)"; empty: no filter
    Str filter_spec;      // e.g. "*.sleepy"
    bool all_files;       // "All files (*.*)" after it
} FileDialog;

// OK: *out is the chosen path. ERR_CANCELLED: the user cancelled. Modal: the owner is disabled while it shows.
Err filedlg_run(HWND owner, const FileDialog *d, Path *out);
