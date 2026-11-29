/*=====================================================================
debugger.cpp
---------------

Copyright (C) Richard Mitton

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
#include "debugger.h"
#include <chrono>
#include <tlhelp32.h>
#include "../utils/osutils.h"

Debugger::Debugger(DWORD processId_)
	: processId(processId_)
	, stopping(false)
	, attached(false)
{
}

Debugger::~Debugger()
{
	detach();
}

void Debugger::attach()
{
	thread = std::thread(&Debugger::run, this);

	// A frozen target never reaches the attach breakpoint; go on with what we have.
	std::unique_lock<std::mutex> lock(mutex);
	attachedChanged.wait_for(lock, std::chrono::seconds(5), [this] { return attached; });
}

void Debugger::detach()
{
	stopping = true;
	if (thread.joinable())
		thread.join();
}

std::vector<DWORD> Debugger::takeNewThreads()
{
	std::lock_guard<std::mutex> lock(mutex);
	std::vector<DWORD> threads;
	threads.swap(newThreads);
	return threads;
}

void Debugger::reportThread(DWORD threadId)
{
	knownThreads.insert(threadId);
	std::lock_guard<std::mutex> lock(mutex);
	newThreads.push_back(threadId);
}

void Debugger::finishAttaching()
{
	{
		std::lock_guard<std::mutex> lock(mutex);
		attached = true;
	}
	attachedChanged.notify_all();
}

void Debugger::run()
{
	// The thread that attaches is the only one that receives the debug events.
	bool debugging = DebugActiveProcess(processId) != FALSE;
	bool exited = false;

	if (debugging)
	{
		DebugSetProcessKillOnExit(FALSE);

		// Attaching reports CREATE_PROCESS_DEBUG_EVENT with the main thread, then
		// CREATE_THREAD_DEBUG_EVENT for every other thread, then the DLLs, and stops
		// at EXCEPTION_BREAKPOINT once all of them are known.
		while (!stopping && !exited)
		{
			DEBUG_EVENT dbgEvent;
			if (!WaitForDebugEvent(&dbgEvent, 50))
			{
				if (GetLastError() == ERROR_SEM_TIMEOUT)
					continue;
				break; // debugging failed; fall back to snapshots
			}

			switch (dbgEvent.dwDebugEventCode)
			{
			case CREATE_PROCESS_DEBUG_EVENT:
				reportThread(dbgEvent.dwThreadId);
				CloseHandle(dbgEvent.u.CreateProcessInfo.hFile);
				break;

			case CREATE_THREAD_DEBUG_EVENT:
				reportThread(dbgEvent.dwThreadId);
				break;

			case EXIT_THREAD_DEBUG_EVENT:
				knownThreads.erase(dbgEvent.dwThreadId);
				break;

			case LOAD_DLL_DEBUG_EVENT:
				CloseHandle(dbgEvent.u.LoadDll.hFile);
				break;

			case EXCEPTION_DEBUG_EVENT:
				if (dbgEvent.u.Exception.ExceptionRecord.ExceptionCode == EXCEPTION_BREAKPOINT)
					finishAttaching();
				break;

			case EXIT_PROCESS_DEBUG_EVENT:
				exited = true;
				break;
			}

			ContinueDebugEvent(dbgEvent.dwProcessId, dbgEvent.dwThreadId, DBG_EXCEPTION_NOT_HANDLED);

			if (dbgEvent.dwDebugEventCode == RIP_EVENT)
				break;
		}

		DebugActiveProcessStop(processId);
	}

	// Not debugging: the target may already have a debugger, or debugging failed.
	if (!stopping && !exited)
	{
		updateFromSnapshot();
		finishAttaching();
		while (!stopping)
		{
			Sleep(50);
			updateFromSnapshot();
		}
	}

	finishAttaching();
}

void Debugger::updateFromSnapshot()
{
	handle_ptr snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0));

	THREADENTRY32 thread;
	thread.dwSize = sizeof(THREADENTRY32);

	if (Thread32First(snapshot.get(), &thread))
	{
		std::set<DWORD> threads;
		do
		{
			if (thread.th32OwnerProcessID != processId)
				continue;

			threads.insert(thread.th32ThreadID);
			if (knownThreads.find(thread.th32ThreadID) == knownThreads.end())
				reportThread(thread.th32ThreadID);

		} while (Thread32Next(snapshot.get(), &thread));

		knownThreads = std::move(threads);
	}
}
