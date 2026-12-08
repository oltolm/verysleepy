/*=====================================================================
profiler.h
----------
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

#pragma once

#include <winsock2.h>
#include <windows.h>
#include <map>
#include <string>

#include "../utils/osutils.h"

// 64 bit mode:
typedef unsigned long long PROFILER_ADDR;

typedef double SAMPLE_TYPE;
typedef struct Symbols Symbols;

#define MAX_CALLSTACK_LEVELS 256

class CallStack
{
public:
	size_t depth;
	DWORD thread_id;
	PROFILER_ADDR addr[MAX_CALLSTACK_LEVELS];

	bool isBefore(const CallStack &other, bool considerThreadId) const
	{
		if (depth != other.depth)
			return (depth < other.depth);

		for (size_t n = 0; n < depth; n++)
		{
			if (addr[n] < other.addr[n])
				return true;
			if (addr[n] > other.addr[n])
				return false;
		}

		if (considerThreadId)
			return thread_id < other.thread_id;

		return false;
	}

	bool operator < (const CallStack &other) const
	{
		return isBefore(other, true);
	}
};

class ProfilerExcep
{
public:
	ProfilerExcep(const std::wstring& s_) : s(s_) {}

	const std::wstring& what() const { return s; }
private:
	std::wstring s;
};

/*=====================================================================
Profiler
--------
does the EIP sampling
=====================================================================*/
class Profiler
{
public:
	/*=====================================================================
	Profiler
	--------

	=====================================================================*/
	// DE: 20090325: Profiler no longer owns callstack since it is shared between multipler profilers
	Profiler(DWORD target_process_id, DWORD target_thread_id,
			 std::map<CallStack, SAMPLE_TYPE>& callstacks);

	// DE: 20090325: Profiler no longer owns callstack and flatcounts since it is shared between multipler profilers
	// AA: 20210821: Removed flatcounts since their contents can be reconstructed on load by iterating over
	//               callstack top address samples and aggregating times for equal keys
	std::map<CallStack, SAMPLE_TYPE> *callstacks;
	bool is64BitProcess;

	// With cpu_only, a sample counts only the share of the interval the thread ran.
	bool sampleTarget(SAMPLE_TYPE timeSpent, Symbols *symbols, bool cpu_only);//throws ProfilerExcep
	bool targetExited() const;
	bool isAttached() const { return target_thread != nullptr && bitness_known; }

	//void saveIPs(std::ostream& stream);//write IP values to a stream

	DWORD getTarget() { return target_thread_id; }
	HANDLE getThreadHandle() const { return target_thread.get(); }

private:
	bool bitness_known;
	DWORD target_thread_id;
	handle_ptr target_thread;
	ULONG64 prev_cycles;
};
