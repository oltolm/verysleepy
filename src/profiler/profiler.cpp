/*=====================================================================
profiler.cpp
------------
File created by ClassTemplate on Thu Feb 24 19:00:30 2005

Copyright (C) Nicholas Chapman
Copyright (C) 2015 Ashod Nakashian

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

http://www.gnu.org/copyleft/gpl.html
=====================================================================*/

#include "profiler.h"

#include "../utils/osutils.h"
#include "symbolinfo.h"
#include <process.h>
#include <cassert>
#include <intrin.h>
#include <optional>
#include <winnt.h>
#include "../utils/dbginterface.h"
#include "../utils/WoW64.h"

#define CONTEXT64_FLAGS		(CONTEXT_AMD64 | CONTEXT_FULL)
#define CONTEXT32_FLAGS		(WOW64_CONTEXT_i386 | WOW64_CONTEXT_FULL)
typedef CONTEXT CONTEXT64;
typedef WOW64_CONTEXT CONTEXT32;

// DE: 20090325: Profiler no longer owns callstack and flatcounts since it is shared between multipler profilers

Profiler::Profiler(DWORD target_process_id_, DWORD target_thread_id_,
				   std::map<CallStack, SAMPLE_TYPE>& callstacks_)
	: callstacks(&callstacks_),
	  is64BitProcess(false),
	  bitness_known(false),
	  target_thread_id(target_thread_id_),
	  target_thread(OpenThread(THREAD_SAMPLE_ACCESS | THREAD_SET_INFORMATION, FALSE, target_thread_id_)),
	  prev_cycles(0)
{
	bitness_known = Is64BitProcess(target_process_id_, is64BitProcess);
}

namespace {

// Resumes a suspended thread on every exit path out of sampleTarget. A thread left
// suspended freezes the target for good: the suspend count only ever goes up, and
// nothing in the profiler brings it back down again.
class ThreadResumer
{
public:
	explicit ThreadResumer(HANDLE thread_) : thread(thread_) {}
	~ThreadResumer() { if (thread) ResumeThread(thread); }
	bool release() { HANDLE t = thread; thread = NULL; return t && ResumeThread(t) != (DWORD)-1; }
	ThreadResumer(const ThreadResumer&) = delete;
	ThreadResumer& operator=(const ThreadResumer&) = delete;
private:
	HANDLE thread;
};

}

// Below this share of the interval, cycles are wakeup noise, not work.
static const double MIN_CPU_ONLY_SHARE = 0.01;

