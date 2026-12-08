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
#include <psapi.h>

#include "modules.h"
#include "pe.h"
#include "text.h"

struct Module {
    Link link;
    DWORD64 base;
    Path image_name;   // terminated

    // NULL if the image couldn't be opened, or isn't a valid PE image.
    BYTE *file_base;
    SIZE_T file_size;
    IMAGE_NT_HEADERS *nt;

    DWORD64 image_base_vma;

    // DWARF is only read on the first lookup that needs it.
    bool dwarf_loaded;
    DwarfModule *dwarf;
};

typedef struct Process {
    Link link;
    HANDLE handle;
    Arena arena;          // the modules
    Pool module_pool;
    Link modules;
    Arena lookup_arena;   // the last lookup's frames
    bool lookup_valid;
    Lookup lookup;
} Process;

static Arena process_arena;
static Pool process_pool;
static Link processes = { &processes, &processes };

Err modules_init(void)
{
    Err e = arena_init(&process_arena, 1 << 20);
    if (e == OK)
        pool_init(&process_pool, &process_arena, sizeof(Process));
    return e;
}

void modules_release(void)
{
    arena_release(&process_arena);
}

static Process *process_find(HANDLE handle)
{
    LIST_FOR(it, &processes) {
        Process *p = LIST_ENTRY(it, Process, link);
        if (p->handle == handle)
            return p;
    }
    return NULL;
}

void process_add(HANDLE handle)
{
    Process *p = pool_get(&process_pool);
    if (!p)
        return;
    if (arena_init(&p->arena, 64 << 20) != OK) {
        pool_put(&process_pool, p);
        return;
    }
    if (arena_init(&p->lookup_arena, 16 << 20) != OK) {
        arena_release(&p->arena);
        pool_put(&process_pool, p);
        return;
    }
    p->handle = handle;
    pool_init(&p->module_pool, &p->arena, sizeof(Module));
    list_init(&p->modules);
    array_init(&p->lookup.frames, &p->lookup_arena);
    list_push_front(&processes, &p->link);
}

static void module_destroy(Module *m)
{
    dwarf_module_close(m->dwarf);
    if (m->file_base)
        UnmapViewOfFile(m->file_base);
}

void process_remove(HANDLE handle)
{
    Process *p = process_find(handle);
    if (!p)
        return;
    LIST_FOR(it, &p->modules)
        module_destroy(LIST_ENTRY(it, Module, link));
    arena_release(&p->lookup_arena);
    arena_release(&p->arena);
    list_remove(&p->link);
    pool_put(&process_pool, p);
}

static Module *module_create(Process *process, HANDLE file, const wchar_t *image_name, DWORD64 base)
{
    Module *m = pool_get(&process->module_pool);
    if (!m)
        return NULL;
    m->base = base;
    // Remembered even without symbols, so that lookups don't retry opening it every time.
    list_push_front(&process->modules, &m->link);

    HANDLE own_file DEFER(defer_close_handle) = NULL;
    if (image_name) {
        if (path_set(&m->image_name, str_from_win32(image_name, PATH_CAP)) != OK) {
            OUTPUT_DEBUG("could not determine module name");
            return m;
        }
    } else {
        // SymGetModuleInfo64 is not reliable for this, as explained in
        // https://msdn.microsoft.com/en-us/library/windows/desktop/ms681336.aspx
        DWORD n = GetModuleFileNameExW(process->handle, (HMODULE)(UINT_PTR)base, m->image_name.chars, PATH_CAP);
        if (n == 0) {
            OUTPUT_DEBUG("could not determine module name");
            return m;
        }
        m->image_name.len = n < PATH_CAP ? (int)n : PATH_CAP - 1;
    }
    const wchar_t *name = path_cstr(&m->image_name);

    if (!file) {
        own_file = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
        if (own_file == INVALID_HANDLE_VALUE) {
            OUTPUT_DEBUG("%ls - file not found", name);
            return m;
        }
        file = own_file;
    }
    HANDLE mapping DEFER(defer_close_handle) = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!mapping)
        return m;
    // The view keeps the mapping alive.
    BYTE *view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (!view)
        return m;
    LARGE_INTEGER size;
    SIZE_T file_size = GetFileSizeEx(file, &size) ? (SIZE_T)size.QuadPart : 0;

    IMAGE_NT_HEADERS *nt = pe_nt_headers(view, file_size);
    if (!nt) {
        OUTPUT_DEBUG("%ls - not a valid PE image", name);
        UnmapViewOfFile(view);
        return m;
    }
    m->file_base = view;
    m->file_size = file_size;
    m->nt = nt;
    m->image_base_vma = pe_image_base(nt);
    return m;
}

