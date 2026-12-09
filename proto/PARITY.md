# Parity with the wx GUI

What the wx GUI (`src/wxProfilerGUI`) does that a user can see, one line each, for phase 6.
References are `file:line` in that folder. Marks: `[x]` the new GUI does it, `[~]` it does it
differently (a note says how), `[ ]` missing, `[-]` dropped on purpose.

The main difference behind many `[~]`: the main window comes first, and the picker, Launch,
Options and the capture window are dialogs over it. The picker has no menu of its own; Open,
Recent, Launch, Options, Exit and Help are the main window's. Progress shows in the status bar, not in dialogs.

## 0. Startup and the app

- [x] App icon on every frame (profilergui.cpp:439, mainwin.cpp:116, threadpicker.cpp:89)
- [~] No target on the command line: the picker (profilergui.cpp:365-423) — over the empty main window; closing it keeps the app open
- [~] A capture that fails to start: "Error: <msg>" box titled "Profiler Error", then a new picker (profilergui.cpp:417-421) — titled "Very Sleepy", no "Error: ", also logged
- [~] Quit, or a capture aborted from the picker, exits (profilergui.cpp:600-601) — an abort goes back to the picker
- [~] After a capture or an open: load with a modal progress dialog, then the main window (profilergui.cpp:346-361, 617-625) — status bar progress, Esc cancels
- [x] Main window title "Very Sleepy - <capture path>" (profilergui.cpp:355)
- [x] Loading collapses OS calls per `MainWinCollapseOS` (default 1) (profilergui.cpp:618)
- [~] Load progress: titled with the app name, core's message, pulses when the total is 0 (profilergui.cpp:330-343) — in the status bar
- [~] Log: errors pop up in GUI mode; stderr on a command-line run (profilergui.cpp:554-558) — the core's errors go to the Log page, never pop up; /r and /a also write to the console
- [~] Info messages dropped during a GUI capture, kept for a command-line one (profilergui.cpp:104, 210) — always kept, in the Log page
- [~] `SLEEPY_SILENT_CRASH` suppresses crash dialogs, else a crash handler (release) (profilergui.cpp:427-434) — in every build; the crash handler was MSVC's only (`cbStartup`), so none
- [~] Appearance Light/Dark/System applied at startup; a change in Options takes a restart (profilergui.cpp:453-466) — applies at once
- [x] The locale is left alone (profilergui.cpp:167-179)

### Command line (profilergui.cpp:51-79, 645-754)

- [x] `/h`, `/?` usage
- [x] `/r:<cmd>` run and profile
- [x] `/a:<pid>` attach; not a number: "Not valid process id: <x>"
- [x] `/i:<file>` or a bare argument: load
- [x] `/o:<file>` save and exit without the GUI; a loaded file is copied
- [x] `/d:N` delay, out of range: "Delay must be between 0 and %d seconds."
- [x] `/t:N` time limit, below 1: "Capture time must be at least 1 second."
- [x] `/q` quiet
- [x] `--wine` / `--mingw` DbgHelp engine
- [x] `/mt`, `/mbt` main or busiest thread
- [x] `/thread:1,2,3`, needs `/a`; malformed ID error; duplicates removed
- [x] `/r` with `/i`: usage; `/r` with `/a`: "/r and /a cannot be used together."
- [x] `/minidump:N`, `/samplerate:N` (1..100), `/cpuonly`, `/symsearchpath:`, `/symcachedir:`, `/usesymserver[-]`, `/symserver:`: override without saving; Options greys those controls

### Settings (profilergui.cpp:444-451, 468, 629-643)

- [x] `SymbolSearchPath` "", `UseSymbolServer` 1, `SymbolServer` msdl, `SymbolCache` local data dir, `UseWine` 0, `Appearance` 2, `SaveMinidump` -1, `SpeedThrottle` 100
- [x] Recent files, up to 9, `file1..fileN`

## 1. Picker (threadpicker.cpp, processlist.cpp, threadlist.cpp)

