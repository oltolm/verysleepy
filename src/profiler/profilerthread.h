/*=====================================================================
profilerthread.h
----------------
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

#pragma once

#include "../utils/mythread.h"
#include "profiler.h"
#include "symbolinfo.h"
#include <atomic>
#include <mutex>

// DE: 20090325 Profiler thread now has a vector of threads to profile
#include <vector>

class Debugger;

/*=====================================================================
ProfilerThread
--------------
a thread that runs the profiler at a certain frequency
=====================================================================*/
class ProfilerThread : public MyThread
{
public:
	/*=====================================================================
	ProfilerThread
	--------------
	HANDLE target_thread:
		handle to thread to profile.

	int num_samples:
		number of samples to take.  Takes ~1000 samples per sec.
		The greater the number of samples, the more accurate the profile.
		Use at least 40000 or so.

	=====================================================================*/
	// DE: 20090325 Profiler thread now has a vector of threads to profile
	// RM: 20130614 Profiler time can now be limited (-1 = until cancelled)
	ProfilerThread(DWORD target_process_id, const std::vector<DWORD>& target_threads,
				   SymbolInfo *sym_info, Debugger *debugger);

	virtual ~ProfilerThread();


	//call this to start profiling.
	void run() override;

	int getNumThreadsRunning() const { return numThreadsRunning.load(); }
	bool getDone() const { return done.load(); }
	bool getFailed() const { return failed.load(); }
	std::wstring getStatus() const { std::lock_guard<std::mutex> lock(progressMutex); return status; }
	SAMPLE_TYPE getDuration() const { return duration.load(); }
	int getSampleProgress() const { return numsamplessofar.load(); }
	void getSymbolsProgress(int *permille, std::wstring *stage) const { std::lock_guard<std::mutex> lock(progressMutex); *permille = symbolsPermille; *stage = symbolsStage; }
	const std::wstring &getFilename() const { return filename; }
	void setPaused(bool paused_) { paused = paused_; }
	void cancel() { cancelled = true; }
	void commitSuicide() { commit_suicide = true; }

	void sample(const SAMPLE_TYPE timeSpent);//for internal use.
private:
	void error(const std::wstring& what);

	void sampleLoop();
	void saveData();

	std::wstring symbolsStage;
	int symbolsPermille, symbolsDone, symbolsTotal;
	mutable std::mutex progressMutex;
	void setStatus(std::wstring value);
	void beginProgress(std::wstring stage, int total=0);
	bool updateProgress();

	// DE: 20090325 callstacks are shared for all threads to profile
	std::map<CallStack, SAMPLE_TYPE> callstacks;

	// DE: 20090325 one Profiler instance per thread to profile
	std::vector<Profiler> profilers;
	Debugger *debugger;
	std::atomic<SAMPLE_TYPE> duration;
	//int numsamples;
	std::wstring status;
	std::atomic<int> numsamplessofar;
	std::atomic<int> numThreadsRunning;
	std::atomic<bool> done;
	std::atomic<bool> paused;
	std::atomic<bool> failed;
	std::atomic<bool> cancelled;
	std::atomic<bool> commit_suicide;
	DWORD target_process_id;
	std::map<DWORD, std::wstring> thread_names;
	std::wstring filename;
	std::wstring target_filename; // captured up front: the target may outlive us, or not
	std::wstring minidump;
	SymbolInfo *sym_info;
};
