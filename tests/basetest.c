// The GUI's base layer: arenas, pools, buffers and formatting, strings, and the containers; and
// the command line.
#include "base.h"
#include "cmdline.h"

static int failures;

static void check(bool ok, Str what)
{
    BUF(line, 256);
    buf_put(&line, ok ? STR(L"ok      ") : STR(L"FAILED  "));
    buf_put(&line, what);
    out_buf(&line);
    failures += !ok;
}

static bool buf_is(Buf *b, Str want)
{
    return !b->over && str_eq(buf_str(b), want);
}

static void test_arena_pool(void)
{
    Arena a;
    check(arena_init(&a, 1 << 20) == OK, STR(L"arena reserves"));
    char *p = ARENA_NEW(&a, char, 100);
    size_t mark = arena_mark(&a);
    double *d = ARENA_NEW(&a, double, 3);
    check(p && d && ((uintptr_t)d & 7) == 0, STR(L"arena aligns"));
    d[0] = 1;
    arena_reset(&a, mark);
    double *again = ARENA_NEW(&a, double, 3);
    check(again == d && again[0] == 0, STR(L"arena reuses after a reset, zeroed"));
    check(arena_push(&a, 2u << 20, 8) == NULL, STR(L"arena refuses more than it reserved"));
    check(ARENA_NEW(&a, char, 600000) != NULL, STR(L"arena commits on demand"));

    Pool pool;
    pool_init(&pool, &a, 40);
    void *x = pool_get(&pool), *y = pool_get(&pool);
    pool_put(&pool, x);
    void *z = pool_get(&pool);
    check(x && y && z == x && pool.live == 2, STR(L"pool reuses a freed slot"));
    arena_release(&a);
}

static Scratch fiber_scratch;
static void *main_fiber;

static void WINAPI scratch_fiber(void *param)
{
    (void)param;
    SCRATCH(s);
    if (scratch_begin(NULL, 0, &s) == OK)
        fiber_scratch = s;
    SwitchToFiber(main_fiber);
}

static void test_scratch(void)
{
    SCRATCH(s);
    check(scratch_begin(NULL, 0, &s) == OK && s.arena, STR(L"scratch begins"));
    int *kept = ARENA_NEW(s.arena, int, 4);
    size_t after = arena_mark(s.arena);
    {
        SCRATCH(other);
        check(scratch_begin(&s.arena, 1, &other) == OK && other.arena && other.arena != s.arena,
              STR(L"scratch avoids the arena a result is kept in"));
        SCRATCH(same);
        check(scratch_begin(NULL, 0, &same) == OK && same.arena == s.arena && same.mark == after,
              STR(L"scratch with no conflict nests in the first arena"));
        (void)ARENA_NEW(same.arena, int, 1000);
        Arena *both[] = { s.arena, other.arena };
        SCRATCH(none);
        check(scratch_begin(both, 2, &none) == ERR_FULL && !none.arena, STR(L"scratch refuses when both conflict"));
    }
    check(kept && arena_mark(s.arena) == after, STR(L"an inner scratch gives back only its own"));

    main_fiber = ConvertThreadToFiber(NULL);
    void *fiber = CreateFiber(0, scratch_fiber, NULL);
    SwitchToFiber(fiber);
    check(main_fiber && fiber && fiber_scratch.arena && fiber_scratch.arena != s.arena,
          STR(L"each fiber has its own scratch"));
    DeleteFiber(fiber);
    ConvertFiberToThread();
}

static void test_buf(void)
{
    BUF(b, 32);
    buf_put(&b, STR(L"a"));
    buf_printf(&b, "%d %#llx", -42, 0x7ff6ac1388ull);
    check(buf_is(&b, STR(L"a-42 0x7ff6ac1388")), STR(L"buf_printf appends numbers"));
    buf_clear(&b);
    buf_printf(&b, "%.2f %.2f %.0f %.1f", 2.675, 14.2549, -0.5, 0.0);
    check(buf_is(&b, STR(L"2.67 14.25 -0 0.0")), STR(L"buf_printf rounds the binary value"));
    buf_clear(&b);
    buf_printf(&b, "%6.3d|%-3u|%5.1f%%", 7, 1u, 99.95);
    check(buf_is(&b, STR(L"   007|1  |100.0%")), STR(L"buf_printf widths and precisions"));
    buf_clear(&b);
    Str s = STR(L"Mu\u00f1oz and more");
    buf_printf(&b, "\u00a9 %.*ls|%ls|%s", 5, s.chars, L"w", "n");
    check(buf_is(&b, STR(L"\u00a9 Mu\u00f1oz|w|n")), STR(L"buf_printf strings: UTF-8 literal, counted wide, narrow"));
    buf_clear(&b);
    int evaluated = 0;
    buf_printf(&b, "%d", ++evaluated);
    check(evaluated == 1 && buf_is(&b, STR(L"1")), STR(L"buf_printf evaluates its arguments once"));
    BUF(cut, 4);
    buf_printf(&cut, "%d", 123456);
    check(cut.over && str_eq(buf_str(&cut), STR(L"123")), STR(L"buf_printf keeps what fits and reports the overflow"));
    BUF(small, 4);
    buf_put(&small, STR(L"abcdef"));
    check(small.over && str_eq(buf_str(&small), STR(L"abc")) && buf_err(&small) == ERR_FULL,
          STR(L"buf keeps what fits and reports the overflow"));
    const wchar_t *c = buf_cstr(&small);
    check(c[3] == 0, STR(L"buf terminates for a Win32 call"));
}