- [~] Modal, titled "Very Sleepy", app icon; 80% of the display, centred; close = quit (threadpicker.cpp:86-89, 214-217, 268-271) — "Very Sleepy - Profile", 900x520 DIP; close goes back to the main window
- [~] File > Open... Ctrl-O (threadpicker.cpp:92, 234-242) — the main window's menu, once the picker is closed
- [~] File > Launch... Ctrl-N (threadpicker.cpp:93, 296-314) — the main window's File > Launch... Ctrl-L; Ctrl-N starts a new instance
- [~] File > Recent files, disabled when empty; a missing file is dropped silently (threadpicker.cpp:94-103, 220-232) — the main window's; a missing file is logged
- [~] File > Exit Alt-X (threadpicker.cpp:105) — the main window's
- [~] Tools > Refresh F5 (threadpicker.cpp:108) — the button and F5
- [~] Tools > Download Symbols (threadpicker.cpp:109) — the button
- [~] Tools > Options... (threadpicker.cpp:110-111) — the main window's Tools > Options...
- [~] Help > Documentation F1, Support, About... (threadpicker.cpp:114-117) — the main window's
- [~] Labels "Select a process to profile:" and "Select thread(s) to profile: (CTRL-click for multiple)" (threadpicker.cpp:165-170) — "(Ctrl+click for several):"
- [x] Bottom row: Refresh, Download, [x] "Profile for set time (s)" + field, Profile All, Profile Selected (threadpicker.cpp:184-194)
- [x] Button tooltips: Refresh, Download, Profile Selected, Profile All, the time field (threadpicker.cpp:138-182)
- [~] Download: progress "Downloading symbols...", busy cursor; reloads symbols and threads; errors in a "Profiler Error" box (processlist.cpp:84-123) — progress in the picker; the threads are read again; errors in the status line and the log
- [x] Profile Selected disabled until a thread is selected (threadlist.cpp:81-90)
- [x] Profile All is the default button, enabled when there are threads (threadpicker.cpp:143-149)
- [x] Profile Selected with nothing selected: all listed threads, no follow (threadpicker.cpp:244-250, 387-393)
- [x] Profile All follows threads started later (threadpicker.cpp:252-258, 370)
- [x] Double-click/Enter on a process or thread row: as Profile Selected (threadpicker.cpp:260-266)
- [x] Time limit check toggles the field; default 100, 1..INT_MAX, disabled at first (threadpicker.cpp:152-159, 331-341)
- [x] The time limit applies to attach and launch; not saved (threadpicker.cpp:376-383)
- [~] The log at the bottom of the picker (threadpicker.cpp:197-198) — a status line; the log is the main window's page

### Process list

- [~] Columns Process 270, Type 45, CPU 50, Total CPU 70, PID 50 (processlist.cpp:42-70) — "Name", Type 50, PID 60
- [x] Cells: name; "64-bit"/"32-bit"; "%i%%" or "-"; "%0.1f s" or "-"; "%u" (processlist.cpp:238-272)
- [~] Sort: CPU descending at first; same column toggles; new column ascending for Process and PID, else descending (processlist.cpp:73, 222-236) — PID starts descending
- [x] Name compares case-insensitively; Type then CPU (processlist.cpp:188-220)
- [~] 1 s timer updates CPU figures and the thread list; no re-sort; skipped while a menu is open (processlist.cpp:166-186) — skipped while Refresh, Download or a symbol load runs; re-sorts
- [~] Refresh selects the process named in `PrevProcess` (never written) (processlist.cpp:274-327) — on the first refresh; written when profiling starts
- [~] Selecting a process loads its symbols (busy cursor) and lists its threads (processlist.cpp:125-138) — on the worker, "Loading symbols..." in the status line
- [x] Column widths and order saved as "ProcessPickerList"

### Thread list

- [~] Multi-select; columns Location 270, CPU 50, Total CPU 70, TID 50, Thread Name 150 (threadlist.cpp:48-70) — Location 220, "ID" 60, "Name" 140
- [x] Cells as the process list's; Location "-" when unknown (threadlist.cpp:168-196)
- [~] Sort: CPU descending at first; new column ascending only for Location; case-sensitive text (threadlist.cpp:112-162) — Location and Name ascending, case-insensitive
- [x] Re-sorted every second, the selection kept (threadlist.cpp:141-146)
- [~] At most 1000 threads, Location for the first 100 (threadlist.cpp:34-35) — every thread listed (the list is virtual); Location for the first 100
- [x] Location: the function at the thread's IP, collapsed through OS modules (threadlist.cpp:258-322)
- [x] "Thread %lu is left suspended" logged once (threadlist.cpp:300-311)
- [x] Column widths and order saved as "ThreadPickerList"

