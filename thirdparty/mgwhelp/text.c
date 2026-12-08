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

#include <windows.h>
#include <dbghelp.h>

#include "demangle.h"

#include "text.h"

wchar_t *to_wide(Arena *a, UINT code_page, const char *s, int *len)
{
    int n = MultiByteToWideChar(code_page, 0, s, -1, NULL, 0);
    wchar_t *w = ARENA_NEW(a, wchar_t, n > 0 ? n : 1);
    if (!w)
        return NULL;
    *len = n > 0 && MultiByteToWideChar(code_page, 0, s, -1, w, n) == n ? n - 1 : 0;
    w[*len] = 0;
    return w;
}

char *to_narrow(Arena *a, UINT code_page, const wchar_t *s, int *len)
{
    int n = WideCharToMultiByte(code_page, 0, s, -1, NULL, 0, NULL, NULL);
    char *c = ARENA_NEW(a, char, n > 0 ? n : 1);
    if (!c)
        return NULL;
    *len = n > 0 && WideCharToMultiByte(code_page, 0, s, -1, c, n, NULL, NULL) == n ? n - 1 : 0;
    c[*len] = 0;
    return c;
}

ULONG copy_truncated_w(const wchar_t *s, int len, wchar_t *dst, size_t cch)
{
    if (cch == 0)
        return 0;
    size_t n = (size_t)len < cch - 1 ? (size_t)len : cch - 1;
    if (n > 0 && n < (size_t)len && s[n - 1] >= 0xd800 && s[n - 1] <= 0xdbff)
        --n;
    mem_copy(dst, s, n * sizeof *dst);
    dst[n] = 0;
    return (ULONG)n;
}

ULONG copy_truncated_a(const char *s, int len, char *dst, size_t cch)
{
    if (cch == 0)
        return 0;
    size_t n = (size_t)len < cch - 1 ? (size_t)len : cch - 1;
    mem_copy(dst, s, n);
    dst[n] = 0;
    return (ULONG)n;
}

typedef struct Demangled {
    ARRAY(char) chars;
    bool full;
} Demangled;

static void demangle_put(const char *s, size_t n, void *opaque)
{
    Demangled *out = opaque;
    if (out->full || array_reserve(&out->chars, out->chars.count + (int)n + 1) != OK) {
        out->full = true;
        return;
    }
    mem_copy(out->chars.items + out->chars.count, s, n);
    out->chars.count += (int)n;
}

const char *demangle(Arena *a, const char *mangled, DWORD flags)
{
    // There can be false positives, such as "_ZwTerminateProcess@8".
    if (mangled[0] != '_' || mangled[1] != 'Z')
        return NULL;

    int options = DMGL_PARAMS | DMGL_TYPES;
    if (flags & UNDNAME_NAME_ONLY)
        options = DMGL_NO_OPTS;
    if (flags & UNDNAME_NO_ARGUMENTS)
        options &= ~DMGL_PARAMS;

    Demangled out = { .full = false };
    array_init(&out.chars, a);
    if (!cplus_demangle_v3_callback(mangled, options, demangle_put, &out) || out.full
        || array_push(&out.chars, '\0') != OK)
        return NULL;
    return out.chars.items;
}
