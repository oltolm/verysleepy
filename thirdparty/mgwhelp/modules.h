/*
 * Copyright 2002-2013 Jose Fonseca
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

// The processes mgwhelp serves, the modules loaded in each, and what an address in them is.
#pragma once

#include <windows.h>

#include "dwarf_module.h"

#include "base.h"

typedef struct Module Module;

// An address looked up: its module and DWARF frames. Callers walking inline frames ask about the
// same address several times in a row, so each process keeps its last lookup; it is valid until
// the next one.
typedef struct Lookup {
    DWORD64 address;
    Module *module;       // NULL when the address is in no module whose file could be read
    DWORD64 module_base;
    DwarfFrames frames;   // empty when the address has no DWARF
} Lookup;

[[nodiscard]] Err modules_init(void);
void modules_release(void);

void process_add(HANDLE process);
void process_remove(HANDLE process);

// A module being loaded at base, file and image_name optional; one that couldn't be read before
// is tried again.
void module_load(HANDLE process, HANDLE file, const wchar_t *image_name, DWORD64 base);
// Forgets the module at base, as another may be loaded there.
void module_unload(HANDLE process, DWORD64 base);

const Lookup *lookup_address(HANDLE process, DWORD64 address);
// The nearest symbol at or below the looked-up address in its module's PE symbol table; name is
// not terminated.
bool lookup_pe_symbol(const Lookup *l, const char **name, int *name_len, DWORD64 *displacement);