## 2. Launch dialog (launchdlg.cpp)

- [x] Title "Launch an EXE", centred
- [x] "Enter a command to execute, with any additional arguments." + field + "..."
- [x] "Working directory." + field + "..."
- [x] Command "...": file dialog, *.exe and *.*; replaces the field with the quoted path
- [~] Directory "...": folder dialog "Choose working directory" — "Choose the working directory"
- [~] Launch (default) and Cancel; an empty command is not checked — an empty command is ignored
- [x] Prefilled from `PrevLaunchPath` (selected, focused) and `PrevLaunchCwd`; saved on Launch
- [x] Launch uses the `/d` delay

## 3. Options (optionsdlg.cpp)

- [x] Title "Options", centred
- [x] Appearance: Light, Dark, System
- [~] Symbol search path list with Add (folder dialog), Remove, Up, Down, enabled per selection; tooltips; the buttons stacked beside the list — a list with one column under a Directory header
- [x] Use symbol server; cache folder picker; server field; both enabled with the check
- [x] MinGW DbgHelp engine: Wine, Dr. MinGW, with tooltips
- [x] Save minidump after N seconds; field enabled with the check; tooltips
- [x] Sample rate: explanation and a 1..100 slider, ticks every 10
- [x] OK, Cancel
- [x] Controls overridden on the command line are disabled
- [x] OK saves the values not overridden and applies them

## 4. Capture window (capturewin.cpp, profilergui.cpp:200-325)

- [x] Title "Very Sleepy - profiling", "Very Sleepy - paused" while paused
- [x] Status "Waiting..."; gauge
- [x] Pause toggle (pause/go icons)
- [x] Skip, shown with a delay, disabled once clicked, hidden after the start; tooltip
- [x] Stop (default), tooltip; Abort, tooltip; Esc and close abort
- [x] Created before the target so focus is not stolen
- [~] Status every 100 ms: "%i samples, %.1fs elapsed, %i threads running", with "/%ds" for a limit; the core's text wins — on the core's notifications, at most every 250 ms
- [x] Gauge pulses without a limit, 0 while paused, elapsed/limit with one
- [~] After Stop or the limit: the window hides; progress "Waiting for symbol query to start..." with Cancel — the window stays and shows the progress; Abort cancels
- [~] Failure before sampling: "Profiler Error" box and back to the picker; after: logged — both a popup, logged, back to the picker

## 5. Main window (mainwin.cpp)

- [x] 75% of the display at first; `MainWinX/Y/W/H/Maximized` restore
- [x] Title "Very Sleepy - <file>" after Open and Save As
- [x] Close saves the window state and exits
- [~] Saved: maximized, layout, rect, the active tabs, collapse OS; restored only if the panes didn't change — one `NgLayout` string, reset when the pages differ
- [~] Focus on Functions at first — the first group's active page

### File menu

- [~] New Ctrl-N: starts a new instance (picker) — also Attach to Process... (the picker) and Launch... Ctrl-L, both capturing into this window
- [x] Open... Ctrl-O: "Very Sleepy Profiles (*.sleepy)"; recent; replaces the capture; an error keeps the old one; views, filters, history reset
- [x] Save As... Ctrl-S: "capture.sleepy", overwrite prompt; title updated; not added to recent
- [x] Export as CSV ("capture.csv")
- [~] Export as Callgrind ("callgrind.capture", progress) — progress in the status bar
- [x] Export as speedscope ("capture.json")
- [x] Export as Flamegraph ("flamegraph.txt")
- [x] Load symbols from minidump: enabled with a minidump; switches to Log, reloads
- [x] Recent files; a missing one dropped
- [~] Exit Alt-X (does not save the window state) — saves it, as closing does