static Module *module_find(Process *process, HANDLE file, const wchar_t *image_name, DWORD64 base)
{
    LIST_FOR(it, &process->modules) {
        Module *m = LIST_ENTRY(it, Module, link);
        if (m->base == base)
            return m;
    }
    return module_create(process, file, image_name, base);
}

static void module_remove(Process *process, DWORD64 base)
{
    LIST_FOR(it, &process->modules) {
        Module *m = LIST_ENTRY(it, Module, link);
        if (m->base == base) {
            list_remove(&m->link);
            module_destroy(m);
            pool_put(&process->module_pool, m);
            process->lookup_valid = false;
            return;
        }
    }
}

void module_load(HANDLE handle, HANDLE file, const wchar_t *image_name, DWORD64 base)
{
    Process *process = process_find(handle);
    if (!process)
        return;

    // An earlier lookup may have found no module here.
    process->lookup_valid = false;

    Module *m = module_find(process, file, image_name, base);
    if (m && !m->file_base) {
        module_remove(process, base);
        module_find(process, file, image_name, base);
    }
}

void module_unload(HANDLE handle, DWORD64 base)
{
    Process *process = process_find(handle);
    if (process)
        module_remove(process, base);
}

// The base address of the module that contains address. SymGetModuleBase64 does the same, but
// often causes problems.
static DWORD64 get_module_base(HANDLE process, DWORD64 address)
{
    if (process == GetCurrentProcess()) {
        HMODULE module = NULL;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                (LPCWSTR)(UINT_PTR)address, &module))
            return (DWORD64)(UINT_PTR)module;
    }

    // Only image mappings are modules; not heap or JIT code, for example.
    MEMORY_BASIC_INFORMATION info;
    if (VirtualQueryEx(process, (LPCVOID)(UINT_PTR)address, &info, sizeof info) != 0 && info.Type == MEM_IMAGE)
        return (DWORD64)(UINT_PTR)info.AllocationBase;

    return SymGetModuleBase64(process, address);
}

const Lookup *lookup_address(HANDLE handle, DWORD64 address)
{
    static const Lookup no_lookup;

    Process *p = process_find(handle);
    if (!p)
        return &no_lookup;

    Lookup *l = &p->lookup;
    if (p->lookup_valid && l->address == address)
        return l;

    p->lookup_valid = true;
    l->address = address;
    l->module = NULL;
    l->module_base = 0;
    arena_reset(&p->lookup_arena, 0);
    array_init(&l->frames, &p->lookup_arena);

    DWORD64 base = get_module_base(handle, address);
    if (!base)
        return l;

    Module *m = module_find(p, NULL, NULL, base);
    if (!m || !m->file_base)
        return l;

    l->module = m;
    l->module_base = m->base;
    if (!m->dwarf_loaded) {
        m->dwarf_loaded = true;
        m->dwarf = dwarf_module_open(m->file_base, m->file_size, path_cstr(&m->image_name), m->image_base_vma);
    }
    if (m->dwarf && dwarf_module_find_frames(m->dwarf, m->base, address, &l->frames) != OK)
        array_clear(&l->frames);   // part of them would number the inline frames wrong
    return l;
}

bool lookup_pe_symbol(const Lookup *l, const char **name, int *name_len, DWORD64 *displacement)
{
    Module *m = l->module;
    if (!m)
        return false;
    DWORD64 addr = m->image_base_vma + l->address - m->base;
    return pe_find_symbol(m->file_base, m->file_size, m->nt, path_cstr(&m->image_name), addr, name, name_len,
        displacement);
}