static void test_str(void)
{
    Str s = STR(L"C:/src/verysleepy/tests/spinsleep.cpp");
    check(str_find(s, STR(L"tests")) == 18 && str_find(s, STR(L"nope")) == -1, STR(L"str_find"));
    check(str_find_nocase(s, STR(L"SPINSLEEP")) == 24, STR(L"str_find_nocase"));
    check(str_rfind_char(s, L'/') == 23 && str_find_char(s, L'/') == 2, STR(L"str_find_char and str_rfind_char"));
    check(str_starts(s, STR(L"C:/")) && str_ends(s, STR(L".cpp")) && !str_ends(s, STR(L".c")), STR(L"str_starts and str_ends"));
    check(str_eq(str_sub(s, 24, 9), STR(L"spinsleep")) && str_sub(s, 100, 5).len == 0, STR(L"str_sub clamps"));
    check(str_eq_nocase(STR(L"Spin"), STR(L"sPIN")) && !str_eq(STR(L"Spin"), STR(L"spin")), STR(L"str_eq and str_eq_nocase"));
    check(str_cmp(STR(L"ab"), STR(L"abc")) < 0 && str_cmp(STR(L"b"), STR(L"abc")) > 0 && str_cmp(s, s) == 0, STR(L"str_cmp"));
    check(str_eq(str_trim(STR(L" \t x y \r\n")), STR(L"x y")), STR(L"str_trim"));
    unsigned long long u;
    int i;
    check(str_to_u64(STR(L"0x7FF6ac1388"), 16, &u) == OK && u == 0x7ff6ac1388ull, STR(L"str_to_u64 hex"));
    check(str_to_u64(STR(L"12a"), 10, &u) == ERR_FORMAT && str_to_u64(STR(L""), 10, &u) == ERR_FORMAT,
          STR(L"str_to_u64 rejects junk"));
    check(str_to_int(STR(L"-17"), &i) == OK && i == -17 && str_to_int(STR(L"99999999999"), &i) == ERR_FORMAT,
          STR(L"str_to_int"));
    check(str_from_win32(L"abc\0def", 10).len == 3 && str_from_win32(NULL, 10).len == 0, STR(L"str_from_win32"));
    Path p;
    check(path_set(&p, s) == OK && path_cstr(&p)[p.len] == 0 && str_eq(path_str(&p), s), STR(L"path"));
    char mem[16];
    Bytes b = { 0, false, COUNTOF(mem), mem };
    bytes_put_str(&b, STR(L"\u00e4x"));
    check(!b.over && b.len == 3 && (unsigned char)b.chars[0] == 0xC3, STR(L"bytes as UTF-8"));
}

