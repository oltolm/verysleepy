# Win32 GUI prototype — TODO

Prototype: `proto/fiberui` (C23, fibers + dispatcher, Clay layout, own dark mode, two-group docking).
Build: `sh proto/fiberui/build.sh`. Test: `fiberui.exe --auto` (and `--auto --light`).

Conventions: fallible functions return the `[[nodiscard]]` `Err` and use out parameters (in-band
NULL/-1 is fine); counted strings (`Str`, `COUNTED_BY`) with NUL-terminated copies only at Win32
calls; short comments; no helper functions just to deduplicate; colours from VS Code Dark Modern.

## 1. Structure
- [x] Split `fiberui.c` into modules: `fiber.c` (fibers, dispatcher, `ui_wait`/`ui_spawn`),
      `layout.c` (Clay layout, docking, drag fibers), `theme.c` (colours, brushes, control theming,
      tab painting), `app.c` (pages, profile/idle fibers, About, `main`), `autopilot.c` (`--auto`).
      One shared header per module; behaviour unchanged; `--auto` still passes.

## 2. Theme
- [x] Hover state on tabs (track the mouse in the tab subclass; repaint the hot item).
- [x] Double-buffer the tab painting so resizing doesn't flicker.
- [x] Follow the system theme: read `AppsUseLightTheme`, switch live on `WM_SETTINGCHANGE`
      ("ImmersiveColorSet"); `--light`/`--dark` override it.
- [x] Drop overlay uses the accent colour (tab.activeBorderTop) in dark mode.

## 3. Docking
- [x] Reorder tabs within a group by dragging along the tab strip (insertion marker while dragging).
- [x] Save the layout (groups, pages, active tabs, split orientation and fraction) as a short string
      in a file next to the exe; restore it on start; fall back to the default on a bad string.
- [x] Keyboard access to the splitter (focusable; arrow keys move it, F6 cycles groups).

## 4. Dialogs
- [x] About dialog rescales on `WM_DPICHANGED` while open.

## 5. Manual checks (need a real mouse; not for agents)
- [x] Drag a tab with the real mouse (`WM_PARENTNOTIFY` → `WM_APP_TABPRESS` path). Works.
- [x] Drag the splitter with the real mouse; check the resize cursor. Works.
- [ ] Move the window between monitors with different DPI. Blocked: both monitors here have the
      same scale; changing one monitor's scale in Settings would also trigger `WM_DPICHANGED`.

## Later (port)
- [ ] Replace the sample pages with Very Sleepy's real views (functions, callers/callees, source, log).
- [ ] `sleepy-tidy`: a clang-tidy check (C++) that no message a fiber may run on (fiber.c's posted
      kinds) is sent on the UI thread, which would run a fiber inside `SendMessage`. Its own exe
      (`clangTidyMain` + our module, as a `--load` plugin would register in its own copy of the
      static clang-tidy registry); optional CMake target, `tidy` over `src/gui`. It evaluates the
      message as a constant, covers the `Send*Message*` family, and also flags a `Want` whose range
      holds a message no fiber can get (today only `ui_wait` says so, at run time).
      Run it on a unity build of `src/gui` (CMake `UNITY_BUILD`, `UNITY_BUILD_BATCH_SIZE 0`, `base.c`
      first in the source list), so one translation unit holds the whole GUI and the check works
      out each function's thread itself, with no annotations: off the UI thread are the functions
      passed to `CreateThread`, `sleepy_set_log` and the session notify, and what they call; on it,
      `main`, the window procedures, `scope_spawn`'s functions and the `WM_APP_CALL` functions.
      Before: rename the clashing statics (`cell` and `context_menu` in views.c and autoviews.c,
      `place` in layout.c and ui.c) and keep fiber.c's `say` clear of autopilot.h's `say` macro.
      Measured and rejected instead: telling sent from posted at run time with `WH_CALLWNDPROC` /
      `WH_CALLWNDPROCRET` hooks (uitest's `test_send_hook`). It is exact, controls' sends included,
      but every SendMessage on the thread goes from about 70 ns to about 7 us.
