/*
 * Copyright 2013-2015 Jose Fonseca
 * Copyright 2009 Kai Wang
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 *
 *
 * Based on elftoolchain-0.6.1/addr2line/addr2line.c
 */

#include <limits.h>

#include "dwarf_find.h"

typedef struct FindContext {
    Dwarf_Addr addr;
    Dwarf_Addr function_addr;
    Dwarf_Addr line_addr;
    DwarfFrames *frames;
    Err err;   // the first failure; later frames are dropped
} FindContext;

// dwarfstack reports DWST_FUNC_ADDR and DWST_LINE_ADDR (when known) before the file and line of
// each frame, innermost inlined function first.
static void find_frames_cb(uint64_t addr, const wchar_t *filename, int lineno, const char *funcname,
    void *context, int columnno)
{
    (void)columnno;
    FindContext *ctx = context;
    switch (lineno) {
    case DWST_BASE_ADDR:
    case DWST_NOT_FOUND:
    case DWST_NO_DBG_SYM:
    case DWST_NO_SRC_FILE:
        return;
    case DWST_FUNC_ADDR:
        ctx->function_addr = addr;
        return;
    case DWST_LINE_ADDR:
        ctx->line_addr = addr;
        return;
    }

    DwarfFrame f = { .function_addr = ctx->function_addr, .line = (unsigned)lineno, .line_addr = ctx->line_addr };
    if (f.function_addr)
        f.offset_addr = ctx->addr - f.function_addr;
    if (f.line_addr)
        f.line_offset_addr = ctx->addr - f.line_addr;
    ctx->function_addr = 0;
    ctx->line_addr = 0;
    if (ctx->err != OK)
        return;

    Arena *a = ctx->frames->arena;
    const char *fn = funcname ? funcname : "";
    int fn_len = 0;
    while (fn[fn_len])
        fn_len++;
    Str file = str_from_win32(filename, INT_MAX);
    char *function = ARENA_NEW(a, char, fn_len + 1);
    wchar_t *file_copy = ARENA_NEW(a, wchar_t, file.len + 1);
    if (!function || !file_copy) {
        ctx->err = ERR_FULL;
        return;
    }
    mem_copy(function, fn, (size_t)fn_len);
    mem_copy(file_copy, file.chars, (size_t)file.len * sizeof(wchar_t));
    f.function = function;
    f.file = file_copy;
    ctx->err = array_push(ctx->frames, f);
}

Err dwarf_find_frames(dwst_module *module, const wchar_t *name, Dwarf_Addr image_base, Dwarf_Addr addr,
    DwarfFrames *frames)
{
    FindContext ctx = { .addr = addr, .frames = frames };
    uint64_t addrs[] = { addr };
    dwstOfModuleW(module, name, image_base, addrs, 1, find_frames_cb, &ctx);
    return ctx.err;
}
