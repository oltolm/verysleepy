/*
Very Sleepy core API: a C interface over the profiler core, for GUIs written in C.
Header is valid C23 and C++17.

Conventions
-----------
Errors.  A function that can fail returns SleepyErr (nodiscard) and hands results back
  through out parameters. Where failure is naturally in-band (a NULL handle, a bool
  query) the value is returned directly. After a failure, sleepy_last_error() holds a
  message for display; it is per thread and valid until the next failing call on that
  thread. Exceptions never cross this boundary.

Strings.  Counted UTF-16 (SleepyStr). Strings passed in need no NUL and are copied.
  Strings returned are NUL terminated too, but len is authoritative.

Ownership.  The caller never frees results. Every array, string and struct filled in by
  a function that takes a handle belongs to that handle. For a SleepyCapture it stays
  valid until the next call on that capture that changes its view state
  (sleepy_capture_set_*, sleepy_capture_reset_root, sleepy_capture_load_minidump)
  or that repeats the same kind of query (a second sleepy_capture_functions replaces the
  first result; callers, callees, threads, ... each have their own storage). Strings in
  rows point into the capture and stay valid until a call that reloads it
  (set_collapse_os, set_os_function, set_os_module, load_minidump) or closes it.
  Pickers and sessions follow the same rule per kind of query.

Threads.  A handle may be used from one thread at a time. The only calls that run on
  other threads are the log function (any thread) and the session notify function (the
  session's worker thread). Nothing here touches a GUI toolkit, the registry or the desktop; there
  are no message boxes. The caller owns settings persistence.

Blocking.  Only these calls take noticeable time: sleepy_capture_open, set_collapse_os,
  set_os_function, set_os_module, load_minidump (reload; progress callback, can be
  cancelled), the exports, sleepy_download_symbols and sleepy_picker_refresh. Starting,
  controlling and stopping a session never blocks on the profiler.
*/
#pragma once

#include <stdbool.h>
#include <wchar.h>

#if !defined(COUNTED_BY)
#if !defined(__cplusplus) && defined(__has_attribute)
#if __has_attribute(counted_by)
#define COUNTED_BY(n) __attribute__((counted_by(n)))
#endif
#endif
#endif
#if !defined(COUNTED_BY)
#define COUNTED_BY(n)
#endif

// Where a pointer field points, for region-tidy: REGION_IN(owner) where its holder is,
// REGION_IN(arena) in its struct's own arena or the one its arena handle names.
#if !defined(REGION_IN)
#if defined(__clang__)
#define REGION_IN(r) __attribute__((annotate("region.in." #r)))
#else
#define REGION_IN(r)
#endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

enum [[nodiscard]] SleepyErr {
	SLEEPY_OK = 0,
	SLEEPY_ERR_FAILED,    // see sleepy_last_error()
	SLEEPY_ERR_INVALID,   // bad argument
	SLEEPY_ERR_NOT_FOUND, // no such function, process, file name, ...
	SLEEPY_ERR_CANCELLED, // a progress callback returned false
	SLEEPY_ERR_STATE,     // not valid now, e.g. the session has no result yet
};
typedef enum SleepyErr SleepyErr;

typedef struct SleepyStr {
	int len;
	const wchar_t *chars COUNTED_BY(len);
} SleepyStr;

// A message starts a stage (len 0: no new message). done < 0 ends the stage; total == 0
// means the length is unknown. Return false to cancel the operation.
typedef bool (*SleepyProgressFn)(void *ctx, SleepyStr message, int done, int total);

// ---- Logging and settings -------------------------------------------------------------

enum { SLEEPY_LOG_ERROR, SLEEPY_LOG_WARNING, SLEEPY_LOG_INFO };

// Where the core's messages go (also the symbol engine's diagnostics, as INFO). May be
// called from any thread. Without one they go to stderr. fn == NULL removes it.
typedef void (*SleepyLogFn)(void *ctx, int level, SleepyStr message);
void sleepy_set_log(SleepyLogFn fn, void *ctx);