bool Profiler::sampleTarget(SAMPLE_TYPE timeSpent, SymbolInfo *syminfo, bool cpu_only)
{
	// DE: 20090325: Moved declaration of stack variables to reduce size of code inside Suspend/Resume thread

	CallStack stack;
	stack.depth = 0;
	stack.thread_id = target_thread_id;

	STACKFRAME64 frame;
	PROFILER_ADDR ip, sp, bp;
	void *context;
	DWORD machine;

	if (!target_thread)
		return false;

	std::optional<ThreadResumer> resumer;

	CONTEXT64 threadcontext64;
	CONTEXT32 threadcontext32;
	if (is64BitProcess)
	{
		context = &threadcontext64;
		threadcontext64.ContextFlags = CONTEXT64_FLAGS;
		machine = IMAGE_FILE_MACHINE_AMD64;

		// Can fail occasionally, for example if you have a debugger attached to the process.
		DWORD result = SuspendThread(target_thread.get());
		if(result == 0xffffffff)
			return false;
		resumer.emplace(target_thread.get());
		if (result != 0)
			return false;

		// The boost gets the thread suspended quickly. On a saturated machine it starves
		// the target, but without it the sample rate collapses (R71).
		int prev_priority = GetThreadPriority(target_thread.get());
		SetThreadPriority(target_thread.get(), THREAD_PRIORITY_TIME_CRITICAL);
		result = GetThreadContext(target_thread.get(), &threadcontext64);
		SetThreadPriority(target_thread.get(), prev_priority);

		if(!result)
			return false;

		ip = threadcontext64.Rip;
		sp = threadcontext64.Rsp;
		bp = threadcontext64.Rbp;
	} else {
		context = &threadcontext32;
		threadcontext32.ContextFlags = CONTEXT32_FLAGS;
		machine = IMAGE_FILE_MACHINE_I386;

		// Can fail occasionally, for example if you have a debugger attached to the process.
		DWORD result = fn_Wow64SuspendThread(target_thread.get());
		if(result == 0xffffffff)
			return false;
		resumer.emplace(target_thread.get());
		if (result != 0)
			return false;

		int prev_priority = GetThreadPriority(target_thread.get());
		SetThreadPriority(target_thread.get(), THREAD_PRIORITY_TIME_CRITICAL);
		result = fn_Wow64GetThreadContext(target_thread.get(), &threadcontext32);
		SetThreadPriority(target_thread.get(), prev_priority);

		if(!result)
			return false;

		ip = threadcontext32.Eip;
		sp = threadcontext32.Esp;
		bp = threadcontext32.Ebp;
	}

	// Under cpu_only, weighted by the share of the interval the thread ran.
	SAMPLE_TYPE weight = timeSpent;

	// Read only once the thread is off the CPU: a running thread's count is stale.
	if (cpu_only)
	{
		// Thread cycles tick with the time-stamp counter; time its rate against QPC.
		struct Clock { unsigned long long tsc; LARGE_INTEGER qpc; };
		static const Clock base = [] { Clock c; QueryPerformanceCounter(&c.qpc); c.tsc = __rdtsc(); return c; }();
		LARGE_INTEGER now, freq;
		QueryPerformanceCounter(&now);
		unsigned long long tsc = __rdtsc();
		QueryPerformanceFrequency(&freq);

		ULONG64 cycles;
		if (QueryThreadCycleTime(target_thread.get(), &cycles))
		{
			// The first sample has no interval to measure; its count is the thread's lifetime.
			if (prev_cycles == 0 || now.QuadPart <= base.qpc.QuadPart)
			{
				prev_cycles = cycles;
				return false;
			}
			double cycles_per_second = double(tsc - base.tsc) * freq.QuadPart / (now.QuadPart - base.qpc.QuadPart);
			ULONG64 ran = cycles - prev_cycles;
			prev_cycles = cycles;
			double share = std::min(1.0, ran / (timeSpent * cycles_per_second));
			if (share < MIN_CPU_ONLY_SHARE)
				return false;
			weight = timeSpent * share;
		}
	}

	DbgHelp *dbgHelp = syminfo->getDbgHelp();
	bool first = true;

	// dbghelp keys its per-process symbol context off the raw HANDLE value that was
	// passed to SymInitialize. SymFunctionTableAccess64/SymGetModuleBase64 fail for any
	// other handle, even one that refers to the same process, and StackWalk64 then has no
	// unwind data to work with. On x64 that leaves it guessing return addresses off the
	// stack, which produces callstacks full of junk addresses. So reuse SymbolInfo's handle.
	HANDLE target_process = syminfo->process_handle.get();

	memset(&frame, 0, sizeof(frame));
	frame.AddrStack.Offset = sp;
	frame.AddrPC.Offset = ip;
	frame.AddrFrame.Offset = bp;
	frame.AddrStack.Mode = frame.AddrPC.Mode = frame.AddrFrame.Mode = AddrModeFlat;
	frame.AddrReturn.Offset = ip;

	while (dbgHelp->Loaded)
	{
		// Add this IP to the stack trace.
		// We skip the first one, as the first call to StackWalk64
		// simply fills in more registers for the current frame,
		// rather than walking down to the next one.
		// Caller frames hold return addresses; step back into the call instruction.
		if (!first)
		{
			stack.addr[stack.depth] = stack.depth == 0 ? ip : ip - 1;
			stack.depth++;
		}
		first = false;

		BOOL result = dbgHelp->StackWalk64(machine, target_process, target_thread.get(),
										   &frame, context, NULL, dbgHelp->SymFunctionTableAccess64,
										   dbgHelp->SymGetModuleBase64, NULL);

		if (!result || stack.depth >= MAX_CALLSTACK_LEVELS)
			break;

		ip = (PROFILER_ADDR)frame.AddrPC.Offset;
		sp = (PROFILER_ADDR)frame.AddrStack.Offset;
		bp = (PROFILER_ADDR)frame.AddrFrame.Offset;

		// Stop once we hit the end of the stack.
		if (frame.AddrReturn.Offset == 0)
		{
			stack.addr[stack.depth] = stack.depth == 0 ? ip : ip - 1;
			stack.depth++;
			break;
		}
	}

	if (!resumer->release())
		throw ProfilerExcep(L"ResumeThread failed.");

	//NOTE: this has to go after ResumeThread.  Otherwise mem allocation needed by std::map
	//may hit a lock held by the suspended thread.
	if (stack.depth > 0)
	{
		(*callstacks)[stack]+=weight;
	}
	return true;
}

// returns true if the target thread has finished
bool Profiler::targetExited() const
{
	if (!target_thread)
		return true;

	DWORD code = WaitForSingleObject(target_thread.get(), 0);
	return code != WAIT_TIMEOUT;
}
