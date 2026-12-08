// Suggestions under an edit, as the shell's autocomplete shows them (wx's TextEntry::AutoComplete).
// The shell reads them on a worker thread through IEnumString; a snapshot that never changes is
// swapped in whole, under the lock.
#pragma once
#include "base.h"

typedef struct CompleteNames CompleteNames;
typedef struct Completion {
    IEnumString iface;          // first: the object the shell holds
    SRWLOCK lock;               // names and cursor
    CompleteNames *names;       // NULL: none
    int cursor;                 // the slot Next continues after, -1 at the start
    IAutoComplete2 *ac;         // NULL until attached
} Completion;

extern IEnumStringVtbl complete_vtbl;
#define COMPLETION_INIT { .iface = { &complete_vtbl }, .lock = SRWLOCK_INIT, .cursor = -1 }

// The shell's autocomplete on edit, suggesting what c holds (UI thread).
[[nodiscard]] Err complete_attach(Completion *c, HWND edit);
// Suggests names, and also each part between any of the characters in seps; repeats and empty
// ones left out.
[[nodiscard]] Err complete_set(Completion *c, const SleepyStrings *names, Str seps);
// --auto: whether the suggestion list shows.
bool complete_dropped(Completion *c);
