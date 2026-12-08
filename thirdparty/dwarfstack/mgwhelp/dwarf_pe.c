/*
 * Copyright 2012 Jose Fonseca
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
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */


#include <stdlib.h>

#include <windows.h>

#include "config.h"
#include "libdwarf_private.h"
#include "dwarf.h"
#include "libdwarf.h"
#include "dwarf_base_types.h"
#include "dwarf_opaque.h"

wchar_t *
dwst_ansi2wide(const char *str)
{
    if (!str) return NULL;
    int len = MultiByteToWideChar(CP_ACP, 0, str, -1, NULL, 0);
    if (!len) return NULL;
    wchar_t *strW = malloc(2 * len);
    if (!strW) return NULL;
    len = MultiByteToWideChar(CP_ACP, 0, str, -1, strW, len);
    if (!len) strW[0] = 0;
    return strW;
}

char *
dwst_wide2ansi(const wchar_t *str)
{
    if (!str) return NULL;
    int len = WideCharToMultiByte(CP_ACP, 0, str, -1, NULL, 0, NULL, NULL);
    if (!len) return NULL;
    char *strA = malloc(len);
    if (!strA) return NULL;
    len = WideCharToMultiByte(CP_ACP, 0, str, -1, strA, len, NULL, NULL);
    if (!len) strA[0] = 0;
    return strA;
}