enum SleepyAttachMode {
	SLEEPY_ATTACH_ALL_THREADS,
	SLEEPY_ATTACH_MAIN_THREAD,
	SLEEPY_ATTACH_BUSIEST_THREAD,
};
typedef enum SleepyAttachMode SleepyAttachMode;

typedef struct SleepySettings {
	SleepyStr symbol_search_path;
	SleepyStr symbol_server;     // URL
	SleepyStr symbol_cache_dir;
	bool use_symbol_server;
	bool use_wine;
	bool cpu_only;               // weight samples by the CPU time the thread used
	int save_minidump_s;         // save a minidump after this many seconds; -1: never
	int throttle;                // 1..100 (percent); out of range is clamped
	SleepyAttachMode attach_mode; // threads chosen when a session names none
} SleepySettings;

// Call once first, before any session or picker. Initializes the symbol engine and
// privileges, and applies the settings.
SleepyErr sleepy_init(const SleepySettings *settings);

// Applies to what starts after the call. Do not change settings while a session runs.
// use_wine can only be turned on (the engine it needs is loaded then).
SleepyErr sleepy_set_settings(const SleepySettings *settings);

// The settings in force. Valid until the next sleepy_set_settings/sleepy_init.
void sleepy_get_settings(SleepySettings *out);

SleepyStr sleepy_last_error(void);

// ---- Process and thread picker ---------------------------------------------------------

typedef struct SleepyPicker SleepyPicker;

typedef struct SleepyProcess {
	unsigned pid;
	bool is_64bit;
	int cpu_percent;          // since the last sleepy_picker_update; -1: unknown
	long long cpu_total_ms;   // -1: unknown
	SleepyStr name;           // executable name
	SleepyStr path;           // full path; empty when it could not be read
} SleepyProcess;

typedef struct SleepyProcesses {
	int count;
	const SleepyProcess *items COUNTED_BY(count);
} SleepyProcesses;

typedef struct SleepyProcThread {
	unsigned tid;
	int cpu_percent;          // since the last sleepy_picker_update; -1: unknown
	long long cpu_total_ms;   // -1: unknown
	SleepyStr name;           // "-" when it has none
	SleepyStr location;       // where sleepy_picker_locate found it; "-" when unknown
} SleepyProcThread;

typedef struct SleepyProcThreads {
	int count;
	const SleepyProcThread *items COUNTED_BY(count);
} SleepyProcThreads;

SleepyErr sleepy_picker_new(SleepyPicker **out);
void sleepy_picker_free(SleepyPicker *picker);

// Lists the processes that can be profiled and their threads again, and takes the CPU
// baseline. Keeps the selection when that process is still there.
SleepyErr sleepy_picker_refresh(SleepyPicker *picker);

// Measures CPU usage since the previous refresh/update (call it about once a second, and
// not sooner than 200 ms after a refresh). Lists are not reordered.
SleepyErr sleepy_picker_update(SleepyPicker *picker);

// Valid until the next refresh.
SleepyErr sleepy_picker_processes(SleepyPicker *picker, SleepyProcesses *out);

// Selects the process whose threads sleepy_picker_threads lists; pid 0 clears it.
SleepyErr sleepy_picker_select(SleepyPicker *picker, unsigned pid);

// Valid until the next refresh, update, select or threads.
SleepyErr sleepy_picker_threads(SleepyPicker *picker, SleepyProcThreads *out);

// Loads the selected process's symbols (from disk and the cache, no download), for
// sleepy_picker_locate. Blocks; selecting another process drops them. The picker's other
// calls are safe from another thread meanwhile.
SleepyErr sleepy_picker_load_symbols(SleepyPicker *picker);

// Samples where each of these threads of the selected process is: the function at its
// instruction pointer, moved out of OS modules to their caller and then to the outermost OS
// function, for the picker's Location column. The next sleepy_picker_threads has it in location; the
// threads not given have "-". Needs sleepy_picker_load_symbols; suspends each thread for a
// moment. Blocks; the picker's other calls are safe from another thread meanwhile.
SleepyErr sleepy_picker_locate(SleepyPicker *picker, const unsigned *tids, int count);

