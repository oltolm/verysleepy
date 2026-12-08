# Phase 7: the core in C

The core (`src/core`, `src/profiler`, `src/utils`: ~6k lines of C++) becomes C23 with arenas,
behind the C API in `src/core/sleepyapi.h`. Neither the internal interfaces nor that API have to
be ported 1:1: where a simpler shape serves the GUI as well, take it, and adjust the GUI.
Same conventions as `src/gui`: `Err` codes with out params, `DEFER`, `COUNTED_BY`, counted
strings, no CRT string functions, `-fsanitize=bounds`.

## What is there

| Part | Files | Lines | C++ it leans on |
|---|---|---|---|
| Capture model | database, latesymbolinfo, export | 1.5k | wstring, map per thread, unordered_map, sort |
| API layer | sleepyapi.cpp | 1.4k | guard() try/catch, mutex, shared_ptr, map |
| Symbols | symbolinfo, dbginterface | 0.7k | wstring caches per module, vector |
| Sampling | profiler, profilerthread, debugger, processinfo, threadinfo | 1.1k | map\<CallStack,double\>, atomics, mutex, thread |
| Utils | stringutils, osutils, log, mythread, zipwriter, except, container | 0.8k | wstring, exceptions |

30 `throw`s; ~160 `std::wstring`, ~60 `std::vector`, ~30 `std::map`.

## Decisions

1. **One base library.** `src/gui/base.{c,h}` minus its GDI/window helpers moves to `src/base`;
   the core and the GUI both use it. The capture's UTF-8 text uses `Bytes`.
2. **One part at a time**, the build green after each, each part redesigned rather than
   transliterated. A part in C implements its own `sleepy_*` functions, so the remaining C++
   reaches it through `sleepyapi.h` or a small internal header of plain types, never base.h.
3. **Lifetimes by arena.** A capture owns one arena (symbols, names, addresses, call stacks);
   each query result goes into a scratch arena reset by the next query, which is what the API
   already promises ("valid until the next call"). A session owns its sampling arena; a
   picker its process list arena, double-buffered as now.
4. **Exceptions become `Err`.** The message goes where `sleepy_last_error` reads it;
   `guard()` goes with the last throw.
5. **Threads:** `CreateThread`, `SRWLOCK`, `<stdatomic.h>`.
6. **Same results, byte for byte.** Where a sum's order or an output's order came from a
   `std::map`, the C keeps that order (sorted keys), so doubles and exports don't drift.

## Stages

0. **Golden tests first** (done). A committed capture (`tests/golden/capture.sleepy`); `goldentest`
   writes every query's result for it (functions in each sort, callers, callees,
   call stacks, threads, lines, stats, with a root and a thread filter) and the four exports.
   The C++ core's output is committed as the expected text; a ctest compares. Every later
   stage must keep it identical, or change it on purpose (`--update`, the diff reviewed).
   List ties are broken by address: the order no longer comes from a hash map's.
1. **Base** (done). `src/gui/base` without its window and GDI parts is `src/base`, the library
   sleepybase. The utils (stringutils, osutils, log, mythread, zipwriter, except, container) wrap
   std types for their C++ callers, so each goes with the last caller that needs it.
2. **Capture model** (done). `capture.c` (load, minidump through dbgeng, queries, view state),
   `export.c`, `core.c` (last error, log). A capture is a Model in its own arena, swapped on a
   reload (a failed or cancelled reload keeps the old one); each kind of query result has its own
   arena; the scratch arena holds what a load or query needs on the way. `bridge.h` is what the
   C++ still calls (the session hands its file over; errors). Golden output unchanged.
3. **Symbols** (done). `symbols.c`: the dbghelp builds as function tables, the settings it
   needs, and a `Symbols` per process in its own arena (sorted modules, name and line tables);
   `symbols.h` is plain, for the sampling C++. Golden output unchanged.
4. **Sampling** (done). `sampler.c`: profiler, profilerthread and debugger, with mythread,
   zipwriter and WoW64. Call stacks sum in a table keyed by the stack's bytes (thread, depth,
   addresses) and are written in the old order; the capture goes out through miniz on a file
   handle. `sampler.h` is plain, for the C++ session; `sampler_stack` serves the picker.
5. **API layer** (done). `picker.c` (with processinfo and threadinfo), `session.c`, and in `core.c`
   the settings and the log. `sleepy_download_symbols` and the symbol engine's log are in
   `symbols.c`; a `Symbols` is reference counted for the picker's locate. `src/profiler` and
   `src/utils` are gone, and with them `guard()`, the exceptions and `bridge.h`.
6. **CMake** (done). The core builds as C23 with the GUI's warnings, and the C tests link it as
   C. C++ is left in Scintilla and Lexilla, drmingw (until phase 8), and the capture tests'
   harness and targets (`capturetest.cpp`, `spinsleep.cpp`, `spinlib.cpp`).

Each stage: golden, api_c and capture tests, `--auto` dark and light, a commit.

## Risks

- Summation order (decision 6): the golden test catches it.
- dbghelp is not thread-safe; the serialization the C++ has (one worker, the symbol lock)
  must carry over exactly.
- The sampling loop's timing: the per-sample cost must not grow (a hash insert per sample
  instead of a map insert should be cheaper; measure samples/s before and after).