static void test_containers(void)
{
    Arena a;
    if (arena_init(&a, 64 << 20) != OK)
        return;

    ARRAY(int) arr;
    array_init(&arr, &a);
    bool ok = true;
    for (int i = 0; i < 1000; i++)
        ok &= array_push(&arr, i) == OK;
    array_remove(&arr, 0);
    check(ok && arr.count == 999 && arr.items[0] == 1 && array_top(&arr) == 999 && array_pop(&arr) == 999,
          STR(L"array grows, removes and pops"));

    DEQUE(unsigned long long) dq;
    deque_init(&dq, &a, 0);
    for (unsigned long long i = 1; i <= 5; i++)
        ok &= deque_push_back(&dq, i) == OK;
    ok &= deque_push_front(&dq, 0ull) == OK;
    unsigned long long front = deque_pop_front(&dq), back = deque_pop_back(&dq);
    for (unsigned long long i = 6; i <= 40; i++)   // wraps and grows
        ok &= deque_push_back(&dq, i) == OK;
    bool order = true;
    for (int i = 0; i < dq.count; i++)
        order &= deque_at(&dq, i) == (unsigned long long)(i < 4 ? i + 1 : i + 2);
    check(ok && front == 0 && back == 5 && dq.count == 39 && order, STR(L"deque pushes and pops at both ends, wraps and grows"));

    DEQUE(unsigned long long) ring;
    deque_init(&ring, &a, 4);
    for (unsigned long long i = 1; i <= 6; i++)
        ok &= deque_push_back(&ring, i) == OK;
    check(ok && ring.count == 4 && deque_at(&ring, 0) == 3 && deque_at(&ring, 3) == 6, STR(L"bounded deque drops the oldest"));

    typedef struct { Link link; int v; } Node;
    Pool nodes;
    pool_init(&nodes, &a, sizeof(Node));
    Link head;
    list_init(&head);
    for (int i = 0; i < 5; i++) {
        Node *n = pool_get(&nodes);
        n->v = i;
        list_push_back(&head, &n->link);
    }
    LIST_FOR(it, &head) {
        Node *n = LIST_ENTRY(it, Node, link);
        if (n->v % 2) {
            list_remove(it);
            pool_put(&nodes, n);
        }
    }
    int sum = 0, count = 0;
    LIST_FOR(it, &head) {
        sum += LIST_ENTRY(it, Node, link)->v;
        count++;
    }
    check(count == 3 && sum == 6 && nodes.live == 3, STR(L"list removes while walking; pool takes the nodes back"));

    Table map;
    table_init(&map, &a, KEY_U64, sizeof(int));
    for (int i = 1; i <= 5000; i++) {
        int *v;
        if (table_put(&map, KEY_U(0x7ff600000000ull + (unsigned)i * 16), (void **)&v) != OK) {
            ok = false;
            break;
        }
        *v = i;
    }
    for (int i = 1; i <= 5000; i += 2)
        table_remove(&map, KEY_U(0x7ff600000000ull + (unsigned)i * 16));
    bool all = map.count == 2500;
    for (int i = 1; i <= 5000; i++) {
        int *v = table_get(&map, KEY_U(0x7ff600000000ull + (unsigned)i * 16));
        all &= i % 2 ? v == NULL : v && *v == i;
    }
    int seen = 0;
    for (int i = table_next(&map, -1); i >= 0; i = table_next(&map, i))
        seen++;
    check(ok && all && seen == 2500, STR(L"table with 64-bit keys: put, get, remove, iterate"));

    Table names;
    set_init(&names, &a, KEY_STR);
    BUF(name, 32);
    for (int i = 0; i < 300; i++) {
        buf_clear(&name);
        buf_printf(&name, "func_%d", i);
        ok &= set_add(&names, KEY_S(buf_str(&name))) == OK;   // the set keeps its own copy
    }
    ok &= set_add(&names, KEY_S(STR(L"func_7"))) == OK;
    table_remove(&names, KEY_S(STR(L"func_8")));
    check(ok && names.count == 299 && table_has(&names, KEY_S(STR(L"func_299"))) &&
          !table_has(&names, KEY_S(STR(L"func_8"))) && !table_has(&names, KEY_S(STR(L"func_"))),
          STR(L"set with string keys"));

    Table bag;
    multiset_init(&bag, &a, KEY_STR);
    ok &= multiset_add(&bag, KEY_S(STR(L"ntdll")), 3) == OK;
    ok &= multiset_add(&bag, KEY_S(STR(L"ntdll")), -1) == OK;
    ok &= multiset_add(&bag, KEY_S(STR(L"kernel32")), 1) == OK;
    ok &= multiset_add(&bag, KEY_S(STR(L"kernel32")), -1) == OK;
    check(ok && multiset_count(&bag, KEY_S(STR(L"ntdll"))) == 2 && multiset_count(&bag, KEY_S(STR(L"kernel32"))) == 0 &&
          bag.count == 1, STR(L"multiset counts and drops at zero"));
    arena_release(&a);
}

#define ARGS(...) COUNTOF(((wchar_t *[]){ L"sleepy", __VA_ARGS__ })), ((wchar_t *[]){ L"sleepy", __VA_ARGS__ })

