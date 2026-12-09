# Very Sleepy

[![Windows build](https://github.com/oltolm/verysleepy/actions/workflows/build-windows.yml/badge.svg?branch=ids)](https://github.com/oltolm/verysleepy/actions/workflows/build-windows.yml)

Very Sleepy is a sampling CPU profiler for Windows. Its GUI is native Win32, written in C: no runtime DLLs to ship, accessible to screen readers, and per-monitor DPI aware. This repository is an actively developed fork of the [Very Sleepy project](https://github.com/VerySleepy/verysleepy).

![Very Sleepy using the dark theme](docs/verysleepy-dark.png)

## Features

* Profile an existing process, selected threads, or a program launched from Very Sleepy
* Resolve Microsoft PDB symbols through DbgHelp and the Microsoft Symbol Server
* Resolve MinGW DWARF symbols with MgwHelp, a DbgHelp replacement derived from Dr. MinGW and maintained in this repository, with substantially improved symbol and line information
* Export profiles as CSV, Callgrind, [speedscope](https://www.speedscope.app/) JSON, or folded stacks for flame graph viewers such as [flameshow](https://github.com/laixintao/flameshow) and [flamelens](https://github.com/YS-L/flamelens)
* Choose a light, dark, or system appearance; the modern palettes also apply to source and call-stack views
* Arrange the result views in docks, dragging tabs between them; window and list layouts are kept
* Reopen captures quickly from the recent-files history
* Filter samples by thread, inspect callers and callees, and jump from profiling results to source lines
* Use Very Sleepy from the [command line](https://github.com/VerySleepy/verysleepy/wiki/Command-Line-Usage), including captures launched from a console

## Documentation

The [upstream project wiki](https://github.com/VerySleepy/verysleepy/wiki) documents the inherited user interface and features, including [command-line operation](https://github.com/VerySleepy/verysleepy/wiki/Command-Line-Usage), [profiling MinGW programs](https://github.com/VerySleepy/verysleepy/wiki/Profiling-MinGW-Programs), and [late symbol resolution](https://github.com/VerySleepy/verysleepy/wiki/Late-Symbol-Resolution). Fork-specific changes are listed in the [release notes](https://github.com/oltolm/verysleepy/releases).

## Download

Installers are available from this fork's [GitHub releases](https://github.com/oltolm/verysleepy/releases). The [Windows build workflow](https://github.com/oltolm/verysleepy/actions/workflows/build-windows.yml) also produces an installer artifact for current development builds.

## Building

### Prerequisites

* [CMake](https://cmake.org/) 3.21 or newer
* MSYS2 UCRT64 with Ninja, GCC, and [NSIS](https://nsis.sourceforge.io/)

Third-party code is vendored under `thirdparty/`, except Scintilla and Lexilla, which CMake downloads at configure time.

Configure the `gcc64` preset in an MSYS2 UCRT64 shell and build the package target:

```sh
cmake --preset gcc64
cmake --build --preset gcc64 --config Release --target package
```

The NSIS installer is written to `build-gcc64/packages/`.

## Thanks

The MinGW symbol support stands on the work of these projects and their authors:

* [Dr. MinGW](https://github.com/jrfonseca/drmingw) by [José Fonseca](https://github.com/jrfonseca): MgwHelp, the DbgHelp replacement that resolves MinGW symbols
* [dwarfstack](https://github.com/ssbssa/dwarfstack) by [Hannes Domani](https://github.com/ssbssa): the DWARF lookup of functions and source lines
* [libdwarf](https://github.com/davea42/libdwarf-code) by [David Anderson](https://github.com/davea42): the DWARF reader

## Contributing

Bug reports and feature requests are welcome in this fork's [issue tracker](https://github.com/oltolm/verysleepy/issues). Please submit code changes as [pull requests](https://github.com/oltolm/verysleepy/pulls).
