// A live process's symbols through dbghelp (src/core/symbols.c). Plain types: the C++ that
// samples and saves captures calls it too.
#pragma once

#include <windows.h>
#include <dbghelp.h>
#include "sleepyapi.h"

#ifdef __cplusplus
extern "C" {
#endif

// Keeps what symbol loading needs from the settings, and loads the dbghelp builds: Dr. MinGW's,
// and Wine's when use_wine (only shipped for Wine). What is loaded stays loaded.
SleepyErr symbols_configure(const SleepySettings *settings);

// Where the symbol engine's diagnostics go (any thread); NULL: nowhere.
typedef void (*SymbolsLogFn)(SleepyStr text);
void symbols_set_log(SymbolsLogFn fn);

typedef struct Symbols Symbols;

// Opens the process and loads its modules' symbols; download: from the symbol server too.
SleepyErr symbols_load(unsigned pid, bool download, Symbols **out);
void symbols_free(Symbols *s);

// Whether the process is 64-bit (else 32-bit, under WoW64).
bool symbols_is64(Symbols *s);

// One step of StackWalk64 in the process, with the handle dbghelp knows it by.
bool symbols_walk(Symbols *s, DWORD machine, HANDLE thread, STACKFRAME64 *frame, void *context);

// The strings returned stay valid until the next call on s.
// The module's name, without its extension; empty when the address is in none.
SleepyStr symbols_module(Symbols *s, unsigned long long address);
// The function's name ("[address]" when unknown), its source file and line.
SleepyStr symbols_function(Symbols *s, unsigned long long address, SleepyStr *file, int *line);
// A minidump of the process in a temporary file, for the caller to delete.
SleepyErr symbols_save_minidump(Symbols *s, SleepyStr *path);

#ifdef __cplusplus
}
#endif
