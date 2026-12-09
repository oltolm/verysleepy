// Drives the C API (src/core/sleepyapi.h) against tests/spinsleep.cpp, from C.
//
// apitest PATH-TO-SPINSLEEP
#include "sleepyapi.h"
#include <windows.h>
#include <shellapi.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Scope-bound cleanup; becomes C2y defer when compilers have it.
#define DEFER(fn) __attribute__((cleanup(fn)))

#define STR(lit) ((SleepyStr){ (int)(sizeof(L##lit) / sizeof(wchar_t)) - 1, L##lit })
#define WSTR(p) ((SleepyStr){ (int)wcslen(p), (p) })

#define CHECK(cond) \
	do { \
		if (!(cond)) { \
			SleepyStr e = sleepy_last_error(); \
			fprintf(stderr, "%s:%d: check failed: %s (last error: %.*ls)\n", __FILE__, __LINE__, #cond, \
				e.len, e.chars); \
			exit(1); \
		} \
	} while (0)
#define OK(call) CHECK((call) == SLEEPY_OK)

static void free_session(SleepySession **s) { if (*s) sleepy_session_free(*s); }
static void close_capture(SleepyCapture **c) { if (*c) sleepy_capture_close(*c); }
static void free_picker(SleepyPicker **p) { if (*p) sleepy_picker_free(*p); }

typedef struct TempDir { wchar_t path[MAX_PATH]; } TempDir;

// Deletes the files in it, then it.
static void remove_dir(TempDir *dir)
{
	wchar_t pattern[MAX_PATH + 4];
	swprintf(pattern, MAX_PATH + 4, L"%ls\\*", dir->path);
	WIN32_FIND_DATAW find;
	HANDLE h = FindFirstFileW(pattern, &find);
	if (h != INVALID_HANDLE_VALUE) {
		do {
			wchar_t file[MAX_PATH * 2];
			swprintf(file, MAX_PATH * 2, L"%ls\\%ls", dir->path, find.cFileName);
			DeleteFileW(file);
		} while (FindNextFileW(h, &find));
		FindClose(h);
	}
	RemoveDirectoryW(dir->path);
}

static volatile LONG notifications;

static void notify(void *ctx)
{
	(void)ctx;
	InterlockedIncrement(&notifications);
}

static void log_to_stderr(void *ctx, int level, SleepyStr message)
{
	(void)ctx;
	if (level != SLEEPY_LOG_INFO) // the symbol engine's diagnostics are chatty
		fprintf(stderr, "[core %d] %.*ls\n", level, message.len, message.chars);
}

static bool count_progress(void *ctx, SleepyStr message, int done, int total)
{
	(void)message; (void)done; (void)total;
	++*(int *)ctx;
	return true;
}

static bool cancel_progress(void *ctx, SleepyStr message, int done, int total)
{
	(void)ctx; (void)message; (void)done; (void)total;
	return false;
}

static bool equals(SleepyStr s, const wchar_t *lit)
{
	return s.len == (int)wcslen(lit) && wmemcmp(s.chars, lit, s.len) == 0;
}

static bool contains(SleepyStr s, const wchar_t *lit)
{
	int n = (int)wcslen(lit);
	for (int i = 0; i + n <= s.len; i++)
		if (wmemcmp(s.chars + i, lit, n) == 0)
			return true;
	return false;
}

static bool nonempty_file(const wchar_t *path)
{
	WIN32_FILE_ATTRIBUTE_DATA data;
	return GetFileAttributesExW(path, GetFileExInfoStandard, &data) &&
		(data.nFileSizeHigh || data.nFileSizeLow);
}

static void free_argv(wchar_t ***argv) { if (*argv) LocalFree(*argv); }

