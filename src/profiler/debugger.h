/*=====================================================================
symbolinfo.h
------------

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
#pragma once

#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

/// Tracks the target's threads from a thread of its own: as the target's debugger
/// while that works, otherwise by polling Toolhelp snapshots. A debuggee stops at
/// every debug event until it is continued, so events are serviced as they arrive,
/// independently of sampling.
class Debugger
{
public:
	Debugger(DWORD processId);
	~Debugger();

	/// Starts tracking. Returns once the threads that exist now have been reported,
	/// the target has exited, or a few seconds have passed.
	void attach();
	/// Stops tracking and lets the target go.
	void detach();

	/// Threads seen since the last call.
	std::vector<DWORD> takeNewThreads();

private:
	DWORD processId;
	std::thread thread;
	std::atomic<bool> stopping;

	std::mutex mutex;
	std::condition_variable attachedChanged;
	bool attached;
	std::vector<DWORD> newThreads;

	// Used by the tracking thread only.
	std::set<DWORD> knownThreads;

	void run();
	void reportThread(DWORD threadId);
	void finishAttaching();
	void updateFromSnapshot();
};
