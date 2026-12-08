// The capture model's results for a fixed capture, compared with committed expected files:
// every query of the C API, and the four exports with and without a root.
//
// goldentest CAPTURE EXPECTED-DIR [--update]
//   --update writes the expected files instead of comparing.
#include "sleepyapi.h"
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFER(fn) __attribute__((cleanup(fn)))
#define STR(lit) ((SleepyStr){ (int)(sizeof(L##lit) / sizeof(wchar_t)) - 1, L##lit })
#define WSTR(p) ((SleepyStr){ (int)wcslen(p), (p) })
#define S(s) (s).len, (s).chars

#define CHECK(cond) \
	do { \
		if (!(cond)) { \
			SleepyStr e = sleepy_last_error(); \
			fprintf(stderr, "%s:%d: check failed: %s (last error: %.*ls)\n", __FILE__, __LINE__, #cond, S(e)); \
			exit(1); \
		} \
	} while (0)
#define OK(call) CHECK((call) == SLEEPY_OK)

static void close_capture(SleepyCapture **c) { if (*c) sleepy_capture_close(*c); }
static void free_argv(wchar_t ***argv) { if (*argv) LocalFree(*argv); }
static void close_file(FILE **f) { if (*f) fclose(*f); }

static const char *sort_names[] = { "name", "exclusive", "inclusive", "module", "source_file", "source_line", "address" };

static void dump_functions(FILE *f, const char *title, const SleepyFunctions *list)
{
	fprintf(f, "%s: %d, total %.17g\n", title, list->count, list->total);
	for (int i = 0; i < list->count; i++) {
		const SleepyFunction *r = &list->items[i];
		fprintf(f, "  %llx %llx %.*ls | %.*ls | %.*ls:%u | %.17g %.17g %.17g %.17g%s\n", r->address,
			r->function_address, S(r->name), S(r->module), S(r->source_file), r->source_line, r->exclusive,
			r->inclusive, r->exclusive_pct, r->inclusive_pct, r->collapsed ? " collapsed" : "");
	}
}

// The function list in every sort, as the order of its addresses.
static void dump_orders(FILE *f, SleepyCapture *cap)
{
	for (int s = SLEEPY_SORT_NAME; s <= SLEEPY_SORT_ADDRESS; s++)
		for (int asc = 0; asc < 2; asc++) {
			SleepyFunctions list;
			OK(sleepy_capture_functions(cap, (SleepySort)s, asc, &list));
			fprintf(f, "order %s %s:", sort_names[s], asc ? "asc" : "desc");
			for (int i = 0; i < list.count; i++)
				fprintf(f, " %llx", list.items[i].address);
			fprintf(f, "\n");
		}
}

static void dump_view(FILE *f, const char *title, SleepyCapture *cap)
{
	SleepyFunctions list;
	OK(sleepy_capture_functions(cap, SLEEPY_SORT_EXCLUSIVE, false, &list));
	dump_functions(f, title, &list);
	dump_orders(f, cap);
}

// Callers, callees, per-thread samples and call stacks of every function in the list.
static void dump_details(FILE *f, SleepyCapture *cap)
{
	SleepyFunctions all;
	OK(sleepy_capture_functions(cap, SLEEPY_SORT_ADDRESS, true, &all));
	int n = all.count;
	unsigned long long *addrs = calloc(n ? n : 1, sizeof *addrs);
	CHECK(addrs);
	for (int i = 0; i < n; i++)
		addrs[i] = all.items[i].address;
	for (int i = 0; i < n; i++) {
		fprintf(f, "function %llx\n", addrs[i]);
		SleepyFunction one;
		OK(sleepy_capture_function(cap, addrs[i], &one));
		dump_functions(f, " self", &(SleepyFunctions){ 1, &one, 0 });
		SleepyFunctions list;
		OK(sleepy_capture_callers(cap, addrs[i], SLEEPY_SORT_EXCLUSIVE, false, &list));
		dump_functions(f, " callers", &list);
		OK(sleepy_capture_callees(cap, addrs[i], SLEEPY_SORT_EXCLUSIVE, false, &list));
		dump_functions(f, " callees", &list);
		SleepyThreadSamples ts;
		OK(sleepy_capture_function_threads(cap, addrs[i], &ts));
		fprintf(f, " threads: %d, total %.17g\n", ts.count, ts.total);
		for (int t = 0; t < ts.count; t++)
			fprintf(f, "  %u %.*ls %.17g %.17g %.17g %.17g\n", ts.items[t].tid, S(ts.items[t].name),
				ts.items[t].exclusive, ts.items[t].inclusive, ts.items[t].exclusive_pct, ts.items[t].inclusive_pct);
		SleepyCallstacks cs;
		OK(sleepy_capture_callstacks(cap, addrs[i], &cs));
		fprintf(f, " callstacks: %d\n", cs.count);
		for (int c = 0; c < cs.count; c++) {
			fprintf(f, "  %.17g %.17g:", cs.items[c].samples, cs.items[c].percent);
			for (int k = 0; k < cs.items[c].frame_count; k++) {
				const SleepyFrame *fr = &cs.items[c].frames[k];
				fprintf(f, " %llx/%llx %.*ls %.*ls %.*ls:%u%s", fr->address, fr->function_address, S(fr->name),
					S(fr->module), S(fr->source_file), fr->source_line, fr->collapsed ? " collapsed" : "");
			}
			fprintf(f, "\n");
		}
	}
	free(addrs);
}

static bool read_file(const wchar_t *path, char **data, long *len);

// The speedscope export names the build ("exporter"); the expected files name none.
static void drop_version(const wchar_t *path)
{
	char *data = NULL;
	long len = 0;
	CHECK(read_file(path, &data, &len));
	data[len] = 0;
	const char *key = "\"exporter\": \"";
	char *at = strstr(data, key);
	CHECK(at);
	at += strlen(key);
	char *end = strchr(at, '"');
	CHECK(end);
	FILE *f DEFER(close_file) = _wfopen(path, L"wb");
	CHECK(f);
	fwrite(data, 1, at - data, f);
	fputs("VERSION", f);
	fwrite(end, 1, data + len - end, f);
	free(data);
}

static void dump_exports(SleepyCapture *cap, const wchar_t *dir, const wchar_t *suffix)
{
	static const wchar_t *names[] = { L"csv", L"callgrind", L"speedscope.json", L"flamegraph.txt" };
	for (int i = 0; i < 4; i++) {
		wchar_t path[MAX_PATH];
		swprintf(path, MAX_PATH, L"%ls\\export%ls.%ls", dir, suffix, names[i]);
		SleepyStr p = WSTR(path);
		OK(i == 0 ? sleepy_capture_export_csv(cap, p)
			: i == 1 ? sleepy_capture_export_callgrind(cap, p, NULL, NULL)
			: i == 2 ? sleepy_capture_export_speedscope(cap, p)
			: sleepy_capture_export_flamegraph(cap, p));
		if (i == 2)
			drop_version(path);
	}
}

static void write_dump(SleepyCapture *cap, const wchar_t *path)
{
	FILE *f DEFER(close_file) = _wfopen(path, L"wb");
	CHECK(f);

	SleepyStats st;
	OK(sleepy_capture_statistics(cap, &st));
	fprintf(f, "target %.*ls\nduration %.17g\nminidump %d\n", S(st.target), st.duration_s, st.has_minidump);
	for (int i = 0; i < st.line_count; i++)
		fprintf(f, "stat %.*ls\n", S(st.lines[i]));

	SleepyNames names;
	OK(sleepy_capture_names(cap, &names));
	const SleepyStrings *lists[] = { &names.functions, &names.modules, &names.source_files };
	const char *kinds[] = { "function", "module", "file" };
	for (int k = 0; k < 3; k++)
		for (int i = 0; i < lists[k]->count; i++)
			fprintf(f, "name %s %.*ls\n", kinds[k], S(lists[k]->items[i]));

	SleepyThreads threads;
	OK(sleepy_capture_threads(cap, &threads));
	for (int i = 0; i < threads.count; i++)
		fprintf(f, "thread %u %.*ls %.17g%s\n", threads.items[i].tid, S(threads.items[i].name), threads.items[i].samples,
			threads.items[i].selected ? " selected" : "");

	dump_view(f, "functions", cap);
	dump_details(f, cap);

	// Exclusive samples per line of every source file.
	for (int i = 0; i < names.source_files.count; i++) {
		SleepyLines lines;
		SleepyErr e = sleepy_capture_lines(cap, names.source_files.items[i], &lines);
		CHECK(e == SLEEPY_OK || e == SLEEPY_ERR_NOT_FOUND);
		fprintf(f, "lines %.*ls:", S(names.source_files.items[i]));
		for (int n = 0; e == SLEEPY_OK && n < lines.count; n++)
			if (lines.samples[n] != 0)
				fprintf(f, " %d=%.17g", n, lines.samples[n]);
		fprintf(f, "\n");
	}

	// The view state: a root, a thread filter, the name filters, collapse off.
	SleepyFunctions all;
	OK(sleepy_capture_functions(cap, SLEEPY_SORT_EXCLUSIVE, false, &all));
	unsigned long long spin = 0;
	for (int i = 0; i < all.count; i++)
		if (all.items[i].name.len == 4 && wmemcmp(all.items[i].name.chars, L"spin", 4) == 0)
			spin = all.items[i].address;
	CHECK(spin);
	OK(sleepy_capture_set_root(cap, spin));
	dump_view(f, "root spin", cap);
	dump_details(f, cap);
	sleepy_capture_reset_root(cap);

	CHECK(threads.count >= 2);
	unsigned two[] = { threads.items[0].tid, threads.items[1].tid };
	OK(sleepy_capture_set_threads(cap, two, 2));
	dump_view(f, "two threads", cap);
	dump_details(f, cap);
	OK(sleepy_capture_set_threads(cap, NULL, 0));

	const SleepyFilters filters[] = {
		{ .name = STR("in"), .module = STR(""), .source_file = STR("") },
		{ .name = STR(""), .module = STR("spin"), .source_file = STR("") },
		{ .name = STR(""), .module = STR(""), .source_file = STR(".cpp") },
	};
	for (int i = 0; i < 3; i++) {
		OK(sleepy_capture_set_filters(cap, &filters[i]));
		char title[32];
		snprintf(title, sizeof title, "filter %d", i);
		dump_view(f, title, cap);
	}
	OK(sleepy_capture_set_filters(cap, &(SleepyFilters){ .name = STR(""), .module = STR(""), .source_file = STR("") }));

	OK(sleepy_capture_set_collapse_os(cap, false, NULL, NULL));
	dump_view(f, "not collapsed", cap);
	dump_details(f, cap);
	OK(sleepy_capture_set_collapse_os(cap, true, NULL, NULL));
}

static bool read_file(const wchar_t *path, char **data, long *len)
{
	FILE *f DEFER(close_file) = _wfopen(path, L"rb");
	if (!f)
		return false;
	fseek(f, 0, SEEK_END);
	*len = ftell(f);
	fseek(f, 0, SEEK_SET);
	*data = malloc(*len + 1);
	return *data && fread(*data, 1, *len, f) == (size_t)*len;
}

// Reports the first line that differs.
static bool same(const wchar_t *got_path, const wchar_t *want_path)
{
	char *got = NULL, *want = NULL;
	long gl = 0, wl = 0;
	if (!read_file(got_path, &got, &gl) || !read_file(want_path, &want, &wl)) {
		fprintf(stderr, "cannot read %ls or %ls\n", got_path, want_path);
		return false;
	}
	bool equal = gl == wl && memcmp(got, want, gl) == 0;
	if (!equal) {
		long line = 1, i = 0;
		while (i < gl && i < wl && got[i] == want[i])
			line += got[i++] == '\n';
		long gs = i, ws = i;
		while (gs > 0 && got[gs - 1] != '\n')
			gs--;
		while (ws > 0 && want[ws - 1] != '\n')
			ws--;
		long ge = gs, we = ws;
		while (ge < gl && got[ge] != '\n')
			ge++;
		while (we < wl && want[we] != '\n')
			we++;
		fprintf(stderr, "%ls differs at line %ld\n  got:  %.*s\n  want: %.*s\n", want_path, line, (int)(ge - gs),
			got + gs, (int)(we - ws), want + ws);
	}
	free(got);
	free(want);
	return equal;
}

int main(void)
{
	int argc;
	wchar_t **argv DEFER(free_argv) = CommandLineToArgvW(GetCommandLineW(), &argc);
	if (!argv || argc < 3 || argc > 4 || (argc == 4 && wcscmp(argv[3], L"--update") != 0)) {
		fprintf(stderr, "usage: goldentest CAPTURE EXPECTED-DIR [--update]\n");
		return 2;
	}
	bool update = argc == 4;

	wchar_t dir[MAX_PATH], temp[MAX_PATH];
	GetTempPathW(MAX_PATH, temp);
	swprintf(dir, MAX_PATH, L"%lsvs-goldentest-%lu", temp, GetCurrentProcessId());
	CHECK(CreateDirectoryW(dir, NULL));
	const wchar_t *out = update ? argv[2] : dir;

	sleepy_set_log(NULL, NULL);
	SleepySettings settings = {
		.symbol_search_path = STR(""),
		.symbol_server = STR(""),
		.symbol_cache_dir = WSTR(dir),
		.use_symbol_server = false,
		.save_minidump_s = -1,
		.throttle = 100,
		.attach_mode = SLEEPY_ATTACH_ALL_THREADS,
	};
	OK(sleepy_init(&settings));

	SleepyCapture *cap DEFER(close_capture) = NULL;
	OK(sleepy_capture_open(WSTR(argv[1]), true, NULL, NULL, &cap));
	wchar_t path[MAX_PATH];
	swprintf(path, MAX_PATH, L"%ls\\dump.txt", out);
	write_dump(cap, path);
	dump_exports(cap, out, L"");
	SleepyFunctions all;
	OK(sleepy_capture_functions(cap, SLEEPY_SORT_EXCLUSIVE, false, &all));
	OK(sleepy_capture_set_root(cap, all.items[0].address));
	dump_exports(cap, out, L"-root");

	static const wchar_t *files[] = {
		L"dump.txt", L"export.csv", L"export.callgrind", L"export.speedscope.json", L"export.flamegraph.txt",
		L"export-root.csv", L"export-root.callgrind", L"export-root.speedscope.json", L"export-root.flamegraph.txt",
	};
	int bad = 0;
	for (int i = 0; i < (int)(sizeof files / sizeof *files); i++) {
		wchar_t got[MAX_PATH], want[MAX_PATH];
		swprintf(got, MAX_PATH, L"%ls\\%ls", dir, files[i]);
		swprintf(want, MAX_PATH, L"%ls\\%ls", argv[2], files[i]);
		if (!update)
			bad += !same(got, want);
		DeleteFileW(got);
	}
	RemoveDirectoryW(dir);
	if (bad) {
		fprintf(stderr, "goldentest: %d file(s) differ\n", bad);
		return 1;
	}
	printf(update ? "goldentest: expected files written\n" : "goldentest: ok\n");
	return 0;
}
