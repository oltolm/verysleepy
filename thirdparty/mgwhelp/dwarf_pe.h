/*
 * Copyright 2012 Jose Fonseca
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

// libdwarf reading a PE image, or the debug file its .gnu_debuglink names. Internal to
// dwarf_module.c.
#pragma once

#include <windows.h>

#include <libdwarf.h>

#include "base.h"

// Opens the DWARF of the image mapped at base, which must stay mapped until pe_dwarf_close; what
// it keeps lives in a. DW_DLV_*.
int pe_dwarf_open(Arena *a, BYTE *base, SIZE_T size, const wchar_t *image, Dwarf_Debug *ret_dbg, Dwarf_Error *error);
int pe_dwarf_close(Dwarf_Debug dbg);