static void test_cmdline(void)
{
    Arena a;
    if (arena_init(&a, 1 << 20) != OK)
        return;
    Cmdline c;
    BUF(error, 256);
    check(cmdline_parse(ARGS(L"/r:C:\\a b.exe x", L"/t:3", L"-o", L"out.sleepy", L"/cpuonly", L"/mt"), &a, &c, &error) == OK &&
          str_eq(c.run, STR(L"C:\\a b.exe x")) && c.time_limit_s == 3 && str_ends(c.save, STR(L"\\out.sleepy")) &&
          c.save.chars[1] == L':' && c.cpu_only && c.attach_mode == SLEEPY_ATTACH_MAIN_THREAD && c.delay_s == 0 &&
          c.over.given == 0, STR(L"cmdline: /r, /t, -o with a space, switches"));
    check(cmdline_parse(ARGS(L"/a", L"1234", L"/thread=5,6,5", L"/d5", L"--wine", L"/mingw", L"/samplerate:500",
                             L"/usesymserver-", L"/symserver:http://x"), &a, &c, &error) == OK &&
          c.pid == 1234 && c.nthreads == 2 && c.threads[0] == 5 && c.threads[1] == 6 && c.delay_s == 5 &&
          c.over.given == (OV_USE_WINE | OV_THROTTLE | OV_USE_SERVER | OV_SERVER) && c.over.use_wine == 0 &&
          c.over.throttle == 100 && c.over.use_server == 0 && str_eq(c.over.server, STR(L"http://x")) &&
          c.time_limit_s == -1, STR(L"cmdline: /a, /thread without repeats, a glued number, overrides"));
    check(cmdline_parse(ARGS(L"capture.sleepy", L"--auto", L"--dark", L"-v"), &a, &c, &error) == OK &&
          str_ends(c.load, STR(L"\\capture.sleepy")) && c.autorun && c.mode == 1 && c.verbose && !c.save.len,
          STR(L"cmdline: a file and the new GUI's switches"));
    check(cmdline_parse(ARGS(L"/r:x", L"/?"), &a, &c, &error) == OK && c.help, STR(L"cmdline: /? asks for help"));
    check(cmdline_parse(ARGS(L"/i:x", L"/o:y", L"/flamegraph"), &a, &c, &error) == OK &&
          c.flamegraph && str_ends(c.load, STR(L"\\x")) && str_ends(c.save, STR(L"\\y")),
          STR(L"cmdline: /flamegraph with /o"));
    const struct { int argc; wchar_t **argv; Str says; } bad[] = {
        { ARGS(L"/t:0"), STR_INIT(L"at least 1 second") },
        { ARGS(L"/a:1", L"/thread:1234,"), STR_INIT(L"Malformed thread ID") },
        { ARGS(L"/r:x", L"/thread:1"), STR_INIT(L"needs /a") },
        { ARGS(L"/r:x", L"/a:1"), STR_INIT(L"cannot be used together") },
        { ARGS(L"/r:x", L"/i:y"), STR_INIT(L"cannot be used together") },
        { ARGS(L"/flamegraph"), STR_INIT(L"needs /o") },
        { ARGS(L"/x"), STR_INIT(L"Unknown option") },
        { ARGS(L"/o"), STR_INIT(L"requires a value") },
        { ARGS(L"/d:abc"), STR_INIT(L"not a correct numeric value") },
        { ARGS(L"/a:abc"), STR_INIT(L"Not valid process id") },
        { ARGS(L"a.sleepy", L"b.sleepy"), STR_INIT(L"Unexpected parameter") },
    };
    bool all = true;
    for (int i = 0; i < COUNTOF(bad); i++) {
        buf_clear(&error);
        bool ok = cmdline_parse(bad[i].argc, bad[i].argv, &a, &c, &error) == ERR_FORMAT &&
                  str_find(buf_str(&error), bad[i].says) >= 0;
        if (!ok)
            out_printf("  case %d: %.*ls", i, STR_ARG(buf_str(&error)));
        all &= ok;
    }
    check(all, STR(L"cmdline: wx's errors"));
    BUF(usage, 8192);
    cmdline_usage(&usage);
    check(!usage.over && str_find(buf_str(&usage), STR(L"  /thread:<tid,...>")) >= 0 &&
          str_find(buf_str(&usage), STR(L"/usesymserver[-]")) >= 0 && str_find(buf_str(&usage), STR(L"/flamegraph")) >= 0 &&
          str_find(buf_str(&usage), STR(L"/auto")) < 0,
          STR(L"cmdline: the usage lists wx's options, not the test switches"));
    arena_release(&a);
}

int main(void)
{
    out_init();
    test_arena_pool();
    test_scratch();
    test_buf();
    test_str();
    test_containers();
    test_cmdline();
    out_printf("%d check(s) failed", failures);
    return failures != 0;
}