// Loads the process's symbols, downloading from the symbol server when the settings
// allow it, so a later capture finds them in the cache. Blocks; do not run it beside a
// session. The progress return value is ignored (a download cannot be cancelled).
SleepyErr sleepy_download_symbols(unsigned pid, SleepyProgressFn progress, void *ctx);

// ---- Profiling sessions ---------------------------------------------------------------

typedef struct SleepySession SleepySession;
typedef struct SleepyCapture SleepyCapture;

// Called from the session's worker thread when the state, the stage text or the progress
// changes, and about four times a second while samples come in. Keep it short (post a
// message to the UI thread); do not call back into the session from it. The first
// notification can come before sleepy_session_* returns.
typedef void (*SleepyNotifyFn)(void *ctx);

typedef struct SleepyLaunchOptions {
	SleepyStr command_line;   // executable and arguments, as for CreateProcess
	SleepyStr working_dir;    // empty: ours
	int delay_s;              // wait this long after the launch before sampling; 0: none
	int time_limit_s;         // stop after this many seconds; -1: until stopped
} SleepyLaunchOptions;

typedef struct SleepyAttachOptions {
	unsigned pid;
	bool follow_new_threads;  // also profile threads the target starts later
	int delay_s;
	int time_limit_s;
	int thread_count;         // 0: choose by the attach_mode setting (as /a does)
	const unsigned *threads COUNTED_BY(thread_count);
} SleepyAttachOptions;

// The launched target is terminated when the capture ends. Both return at once; the
// work (starting the target, loading symbols, sampling, saving) runs on a worker.
SleepyErr sleepy_session_launch(const SleepyLaunchOptions *options, SleepyNotifyFn notify,
                                void *ctx, SleepySession **out);
SleepyErr sleepy_session_attach(const SleepyAttachOptions *options, SleepyNotifyFn notify,
                                void *ctx, SleepySession **out);

enum SleepyState {
	SLEEPY_STARTING,   // launching or attaching, loading symbols, delay
	SLEEPY_SAMPLING,
	SLEEPY_SAVING,     // stopped; writing the capture (progress_permille)
	SLEEPY_DONE,       // a result is available
	SLEEPY_FAILED,     // text holds the reason
	SLEEPY_CANCELLED,
};
typedef enum SleepyState SleepyState;

typedef struct SleepyStatus {
	SleepyState state;
	unsigned pid;             // the target, once known; 0 before
	int samples;
	double elapsed_s;         // sampled time (a pause does not count)
	int threads_running;
	int time_limit_s;         // as given; -1: none
	bool paused;              // sampling is paused, not only asked to be
	int progress_permille;    // saving: 0..1000; otherwise -1
	SleepyStr text;           // what it is doing, or the failure; may be empty
} SleepyStatus;

// The latest snapshot the worker published; never blocks. Call it from one thread. text stays
// valid until the next call on this session.
void sleepy_session_status(SleepySession *session, SleepyStatus *out);

void sleepy_session_pause(SleepySession *session, bool paused);

// Ends sampling and saves the capture (SLEEPY_SAVING, then DONE). Does nothing once
// stopped.
void sleepy_session_stop(SleepySession *session);

// Ends it and discards everything (CANCELLED). Also works while starting.
void sleepy_session_cancel(SleepySession *session);

// Ends the delay (delay_s) early and starts sampling now. Does nothing once the delay is
// over or when there is none.
void sleepy_session_skip_delay(SleepySession *session);

// DONE only (else SLEEPY_ERR_STATE). Opens the capture the session wrote, handing the
// file over: the capture deletes it when closed. Can be called once.
SleepyErr sleepy_session_open_result(SleepySession *session, bool collapse_os,
                                     SleepyProgressFn progress, void *ctx,
                                     SleepyCapture **out);

// DONE only. Copies the result to path (the session keeps ownership of the file).
SleepyErr sleepy_session_save_result(SleepySession *session, SleepyStr path);

// Cancels it if it still runs (this waits for the worker, which ends within moments),
// and deletes the result unless it was opened.
void sleepy_session_free(SleepySession *session);

// ---- Captures --------------------------------------------------------------------------

// The view state starts as: no root, all threads, no filters.
SleepyErr sleepy_capture_open(SleepyStr path, bool collapse_os, SleepyProgressFn progress,
                              void *ctx, SleepyCapture **out);
