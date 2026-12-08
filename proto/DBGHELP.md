# Phase 8: the symbol DLL without drmingw (done)

`dbghelpdr.dll` is built from vendored C in `thirdparty`. mgwhelp answers DWARF and PE exports
itself and forwards the rest (CodeView/PDB) to Microsoft's dbghelp under the name
`dbghelpms.dll`. The core keeps calling dbghelp (`src/core/symbols.c`). This file is the plan the
DLL was built by, kept as the record of what was decided and why.

## What is there

| Part | Where | Lines, C + headers | Does |
|---|---|---|---|
| mgwhelp | `thirdparty/mgwhelp` | 1.7k + 0.4k | the 111 exports, 20 implemented, 91 forwarded: `pe`, `text`, `modules`, `dwarf_module`, `dwarf_pe` |
| libdwarf | `thirdparty/libdwarf`, from 2.3.1 | 18k + 11k | DIEs, lines, aranges and inlines on PE sections, in an arena per `Dwarf_Debug` and the caller's |
| libiberty | `thirdparty/libiberty` | 5.5k + 0.8k | `cplus_demangle_v3_callback` |
| miniz | `thirdparty/miniz` | | zlib's `uncompress`, for `.zdebug_*` sections |

64-bit only; 32-bit targets go through the same DLL. Nothing is downloaded at configure time.
`dbghelptest` (ctest `dbghelp`) holds the DLL to the answers drmingw's gave for the committed
test modules, and checks that lookups leave no memory behind.

## Where it started

drmingw's mgwhelp (C++, 2.1k lines) from the `thirdparty/drmingw` submodule, with dwarfstack
(2.0k), libdwarf 2.3.1 (61k lines built, 26k of headers), libiberty's demangler, zlib as a
submodule and zstd fetched at configure time. The 32-bit build machinery (`mgwhelp32*.def`, the
decorated `dbghelp.def`) was unused.

## Decisions

1. **mgwhelp stays whole.** It implements the entire dbghelp interface, used by sleepy or not:
   all 111 exports, implemented and forwarded alike. Cutting applies only below it.
2. **Cut dwarfstack and libdwarf to what mgwhelp reaches.** dwarfstack's exception handler,
   dialog and process walk go; libdwarf's ELF and Mach-O readers, CFA/frame, gdbindex,
   debugnames and whatever else nothing reaches.
3. **C23 with arenas/pools**, the conventions of `src/base` (`Err`, `DEFER`, `COUNTED_BY`,
   counted strings). A module's DWARF lives in its own arena, and so does each `Dwarf_Debug`.
4. **No downloads at configure time.** zlib goes for miniz (already vendored; it has zlib's
   `uncompress`), for `.zdebug_*` sections. zstd goes: on PE only `.zdebug_*` (zlib) reaches
   libdwarf, as zstd comes with ELF's `SHF_COMPRESSED` flag, which mgwhelp never sets.
5. **Licenses stay with the code:** mgwhelp, dwarfstack and libdwarf are LGPL 2.1 (a few
   libdwarf files BSD), `cp-demangle.c` GPL with the libiberty linking exception.
6. **Golden test modules are committed binaries**, so the expected text doesn't change with the
   compiler.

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
   A lookup's walk checks a DIE's range before entering it, and enters only namespaces and the
   functions, inlined calls and blocks that contain the address; dwarfstack read the unit's whole
   tree first, every type in it included. Profiling GCC's cc1plus (745 MB of `.debug_info`),
   resolution after the target exits took 119 s with drmingw's DLL, 75 s before this, 7 s after.
   mgwhelp is split into interfaces and implementations: `pe` (headers, COFF symbols), `text`
   (conversions, demangling), `modules` (processes, modules, lookups), and `mgwhelp.c` with the
   exports alone.
5. **libdwarf on arenas**: its allocator first (per `Dwarf_Debug`), then the conventions as
   far as they pay. The allocator is gone: a `Dwarf_Debug` and all it caches (abbreviations,
   sections, CU contexts, loclists, rnglists, line tables, `dwarfstring`s grown on it) live in one
   arena, never freed until `dwarf_finish` releases it; there are no deallocs or destructors.
   Dead code is gone: what the linker's section GC drops from the DLL, declarations without a
   definition, and `#if` branches no build takes (`PRINTING_DETAILS`, big-endian, MSVC, the
   debug switches), with the printf callback and verbose mode nothing can turn on. The tied-file
   (split DWARF secondary) code and the section-group map are gone: nothing set a tied file, and
   without ELF COMDAT groups a section's group follows from its name; tsearch went with them.
   `libdwarf.h` keeps only what something uses: the defines, typedefs and structs of cut code,
   the docs of gone functions and the groups left empty went, by deletions alone: what stays is
   untouched, blank lines included, so upstream changes to it still port by hand cleanly. Groups
   still partly used (`DW_FTYPE_*`, `DW_LKIND_*`, the `DW_DLE_*` numbers) stay whole.
   Errors are never freed: a `Dwarf_Debug` interns its first 64 distinct ones, and past those, or
   without one, an error is a static one per number, without its message. A `dwarfstring`
   constructed with no `Dwarf_Debug` is cut at its static space. libdwarf makes no CRT allocation
   now. Temporaries use the fiber's scratch arenas (base's `scratch_begin`),
   reset when a scope ends: the line-table header's format arrays and the error-message strings
   (`DWARFSTRING_SCRATCH`) use it, so neither has frees or destructors on its error paths.
   What libdwarf hands out (DIEs, attributes and their lists, ranges, range-list heads and the
   `dwarf_srcfiles` names) goes to an arena the caller passes; the `Dwarf_Debug`'s arena keeps
   only what it caches, so lookups do not grow it; `dwarf_srcfiles` reads its line table header in
   scratch.

Each stage: golden, ctest (the capture tests resolve DWARF frames, 32-bit targets too), a commit.
`--auto` dark and light only when a stage touches the GUI or what mgwhelp exports: its checks are
the GUI's, slow and at times flaky, and catch nothing in libdwarf that ctest misses.

## Risks

- libdwarf fixes (malformed DWARF is its main bug class) no longer arrive by updating; they
  have to be ported by hand.
- Memory: mgwhelp keeps a module's DWARF for the process's life, so repeated lookups must not
  grow it. `dbghelptest` makes a first pass over each test module's code, then five more, which
  must leave the process's private bytes where they were (64 KiB slack); they do, exactly.