int main(void)
{
	int argc;
	wchar_t **argv DEFER(free_argv) = CommandLineToArgvW(GetCommandLineW(), &argc);
	if (!argv || argc != 2) {
		fprintf(stderr, "usage: apitest PATH-TO-SPINSLEEP\n");
		return 2;
	}

	TempDir dir DEFER(remove_dir) = {0};
	wchar_t temp[MAX_PATH];
	GetTempPathW(MAX_PATH, temp);
	swprintf(dir.path, MAX_PATH, L"%lsvs-apitest-%lu", temp, GetCurrentProcessId());
	CreateDirectoryW(dir.path, NULL);

	// Settings: no symbol server, so nothing touches the network.
	sleepy_set_log(log_to_stderr, NULL);
	SleepySettings settings = {
		.symbol_search_path = STR(""),
		.symbol_server = STR("https://msdl.microsoft.com/download/symbols"),
		.symbol_cache_dir = WSTR(dir.path),
		.use_symbol_server = false,
		.save_minidump_s = -1,
		.throttle = 100,
		.attach_mode = SLEEPY_ATTACH_ALL_THREADS,
	};
	OK(sleepy_init(&settings));
	SleepySettings back;
	sleepy_get_settings(&back);
	CHECK(back.throttle == 100 && !back.use_symbol_server && back.save_minidump_s == -1);

	// Error paths.
	SleepyCapture *missing DEFER(close_capture) = NULL;
	CHECK(sleepy_capture_open(STR("C:/no/such/file.sleepy"), true, NULL, NULL, &missing) == SLEEPY_ERR_FAILED);
	CHECK(missing == NULL && sleepy_last_error().len > 0);
	SleepySession *bad DEFER(free_session) = NULL;
	CHECK(sleepy_session_launch(&(SleepyLaunchOptions){ .command_line = STR("x"), .time_limit_s = 0 },
		NULL, NULL, &bad) == SLEEPY_ERR_INVALID);
	CHECK(bad == NULL);

	// Launch spinsleep and wait until it has been sampled for a while.
	wchar_t command[MAX_PATH + 4];
	swprintf(command, MAX_PATH + 4, L"\"%ls\"", argv[1]);
	SleepySession *session DEFER(free_session) = NULL;
	OK(sleepy_session_launch(&(SleepyLaunchOptions){ .command_line = WSTR(command), .working_dir = STR(""),
		.time_limit_s = -1 }, notify, NULL, &session));
	SleepyStatus status;
	ULONGLONG deadline = GetTickCount64() + 60000;
	for (;;) {
		sleepy_session_status(session, &status);
		CHECK(status.state != SLEEPY_FAILED && status.state != SLEEPY_CANCELLED);
		if (status.state == SLEEPY_SAMPLING && status.elapsed_s >= 1.5)
			break;
		CHECK(GetTickCount64() < deadline);
		Sleep(20);
	}
	CHECK(status.pid != 0 && status.samples > 0 && status.threads_running > 0 && notifications > 0);

	// The picker sees the target and its threads.
	SleepyPicker *picker DEFER(free_picker) = NULL;
	OK(sleepy_picker_new(&picker));
	OK(sleepy_picker_refresh(picker));
	Sleep(200);
	OK(sleepy_picker_update(picker));
	SleepyProcesses procs;
	OK(sleepy_picker_processes(picker, &procs));
	bool found = false;
	for (int i = 0; i < procs.count; i++)
		if (procs.items[i].pid == status.pid) {
			found = true;
			CHECK(contains(procs.items[i].name, L"spinsleep") && contains(procs.items[i].path, L"spinsleep"));
		}
	CHECK(found);
	OK(sleepy_picker_select(picker, status.pid));
	SleepyProcThreads pthreads;
	OK(sleepy_picker_threads(picker, &pthreads));
	CHECK(pthreads.count >= 5);
	CHECK(sleepy_picker_select(picker, 1) == SLEEPY_ERR_NOT_FOUND);

	// Pause, resume, stop.
	sleepy_session_pause(session, true);
	deadline = GetTickCount64() + 10000;
	for (;;) {
		sleepy_session_status(session, &status);
		if (status.paused)
			break;
		CHECK(GetTickCount64() < deadline);
		Sleep(20);
	}
	sleepy_session_pause(session, false);
	sleepy_session_stop(session);
	deadline = GetTickCount64() + 60000;
	for (;;) {
		sleepy_session_status(session, &status);
		CHECK(status.state != SLEEPY_FAILED && status.state != SLEEPY_CANCELLED);
		if (status.state == SLEEPY_DONE)
			break;
		CHECK(GetTickCount64() < deadline);
		Sleep(20);
	}

	int progress_calls = 0;
	SleepyCapture *cap DEFER(close_capture) = NULL;
	OK(sleepy_session_open_result(session, true, count_progress, &progress_calls, &cap));
	CHECK(progress_calls > 0);
	SleepyCapture *again = NULL;
	CHECK(sleepy_session_open_result(session, true, NULL, NULL, &again) == SLEEPY_ERR_STATE);

	// The spin function: exclusive time, module and source file.
	SleepyFunctions all;
	OK(sleepy_capture_functions(cap, SLEEPY_SORT_EXCLUSIVE, false, &all));
	CHECK(all.count > 0 && all.total > 0);
	SleepyFunction spin = {0};
	for (int i = 0; i < all.count; i++)
		if (equals(all.items[i].name, L"spin"))
			spin = all.items[i];
	CHECK(spin.name.len == 4 && spin.exclusive > 0 && spin.inclusive >= spin.exclusive);
	CHECK(contains(spin.module, L"spinsleep") && contains(spin.source_file, L"spinsleep.cpp") && spin.source_line > 0);
	CHECK(spin.exclusive_pct > 10 && spin.exclusive_pct <= 100);
	double total = all.total;

	SleepyFunction one;
	OK(sleepy_capture_function(cap, spin.address, &one));
	CHECK(equals(one.name, L"spin") && one.exclusive == spin.exclusive);
	CHECK(spin.function_address == spin.address && one.function_address == spin.address);
	CHECK(sleepy_capture_function(cap, 1, &one) == SLEEPY_ERR_NOT_FOUND);

	// Callers, callees, per-thread samples, call stacks.
	SleepyFunctions callers, callees;
	OK(sleepy_capture_callers(cap, spin.address, SLEEPY_SORT_EXCLUSIVE, false, &callers));
	OK(sleepy_capture_callees(cap, spin.address, SLEEPY_SORT_NAME, true, &callees));
	CHECK(callers.count >= 1 && callers.items[0].exclusive > 0 && callers.total > 0);
	for (int i = 0; i < callers.count; i++) {
		SleepyFunction caller;
		OK(sleepy_capture_function(cap, callers.items[i].address, &caller));
		CHECK(caller.function_address == callers.items[i].function_address);
	}
	CHECK(callees.count == 0 || callees.items[0].exclusive > 0);
	SleepyThreadSamples tsamples;
	OK(sleepy_capture_function_threads(cap, spin.address, &tsamples));
	CHECK(tsamples.count >= 1 && equals(tsamples.items[0].name, L"spin") && tsamples.items[0].exclusive > 0);
	SleepyCallstacks stacks;
	OK(sleepy_capture_callstacks(cap, spin.address, &stacks));
	CHECK(stacks.count >= 1 && stacks.items[0].frame_count >= 1 && equals(stacks.items[0].frames[0].name, L"spin") &&
		stacks.items[0].frames[0].function_address == spin.address);

	// Source lines of the file.
	SleepyLines lines;
	OK(sleepy_capture_lines(cap, spin.source_file, &lines));
	double line_total = 0;
	for (int i = 0; i < lines.count; i++)
		line_total += lines.samples[i];
	CHECK(lines.count > (int)spin.source_line && line_total >= spin.exclusive * 0.99);
	CHECK(sleepy_capture_lines(cap, STR("no such file"), &lines) == SLEEPY_ERR_NOT_FOUND);

	// Root: only the samples under spin; resetting gives the whole list back.
	OK(sleepy_capture_set_root(cap, spin.address));
	unsigned long long root;
	CHECK(sleepy_capture_root(cap, &root) && root == spin.address);
	OK(sleepy_capture_functions(cap, SLEEPY_SORT_INCLUSIVE, false, &all));
	CHECK(all.total > 0 && all.total < total);
	for (int i = 0; i < all.count; i++)
		if (equals(all.items[i].name, L"half"))
			CHECK(all.items[i].inclusive == 0);
	sleepy_capture_reset_root(cap);
	CHECK(!sleepy_capture_root(cap, &root));
	OK(sleepy_capture_functions(cap, SLEEPY_SORT_NAME, true, &all));
	CHECK(fabs(all.total - total) < 1e-9);
	CHECK(sleepy_capture_set_root(cap, 1) == SLEEPY_ERR_NOT_FOUND);

	// Thread filter: the spin thread alone.
	SleepyThreads threads;
	OK(sleepy_capture_threads(cap, &threads));
	unsigned spin_tid = 0;
	for (int i = 0; i < threads.count; i++)
		if (equals(threads.items[i].name, L"spin")) {
			spin_tid = threads.items[i].tid;
			CHECK(threads.items[i].samples > 0 && !threads.items[i].selected);
		}
	CHECK(spin_tid != 0);
	OK(sleepy_capture_set_threads(cap, &spin_tid, 1));
	OK(sleepy_capture_functions(cap, SLEEPY_SORT_EXCLUSIVE, false, &all));
	CHECK(all.total > 0 && all.total < total);
	CHECK(equals(all.items[0].name, L"spin"));
	OK(sleepy_capture_threads(cap, &threads));
	for (int i = 0; i < threads.count; i++)
		CHECK(threads.items[i].selected == (threads.items[i].tid == spin_tid));
	OK(sleepy_capture_set_threads(cap, NULL, 0));

	// Name filter keeps only matching functions.
	OK(sleepy_capture_set_filters(cap, &(SleepyFilters){ .name = STR("spin"), .module = STR(""),
		.source_file = STR("") }));
	OK(sleepy_capture_functions(cap, SLEEPY_SORT_NAME, true, &all));
	CHECK(all.count >= 1);
	for (int i = 0; i < all.count; i++)
		CHECK(contains(all.items[i].name, L"spin"));
	OK(sleepy_capture_set_filters(cap, &(SleepyFilters){ .name = STR(""), .module = STR(""),
		.source_file = STR("") }));
	OK(sleepy_capture_functions(cap, SLEEPY_SORT_NAME, true, &all));
	CHECK(all.count > 1);

	SleepyStats stats;
	OK(sleepy_capture_statistics(cap, &stats));
	CHECK(stats.line_count > 0 && stats.duration_s > 0 && contains(stats.target, L"spinsleep") &&
		stats.path.len > 0);

	// Names for completion cover the whole capture.
	SleepyNames names;
	OK(sleepy_capture_names(cap, &names));
	found = false;
	for (int i = 0; i < names.functions.count; i++)
		found |= equals(names.functions.items[i], L"spin");
	CHECK(found && names.modules.count > 0 && names.source_files.count > 0);

	// Exports, with a root set (they honour it).
	OK(sleepy_capture_set_root(cap, spin.address));
	wchar_t out[MAX_PATH];
	int callgrind_calls = 0;
	swprintf(out, MAX_PATH, L"%ls\\out.csv", dir.path);
	OK(sleepy_capture_export_csv(cap, WSTR(out)));
	CHECK(nonempty_file(out));
	swprintf(out, MAX_PATH, L"%ls\\callgrind.out", dir.path);
	OK(sleepy_capture_export_callgrind(cap, WSTR(out), count_progress, &callgrind_calls));
	CHECK(nonempty_file(out) && callgrind_calls > 0);
	swprintf(out, MAX_PATH, L"%ls\\out.json", dir.path);
	OK(sleepy_capture_export_speedscope(cap, WSTR(out)));
	CHECK(nonempty_file(out));
	swprintf(out, MAX_PATH, L"%ls\\out.txt", dir.path);
	OK(sleepy_capture_export_flamegraph(cap, WSTR(out)));
	CHECK(nonempty_file(out));
	CHECK(sleepy_capture_export_csv(cap, STR("C:/no/such/dir/x.csv")) == SLEEPY_ERR_FAILED);
	CHECK(sleepy_last_error().len > 0);

	// Collapsing reloads and keeps the root.
	OK(sleepy_capture_set_collapse_os(cap, false, NULL, NULL));
	CHECK(!sleepy_capture_collapse_os(cap) && sleepy_capture_root(cap, &root) && root == spin.address);
	OK(sleepy_capture_functions(cap, SLEEPY_SORT_EXCLUSIVE, false, &all));
	CHECK(all.total > 0);
	sleepy_capture_reset_root(cap);

	// Save as, close, reopen; a cancelled open fails cleanly.
	wchar_t saved[MAX_PATH];
	swprintf(saved, MAX_PATH, L"%ls\\saved.sleepy", dir.path);
	OK(sleepy_capture_save_as(cap, WSTR(saved)));
	CHECK(nonempty_file(saved));
	sleepy_capture_close(cap);
	cap = NULL;
	SleepyCapture *cancelled DEFER(close_capture) = NULL;
	CHECK(sleepy_capture_open(WSTR(saved), true, cancel_progress, NULL, &cancelled) == SLEEPY_ERR_CANCELLED);
	CHECK(cancelled == NULL);
	OK(sleepy_capture_open(WSTR(saved), true, NULL, NULL, &cap));
	OK(sleepy_capture_functions(cap, SLEEPY_SORT_EXCLUSIVE, false, &all));
	found = false;
	for (int i = 0; i < all.count; i++)
		found |= equals(all.items[i].name, L"spin");
	CHECK(found);

	// A second capture while the first is open, and a session cancelled while starting.
	SleepyCapture *second DEFER(close_capture) = NULL;
	OK(sleepy_capture_open(WSTR(saved), false, NULL, NULL, &second));
	SleepySession *doomed DEFER(free_session) = NULL;
	OK(sleepy_session_launch(&(SleepyLaunchOptions){ .command_line = WSTR(command), .working_dir = STR(""),
		.time_limit_s = -1 }, NULL, NULL, &doomed));
	sleepy_session_cancel(doomed);
	deadline = GetTickCount64() + 60000;
	for (;;) {
		sleepy_session_status(doomed, &status);
		if (status.state == SLEEPY_CANCELLED)
			break;
		CHECK(status.state != SLEEPY_DONE && status.state != SLEEPY_FAILED);
		CHECK(GetTickCount64() < deadline);
		Sleep(20);
	}
	CHECK(sleepy_session_open_result(doomed, true, NULL, NULL, &again) == SLEEPY_ERR_STATE);

	// A long delay is skipped on request.
	SleepySession *delayed DEFER(free_session) = NULL;
	OK(sleepy_session_launch(&(SleepyLaunchOptions){ .command_line = WSTR(command), .working_dir = STR(""),
		.delay_s = 60, .time_limit_s = -1 }, NULL, NULL, &delayed));
	sleepy_session_skip_delay(delayed);
	deadline = GetTickCount64() + 30000;
	for (;;) {
		sleepy_session_status(delayed, &status);
		if (status.state == SLEEPY_SAMPLING)
			break;
		CHECK(status.state != SLEEPY_DONE && status.state != SLEEPY_FAILED && status.state != SLEEPY_CANCELLED);
		CHECK(GetTickCount64() < deadline);
		Sleep(20);
	}
	sleepy_session_cancel(delayed);

	printf("apitest: ok\n");
	return 0;
}
