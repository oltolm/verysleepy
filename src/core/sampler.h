// Sampling a process's threads and writing the capture (src/core/sampler.c).
#pragma once

#include "sleepyapi.h"
#include "symbols.h"

typedef struct SamplerOptions {
    unsigned pid;
    const unsigned *threads;   // the threads to sample; not with follow
    int thread_count;
    bool follow;               // a debugger reports the threads, and those started later
    bool cpu_only;             // weight by the share of the interval a thread ran
    int throttle;              // percent of the full rate, 1..100
    int minidump_s;            // when to save a minidump; -1: never
} SamplerOptions;

typedef struct SamplerStatus {
    int samples;
    double elapsed_s;
    int threads_running;
    bool done, failed;
    bool paused;               // sampling is paused, not only asked to be
    SleepyStr stage;           // of writing the capture; static text
    int permille;              // of the stage; -1: unknown
} SamplerStatus;

typedef struct Sampler Sampler;

// Starts sampling on a thread of its own. symbols (the process's) must outlive the sampler.
SleepyErr sampler_start(const SamplerOptions *o, Symbols *symbols, Sampler **out);
// The latest status the sampling thread published. Call it from one thread.
void sampler_status(Sampler *s, SamplerStatus *out);
// true once the thread has ended.
bool sampler_wait(Sampler *s, unsigned ms);
void sampler_pause(Sampler *s, bool paused);
// Ends sampling; the capture is written then.
void sampler_stop(Sampler *s);
// Ends sampling or writing, without a capture.
void sampler_cancel(Sampler *s);
// The capture, once the thread has ended (sampler_wait) and it is done; the file is the
// caller's to delete.
SleepyStr sampler_result(Sampler *s);
// Cancels, waits for the thread and frees; deletes the file unless done.
void sampler_free(Sampler *s);

// The thread's call stack now, innermost first; *depth 0 when it could not be sampled. Fails
// when the thread could not be resumed: it is left suspended.
SleepyErr sampler_stack(Symbols *symbols, unsigned tid, unsigned long long *addrs, int cap, int *depth);
