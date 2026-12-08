# Phase 8: the symbol DLL without drmingw

`dbghelpdr.dll` is drmingw's mgwhelp, built from the `thirdparty/drmingw` submodule. It answers
DWARF and PE exports itself and forwards the rest (CodeView/PDB) to Microsoft's dbghelp under the
name `dbghelpms.dll`. The core keeps calling dbghelp (`src/core/symbols.c`); only where the DLL
comes from and what it is written in change.

## What is there

| Part | Source | Lines | Used by mgwhelp |
|---|---|---|---|
| mgwhelp | drmingw `src/mgwhelp` (C++) | 2.1k | all: 111 exports, 20 implemented, 91 forwarded |
| common | drmingw `src/common` | 2.4k | `outdbg.h`, `paths.h` only (~130) |
| dwarfstack | oltolm fork, ced0a32 (C) | 2.0k built | `dwstModuleOpen`, `dwstModuleClose`, `dwstOfModuleW` |
| libdwarf | 2.3.1 (C) | 61k built + 26k headers | object init on PE sections, DIEs, lines, aranges, inlines |
| libiberty | `cp-demangle.c` (C) | 6.4k | `cplus_demangle_v3` |
| zlib | submodule | 15 files | libdwarf: `.zdebug_*` sections |
| zstd | 1.5.7, FetchContent at configure time | | libdwarf: zstd-compressed ELF sections, unreachable from PE |

The 32-bit build machinery (`mgwhelp32*.def`, the decorated `dbghelp.def`) is unused: sleepy is
64-bit only; 32-bit targets go through the same 64-bit DLL.

## Decisions

1. **mgwhelp stays whole.** It implements the entire dbghelp interface, used by sleepy or not:
   all 111 exports, implemented and forwarded alike. Cutting applies only below it.
2. **Cut dwarfstack and libdwarf to what mgwhelp reaches.** dwarfstack's exception handler,
   dialog and process walk go; libdwarf's ELF and Mach-O readers, CFA/frame, gdbindex,
   debugnames and whatever else nothing reaches.
3. **C23 with arenas/pools**, the conventions of `src/base` (`Err`, `DEFER`, `COUNTED_BY`,
   counted strings). A module's DWARF lives in its own arena; libdwarf's central allocator
   (`dwarf_alloc.c`) is where pools come in.
4. **No downloads at configure time.** zlib goes for miniz (already vendored; it has zlib's
   `uncompress`), for `.zdebug_*` sections. zstd goes: on PE only `.zdebug_*` (zlib) reaches
   libdwarf, as zstd comes with ELF's `SHF_COMPRESSED` flag, which mgwhelp never sets.
6. **Golden test modules are committed binaries**, so the expected text doesn't change with the
   compiler.
5. **Licenses stay with the code:** mgwhelp, dwarfstack and libdwarf are LGPL 2.1 (a few
   libdwarf files BSD), `cp-demangle.c` GPL with the libiberty linking exception.

## Stages

0. **Golden test first** (done). `dbghelptest` loads a dbghelp DLL by path and the committed
   modules in `tests/dbghelp` (`build.ps1` rebuilds them: DWARF 5 and 4 with inlines three deep,
   C++ names and three units; no DWARF but COFF symbols; stripped; 32-bit with and without
   DWARF). For every address of their code it prints, a line per run of equal answers, the
   symbol, the line and every inline frame, wide on one handle and narrow on another; then
   unload and reload elsewhere; then `UnDecorateSymbolName[W]` over names, flags and buffer
   sizes. All 20 functions mgwhelp implements are called. The submodule's DLL wrote the
   expected text; every later stage keeps it identical. No compressed-section module: the PE
   toolchain cannot write one (`-gz`, `objcopy` and `ld` refuse).
