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

// Text: encoding conversions, copies cut to a caller's buffer, C++ demangling, debug output.
#pragma once

#include <windows.h>

#include "base.h"

#define OUTPUT_DEBUG(fmt, ...) \
    do { BUF(msg_, 512); buf_printf(&msg_, "MGWHELP: " fmt "\n" __VA_OPT__(,) __VA_ARGS__); \
        OutputDebugStringW(buf_cstr(&msg_)); } while (0)

// s, terminated, converted into the arena, terminated; empty when it does not convert, NULL when
// the arena is full. len excludes the terminator.
wchar_t *to_wide(Arena *a, UINT code_page, const char *s, int *len);
char *to_narrow(Arena *a, UINT code_page, const wchar_t *s, int *len);

// s copied to dst, cut short to fit cch characters with the terminator (the wide one not
// splitting a surrogate pair); the count copied, without the terminator.
ULONG copy_truncated_w(const wchar_t *s, int len, wchar_t *dst, size_t cch);
ULONG copy_truncated_a(const char *s, int len, char *dst, size_t cch);

// mangled demangled into the arena, terminated, as dbghelp's UNDNAME_* flags ask; NULL when it is
// not a mangled C++ name.
const char *demangle(Arena *a, const char *mangled, DWORD flags);
