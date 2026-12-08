/*
 * Copyright 2013-2015 Jose Fonseca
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
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#pragma once

#include <windows.h>

#include <dwarf.h>
#include <libdwarf.h>
#include <dwarfstack.h>

#include "base.h"

typedef struct DwarfFrame {
    const char *function;   // UTF-8, terminated; empty when unknown
    Dwarf_Addr function_addr;
    DWORD64 offset_addr;

    const wchar_t *file;    // terminated; empty when unknown
    unsigned line;
    Dwarf_Addr line_addr;
    DWORD64 line_offset_addr;
} DwarfFrame;

typedef ARRAY(DwarfFrame) DwarfFrames;

// All frames of an address, appended to frames with their strings in its arena: the innermost
// inlined function first, the function that physically contains the address last. Callers of
// inlined functions report the line of the call site. None when the address has no DWARF.
[[nodiscard]] Err dwarf_find_frames(dwst_module *module, const wchar_t *name, Dwarf_Addr image_base,
    Dwarf_Addr addr, DwarfFrames *frames);
