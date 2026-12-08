/*
 * Copyright (C) 2013-2025 Hannes Domani
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

// The DWARF of a PE image: the source frames of an address, inlined functions included.
#pragma once

#include <windows.h>

#include "base.h"

typedef struct DwarfFrame {
    const char *function;   // UTF-8, terminated; empty when unknown
    uint64_t function_addr;  // the entry; 0 when unknown
    uint64_t offset_addr;    // from function_addr

    const wchar_t *file;    // terminated; empty when unknown
    unsigned line;
    uint64_t line_addr;      // where the line's code starts; 0 for the outer frames of inlined code
    uint64_t line_offset_addr;
} DwarfFrame;

typedef ARRAY(DwarfFrame) DwarfFrames;

typedef struct DwarfModule DwarfModule;

// The DWARF of the image mapped at base, or of the debug file its .gnu_debuglink names;
// image_base is its preferred image base, and base stays mapped until dwarf_module_close. NULL
// when there is none.
DwarfModule *dwarf_module_open(BYTE *base, SIZE_T size, const wchar_t *image, uint64_t image_base);
void dwarf_module_close(DwarfModule *m);

// The frames of addr in the module, loaded at load_base, appended to frames with their names in
// its arena: the innermost inlined function first, the function that physically contains addr
// last. Callers of inlined functions report the line of the call site. None when addr has no
// DWARF.
[[nodiscard]] Err dwarf_module_find_frames(DwarfModule *m, uint64_t load_base, uint64_t addr, DwarfFrames *frames);