void sleepy_capture_close(SleepyCapture *capture);

// Copies the capture file. The capture keeps working from its previous file.
SleepyErr sleepy_capture_save_as(SleepyCapture *capture, SleepyStr path);

// Loads symbols from the minidump saved in the capture (see has_minidump in the
// statistics); they stay for later reloads. The view state is kept.
SleepyErr sleepy_capture_load_minidump(SleepyCapture *capture, SleepyProgressFn progress,
                                       void *ctx);

// A function as the lists show it. address is what identifies it across reloads (id
// does not); for callers and callees it is the call site's address.
typedef struct SleepyFunction {
	unsigned long long address;
	unsigned long long function_address; // the function's own; differs from address for call sites
	unsigned long long id;
	SleepyStr name;
	SleepyStr module;
	SleepyStr source_file;
	unsigned source_line;
	double exclusive;         // seconds of sampled time; for callers/callees: the count
	double inclusive;
	double exclusive_pct;     // of the list's total
	double inclusive_pct;
	bool collapsed;           // inside a collapsed (OS) function or module
} SleepyFunction;

typedef struct SleepyFunctions {
	int count;
	const SleepyFunction *items COUNTED_BY(count);
	double total;             // the percentages' 100%
} SleepyFunctions;

enum SleepySort {
	SLEEPY_SORT_NAME,
	SLEEPY_SORT_EXCLUSIVE,
	SLEEPY_SORT_INCLUSIVE,
	SLEEPY_SORT_MODULE,
	SLEEPY_SORT_SOURCE_FILE,
	SLEEPY_SORT_SOURCE_LINE,
	SLEEPY_SORT_ADDRESS,
};
typedef enum SleepySort SleepySort;

// The function list under the current root, thread filter and name/module/file filters.
SleepyErr sleepy_capture_functions(SleepyCapture *capture, SleepySort sort, bool ascending,
                                   SleepyFunctions *out);

// One function by address (any address the capture has: a call site finds its function;
// its counts are the function's in the unfiltered list).
SleepyErr sleepy_capture_function(SleepyCapture *capture, unsigned long long address,
                                  SleepyFunction *out);

// Who calls / what is called by the function, with sample counts. NOT_FOUND for an
// unknown address. The thread filter and the root apply; the name filters do not.
SleepyErr sleepy_capture_callers(SleepyCapture *capture, unsigned long long address,
                                 SleepySort sort, bool ascending, SleepyFunctions *out);
SleepyErr sleepy_capture_callees(SleepyCapture *capture, unsigned long long address,
                                 SleepySort sort, bool ascending, SleepyFunctions *out);

typedef struct SleepyFrame {
	unsigned long long address;
	unsigned long long function_address;
	SleepyStr name;
	SleepyStr module;
	SleepyStr source_file;
	unsigned source_line;
	bool collapsed;
} SleepyFrame;

typedef struct SleepyCallstack {
	double samples;
	double percent;           // of the function list's total
	int frame_count;
	const SleepyFrame *frames REGION_IN(owner) COUNTED_BY(frame_count); // leaf first
} SleepyCallstack;

typedef struct SleepyCallstacks {
	int count;
	const SleepyCallstack *items COUNTED_BY(count); // most samples first
} SleepyCallstacks;

// The call stacks that contain the function.
SleepyErr sleepy_capture_callstacks(SleepyCapture *capture, unsigned long long address,
                                    SleepyCallstacks *out);

typedef struct SleepyThreadRow {
	unsigned tid;
	SleepyStr name;
	double samples;           // over the whole capture, ignoring root and thread filter
	bool selected;            // in the thread filter
} SleepyThreadRow;

typedef struct SleepyThreads {
	int count;
	const SleepyThreadRow *items COUNTED_BY(count);  // by tid
} SleepyThreads;

SleepyErr sleepy_capture_threads(SleepyCapture *capture, SleepyThreads *out);

// Restricts everything to these threads; count 0 means all threads.
SleepyErr sleepy_capture_set_threads(SleepyCapture *capture, const unsigned *tids, int count);