1. **Vendor as is** (done). `thirdparty/mgwhelp` (with `outdbg.h`, `paths.h` and `version.h`
   from drmingw's common), `thirdparty/dwarfstack` (the library, not its own libdwarf and zlib),
   `thirdparty/libdwarf` (the library's sources, flat, without the unbuilt `dwarf_frame_iter.c`),
   `thirdparty/libiberty` (the demangler); each with its license and a `VERSION`. One CMake file,
   `thirdparty/mgwhelp/CMakeLists.txt`, 64-bit only, still forwarding to `dbghelpms.dll`. As in
   drmingw, only mgwhelp gets drmingw's definitions and options; the libraries are built plain.
   libdwarf's `config.h` is written by hand; zlib becomes miniz, and libdwarf decompresses with
   zlib alone (it wanted zstd too), reporting zstd-compressed sections as unsupported. The
   drmingw submodule goes.
2. **Cut** (done) dwarfstack and libdwarf (decision 2), file by file. PE's `--gc-sections` keeps
   every function its unwind data names, so the analysis links objects built without unwind tables.
   libdwarf: the 24 files nothing reaches go (ELF, Mach-O and PE readers, object detection, frame
   and CFA reading, gdbindex, macro, print_lines, ...) and the headers only they included;
   `dwarf_init_path` and its kind go from `dwarf_generic_init.c`, leaving `dwarf_finish`; files
   alive only for the allocator's constructors and destructors keep just those (frame, loc,
   debugnames, gnu_index, dsc, macro5) or the few functions used (seekr, debuglink). Dead functions
   in the remaining files, and declarations in `libdwarf.h`, stay for stage 5. Sources 61k -> 32k
   lines, headers 26k -> 21k. dwarfstack keeps `dwstModuleOpen/Close` and `dwstOfModuleW`.
3. **mgwhelp in C** (done): the process and module lists and the lookup cache in arenas; the 111
   exports unchanged. Processes come from a pool, each with an arena for its modules (a pool) and
   one for the last lookup's frames; conversions, demangling (`cplus_demangle_v3_callback`) and the
   narrow functions' wide calls use a scratch arena, and the file name a line function returns
   lives in an arena reset by the next line call, as the static strings did. A PE object for
   libdwarf lives in its own arena. `outdbg.h` and `paths.h` went; mgwhelp links `sleepybase`.
4. **dwarfstack in C with arenas** (done). It became mgwhelp's `dwarf_module`, the one DWARF
   interface (`dwarf_module_open`, `dwarf_module_find_frames`, `dwarf_module_close`; libdwarf stays
   behind it), which appends the frames to the caller's array with their names in its arena. A
   module, its units, their ranges and libdwarf's PE object (`dwarf_pe.c`, internal) share one
   arena. The callback and its `DWST_*` line numbers, `dwarf_find` and the narrow paths went.
   mgwhelp is split into interfaces and implementations: `pe` (headers, COFF symbols), `text`
   (conversions, demangling), `modules` (processes, modules, lookups), and `mgwhelp.c` with the
   exports alone.
5. **libdwarf on arenas/pools**: its allocator first (per `Dwarf_Debug`), then the conventions as
   far as they pay. The allocator is done: a `Dwarf_Debug` and all `_dwarf_get_alloc` gives out live
   in one arena, from pools by size class; a live list runs the destructors at finish. Errors made
   without a `Dwarf_Debug` take one of a few static slots.
   Dead code is gone: what the linker's section GC drops from the DLL, declarations without a
   definition, and `#if` branches no build takes (`PRINTING_DETAILS`, big-endian, MSVC, the
   debug switches), with the printf callback and verbose mode nothing can turn on. What a
   `Dwarf_Debug` owns comes from its pools (`_dwarf_calloc`, `_dwarf_free`): abbreviations, sections,
   ranges, loclists, rnglists, line tables. The tied-file
   (split DWARF secondary) code and the section-group map are gone: nothing set a tied file, and
   without ELF COMDAT groups a section's group follows from its name; tsearch went with them. An
   error carries its message in its own allocation. A `dwarfstring` grows in the pools
   of the `Dwarf_Debug` it is constructed with; one with none is cut at its static space. libdwarf
   makes no CRT allocation now. Temporaries have scoped scratch, a second arena per `Dwarf_Debug`,
   reset when a scope ends: the line-table header's format arrays and the error-message strings
   (`DWARFSTRING_SCRATCH`) use it, so neither has frees or destructors on its error paths.

Each stage: golden, ctest (the capture tests resolve DWARF frames, 32-bit targets too), `--auto`
dark and light, a commit.

## Risks

- libdwarf fixes (malformed DWARF is its main bug class) no longer arrive by updating; they
  have to be ported by hand.
- libdwarf is most of the work (61k lines). Stage 5 may stop at the allocator.
- Memory: mgwhelp keeps a module's DWARF for the process's life; repeated lookups must not grow
  an arena without bound (pools for what libdwarf frees per lookup).
