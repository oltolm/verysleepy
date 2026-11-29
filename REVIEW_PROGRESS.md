# Source code review

Baseline: `39ae94e` (`fork/ids`). Scope: the 63 tracked first-party C++ source, header, and header-template files under `src/`. Native 32-bit Windows is outside scope; profiling 32-bit processes on 64-bit Windows is in scope.

Progress: **63/63 files reviewed (100% static coverage); 22/23 findings fixed in separate commits; R06 was not a bug and its fix is reverted**. Each listed file was read against the reset baseline, and relevant callers, state, and ownership were traced. Fixes and verification are recorded per finding below. The P3 measurement task is separate from these fixes.

## Priorities

| Priority | Meaning |
| --- | --- |
| P0 | Reachable crash, data loss, or security issue in a normal supported flow. |
| P1 | Supported profiling flow fails, hangs, or produces incorrect results. |
| P2 | Recoverable feature or UI defect with a concrete failure path. |
| P3 | Performance or cleanup candidate requiring measurement; not treated as a bug fix. |

## Findings

| ID | Priority | Status | Location | Failure path and evidence | Verification | Fix commit |
| --- | --- | --- | --- | --- | --- | --- |
| R01 | P0 | Fixed | `database.cpp:148-169` | A capture ZIP missing any required entry inserts a null pointer through `entries[name]`, then dereferences it before `enforce` can report the missing data. Opening a malformed capture can crash the app. | GCC build passed; a versioned ZIP missing `Symbols.txt` exits with code 1. | `1bfc618` |
| R02 | P0 | Fixed | `proclist.cpp:170-189`, `proclist.cpp:222` | `showList` replaces its `std::vector<Item>` before `displayList` reads old row pointers. When a different caller/callee list needs reallocation, a selected old row points to freed storage and is dereferenced. | GCC build passed; GUI selection test pending. | `ccfa9c7` |
| R03 | P1 | Fixed | `profilerthread.h:68-78`, `profilergui.cpp:205-264` | The GUI reads `status`, progress fields, and flags while the worker writes them with no synchronization. The `std::wstring` status can be read during mutation; this is a C++ data race. | GCC build passed; concurrent GUI test pending. | `9018314` |
| R04 | P1 | Fixed | `profiler.cpp:106-147`, `profiler.cpp:192-202` | A successful suspend returns the thread's previous suspend count. When that count is already positive, the sampler still records a stack and elapsed CPU time for a thread that was not running. | GCC build passed; suspended-thread test pending. | `493c3cc` |
| R05 | P1 | Fixed | `profilergui.cpp:818-819`, `profilergui.cpp:222` | `-t 0` is accepted and used as the progress denominator. The first progress update divides by zero and can end capture immediately. | GCC build passed; `sleepy.com -t 0` exits with code 255. | `b61494c` |
| R06 | P1 | Reverted | `profilergui.cpp:173-174`, `profilergui.cpp:421-424` | An immediate launch selects the main thread but leaves `attach_all_threads` true. `LaunchProfiler` then creates a debugger and `ProfilerThread` ignores that single-thread vector, profiling all threads. Not a bug: only the main thread exists at launch, and the debugger adds the rest. The fix left `/r` sampling the main thread alone. | `/r` on a five-thread target captures all threads again; `/r /mt` captures the main thread only. | `5cbfa9b`, reverted |
| R07 | P1 | Fixed | `profilergui.cpp:427-438` | `-d` accepts any `long`; multiplication by 1000 into `int` can overflow before the wait dialog and elapsed comparison. | GCC build passed; boundary-input test pending. | `fc4ffa9` |
| R08 | P1 | Fixed | `database.cpp:96-106`, `database.cpp:113-117` | Reload clears symbols and call stacks but retains modules, module map, thread names, stats, filename, duration, and the old root pointer. Data from a prior capture can appear in the next one. | GCC build passed; two-capture GUI test pending. | `e81aa5e` |
| R09 | P1 | Fixed | `latesymbolinfo.cpp:99-113` | `loadMinidump` creates a debugger client and waits for an event without opening the dump file. The requested minidump symbols cannot enter a dump session. | GCC build passed; minidump test pending. | `b43800e` |
| R10 | P1 | Fixed | `capturewin.cpp:48-51`, `capturewin.cpp:118-132`, `profilergui.cpp:181-240` | Stop, Abort, and Pause flags are initialized only in the constructor. Reusing the same capture dialog carries those flags into the next profiling session. | GCC build passed; two-session GUI test pending. | `f457a24` |
| R11 | P1 | Fixed | `profilerthread.cpp:182`, `profilerthread.cpp:330-355`, `symbolinfo.cpp:401-408` | A failed `MiniDumpWriteDump` throws `SleepyException` from the worker's sample loop. The worker catches only `ProfilerExcep`, so the exception escapes its thread entry point and terminates the app. | GCC build passed; forced minidump failure test pending. | `46e2a5c` |
| R12 | P1 | Fixed | `mainwin.cpp:1084-1095`, `mainwin.cpp:1176-1184`, `database.cpp:96-106` | Reload destroys symbols and call stacks while the visible lists, call-stack view, and history still hold pointers to them. The subsequent refresh uses those stale pointers. | GCC build passed; GUI reload test pending. | `6190553` |
| R13 | P1 | Fixed | `mainwin.cpp:557-588` | Opening a different capture updates the database and title but never updates `MainWin::profilepath`. Save As then copies the previously opened capture. | GCC build passed; two-capture GUI test pending. | `08475dc` |
| R14 | P1 | Fixed | `profilergui.cpp:69-70`, `profilergui.cpp:851-854` | `-mt` and `-mbt` are declared as switches but parsed with the overload for string-valued options. The selected attach mode is therefore not applied. | GCC build passed; command-line attach test pending. | `20fcfb3` |
| R15 | P1 | Fixed | `profilergui.cpp:315-343`, `profilergui.cpp:737-747` | `/thread` first intersects explicit IDs with the thread list chosen by saved attach mode. If the saved mode is main or busiest, another explicitly requested thread is silently removed. | GCC build passed; command-line attach test pending. | `16834e8` |
| R16 | P1 | Fixed | `mainwin.cpp:841-877`, `mainwin.cpp:914-951`, `database.cpp:501-511` | Speedscope and folded-stack exports iterate every stored call stack, bypassing the selected profile root used by the visible lists and callgrind export. Exported results include samples excluded from the chosen root. | GCC build passed; rooted-capture export comparison pending. | `029bc20` |
| R17 | P2 | Fixed | `debugger.cpp:144-154`, `profilerthread.cpp:321-331` | Snapshot polling passes an owned `OpenThread` handle to a callback that opens another handle; the original handle is never closed. Repeated thread creation leaks handles. | GCC build passed; runtime handle test pending. | `2e1c670` |
| R18 | P2 | Fixed | `profilergui.cpp:511-520` | If `loadFromPath` throws, the raw `Database` allocated just before it is leaked. | GCC build passed; fault-path test pending. | `0951c0f` |
| R19 | P2 | Fixed | `mainwin.cpp:613-624`, `proclist.cpp:227-228`, `threadsview.cpp:332-333` | Empty or fully filtered captures have `totalcount == 0`; percentage exports and list labels divide by it and display nonfinite values. | GCC build passed; empty-capture GUI test pending. | `0a5d371` |
| R20 | P2 | Fixed | `launchdlg.cpp:101-114`, `profilergui.cpp:396-398` | The file chooser inserts an executable path without quotes while `CreateProcess` receives no separate application name. Chosen paths containing spaces can launch incorrectly or fail. | GCC build passed; GUI launch test pending. | `fd02029` |
| R21 | P2 | Fixed | `mainwin.cpp:810-819`, `utils/stringutils.cpp:69-80` | Speedscope JSON strings escape quotes and backslashes but write control characters literally. A symbol or source path containing a newline produces invalid JSON. | GCC build passed; export fixture test pending. | `2c76b86` |
| R22 | P2 | Fixed | `CallstackView.cpp:102-108`, `mainwin.cpp:1176-1184` | Passing a null focused symbol to `showCallStack` returns without clearing the previous symbol's call stacks, leaving stale rows after an empty selection. | GCC build passed; GUI selection test pending. | `861ad63` |
| R23 | P2 | Fixed | `sourceview.cpp:202-210` | Source line numbers are one-based, while `GotoLine` is zero-based; the caret moves to the next line and zero produces an invalid marker line. | GCC build passed; source-view test pending. | `e1618df` |

