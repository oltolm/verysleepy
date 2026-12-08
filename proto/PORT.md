# Port plan: Very Sleepy GUI from wxWidgets to the fiber/Win32 design

Overall goal: a mostly self-contained profiler. Dependencies are vendored and cut to what we
use; outside the tree there is only Windows (Win32, dbgeng, Microsoft's dbghelp behind our DLL).

Goal of this plan: drop wxWidgets entirely. The prototype in `proto/fiberui` (fibers + dispatcher, Clay layout,
own dark mode, docking, layout persistence; ~1.8k lines of C) becomes the GUI foundation.

## What exists today

- GUI: `src/wxProfilerGUI`, ~8.7k lines of C++ in 37 files.
  - Main window (`mainwin.cpp`, 1.4k): menus, three wxAUI areas, filters (wxPropertyGrid), status
    gauge, back/forward history, set/reset root, exports.
  - Views: function list (`proclist`), callers/callees (`CallstackView`), per-thread samples
    (`threadsview`), source (`sourceview`: wxStyledTextCtrl/Scintilla, C++ lexer, per-line
    sample margin), log (`logview`).
  - Dialogs/windows: thread picker (process + thread lists), launch, options, capture progress
    (with pause), about.
  - Services: wxConfig (settings), wxFileHistory (recent files), wxFileDialog/wxDirDialog,
    wxLaunchDefaultBrowser, wxTimer.
- wx inside non-GUI code:
  - `wxProfilerGUI/database.cpp` (54 refs): loading `.sleepy` files — a **zip archive** read with
    wxZipInputStream/wxTextInputStream; wxString throughout.
  - `wxProfilerGUI/profilergui.cpp` (94 refs): app startup, command line, capture flow, saving
    `.sleepy` (wxZipOutputStream), wxProgressDialog.
  - `profiler/profilerthread.cpp` (18), `profiler/symbolinfo.cpp` (8), a few in `utils/`:
    wxLog*, temp files, wxString.
  - Exports (CSV, Callgrind, speedscope, flamegraph) live in `mainwin.cpp`, i.e. in the GUI.

## Decisions (2026-12-06)

1. **Core language during the port:** the GUI is written in C over the existing C++ core through
   a small `extern "C"` API. The core moves to C with arenas later (phase 7).
2. **`.sleepy` zip I/O without wx:** vendor miniz (single C file, MIT).
3. **Source view:** Scintilla + Lexilla, used directly (no wx wrapper). They are C++,
   linked statically (C++ runtime too). Not vendored: we still hope to find a small replacement.
   CMake downloads a pinned upstream release of each at configure time and builds static
   libraries (MSYS2's SciTE package has only DLLs). Our C code only creates the `Scintilla` window class and talks to it with
   `SCI_*` messages (or the direct function from `SCI_GETDIRECTFUNCTION`), so no C++ leaks into
   the GUI. Same features as today: C++ lexer, line numbers, per-line sample counts in a
   right-aligned text margin (`SC_MARGIN_RTEXT`), hot-line markers. Dark/light by setting the
   style colours; scrollbars via `SetWindowTheme`. Prototyped in `proto/fiberui/source.c`
   (Scintilla 5.7.0 + Lexilla 5.6.0, pinned in `deps.sh`; ~50k lines of C++, Lexilla trimmed to
   the C++ lexer; prototype exe 2.4 MB stripped). Accessibility: none on Win32 (no MSAA/UIA provider; a
   screen reader sees a Pane and the caret) — open question for the parity pass in phase 6.
4. **Menu bar in dark mode:** native `HMENU` bar drawn dark via the undocumented
   `WM_UAHDRAWMENU`/`WM_UAHDRAWMENUITEM` (prototyped in `proto/fiberui/menu.c`, works on
   10.0.26300; falls back to the light system bar if Windows changes them). Popups stay
   system-drawn, dark via uxtheme ordinals 135/136/133 (Windows' dark palette, not Dark Modern;
   decided 2026-12-06).
5. **Settings storage:** registry, same keys as wxConfig uses now, so settings and recent files
   carry over.

## Phases

Each phase ends with a working build; the wx GUI keeps shipping until phase 6.

1. **Core without wx** (C++ still). Replace wxString with `std::wstring` or a counted string at
   the boundaries, wx file/temp/log calls with Win32/CRT, zip I/O per decision 2, progress via a
   callback instead of wxProgressDialog. Move the four exports out of `mainwin.cpp` into the core.
   Define the C API the new GUI uses: open/save capture, start/attach/stop profiling, query
   functions/callers/callees/threads/source lines, set root, filters, exports.
   `tests/` keep passing; the wx GUI is switched to the same core API.
   Before phase 3, two small prototypes in `proto/fiberui`: the dark UAH menu bar (decision 4)
   and the Scintilla source view, dark and light, with sample counts in the margin (decision 3).
2. **GUI foundation in the tree.** Move `proto/fiberui`'s fiber, layout, theme modules into
   `src/gui/` (C23), new CMake target `verysleepy-ng` beside the wx one. Native menu bar,
   accelerators, status bar, settings + recent files, file dialogs (`IFileDialog`).
3. **Main views.** Function list (owner-data, sortable columns, filter box), callers and callees,
   per-thread samples, log, source view per decision 3. Selection drives the other views;
   back/forward history and set/reset root. Docking groups as in the prototype; default layout
   matching today's.
4. **Capture flow.** Thread picker (process and thread lists, refresh), launch dialog, capture
   window with progress and pause, options dialog. Each dialog is a fiber-driven popup like the
   prototype's About box.
5. **Files and extras.** Open/save `.sleepy`, recent files, exports, minidump symbols, filters
   panel (replacing wxPropertyGrid with plain edit controls), statistics view, help links
   (`ShellExecuteW`), command line options (same as today's).
6. **Switch over.** Parity check against the wx GUI (checklist from its menus and views),
   accessibility pass (Narrator/Inspect on every view), dark/light, DPI. Then delete
   `src/wxProfilerGUI`, drop wx from CMake and the MSYS2 dependency; retire the local wx patches.
   Done 2026-12-07: the new GUI is sleepy.exe/sleepy.com; `proto/PARITY.md` records what differs.
7. **Later: core to C with arenas** (idea 1), behind the same C API so the GUI doesn't change.
8. **Later: symbol DLL without drmingw** (idea 4). Vendor mgwhelp, dwarfstack and libdwarf into
   `thirdparty/` and drop the drmingw submodule. Keep mgwhelp whole: it implements the entire
   dbghelp interface, used or not. Cut dwarfstack and libdwarf to what mgwhelp needs, and convert
   all three to C with arenas/pools (same arena design as phase 7). The DLL keeps its dbghelp interface: it answers DWARF itself and forwards the rest
   (CodeView/PDB) to Microsoft's dbghelp, and the core keeps calling dbghelp.

## Rough size

- Phase 1: a few hundred lines changed in the core, plus zip I/O (0.5–1k if written ourselves).
- Phases 2–5: the wx GUI is 8.7k lines of C++; expect roughly 5–7k lines of C on top of the
  ~1.8k-line foundation, since wx plumbing (event tables, sizers, wxAUI) disappears and lists are
  owner-data.

## Risks

- Dark menu bar (decision 4) has no documented API.
- Scintilla/Lexilla are a C++ build dependency, linked statically, and the largest outside piece;
  keep them behind the window-message interface so a smaller replacement can drop in. Their screen-reader support is weaker than native controls'.
- Capture-time UI runs while the profiler thread samples; keep the UI-to-core calls non-blocking
  (results posted back as `WM_APP_*` messages to the waiting fiber).
