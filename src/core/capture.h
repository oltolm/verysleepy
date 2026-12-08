// The capture model, shared by capture.c (loading, queries, view state) and export.c.
#pragma once

#include "core.h"

typedef struct Symbol {
    unsigned long long address;   // the first address seen for it
    Str name;
    int file, module;             // into Model.files and Model.modules
    bool collapse_function, collapse_module;   // in the OS lists when it was loaded
    // The view, recomputed in place.
    bool filtered;                // hidden by the name filters
    double exclusive, inclusive;  // in the function list
} Symbol;

typedef struct AddrInfo {
    int symbol;
    unsigned line;
} AddrInfo;

typedef struct Frame {
    unsigned long long address;
    int symbol;
    unsigned line;
} Frame;

typedef struct ThreadCount {
    unsigned tid;
    double count;
} ThreadCount;

typedef struct Stack {
    int depth;
    int thread_count;
    const Frame *frames REGION_IN(owner) COUNTED_BY(depth);                 // leaf first
    const ThreadCount *threads REGION_IN(owner) COUNTED_BY(thread_count);   // by tid
    // The view, recomputed in place.
    bool included;                // has the root, and samples in the selected threads
    double weight;                // its samples in the selected threads
} Stack;

typedef struct ThreadName {
    unsigned tid;
    Str name;
} ThreadName;

// One load of the file, in its own arena (the struct too); a reload builds a new one and then
// drops the old.
typedef struct Model {
    Arena arena;
    ARRAY(Symbol) symbols;
    ARRAY(Str) names;             // symbols[i].name, for sleepy_capture_names
    ARRAY(Str) files, modules;
    Table addrs;                  // address -> AddrInfo
    ARRAY(Stack) stacks;          // by depth, then addresses; no two alike
    ARRAY(ThreadName) threads;    // by tid
    ARRAY(Str) stats;
    Str target;
    double duration;
    bool has_minidump;
    double total;                 // the function list's
} Model;

// dbgeng's, kept open: names are looked up in it on every load.
typedef struct Minidump {
    struct IDebugClient5 *client;
    struct IDebugControl4 *control;
    struct IDebugSymbols3 *symbols;
    Path file;                    // the dump extracted from the capture; deleted at close
} Minidump;

struct SleepyCapture {
    Arena self;                   // holds this struct
    Model *model;
    Path path;
    bool own_file;                // the session's result: deleted at close
    bool collapse_os;
    Minidump dump;
    int root;                     // a symbol; -1: none
    Arena filter_arena;
    Str filter_name, filter_module, filter_file;
    Arena thread_arena;
    ARRAY(unsigned) thread_filter;   // sorted; empty: all threads
    Arena scratch;
    // Query results, one arena per kind.
    Arena functions_arena, callers_arena, callees_arena, stacks_arena, threads_arena, samples_arena, lines_arena;
    SleepyFunction one;
};

// Parses the longest number at s[*at] (after spaces); false when there is none.
bool parse_double(Str s, int *at, double *out);
// The source line of an address of the capture.
unsigned line_at(const Model *m, unsigned long long address);