### View menu

- [x] Back Alt-Left, Forward Alt-Right, enabled per history
- [x] Show Profiling Statistics: "Statistics" dialog, path, blank line, the stats
- [x] Hide Collapsed Functions (check): reloads, keeps root, threads and history
- [x] Reset Profile Root, enabled with a root
- [x] Reset Window Layout: default panes, first tabs, focus Functions
- [x] Reset Filters: clears the three boxes and the thread selection

### Help menu

- [x] Documentation F1, Support, About...

### Status bar

- [x] "Source file: <path>" and "Line %d" (the caret's line in Source)
- [x] Menu and context menu help strings on hover
- [-] Progress gauge: "Populating list...", "Collecting autocomplete data...", "Applying autocomplete data..." — the lists are owner-data; suggestions are built at once

### Layout

- [~] Panes: Main Views (Functions), Details (Averages, Call Stacks, Filters), Source / Log (Source, Log) — tab groups: Functions beside Averages, Call Stacks, Filters, above Source, Log
- [~] Panes resize only; minimum sizes — a splitter per split, 10-90%; tabs move
- [~] Tabs move and split — at most four groups
- [x] Averages: Called From, Child Calls, Per Thread Samples, stacked as wx had them before ef4d314 — a dock nested in the Averages page: tabs move and split, also to and from the main window; an emptied Averages stays as a drop target; saved inside NgLayout
- [x] Filters: the three boxes, then Threads

### Navigation

- [x] focusSymbol: Source tab, source shown, the function selected in Functions, Callers, Callees — not when Source would hide the page with the focus
- [x] inspectSymbol: also fills Callers, Callees, Per Thread Samples, Call Stacks; history (truncate forward, no duplicate)
- [x] Refresh keeps the focused symbol and source position
- [~] Reload (collapse, minidump) keeps threads still there, history entries that resolve, focus; failure resets with title "Very Sleepy" — the title keeps the path
- [x] Open resets highlights, history, focus, filters
- [x] KiFastSystemCallRet: the hint instead of a file
- [x] Source line costs from the capture
- [x] Highlights live in Functions, Callers, Callees, Call Stacks
- [~] Core errors from root, filters, threads logged — context-menu Set root and Reset Filters log fixed text; Reset Root isn't checked

## 6. Functions, Called From, Child Calls (proclist.cpp)

- [x] Single selection
- [x] Functions columns: Name 360, Exclusive, Inclusive, % Exclusive, % Inclusive, Module, Source File, Source Line, Address
- [~] Callers/Callees columns: Name 170, Samples, % Calls, Module, Source File, Source Line, Address — Name 260
- [x] Cells "%0.2fs", "%0.2f%%", "%u", "%#llx"
- [x] Sort: Exclusive or Samples descending at first; toggles; text ascending, numbers descending; not saved
- [x] Rows: collapsed colour; dimmed when both 0; highlight background
- [x] Repopulating keeps selection and focus by address, scrolls to the focused row
- [x] Callers/Callees empty until a symbol is inspected
- [x] Select in Functions: inspect; in Callers/Callees: focus; double-click/Enter there: inspect
- [x] Right-click or the Menu key: the context menu, with a focused row
- [x] Column widths and order saved: FunctionsList, CallersList, CalleesList

## 7. Function context menu (contextmenu.cpp)

- [x] Copy: selected rows, every column tab-separated, no header
- [x] Collapse child calls (check)
- [x] Collapse all <MODULE> calls (check, upper case)
- [x] Set root to <function>
- [x] Filter functions to / modules to / source files to
- [x] Highlight / Unhighlight <function>
- [x] Help strings in the status bar

## 8. Call Stacks (CallstackView.cpp)

- [x] Toolbar: Previous, Next, CSV (tooltips), label "Call stack %d of %d | Accounted for %0.2fs (%0.2f%%)"
- [x] Enabled per position; CSV with any stacks
- [x] Columns Name, Module, Source File, Source Line, Address; no sorting; saved as CallStackList
- [x] Rows: collapsed colour, highlight background, the inspected function bold
- [x] Refresh keeps the same stack if it is still there
- [x] Select a frame: focusSymbol
- [x] Right-click: the context menu
- [~] CSV: "callstack.csv", header, every field quoted; failure "Could not export profile data." — the failure is logged, not a box

## 9. Log (logview.cpp)

- [x] Read-only, appends, scrolls to the end
- [x] dbghelp's backspaces: the first a newline, the rest "."
- [x] Context menu: Copy, Select All, Clear Log (disabled when empty)

## 10. Source (sourceview.cpp)

- [x] Read-only Scintilla, tab width 8
- [x] "Select a procedure from the list above.", "[ No source file available for this location. ]", "[ Could not open file '<path>'. ]", the KiFastSystemCallRet hint
- [~] Reads the file as Unicode text — by its BOM, else UTF-8 if valid, else ANSI
- [x] CRT source fallback through `*COMNTOOLS`
- [~] C++ colouring, keywords from keywords.txt; Consolas 10 — keywords built in, C++11 ones too; more styles
- [x] Line numbers; a margin with "%0.2fs " per line in the cost colour
- [x] The function's line centred and marked
- [x] The caret's position in the status bar

## 11. Filters (mainwin.cpp, threadsview.cpp)

- [~] Function Name, Module, Source File boxes — labelled edit boxes, not a property grid
- [x] Suggestions: function names and their `::` parts, files and their folders, modules
- [~] A change applies the filters; not saved; reset on open — 200 ms after typing stops
- [~] Threads: multi-select, TID 80, Thread Name 200; TID ascending; toggles — Name 240
- [x] A 100 ms pause after a selection change, then the thread filter
- [x] Rebuilt on open/reload, keeping the selection by TID
- [x] Reset Filters clears it
- [x] From Per Thread Samples: focus the thread's row in collapsed colour
- [x] Column widths and order saved as FilterThreadsList

## 12. Per Thread Samples (threadsview.cpp)

- [x] Columns TID, Thread Name, Exclusive, Inclusive, % Exclusive, % Inclusive
- [x] "%0.2fs", "%0.2f%%" of the function's samples
- [x] Exclusive descending at first; ties on the other figure; name case-insensitive
- [x] The inspected function's per-thread samples
- [x] Double-click/Enter: the thread in Filters > Threads
- [x] Column widths and order saved as ThreadSamplesList

## 13. Column persistence (persistentlistctrl.cpp)

- [~] Width and order per column, restored at creation, saved at destruction — kept as the user changes them, in DIPs, in our own NgColumns<list> values

## 14. Colours (palette.h), light / dark

- [x] collapsed #26569E / #85B6FF
- [x] dimmed #868686 / #9D9D9D
- [x] highlight #E4CC9D / #5D4616
- [x] cost #895503 / #E2C08D
- [~] margin background #F8F8F8 / #202020, foreground #6E7681 — the background is the editor's
- [x] code: default #3B3B3B / #CCCCCC, keyword #0000FF / #569CD6, string #A31515 / #CE9178, number #098658 / #B5CEA8, comment #008000 / #6A9955
- [x] Dark lists with dark scroll bars and a visible unfocused selection — Explorer's ItemsView theme; it has no scroll bar, so comctl32's OpenNcThemeData import is patched to DarkMode_Explorer's, as Notepad++ does

## 15. About (aboutdlg.cpp)

- [x] "About Very Sleepy": icon, "Very Sleepy <VERSION>", "Open-source CPU profiler"
- [x] Credits with links (Very Sleepy: Mitton, Panteleev, Munn, Vance, Muñoz Garcia, Engelbrecht, Köhler, others; Sleepy: Chapman)
- [x] Copyright and GPL note; link to the web site; OK

## 16. Small things

- [~] Recent files shared by the picker and the main window — one list, the main window's
- [~] Ctrl-N: Launch in the picker, New in the main window — New everywhere; Launch is Ctrl+L in the main window
- [x] Selecting a symbol anywhere switches the bottom pane to Source
- [x] Load symbols from minidump switches to Log first
- [x] A list keeps the user's selection and scroll until the app repopulates, re-sorts or moves its selection — ui_list_reselect, as the native list selects on its own
