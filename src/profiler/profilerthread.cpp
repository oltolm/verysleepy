/*=====================================================================
profilerthread.cpp
------------------
File created by ClassTemplate on Thu Feb 24 19:29:41 2005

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

#include "profilerthread.h"
#include "prefs.h"
#include "debugger.h"
#include "threadinfo.h"
#include <iostream>
#include <random>
#include <set>
#include <sstream>

#include "../utils/log.h"
#include "../utils/osutils.h"
#include "../utils/except.h"
#include "../utils/stringutils.h"
#include "../utils/zipwriter.h"
#include <cassert>
#include <algorithm>
#include <utility>
#include <Psapi.h>
#include <timeapi.h>
#include "appinfo.h"

#ifdef _MSC_VER
#pragma comment(lib, "winmm.lib")
#endif

// DE: 20090325: Profiler has a list of threads to profile
// RM: 20130614: Profiler time can now be limited (-1 = until cancelled)
ProfilerThread::ProfilerThread(DWORD target_process_id_, const std::vector<DWORD>& target_threads,
							   Symbols *sym_info_, Debugger *debugger_)
	: profilers(),
	  debugger(debugger_),
	  target_process_id(target_process_id_),
	  sym_info(sym_info_)
{
	// AA: 20210822: If we have a debugger, it will report all available threads
	//               So, only use the passed vector when we have no debugger
	if (!debugger)
	{
		// DE: 20090325: Profiler has a list of threads to profile, one Profiler instance per thread
		profilers.reserve(target_threads.size());
		for (DWORD thread_id : target_threads)
		{
			Profiler profiler(target_process_id_, thread_id, callstacks);
			if (!profiler.isAttached())
			{
				core_log(CORE_LOG_ERROR, L"Cannot profile thread %lu", thread_id);
				continue;
			}
			profilers.push_back(std::move(profiler));
			handle_ptr target_thread(OpenThread(THREAD_SAMPLE_ACCESS, FALSE, thread_id));
			thread_names[thread_id] = getThreadDescriptorName(target_thread.get());
		}
	}

	// Ask for the image path now rather than when the capture is written. A target that
	// runs to completion is gone by then, and the answer was silently a question mark.
	{
		wchar_t path[MAX_PATH] = L"";
		handle_ptr target_process(OpenProcess(PROCESS_ALL_ACCESS, FALSE, target_process_id_));
		if (GetModuleFileNameEx(target_process.get(), NULL, path, _countof(path)))
			target_filename = path;
	}

	numsamplessofar = 0;
	done = false;
	failed = false;
	paused = false;
	cancelled = false;
	commit_suicide = false;
	symbolsPermille = 0;
	duration = 0;
	numThreadsRunning = (int)target_threads.size();
	setStatus(L"Initializing");

	wchar_t tempDir[MAX_PATH + 1];
	wchar_t tempFile[MAX_PATH];
	if (GetTempPathW(_countof(tempDir), tempDir) && GetTempFileNameW(tempDir, L"slp", 0, tempFile))
		filename = tempFile;
}


ProfilerThread::~ProfilerThread()
{
	delete debugger;

	// Only a finished capture is handed on; the GUI deletes that one at exit.
	if (!minidump.empty())
		DeleteFileW(minidump.c_str());
	if (!done && !filename.empty())
		DeleteFileW(filename.c_str());
}


void ProfilerThread::sample(const SAMPLE_TYPE timeSpent)
{
	// DE: 20090325: Profiler has a list of threads to profile, one Profiler instance per thread
	// RJM- We traverse them in random order. The act of profiling causes the Windows scheduler
	//      to re-schedule, and if we did them in sequence, it'll always schedule the first one.
	//      This starves the other N-1 threads. For lack of a better option, using a shuffle
	//      at least re-schedules them evenly.

	duration.store(duration.load() + timeSpent);

	const size_t count = profilers.size();
	if (count == 0)
	{
		// No thread could be attached, or all have exited: the capture is over.
		numThreadsRunning = 0;
		return;
	}

	// Seeded once: a fresh default engine every tick applied the same permutation each time.
	static std::default_random_engine dre(std::random_device{}());
	std::shuffle(profilers.begin(), profilers.end(), dre);

	for (auto& profiler : profilers)
	{
		try
		{
			if (profiler.sampleTarget(timeSpent, sym_info, prefs.cpuOnly))
				++numsamplessofar;
		}
		catch (const ProfilerExcep& e)
		{
			error(L"ProfilerExcep: " + e.what());
			this->commit_suicide = true;
		}
	}
	profilers.erase(std::remove_if(profilers.begin(), profilers.end(),
								   [this](Profiler& p) -> bool {
									   if (!p.targetExited())
										   return false;
									   // Named when found, often before it ran SetThreadDescription.
									   std::wstring name = getThreadDescriptorName(p.getThreadHandle());
									   if (name != L"-")
										   thread_names[p.getTarget()] = name;
									   return true;
								   }),
					profilers.end());

	numThreadsRunning = (int)profilers.size();
}

void ProfilerThread::sampleLoop()
{
	timeBeginPeriod(1);

	LARGE_INTEGER prev, now, start, freq;
	QueryPerformanceFrequency(&freq);
	QueryPerformanceCounter(&start);
	prev = start;

	bool minidump_saved = false;

	while(!this->commit_suicide)
	{
		if (paused)
		{
			Sleep(100);
			QueryPerformanceCounter(&prev);
			continue;
		}

		if (debugger)
		{
			for (DWORD thread_id : debugger->takeNewThreads())
			{
				Profiler profiler(target_process_id, thread_id, callstacks);
				if (!profiler.isAttached())
					continue;
				profilers.push_back(std::move(profiler));
				handle_ptr target_thread(OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, thread_id));
				thread_names[thread_id] = getThreadDescriptorName(target_thread.get());
			}
		}

		QueryPerformanceCounter(&now);

		__int64 diff = now.QuadPart - prev.QuadPart;
		double t = (double)diff / (double)freq.QuadPart;

		__int64 elapsed = now.QuadPart - start.QuadPart;
		if (!minidump_saved && prefs.saveMinidump.GetValue()>=0 && elapsed >= prefs.saveMinidump.GetValue() * freq.QuadPart)
		{
			minidump_saved = true;
			setStatus(L"Saving minidump");
			SleepyStr path;
			if (symbols_save_minidump(sym_info, &path) == SLEEPY_OK)
				minidump.assign(path.chars, path.len);
			else
			{
				SleepyStr e = sleepy_last_error();
				core_log(CORE_LOG_WARNING, L"Could not save minidump: %.*ls", e.len, e.chars);
			}
			setStatus(L"");
			QueryPerformanceCounter(&prev);
			continue;
		}

		sample(t);

		int ms = 100 / prefs.throttle.GetValue();
		Sleep(ms);

		prev = now;
	}

	timeEndPeriod(1);
}

void ProfilerThread::saveData()
{
	ZipWriter zip;
	std::wostringstream txt;
	wchar_t num[32];

	// Text entries are UTF-8 with CRLF line ends.
	auto flush = [&]() {
		std::string utf8 = wideToUtf8(txt.str());
		zip.write(utf8.data(), utf8.size());
		txt.str(L"");
	};

	if (!zip.open(filename))
	{
		error(L"Error writing to file");
		return;
	}

	//------------------------------------------------------------------------

	if (!minidump.empty())
	{
		beginProgress(L"Copying minidump", 100);
		if (FILE *stream = _wfopen(minidump.c_str(), L"rb"))
		{
			zip.addFile("minidump.dmp", stream);
			fclose(stream);
		}
		DeleteFileW(minidump.c_str());
	}

	//------------------------------------------------------------------------
	beginProgress(L"Saving stats", 100);
	zip.putNextEntry("Stats.txt");

	time_t rawtime;
	time(&rawtime);
	std::string date = asctime(localtime(&rawtime));
	date.pop_back(); // asctime ends in a line feed
	swprintf(num, _countof(num), L"%f", duration.load());
	txt << "Filename: " << (target_filename.empty() ? L"?" : target_filename)
		<< "\r\n";
	txt << "Duration: " << num << "\r\n";
	txt << "Date: " << date.c_str() << "\r\n";
	txt << "Samples: " << numsamplessofar << "\r\n";
	flush();

	//------------------------------------------------------------------------
	beginProgress(L"Summarizing results");

	std::set<PROFILER_ADDR> used_addresses;
	std::set<DWORD> used_thread_ids;

	for (auto i = callstacks.begin(); i != callstacks.end(); ++i)
	{
		const CallStack &callstack = i->first;
		used_thread_ids.insert(callstack.thread_id);
		for (size_t n=0;n<callstack.depth;n++)
		{
			used_addresses.insert(callstack.addr[n]);
		}
	}

	//------------------------------------------------------------------------
	beginProgress(L"Querying and saving symbols", used_addresses.size());
	zip.putNextEntry("Symbols.txt");

	for (auto addr : used_addresses)
	{
		SleepyStr file;
		int proclinenum;
		SleepyStr name = symbols_function(sym_info, addr, &file, &proclinenum);
		const std::wstring proc_name(name.chars, name.len), procfile(file.chars, file.len);
		SleepyStr module = symbols_module(sym_info, addr);
		swprintf(num, _countof(num), L"%#llx", addr);
		txt << num;
		txt << " ";
		writeQuote(txt, std::wstring(module.chars, module.len));
		txt << " ";
		writeQuote(txt, proc_name);
		txt << " ";
		writeQuote(txt, procfile);
		txt << " ";
		txt << proclinenum;
		txt << "\r\n";
		flush();

		if (updateProgress())
			return;
	}

	//------------------------------------------------------------------------
	beginProgress(L"Saving callstacks", callstacks.size());
	zip.putNextEntry("Callstacks.txt");

	for (auto i = callstacks.begin(); i != callstacks.end();)
	{
		const CallStack &callstack = i->first;

		// write callstack addresses
		for( size_t d=0;d<callstack.depth;d++ )
		{
			swprintf(num, _countof(num), L"%#llx", callstack.addr[d]);
			txt << " " << num;
		}
		txt << "\r\n";

		// write pairs of thread_id and count for each identical callstack
		do
		{
			txt << " " << (unsigned)i->first.thread_id;
			txt << " " << i->second;
			++i;
		}
		while ( i != callstacks.end() && !callstack.isBefore(i->first, false) );
		txt << "\r\n";
		flush();

		if (updateProgress())
			return;
	}

	//------------------------------------------------------------------------
	beginProgress(L"Saving threads", used_thread_ids.size());
	zip.putNextEntry("Threads.txt");

	for (auto tid : used_thread_ids)
	{
		// One name per line: a line break inside one would shift every pair after it.
		std::wstring name = thread_names[tid];
		std::replace(name.begin(), name.end(), L'\n', L' ');
		std::replace(name.begin(), name.end(), L'\r', L' ');
		txt << (unsigned)tid << "\r\n";
		txt << name << "\r\n";
		flush();

		if (updateProgress())
			return;
	}

	//------------------------------------------------------------------------
	// Change FORMAT_VERSION when the file format changes
	// (and becomes unreadable by older versions of Sleepy).
	zip.putNextEntry("Version " FORMAT_VERSION " required");
	txt << FORMAT_VERSION << "\r\n";
	flush();

	// Closing writes the zip's central directory; a failure there (a full disk) leaves
	// an unreadable capture, so it has to be checked rather than left to the destructors.
	if (!zip.close())
	{
		error(L"Error writing to file");
		return;
	}
}

void ProfilerThread::run()
{
	if (debugger)
		debugger->attach();

	setStatus(L"");
	try
	{
		sampleLoop();
	} catch(ProfilerExcep& e) {
		// see if it's an actual error, or did the thread just finish naturally
		for (auto& profiler : profilers)
		{
			if (!profiler.targetExited())
			{
				error(L"ProfilerExcep: " + e.what());
				return;
			}
		}

		numThreadsRunning = 0;
	}

	setStatus(L"Exiting");

	// Threads found during the capture were named when found, often before they ran
	// SetThreadDescription; read the names of those still running again.
	for (auto& profiler : profilers)
	{
		std::wstring name = getThreadDescriptorName(profiler.getThreadHandle());
		if (name != L"-")
			thread_names[profiler.getTarget()] = name;
	}

	if (debugger)
		debugger->detach();

	if (cancelled)
		return;

	setPriority(THREAD_PRIORITY_NORMAL);

	saveData();

	done = true;
}

void ProfilerThread::error(const std::wstring& what)
{
	// No UI from this thread: the log sink decides how the message is shown.
	core_log(CORE_LOG_ERROR, L"%ls", what.c_str());
	failed = true;
}

void ProfilerThread::beginProgress(std::wstring stage, int total)
{
	std::lock_guard<std::mutex> lock(progressMutex);
	symbolsStage = stage;
	symbolsDone = 0;
	symbolsTotal = total;
	symbolsPermille = 0;
}

bool ProfilerThread::updateProgress()
{
	symbolsDone++;
	{
		std::lock_guard<std::mutex> lock(progressMutex);
		symbolsPermille = MulDiv(symbolsDone, 1000, symbolsTotal);
	}
	if (cancelled)
	{
		failed = true;
		return true;
	}
	return false;
}

void ProfilerThread::setStatus(std::wstring value)
{
	std::lock_guard<std::mutex> lock(progressMutex);
	status = std::move(value);
}
