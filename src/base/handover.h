// What threads share. Each boundary between two threads is one of these:
// - Latest wins (Handover): the writer fills its own report and publishes it; the reader takes
//   the newest whole report when it looks, and the ones it did not see are skipped. For status
//   and progress.
// - Every item: two batches, one filling and one being taken; a lock is held only to add an
//   item or to swap them, and the taker works through its batch with no lock held. For what
//   must not be lost: the log page's lines, the sampler's fresh threads.
// - Command: one atomic word, written by one side and read by the other when it gets to it
//   (cancel, stop, pause, skip). What the reader did comes back through its status.
// Anything else is one thread's own, or handed over whole: a job's input before its thread
// starts, its result once the thread has ended. A thread that has news for the UI thread
// posts it a message; the UI thread then takes what is there.
#pragma once
#include "base.h"

// A report is one whole snapshot of what the writer tells the reader, a struct of the caller's
// (a job's progress, a session's status); the writer fills it completely before publishing it.
// The caller keeps three: each is the writer's (back), the reader's (front) or on its way
// (middle). Only middle is touched by both.
typedef struct {
    int back, front;
    volatile LONG middle;   // with HANDOVER_FRESH until the reader takes it
} Handover;

enum { HANDOVER_FRESH = 4 };

// No report on its way. The reader's front report is the first it reads: fill it beforehand.
void handover_init(Handover *h);

// The writer: publishes the report at back, replacing one the reader has not taken; back is
// then the next one to fill. true: the reader had taken the last one, so it may need waking.
bool handover_put(Handover *h);

// The reader: makes the newest published report front. false: none since the last take, and
// front is unchanged.
bool handover_take(Handover *h);
