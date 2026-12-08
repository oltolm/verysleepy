// The shell's autocomplete with our own IEnumString. The objects are static, so the counts do
// nothing; a snapshot is an arena holding a string set, released once it is swapped out.
#include "complete.h"
#include <shlguid.h>

struct CompleteNames {
    Arena arena;   // holds this struct too
    Table set;     // KEY_STR, no values
};

static inline void defer_unlock(SRWLOCK **l) { if (*l) ReleaseSRWLockExclusive(*l); }

static HRESULT STDMETHODCALLTYPE enum_query(IEnumString *self, REFIID riid, void **out)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IEnumString)) {
        *out = self;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE enum_addref(IEnumString *self) { (void)self; return 2; }
static ULONG STDMETHODCALLTYPE enum_release(IEnumString *self) { (void)self; return 1; }

// On the shell's worker thread.
static HRESULT STDMETHODCALLTYPE enum_next(IEnumString *self, ULONG n, LPOLESTR *out, ULONG *fetched)
{
    Completion *c = (Completion *)self;
    SRWLOCK *held DEFER(defer_unlock) = &c->lock;
    AcquireSRWLockExclusive(held);
    ULONG got = 0;
    while (got < n && c->names) {
        int i = table_next(&c->names->set, c->cursor);
        if (i < 0)
            break;
        Str s = c->names->set.keys[i].s;
        wchar_t *copy = CoTaskMemAlloc(((size_t)s.len + 1) * sizeof(wchar_t));   // the caller frees it
        if (!copy)
            break;
        mem_copy(copy, s.chars, (size_t)s.len * sizeof(wchar_t));
        copy[s.len] = 0;
        out[got++] = copy;
        c->cursor = i;
    }
    if (fetched)
        *fetched = got;
    return got == n ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE enum_skip(IEnumString *self, ULONG n)
{
    Completion *c = (Completion *)self;
    SRWLOCK *held DEFER(defer_unlock) = &c->lock;
    AcquireSRWLockExclusive(held);
    for (ULONG k = 0; k < n; k++) {
        int i = c->names ? table_next(&c->names->set, c->cursor) : -1;
        if (i < 0)
            return S_FALSE;
        c->cursor = i;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE enum_reset(IEnumString *self)
{
    Completion *c = (Completion *)self;
    SRWLOCK *held DEFER(defer_unlock) = &c->lock;
    AcquireSRWLockExclusive(held);
    c->cursor = -1;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE enum_clone(IEnumString *self, IEnumString **out)
{
    (void)self;
    *out = NULL;
    return E_NOTIMPL;
}

IEnumStringVtbl complete_vtbl = {
    .QueryInterface = enum_query, .AddRef = enum_addref, .Release = enum_release,
    .Next = enum_next, .Skip = enum_skip, .Reset = enum_reset, .Clone = enum_clone,
};

Err complete_attach(Completion *c, HWND edit)
{
    IAutoComplete2 *ac = NULL;
    if (FAILED(CoCreateInstance(&CLSID_AutoComplete, NULL, CLSCTX_INPROC_SERVER, &IID_IAutoComplete2, (void **)&ac)))
        return ERR_COM;
    if (FAILED(ac->lpVtbl->SetOptions(ac, ACO_AUTOSUGGEST | ACO_UPDOWNKEYDROPSLIST)) ||
        FAILED(ac->lpVtbl->Init(ac, edit, (IUnknown *)&c->iface, NULL, NULL))) {
        ac->lpVtbl->Release(ac);
        return ERR_COM;
    }
    c->ac = ac;   // kept for the edit's life
    return OK;
}

Err complete_set(Completion *c, const SleepyStrings *names, Str seps)
{
    Arena a;
    if (arena_init(&a, 256 << 20) != OK)
        return ERR_FULL;
    CompleteNames *n = ARENA_NEW(&a, CompleteNames, 1);
    if (!n) {
        arena_release(&a);
        return ERR_FULL;
    }
    n->arena = a;   // from here on only this copy is used
    set_init(&n->set, &n->arena, KEY_STR);
    Err e = OK;
    for (int i = 0; e == OK && i < names->count; i++) {
        Str s = names->items[i];
        if (s.len)
            e = set_add(&n->set, KEY_S(s));
        for (int from = 0, at = 0; e == OK && seps.len && at <= s.len; at++) {
            if (at < s.len && str_find_char(seps, s.chars[at]) < 0)
                continue;
            if (at > from && at - from < s.len)
                e = set_add(&n->set, KEY_S(str_sub(s, from, at - from)));
            from = at + 1;
        }
    }
    if (e != OK) {
        Arena mine = n->arena;
        arena_release(&mine);
        return e;
    }
    CompleteNames *old;
    {
        SRWLOCK *held DEFER(defer_unlock) = &c->lock;
        AcquireSRWLockExclusive(held);
        old = c->names;
        c->names = n;
        c->cursor = -1;
    }
    if (old) {
        Arena theirs = old->arena;
        arena_release(&theirs);
    }
    return OK;
}

bool complete_dropped(Completion *c)
{
    IAutoCompleteDropDown *dd = NULL;
    if (!c->ac || FAILED(c->ac->lpVtbl->QueryInterface(c->ac, &IID_IAutoCompleteDropDown, (void **)&dd)))
        return false;
    DWORD flags = 0;
    bool shown = SUCCEEDED(dd->lpVtbl->GetDropDownStatus(dd, &flags, NULL)) && (flags & ACDD_VISIBLE);
    dd->lpVtbl->Release(dd);
    return shown;
}
