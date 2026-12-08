// The exports: CSV, callgrind, speedscope JSON, and folded stacks for flame graphs. They follow
// the root and the thread filter; callgrind also skips what the name filters hide and, when
// collapsing, OS code.
#include "capture.h"
#include "appinfo.h"
#include "version.h"

// Buffered UTF-8 into a file; in text mode \n goes out as \r\n.
typedef struct Writer {
    HANDLE file;
    bool text;
    bool failed;
    Bytes out;
} Writer;

static void defer_writer_close(Writer *w) { defer_close_handle(&w->file); }

static SleepyErr w_open(Writer *w, SleepyStr path, bool text, Arena *a)
{
    SleepyErr e = check_str(path);
    if (e != SLEEPY_OK)
        return e;
    Path p;
    if (path_set(&p, path) != OK)
        return core_fail(SLEEPY_ERR_INVALID, "The path is too long");
    if (bytes_in_arena(a, 1 << 16, &w->out) != OK)
        return core_fail_memory();
    w->text = text;
    w->file = CreateFileW(path_cstr(&p), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (w->file == INVALID_HANDLE_VALUE)
        return core_fail(SLEEPY_ERR_FAILED, "Could not export profile data.");
    return SLEEPY_OK;
}

static void w_flush(Writer *w)
{
    DWORD wrote;
    if (w->out.len && !w->failed &&
        (!WriteFile(w->file, w->out.chars, (DWORD)w->out.len, &wrote, NULL) || wrote != (DWORD)w->out.len))
        w->failed = true;
    bytes_clear(&w->out);
}

static SleepyErr w_finish(Writer *w)
{
    w_flush(w);
    BOOL closed = CloseHandle(w->file);
    w->file = NULL;
    if (w->failed || !closed)
        return core_fail(SLEEPY_ERR_FAILED, "Could not export profile data.");
    return SLEEPY_OK;
}

static void w_bytes(Writer *w, const char *p, int n)
{
    while (n > 0) {
        int run = 0;
        while (run < n && !(w->text && p[run] == '\n'))
            run++;
        for (int at = 0; at < run;) {
            int room = w->out.cap - 1 - w->out.len;
            if (room <= 0) {
                w_flush(w);
                continue;
            }
            int take = run - at < room ? run - at : room;
            bytes_put(&w->out, p + at, take);
            at += take;
        }
        if (run < n) {
            if (w->out.cap - 1 - w->out.len < 2)
                w_flush(w);
            bytes_put(&w->out, "\r\n", 2);
            run++;
        }
        p += run;
        n -= run;
    }
}

#define w_lit(w, lit) w_bytes((w), (lit), (int)sizeof(lit) - 1)

static void w_str(Writer *w, Str s)
{
    for (int at = 0; at < s.len;) {
        int take = s.len - at < 1024 ? s.len - at : 1024;
        if (take < s.len - at && s.chars[at + take - 1] >= 0xD800 && s.chars[at + take - 1] <= 0xDBFF)
            take--;   // not between a surrogate pair's halves
        BYTES(b, 4096);
        bytes_put_str(&b, str_sub(s, at, take));
        w_bytes(w, b.chars, b.len);
        at += take;
    }
}

#define w_printf(w, fmt, ...) \
    do { PRINTF_CHECK(fmt __VA_OPT__(,) __VA_ARGS__); w_printf_((w), L"" fmt __VA_OPT__(,) __VA_ARGS__); } while (0)

static void w_printf_(Writer *w, const wchar_t *fmt, ...)
{
    BUF(text, 256);
    va_list ap;
    va_start(ap, fmt);
    buf_vprintf_(&text, fmt, ap);
    va_end(ap);
    w_str(w, buf_str(&text));
}

// Where a stack ends in the view: just above the root.
static int stack_top(const SleepyCapture *c, const Stack *s)
{
    for (int i = 0; i < s->depth; i++)
        if (s->frames[i].symbol == c->root)
            return i + 1;
    return s->depth;
}

// ---- CSV ---------------------------------------------------------------------------------------

static void w_csv_field(Writer *w, Str s)
{
    w_lit(w, "\"");
    int from = 0;
    for (int i = 0; i < s.len; i++) {
        if (s.chars[i] == L'"') {
            w_str(w, str_sub(s, from, i - from));
            w_lit(w, "\"");
            from = i;
        }
    }
    w_str(w, str_sub(s, from, -1));
    w_lit(w, "\"");
}

SleepyErr sleepy_capture_export_csv(SleepyCapture *c, SleepyStr path)
{
    ARENA_SCOPE(scope, &c->scratch);
    Writer w DEFER(defer_writer_close) = { 0 };
    SleepyErr e = w_open(&w, path, true, &c->scratch);
    if (e != SLEEPY_OK)
        return e;
    const Model *m = c->model;
    w_lit(&w, "Name,Exclusive secs,Inclusive secs,% Exclusive,% Inclusive,Module,Source File,Source Line\n");
    for (int i = 0; i < m->symbols.count; i++) {
        const Symbol *s = &m->symbols.items[i];
        w_csv_field(&w, s->name);
        w_printf(&w, ",%g,%g,%g,%g,", s->exclusive, s->inclusive, m->total > 0 ? s->exclusive * 100.0 / m->total : 0.0,
                 m->total > 0 ? s->inclusive * 100.0 / m->total : 0.0);
        w_csv_field(&w, m->modules.items[s->module]);
        w_lit(&w, ",");
        w_csv_field(&w, m->files.items[s->file]);
        w_printf(&w, ",%u\n", line_at(m, s->address));
    }
    return w_finish(&w);
}

// ---- Callgrind ---------------------------------------------------------------------------------

typedef struct LineCost {
    unsigned line;
    double samples;
} LineCost;

typedef struct CallCost {
    unsigned line;
    int callee;
    double samples;
    unsigned calls;
} CallCost;

// A name's number in the file, and the name the first time; file names with / for QCachegrind.
static Err w_name(Writer *w, Table *ids, const char *key, Str name, bool file)
{
    int before = ids->count;
    long long *id;
    if (table_put(ids, KEY_S(name), (void **)&id) != OK)
        return ERR_FULL;
    if (ids->count == before) {
        w_printf(w, "%s=(%lld)\n", key, *id);
        return OK;
    }
    *id = ids->count;
    w_printf(w, "%s=(%lld) ", key, *id);
    int from = 0;
    for (int i = 0; file && i < name.len; i++) {
        if (name.chars[i] == L'\\') {
            w_str(w, str_sub(name, from, i - from));
            w_lit(w, "/");
            from = i + 1;
        }
    }
    w_str(w, str_sub(name, from, -1));
    w_lit(w, "\n");
    return OK;
}

static void w_events(Writer *w, unsigned line, double samples, double duration)
{
    w_printf(w, "%u %llu %llu\n", line, (unsigned long long)(samples * 1000000.0 + 0.499999999),
             (unsigned long long)(duration > 0 ? samples * 1000000.0 / duration + 0.499999999 : 0));
}

SleepyErr sleepy_capture_export_callgrind(SleepyCapture *c, SleepyStr path, SleepyProgressFn progress, void *ctx)
{
    ARENA_SCOPE(scope, &c->scratch);
    Arena *a = &c->scratch;
    Writer w DEFER(defer_writer_close) = { 0 };
    SleepyErr e = w_open(&w, path, false, a);
    if (e != SLEEPY_OK)
        return e;
    const Model *m = c->model;
    Progress p = { progress, ctx };
    int count = m->symbols.count;

    // Skipped: what the name filters hide, and OS code when collapsing.
    bool *skipped = ARENA_NEW(a, bool, count + 1);
    // The stacks in the view that have each symbol: list[starts[n]..starts[n + 1]).
    int *starts = ARENA_NEW(a, int, count + 2);
    int *fill = ARENA_NEW(a, int, count + 1);
    bool *seen = ARENA_NEW(a, bool, count + 1);
    if (!skipped || !starts || !fill || !seen)
        return core_fail_memory();
    for (int n = 0; n < count; n++) {
        const Symbol *s = &m->symbols.items[n];
        skipped[n] = (c->collapse_os && (s->collapse_function || s->collapse_module)) || s->filtered;
    }
    for (int i = 0; i < m->stacks.count; i++) {
        const Stack *s = &m->stacks.items[i];
        if (!s->included)
            continue;
        for (int f = 0; f < s->depth; f++) {
            if (!seen[s->frames[f].symbol])
                starts[s->frames[f].symbol + 1]++;
            seen[s->frames[f].symbol] = true;
        }
        for (int f = 0; f < s->depth; f++)
            seen[s->frames[f].symbol] = false;
    }
    for (int n = 0; n < count; n++) {
        starts[n + 1] += starts[n];
        fill[n] = starts[n];
    }
    int *list = ARENA_NEW(a, int, starts[count] + 1);
    if (!list)
        return core_fail_memory();
    for (int i = 0; i < m->stacks.count; i++) {
        const Stack *s = &m->stacks.items[i];
        if (!s->included)
            continue;
        for (int f = 0; f < s->depth; f++) {
            if (!seen[s->frames[f].symbol])
                list[fill[s->frames[f].symbol]++] = i;
            seen[s->frames[f].symbol] = true;
        }
        for (int f = 0; f < s->depth; f++)
            seen[s->frames[f].symbol] = false;
    }

    w_lit(&w, "# callgrind format\n");
    w_lit(&w, "event: t : Microseconds Spent Total\n");
    w_lit(&w, "event: ps : Microseconds Spent Per Second\n");
    w_lit(&w, "events: t ps\n");
    double duration = 1.0;
    for (int i = 0; i < m->stats.count; i++) {
        Str line = m->stats.items[i];
        if (str_starts(line, STR(L"Filename: "))) {
            w_lit(&w, "cmd: ");
            w_str(&w, str_sub(line, 10, -1));
            w_lit(&w, "\n");
        }
        if (str_starts(line, STR(L"Date: "))) {
            w_lit(&w, "desc: ");
            w_str(&w, str_sub(line, 6, -1));
            w_lit(&w, "\n");
        }
        int at = 10;
        if (str_starts(line, STR(L"Duration: ")) && !parse_double(line, &at, &duration))
            duration = 0;
    }

    Table ob, fl, fn;
    table_init(&ob, a, KEY_STR, sizeof(long long));
    table_init(&fl, a, KEY_STR, sizeof(long long));
    table_init(&fn, a, KEY_STR, sizeof(long long));
    ARRAY(LineCost) self;
    ARRAY(CallCost) calls;
    array_init(&self, a);
    array_init(&calls, a);
    for (int n = 0; n < count; n++) {
        if (!progress_report(p, STR(L"Writing callgrind file..."), n, count > 0 ? count : 1))
            return core_fail_cancelled();
        const Symbol *sym = &m->symbols.items[n];
        array_clear(&self);
        array_clear(&calls);
        for (int k = starts[n]; k < starts[n + 1]; k++) {
            const Stack *s = &m->stacks.items[list[k]];
            int depth = s->depth, top = s->depth - 1;
            for (int i = 0; i < depth; i++) {
                const Frame *f = &s->frames[i];
                if (f->symbol == c->root)
                    depth = i + 1;   // nothing above the root
                if (f->symbol != n)
                    continue;
                // A skipped function's own row goes on where its caller is not skipped.
                if (skipped[n] && (i == top || skipped[s->frames[i + 1].symbol]))
                    continue;
                const Frame *callee = i ? &s->frames[i - 1] : NULL;
                if (!callee || (skipped[n] && skipped[callee->symbol])) {
                    int at = 0;
                    while (at < self.count && self.items[at].line < f->line)
                        at++;
                    if (at == self.count || self.items[at].line != f->line) {
                        if (array_push(&self, ((LineCost){ 0 })) != OK)
                            return core_fail_memory();
                        mem_move(self.items + at + 1, self.items + at, (size_t)(self.count - 1 - at) * sizeof(LineCost));
                        self.items[at] = (LineCost){ f->line, 0 };
                    }
                    self.items[at].samples += s->weight;
                } else if (i < top || callee->symbol != n) {   // not the leaf calling itself
                    int at = 0;
                    while (at < calls.count && (calls.items[at].line < f->line ||
                                                (calls.items[at].line == f->line && calls.items[at].callee < callee->symbol)))
                        at++;
                    if (at == calls.count || calls.items[at].line != f->line || calls.items[at].callee != callee->symbol) {
                        if (array_push(&calls, ((CallCost){ 0 })) != OK)
                            return core_fail_memory();
                        mem_move(calls.items + at + 1, calls.items + at, (size_t)(calls.count - 1 - at) * sizeof(CallCost));
                        calls.items[at] = (CallCost){ f->line, callee->symbol, 0, 0 };
                    }
                    calls.items[at].samples += s->weight;
                    calls.items[at].calls++;
                }
            }
        }
        if (!self.count && !calls.count)
            continue;

        w_lit(&w, "\n");
        if (w_name(&w, &ob, "ob", m->modules.items[sym->module], false) != OK ||
            w_name(&w, &fl, "fl", m->files.items[sym->file], true) != OK || w_name(&w, &fn, "fn", sym->name, false) != OK)
            return core_fail_memory();
        for (int i = 0; i < self.count; i++)
            w_events(&w, self.items[i].line, self.items[i].samples, duration);
        for (int i = 0; i < calls.count; i++) {
            const Symbol *callee = &m->symbols.items[calls.items[i].callee];
            if (w_name(&w, &ob, "cob", m->modules.items[callee->module], false) != OK ||
                w_name(&w, &fl, "cfl", m->files.items[callee->file], true) != OK ||
                w_name(&w, &fn, "cfn", callee->name, false) != OK)
                return core_fail_memory();
            w_printf(&w, "calls=%u %u\n", calls.items[i].calls, line_at(m, callee->address));
            w_events(&w, calls.items[i].line, calls.items[i].samples, duration);
        }
    }
    return w_finish(&w);
}

// ---- Speedscope --------------------------------------------------------------------------------

static void w_json(Writer *w, Str s)
{
    w_lit(w, "\"");
    int from = 0;
    for (int i = 0; i < s.len; i++) {
        wchar_t ch = s.chars[i];
        if (ch != L'\\' && ch != L'"' && ch >= 0x20)
            continue;
        w_str(w, str_sub(s, from, i - from));
        if (ch < 0x20) {
            w_printf(w, "\\u%04X", (unsigned)ch);
        } else {
            w_lit(w, "\\");
            w_str(w, str_sub(s, i, 1));
        }
        from = i + 1;
    }
    w_str(w, str_sub(s, from, -1));
    w_lit(w, "\"");
}

SleepyErr sleepy_capture_export_speedscope(SleepyCapture *c, SleepyStr path)
{
    ARENA_SCOPE(scope, &c->scratch);
    Writer w DEFER(defer_writer_close) = { 0 };
    SleepyErr e = w_open(&w, path, true, &c->scratch);
    if (e != SLEEPY_OK)
        return e;
    const Model *m = c->model;
    w_lit(&w, "{\n");
    w_lit(&w, "    \"$schema\": \"https://www.speedscope.app/file-format-schema.json\",\n");
    w_lit(&w, "    \"name\": ");
    w_json(&w, m->target);
    w_lit(&w, ",\n");
    w_lit(&w, "    \"exporter\": \"" APPNAME "@" VERSION "\",\n");
    w_lit(&w, "    \"shared\": {\n");
    w_lit(&w, "        \"frames\": [\n");
    for (int i = 0; i < m->symbols.count; i++) {
        const Symbol *s = &m->symbols.items[i];
        if (i)
            w_lit(&w, ",\n");
        w_lit(&w, "            {\n");
        w_lit(&w, "                \"name\": ");
        w_json(&w, s->name);
        w_lit(&w, ",\n");
        w_lit(&w, "                \"file\": ");
        w_json(&w, m->files.items[s->file]);
        w_lit(&w, ",\n");
        w_printf(&w, "                \"line\": %u\n", line_at(m, s->address));
        w_lit(&w, "            }");
    }
    w_lit(&w, "\n");
    w_lit(&w, "        ]\n");
    w_lit(&w, "    },\n");
    w_lit(&w, "    \"profiles\": [\n");
    w_lit(&w, "        {\n");
    w_lit(&w, "            \"type\": \"sampled\",\n");
    w_lit(&w, "            \"name\": ");
    w_json(&w, m->target);
    w_lit(&w, ",\n");
    w_lit(&w, "            \"unit\": \"seconds\",\n");
    w_lit(&w, "            \"startValue\": 0,\n");
    w_printf(&w, "            \"endValue\": %g,\n", m->duration);
    w_lit(&w, "            \"samples\": [\n");
    bool first = true;
    for (int i = 0; i < m->stacks.count; i++) {
        const Stack *s = &m->stacks.items[i];
        if (!s->included)
            continue;
        if (!first)
            w_lit(&w, ",\n");
        first = false;
        w_lit(&w, "                [\n");
        // From the root to the leaf.
        for (int top = stack_top(c, s), f = top; f-- > 0;) {
            if (f != top - 1)
                w_lit(&w, ",\n");
            w_printf(&w, "                    %d", s->frames[f].symbol);
        }
        w_lit(&w, "\n");
        w_lit(&w, "                ]");
    }
    w_lit(&w, "\n");
    w_lit(&w, "            ],\n");
    w_lit(&w, "            \"weights\": [\n");
    first = true;
    for (int i = 0; i < m->stacks.count; i++) {
        const Stack *s = &m->stacks.items[i];
        if (!s->included)
            continue;
        if (!first)
            w_lit(&w, ",\n");
        first = false;
        w_printf(&w, "                %g", s->weight);
    }
    w_lit(&w, "\n");
    w_lit(&w, "            ]\n");
    w_lit(&w, "        }\n");
    w_lit(&w, "    ]\n");
    w_lit(&w, "}\n");
    return w_finish(&w);
}

// ---- Flame graph (folded stacks) ---------------------------------------------------------------

typedef struct Folded {
    Str stack;
    double samples;
} Folded;

static int folded_order(void *ctx, int a, int b)
{
    const Folded *f = ctx;
    return str_cmp(f[a].stack, f[b].stack);
}

SleepyErr sleepy_capture_export_flamegraph(SleepyCapture *c, SleepyStr path)
{
    ARENA_SCOPE(scope, &c->scratch);
    Arena *a = &c->scratch;
    Writer w DEFER(defer_writer_close) = { 0 };
    SleepyErr e = w_open(&w, path, false, a);   // flamegraph.pl strips only \n
    if (e != SLEEPY_OK)
        return e;
    const Model *m = c->model;

    // root;...;leaf, each distinct stack once with its samples summed.
    Table index;
    table_init(&index, a, KEY_STR, sizeof(int));
    ARRAY(Folded) stacks;
    array_init(&stacks, a);
    for (int i = 0; i < m->stacks.count; i++) {
        const Stack *s = &m->stacks.items[i];
        if (!s->included || s->weight <= 0.0 || !s->depth)
            continue;
        int top = stack_top(c, s), len = top - 1;
        for (int f = 0; f < top; f++)
            len += m->symbols.items[s->frames[f].symbol].name.len;
        Buf folded;
        if (buf_in_arena(a, len + 1, &folded) != OK)
            return core_fail_memory();
        for (int f = top; f-- > 0;) {
            if (folded.len)
                buf_putc(&folded, L';');
            Str name = m->symbols.items[s->frames[f].symbol].name;
            for (int k = 0; k < name.len; k++)
                buf_putc(&folded, name.chars[k] == L';' ? L':' : name.chars[k] == L'\n' || name.chars[k] == L'\r' ? L' ' : name.chars[k]);
        }
        int before = index.count;
        int *at;
        if (table_put(&index, KEY_S(buf_str(&folded)), (void **)&at) != OK)
            return core_fail_memory();
        if (index.count > before) {
            *at = stacks.count;
            if (array_push(&stacks, ((Folded){ buf_str(&folded), 0 })) != OK)
                return core_fail_memory();
        }
        stacks.items[*at].samples += s->weight;
    }
    int n = stacks.count;
    int *order = ARENA_NEW(a, int, n + 1);
    if (!order)
        return core_fail_memory();
    for (int i = 0; i < n; i++)
        order[i] = i;
    if (sort_ints(order, n, folded_order, stacks.items, a) != OK)
        return core_fail_memory();

    // Weights in milliseconds, as integers; the running total is rounded rather than each stack,
    // so the file's total matches the views (/cpuonly weights are fractions of a sample).
    double exact = 0;
    long long written = 0;
    for (int i = 0; i < n; i++) {
        const Folded *f = &stacks.items[order[i]];
        exact += f->samples * 1000.0;
        long long weight = __builtin_llround(exact) - written;
        if (weight <= 0)
            continue;
        written += weight;
        w_str(&w, f->stack);
        w_printf(&w, " %lld\n", weight);
    }
    return w_finish(&w);
}