typedef struct SleepyThreadSample {
	unsigned tid;
	SleepyStr name;
	double exclusive;
	double inclusive;
	double exclusive_pct;     // of the function's inclusive total
	double inclusive_pct;
} SleepyThreadSample;

typedef struct SleepyThreadSamples {
	int count;
	const SleepyThreadSample *items COUNTED_BY(count);  // most exclusive first
	double total;
} SleepyThreadSamples;

// Per-thread samples of one function.
SleepyErr sleepy_capture_function_threads(SleepyCapture *capture, unsigned long long address,
                                          SleepyThreadSamples *out);

typedef struct SleepyLines {
	int count;
	const double *samples COUNTED_BY(count); // samples[n]: line n (index 0 unused)
} SleepyLines;

// Exclusive samples per source line of a file (the name as in SleepyFunction.source_file).
// Reading the file's text is up to the caller. NOT_FOUND if the capture has no such file.
SleepyErr sleepy_capture_lines(SleepyCapture *capture, SleepyStr file, SleepyLines *out);

typedef struct SleepyStats {
	SleepyStr path;           // the capture file
	SleepyStr target;         // the profiled executable
	double duration_s;
	bool has_minidump;
	int line_count;
	const SleepyStr *lines COUNTED_BY(line_count); // the capture's own statistics, one per line
} SleepyStats;

SleepyErr sleepy_capture_statistics(SleepyCapture *capture, SleepyStats *out);

typedef struct SleepyStrings {
	int count;
	const SleepyStr *items COUNTED_BY(count);
} SleepyStrings;

// Every function, module and source file name the capture has, whatever the view state
// (for completion in filter boxes). Not sorted; strings as in the rows.
typedef struct SleepyNames {
	SleepyStrings functions;
	SleepyStrings modules;
	SleepyStrings source_files;
} SleepyNames;

SleepyErr sleepy_capture_names(SleepyCapture *capture, SleepyNames *out);

// ---- View state ---------------------------------------------------------------------

// Shows only samples whose stacks pass through the function, up to it.
SleepyErr sleepy_capture_set_root(SleepyCapture *capture, unsigned long long address);
void sleepy_capture_reset_root(SleepyCapture *capture);
// false when there is none.
bool sleepy_capture_root(SleepyCapture *capture, unsigned long long *address);

// Counts calls below OS functions and modules as inside them. These reload the capture
// (root and thread filter are kept; the name filters are applied again).
SleepyErr sleepy_capture_set_collapse_os(SleepyCapture *capture, bool collapse,
                                         SleepyProgressFn progress, void *ctx);
bool sleepy_capture_collapse_os(SleepyCapture *capture);

// The list of functions and modules that count as OS code is shared by all captures.
bool sleepy_is_os_function(SleepyStr name);
bool sleepy_is_os_module(SleepyStr name);
SleepyErr sleepy_capture_set_os_function(SleepyCapture *capture, SleepyStr name, bool collapsed,
                                         SleepyProgressFn progress, void *ctx);
SleepyErr sleepy_capture_set_os_module(SleepyCapture *capture, SleepyStr name, bool collapsed,
                                       SleepyProgressFn progress, void *ctx);

// Hides functions from the function list (and the callgrind export) unless their name,
// module and source file each contain the text (case sensitive; empty: any).
typedef struct SleepyFilters {
	SleepyStr name;
	SleepyStr module;
	SleepyStr source_file;
} SleepyFilters;

SleepyErr sleepy_capture_set_filters(SleepyCapture *capture, const SleepyFilters *filters);

// ---- Exports (they honour the root and the thread filter) -------------------------------

SleepyErr sleepy_capture_export_csv(SleepyCapture *capture, SleepyStr path);
// progress: done counts functions handled, total is the function count; may be NULL.
SleepyErr sleepy_capture_export_callgrind(SleepyCapture *capture, SleepyStr path,
                                          SleepyProgressFn progress, void *ctx);
SleepyErr sleepy_capture_export_speedscope(SleepyCapture *capture, SleepyStr path);
SleepyErr sleepy_capture_export_flamegraph(SleepyCapture *capture, SleepyStr path);

#ifdef __cplusplus
}
#endif