### Measurement only

| Priority | Location | Question | Required evidence before a change |
| --- | --- | --- | --- |
| P3 | `threadlist.cpp:37` | Does the 1000-row thread picker cap affect responsiveness or hide useful selection? | Benchmark a process with more than 1000 threads and measure refresh and selection latency. |

Verification: `cmake --build --preset gcc64 --parallel $env:NUMBER_OF_PROCESSORS` passed after every fix. The malformed ZIP and `-t 0` failure paths were checked through `sleepy.com`; other runtime failure paths remain untested. The MSVC build and GUI workflows remain untested.

## Coverage

Unchecked files have not yet passed this review, even if mentioned in a finding.

- [x] `src/appinfo.h.in`
- [x] `src/profiler/debugger.cpp`
- [x] `src/profiler/debugger.h`
- [x] `src/profiler/processinfo.cpp`
- [x] `src/profiler/processinfo.h`
- [x] `src/profiler/profiler.cpp`
- [x] `src/profiler/profiler.h`
- [x] `src/profiler/profilerthread.cpp`
- [x] `src/profiler/profilerthread.h`
- [x] `src/profiler/symbolinfo.cpp`
- [x] `src/profiler/symbolinfo.h`
- [x] `src/profiler/threadinfo.cpp`
- [x] `src/profiler/threadinfo.h`
- [x] `src/utils/WoW64.cpp`
- [x] `src/utils/WoW64.h`
- [x] `src/utils/container.h`
- [x] `src/utils/dbginterface.cpp`
- [x] `src/utils/dbginterface.h`
- [x] `src/utils/except.h`
- [x] `src/utils/mythread.cpp`
- [x] `src/utils/mythread.h`
- [x] `src/utils/osutils.cpp`
- [x] `src/utils/osutils.h`
- [x] `src/utils/stringutils.cpp`
- [x] `src/utils/stringutils.h`
- [x] `src/version.h.in`
- [x] `src/wxProfilerGUI/CallstackView.cpp`
- [x] `src/wxProfilerGUI/CallstackView.h`
- [x] `src/wxProfilerGUI/aboutdlg.cpp`
- [x] `src/wxProfilerGUI/aboutdlg.h`
- [x] `src/wxProfilerGUI/capturewin.cpp`
- [x] `src/wxProfilerGUI/capturewin.h`
- [x] `src/wxProfilerGUI/contextmenu.cpp`
- [x] `src/wxProfilerGUI/contextmenu.h`
- [x] `src/wxProfilerGUI/database.cpp`
- [x] `src/wxProfilerGUI/database.h`
- [x] `src/wxProfilerGUI/latesymbolinfo.cpp`
- [x] `src/wxProfilerGUI/latesymbolinfo.h`
- [x] `src/wxProfilerGUI/launchdlg.cpp`
- [x] `src/wxProfilerGUI/launchdlg.h`
- [x] `src/wxProfilerGUI/logview.cpp`
- [x] `src/wxProfilerGUI/logview.h`
- [x] `src/wxProfilerGUI/mainwin.cpp`
- [x] `src/wxProfilerGUI/mainwin.h`
- [x] `src/wxProfilerGUI/optionsdlg.cpp`
- [x] `src/wxProfilerGUI/optionsdlg.h`
- [x] `src/wxProfilerGUI/palette.h`
- [x] `src/wxProfilerGUI/persistentlistctrl.cpp`
- [x] `src/wxProfilerGUI/persistentlistctrl.h`
- [x] `src/wxProfilerGUI/processlist.cpp`
- [x] `src/wxProfilerGUI/processlist.h`
- [x] `src/wxProfilerGUI/proclist.cpp`
- [x] `src/wxProfilerGUI/proclist.h`
- [x] `src/wxProfilerGUI/profilergui.cpp`
- [x] `src/wxProfilerGUI/profilergui.h`
- [x] `src/wxProfilerGUI/sourceview.cpp`
- [x] `src/wxProfilerGUI/sourceview.h`
- [x] `src/wxProfilerGUI/threadlist.cpp`
- [x] `src/wxProfilerGUI/threadlist.h`
- [x] `src/wxProfilerGUI/threadpicker.cpp`
- [x] `src/wxProfilerGUI/threadpicker.h`
- [x] `src/wxProfilerGUI/threadsview.cpp`
- [x] `src/wxProfilerGUI/threadsview.h`



