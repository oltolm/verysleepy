// The extern "C" API over the core, see sleepyapi.h.
#include "../profiler/symbolinfo.h"
#include "sleepyapi.h"
#include "bridge.h"
#include "../profiler/debugger.h"
#include "../profiler/prefs.h"
#include "../profiler/processinfo.h"
#include "../profiler/profiler.h"
#include "../profiler/profilerthread.h"
#include "../utils/dbginterface.h"
#include "../utils/except.h"
#include "../utils/log.h"
#include "../utils/osutils.h"
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

namespace {

// ---- Errors and strings ----------------------------------------------------------------

void setError(const std::wstring& message)
{
	core_error_set(SleepyStr{(int)message.size(), message.c_str()});
}

// An error with its own code; any other SleepyException is SLEEPY_ERR_FAILED.
class ApiError : public SleepyException
{
public:
	ApiError(SleepyErr code, const std::wstring& what) : SleepyException(what), code(code) {}
	SleepyErr code;
};

template<typename F>
SleepyErr guard(F&& body)
{
	try
	{
		return body();
	}
	catch (const ApiError& e)
	{
		setError(e.wwhat());
		return e.code;
	}
	catch (const SleepyException& e)
	{
		setError(e.wwhat());
		return SLEEPY_ERR_FAILED;
	}
	catch (const std::exception& e)
	{
		setError(utf8ToWide(e.what()));
		return SLEEPY_ERR_FAILED;
	}
	catch (...)
	{
		setError(L"Unknown error");
		return SLEEPY_ERR_FAILED;
	}
}

SleepyStr str(const std::wstring& s)
{
	return SleepyStr{(int)s.size(), s.c_str()};
}

std::wstring wstr(SleepyStr s)
{
	if (s.len < 0 || (s.len > 0 && !s.chars))
		throw ApiError(SLEEPY_ERR_INVALID, L"Invalid string argument");
	return std::wstring(s.chars ? s.chars : L"", s.len);
}

// ---- Progress ----------------------------------------------------------------------------

struct ProgressAdapter
{
	SleepyProgressFn fn;
	void *ctx;
	bool cancelled = false;
};

bool progressThunk(void *context, const wchar_t *message, int done, int total)
{
	auto *a = static_cast<ProgressAdapter *>(context);
	SleepyStr m = message ? SleepyStr{(int)wcslen(message), message} : SleepyStr{0, L""};
	if (!a->fn(a->ctx, m, done, total))
	{
		a->cancelled = true;
		return false;
	}
	return true;
}

// ---- Log -----------------------------------------------------------------------------------

struct LogTarget
{
	SleepyLogFn fn;
	void *ctx;
};
std::atomic<LogTarget *> logTarget(nullptr);

void coreSink(int level, const wchar_t *msg)
{
	LogTarget *t = logTarget;
	if (t)
		t->fn(t->ctx, level, SleepyStr{(int)wcslen(msg), msg});
}

std::atomic<ProgressAdapter *> downloadProgress(nullptr);

void symLogForward(const wchar_t *text)
{
	if (logTarget)
		core_log(CORE_LOG_INFO, L"%ls", text);
	if (ProgressAdapter *a = downloadProgress)
		progressThunk(a, text, 0, 0);
}

}

// ---- Settings ----------------------------------------------------------------------------

namespace {

bool initialized = false;
std::wstring settingsStrings[3];

SleepyErr applySettings(const SleepySettings *s)
{
	return guard([&] {
		if (!s)
			throw ApiError(SLEEPY_ERR_INVALID, L"No settings");
		prefs.symSearchPath.SetConfigValue(wstr(s->symbol_search_path));
		prefs.symServer.SetConfigValue(wstr(s->symbol_server));
		prefs.symCacheDir.SetConfigValue(wstr(s->symbol_cache_dir));
		prefs.useSymServer.SetConfigValue(s->use_symbol_server);
		prefs.useWinePref = s->use_wine;
		prefs.useWineSwitch = prefs.useMingwSwitch = false;
		prefs.cpuOnly = s->cpu_only;
		prefs.saveMinidump.SetConfigValue(s->save_minidump_s);
		prefs.throttle.SetConfigValue(Prefs::ValidateThrottle(s->throttle));
		prefs.attachMode = s->attach_mode == SLEEPY_ATTACH_MAIN_THREAD ? ATTACH_MAIN_THREAD
						   : s->attach_mode == SLEEPY_ATTACH_BUSIEST_THREAD ? ATTACH_MOST_BUSY_THREAD
																			: ATTACH_ALL_THREAD;
		dbgHelpInit(prefs.UseWine());
		return SLEEPY_OK;
	});
}

}

extern "C" {

void sleepy_set_log(SleepyLogFn fn, void *ctx)
{
	// Targets are tiny and replaced rarely; the old one may still be in use by another
	// thread, so it is not freed.
	logTarget = fn ? new LogTarget{fn, ctx} : nullptr;
	core_set_log_sink(fn ? coreSink : nullptr);
}

SleepyErr sleepy_init(const SleepySettings *settings)
{
	SleepyErr err = applySettings(settings);
	if (err != SLEEPY_OK)
		return err;
	if (!initialized)
	{
		initialized = true;
		InitSysInfo();
		EnableDebugPrivilege();
		g_symLog = symLogForward;
	}
	return SLEEPY_OK;
}

SleepyErr sleepy_set_settings(const SleepySettings *settings)
{
	return applySettings(settings);
}

void sleepy_get_settings(SleepySettings *out)
{
	settingsStrings[0] = prefs.symSearchPath.GetValue();
	settingsStrings[1] = prefs.symServer.GetValue();
	settingsStrings[2] = prefs.symCacheDir.GetValue();
	out->symbol_search_path = str(settingsStrings[0]);
	out->symbol_server = str(settingsStrings[1]);
	out->symbol_cache_dir = str(settingsStrings[2]);
	out->use_symbol_server = prefs.useSymServer.GetValue();
	out->use_wine = prefs.useWinePref;
	out->cpu_only = prefs.cpuOnly;
	out->save_minidump_s = prefs.saveMinidump.GetValue();
	out->throttle = prefs.throttle.GetValue();
	out->attach_mode = prefs.attachMode == ATTACH_MAIN_THREAD ? SLEEPY_ATTACH_MAIN_THREAD
					   : prefs.attachMode == ATTACH_MOST_BUSY_THREAD ? SLEEPY_ATTACH_BUSIEST_THREAD
																	 : SLEEPY_ATTACH_ALL_THREADS;
}

}

// ---- Picker ---------------------------------------------------------------------------

struct SleepyPicker
{
	// Every call holds it, but load_symbols and locate only around their reads and writes:
	// they run on a worker while the UI thread goes on calling the others.
	std::mutex mutex;
	std::vector<ProcessInfo> processes;
	std::vector<std::wstring> paths;
	DWORD selected = 0;
	ULONGLONG lastProcessTick = 0, lastThreadTick = 0;
	std::vector<SleepyProcess> processRows;
	std::vector<SleepyProcThread> threadRows;
	std::shared_ptr<SymbolInfo> symbols;            // the selected process's; a locate holds its own reference
	std::map<DWORD, std::wstring> located;          // locate's answer
	std::map<DWORD, std::wstring> shownLocations;   // what threadRows point into
	bool warnedSuspended = false;

	ProcessInfo *find(DWORD pid)
	{
		for (auto& p : processes)
			if (p.getID() == pid)
				return &p;
		return nullptr;
	}
};

namespace {

__int64 fileTimeDiff(FILETIME before, FILETIME after)
{
	__int64 i0 = ((__int64)(before.dwHighDateTime) << 32) + before.dwLowDateTime;
	__int64 i1 = ((__int64)(after.dwHighDateTime) << 32) + after.dwLowDateTime;
	return i1 - i0;
}

__int64 fileTimeTotal(FILETIME time)
{
	return ((__int64)(time.dwHighDateTime) << 32) + time.dwLowDateTime;
}

void measureProcesses(SleepyPicker *p)
{
	ULONGLONG now = GetTickCount64();
	int diff = (int)(now - p->lastProcessTick);
	p->lastProcessTick = now;

	for (auto& process : p->processes)
	{
		process.cpuUsage = -1;
		process.totalCpuTimeMs = -1;

		handle_ptr handle(OpenProcess(PROCESS_ALL_ACCESS, FALSE, process.getID()));
		if (!handle)
			continue;
		FILETIME creation, exit, kernel, user;
		if (!GetProcessTimes(handle.get(), &creation, &exit, &kernel, &user))
			continue;
		__int64 cores = GetCoresForProcess(handle.get());
		__int64 kernelDiff = fileTimeDiff(process.prevKernelTime, kernel);
		__int64 userDiff = fileTimeDiff(process.prevUserTime, user);
		process.prevKernelTime = kernel;
		process.prevUserTime = user;
		if (diff > 0 && cores > 0)
			process.cpuUsage = (((kernelDiff + userDiff) / 10000) * 100 / diff) / cores;
		process.totalCpuTimeMs = (fileTimeTotal(kernel) + fileTimeTotal(user)) / 10000;
	}
}

void measureThreads(SleepyPicker *p)
{
	ULONGLONG now = GetTickCount64();
	int diff = (int)(now - p->lastThreadTick);
	p->lastThreadTick = now;
	if (ProcessInfo *process = p->find(p->selected))
		for (auto& thread : process->threads)
			thread.recalcUsage(diff);
}

}

extern "C" {

SleepyErr sleepy_picker_new(SleepyPicker **out)
{
	return guard([&] {
		*out = new SleepyPicker;
		return SLEEPY_OK;
	});
}

void sleepy_picker_free(SleepyPicker *picker)
{
	delete picker;
}

SleepyErr sleepy_picker_refresh(SleepyPicker *picker)
{
	return guard([&] {
		std::lock_guard<std::mutex> lock(picker->mutex);
		picker->processes = ProcessInfo::enumProcesses();
		picker->paths.assign(picker->processes.size(), std::wstring());
		for (size_t i = 0; i < picker->processes.size(); i++)
		{
			handle_ptr handle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
										  picker->processes[i].getID()));
			wchar_t path[MAX_PATH * 4];
			DWORD size = _countof(path);
			if (handle && QueryFullProcessImageNameW(handle.get(), 0, path, &size))
				picker->paths[i] = path;
		}
		if (!picker->find(picker->selected))
		{
			picker->selected = 0;
			picker->symbols.reset();
			picker->located.clear();
		}
		picker->lastProcessTick = picker->lastThreadTick = GetTickCount64();
		measureProcesses(picker);
		measureThreads(picker);
		return SLEEPY_OK;
	});
}

SleepyErr sleepy_picker_update(SleepyPicker *picker)
{
	return guard([&] {
		std::lock_guard<std::mutex> lock(picker->mutex);
		measureProcesses(picker);
		measureThreads(picker);
		return SLEEPY_OK;
	});
}

SleepyErr sleepy_picker_processes(SleepyPicker *picker, SleepyProcesses *out)
{
	return guard([&] {
		std::lock_guard<std::mutex> lock(picker->mutex);
		picker->processRows.clear();
		for (size_t i = 0; i < picker->processes.size(); i++)
		{
			const ProcessInfo& p = picker->processes[i];
			SleepyProcess row{};
			row.pid = p.getID();
			row.is_64bit = p.getIs64Bits();
			row.cpu_percent = p.cpuUsage;
			row.cpu_total_ms = p.totalCpuTimeMs;
			row.name = str(p.getName());
			row.path = str(picker->paths[i]);
			picker->processRows.push_back(row);
		}
		out->count = (int)picker->processRows.size();
		out->items = picker->processRows.data();
		return SLEEPY_OK;
	});
}

SleepyErr sleepy_picker_select(SleepyPicker *picker, unsigned pid)
{
	return guard([&] {
		std::lock_guard<std::mutex> lock(picker->mutex);
		if (pid && !picker->find(pid))
			throw ApiError(SLEEPY_ERR_NOT_FOUND, L"No such process in the list");
		if (pid != picker->selected)
		{
			picker->symbols.reset();
			picker->located.clear();
		}
		picker->selected = pid;
		picker->lastThreadTick = GetTickCount64();
		measureThreads(picker);
		return SLEEPY_OK;
	});
}

SleepyErr sleepy_picker_threads(SleepyPicker *picker, SleepyProcThreads *out)
{
	return guard([&] {
		std::lock_guard<std::mutex> lock(picker->mutex);
		picker->threadRows.clear();
		picker->shownLocations = picker->located;
		static const std::wstring unknown = L"-";
		if (ProcessInfo *process = picker->find(picker->selected))
			for (const auto& t : process->threads)
			{
				auto at = picker->shownLocations.find(t.getID());
				picker->threadRows.push_back(SleepyProcThread{
					t.getID(), t.cpuUsage, t.totalCpuTimeMs, str(t.getName()),
					str(at != picker->shownLocations.end() ? at->second : unknown)});
			}
		out->count = (int)picker->threadRows.size();
		out->items = picker->threadRows.data();
		return SLEEPY_OK;
	});
}

SleepyErr sleepy_picker_load_symbols(SleepyPicker *picker)
{
	return guard([&] {
		DWORD pid;
		{
			std::lock_guard<std::mutex> lock(picker->mutex);
			pid = picker->selected;
		}
		if (!pid)
			throw ApiError(SLEEPY_ERR_NOT_FOUND, L"No process selected");
		auto symbols = std::make_shared<SymbolInfo>();
		symbols->loadSymbols(pid, false);
		std::lock_guard<std::mutex> lock(picker->mutex);
		if (picker->selected == pid)   // else another process was selected meanwhile
			picker->symbols = std::move(symbols);
		return SLEEPY_OK;
	});
}

SleepyErr sleepy_picker_locate(SleepyPicker *picker, const unsigned *tids, int count)
{
	return guard([&] {
		DWORD pid;
		std::shared_ptr<SymbolInfo> symbols;
		{
			std::lock_guard<std::mutex> lock(picker->mutex);
			pid = picker->selected;
			symbols = picker->symbols;
		}
		std::map<DWORD, std::wstring> located;
		std::wstring suspended;
		for (int i = 0; pid && symbols && i < count; i++)
		{
			PROFILER_ADDR at = 0;
			try
			{
				std::map<CallStack, SAMPLE_TYPE> callstacks;
				Profiler profiler(pid, tids[i], callstacks);
				if (!profiler.sampleTarget(0, symbols.get(), false) || profiler.targetExited() || callstacks.empty())
					continue;
				const CallStack &stack = callstacks.begin()->first;
				at = stack.addr[0];
				// Out of the OS modules to their caller, then to the outermost OS function.
				for (size_t n = 0; n < stack.depth; n++)
				{
					if (!sleepy_is_os_module(str(symbols->getModuleNameForAddr(stack.addr[n]))))
						break;
					at = stack.addr[n];
				}
				for (int n = (int)stack.depth - 1; n >= 0; n--)
				{
					std::wstring file;
					int line;
					if (sleepy_is_os_function(str(symbols->getProcForAddr(stack.addr[n], file, line))))
					{
						at = stack.addr[n];
						break;
					}
				}
			}
			catch (const ProfilerExcep& e)
			{
				// Only when the thread it suspended could not be resumed: the target is frozen.
				if (suspended.empty())
					suspended = L"Thread " + std::to_wstring(tids[i]) + L" is left suspended: " + e.what();
				continue;
			}
			std::wstring file;
			int line;
			if (at)
				located[tids[i]] = symbols->getProcForAddr(at, file, line);
		}
		std::lock_guard<std::mutex> lock(picker->mutex);
		if (!suspended.empty() && !picker->warnedSuspended)
		{
			picker->warnedSuspended = true;   // once: this runs every second
			core_log(CORE_LOG_WARNING, L"%ls", suspended.c_str());
		}
		if (picker->selected == pid)
			picker->located = std::move(located);
		return SLEEPY_OK;
	});
}

SleepyErr sleepy_download_symbols(unsigned pid, SleepyProgressFn progress, void *ctx)
{
	return guard([&] {
		ProgressAdapter pa{progress, ctx};
		SymbolInfo info;
		if (progress)
			downloadProgress = &pa;
		try
		{
			info.loadSymbols(pid, true);
		}
		catch (...)
		{
			downloadProgress = nullptr;
			throw;
		}
		downloadProgress = nullptr;
		if (progress)
			progress(ctx, SleepyStr{0, L""}, -1, 0);
		return SLEEPY_OK;
	});
}

}

// ---- Session ---------------------------------------------------------------------------

namespace {

// A process created with DEBUG_ONLY_THIS_PROCESS stops at a breakpoint once the loader
// has mapped its static imports; waiting for that is how we know the module list is
// worth reading. A 32-bit target stops twice: only the second (STATUS_WX86_BREAKPOINT)
// means its own imports are in.
bool waitForLoaderBreakpoint(DEBUG_EVENT& dbgEvent, bool wow64)
{
	const DWORD STATUS_WX86_BREAKPOINT_ = 0x4000001F;
	const DWORD loaderBreakpoint = wow64 ? STATUS_WX86_BREAKPOINT_ : EXCEPTION_BREAKPOINT;

	while (WaitForDebugEvent(&dbgEvent, 30000))
	{
		switch (dbgEvent.dwDebugEventCode)
		{
		case CREATE_PROCESS_DEBUG_EVENT:
			CloseHandle(dbgEvent.u.CreateProcessInfo.hFile);
			break;

		case LOAD_DLL_DEBUG_EVENT:
			CloseHandle(dbgEvent.u.LoadDll.hFile);
			break;

		case EXCEPTION_DEBUG_EVENT:
			if (dbgEvent.u.Exception.ExceptionRecord.ExceptionCode == loaderBreakpoint)
				return true; // still stopped, and the loader is done
			break;

		case EXIT_PROCESS_DEBUG_EVENT:
			// It died during startup; no breakpoint is coming.
			ContinueDebugEvent(dbgEvent.dwProcessId, dbgEvent.dwThreadId, DBG_CONTINUE);
			return false;
		}

		ContinueDebugEvent(dbgEvent.dwProcessId, dbgEvent.dwThreadId, DBG_CONTINUE);
	}
	return false;
}

// The target has to outlive the debugging session; we only debug it while it starts.
void releaseFromLoaderBreakpoint(const DEBUG_EVENT& dbgEvent, DWORD process_id)
{
	DebugSetProcessKillOnExit(FALSE);
	ContinueDebugEvent(dbgEvent.dwProcessId, dbgEvent.dwThreadId, DBG_CONTINUE);
	DebugActiveProcessStop(process_id);
}

DWORD busiestThread(ProcessInfo& process_info)
{
	__int64 max = -1;
	DWORD busiest = 0;
	for (auto& thread_info : process_info.threads)
	{
		thread_info.recalcUsage(0);
		if (max < thread_info.totalCpuTimeMs)
		{
			max = thread_info.totalCpuTimeMs;
			busiest = thread_info.getID();
		}
	}
	return busiest;
}

std::vector<DWORD> threadsByAttachMode(ProcessInfo& process_info)
{
	std::vector<DWORD> ids;
	if (process_info.threads.empty())
		return ids;
	switch (prefs.attachMode)
	{
	case ATTACH_MAIN_THREAD:
		ids.push_back(process_info.threads.front().getID());
		break;
	case ATTACH_MOST_BUSY_THREAD:
		if (DWORD busiest = busiestThread(process_info))
			ids.push_back(busiest);
		break;
	default:
		for (auto& thread_info : process_info.threads)
			ids.push_back(thread_info.getID());
	}
	return ids;
}

}

struct SleepySession
{
	// Options.
	bool launch = false;
	std::wstring commandLine, workingDir;
	DWORD pid = 0;
	bool follow = false;
	std::vector<DWORD> tids;
	bool explicitThreads = false;
	int delayS = 0, limitS = -1;
	SleepyNotifyFn notify = nullptr;
	void *notifyCtx = nullptr;

	std::thread worker;
	std::atomic<bool> cancelReq{false}, stopReq{false}, paused{false}, skipReq{false};

	// Status, under the mutex.
	std::mutex mutex;
	SleepyState state = SLEEPY_STARTING;
	std::wstring text;
	int samples = 0, threadsRunning = 0, permille = -1;
	double elapsed = 0;
	std::wstring statusText; // what status() hands out

	std::wstring resultPath;
	bool opened = false;

	handle_ptr process; // the launched target
	std::unique_ptr<SymbolInfo> sym;
	std::unique_ptr<ProfilerThread> pt;

	ULONGLONG lastNotify = 0;
	int notifiedSamples = -1;

	void changed()
	{
		lastNotify = GetTickCount64();
		if (notify)
			notify(notifyCtx);
	}

	void setState(SleepyState s, const wchar_t *t = L"")
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			state = s;
			text = t;
			permille = -1;
		}
		changed();
	}

	// Loading fails at first for a fresh process: it has not registered with CSRSS yet.
	void loadSymbols()
	{
		int retry = 100;
		while (retry--)
		{
			Sleep(10);
			try
			{
				// loadSymbols is single use, so start from a fresh object every time.
				sym = std::make_unique<SymbolInfo>();
				sym->loadSymbols(pid, false);
				break;
			}
			catch (...)
			{
				if (retry == 0)
					throw;
			}
		}
	}

	void delay()
	{
		setState(SLEEPY_STARTING, L"Waiting before the capture");
		for (ULONGLONG start = GetTickCount64(); GetTickCount64() - start < (ULONGLONG)delayS * 1000;)
		{
			if (cancelReq || skipReq)
				return;
			Sleep(20);
		}
	}

	void startTarget()
	{
		STARTUPINFOW si = {};
		si.cb = sizeof(si);
		PROCESS_INFORMATION pi = {};
		std::wstring cmd = commandLine; // CreateProcess wants it mutable

		// A debugged process gets the debug heap for life, which slows it down and shows
		// up in the profile. The child inherits this; an explicit setting wins.
		if (!GetEnvironmentVariableW(L"_NO_DEBUG_HEAP", NULL, 0))
			SetEnvironmentVariableW(L"_NO_DEBUG_HEAP", L"1");

		wenforce(CreateProcessW(NULL, &cmd[0], NULL, NULL, FALSE, DEBUG_ONLY_THIS_PROCESS, NULL,
								workingDir.empty() ? NULL : workingDir.c_str(), &si, &pi),
				 L"CreateProcess");
		process.reset(pi.hProcess); // terminated when the session ends
		handle_ptr thread(pi.hThread);
		pid = pi.dwProcessId;

		DEBUG_EVENT loaderEvent = {};
		if (waitForLoaderBreakpoint(loaderEvent, !Is64BitProcess(pi.hProcess)))
			releaseFromLoaderBreakpoint(loaderEvent, pid);
		else
			DebugActiveProcessStop(pid);

		if (!CanProfileProcess(pi.hProcess))
			throw SleepyException(L"Unsupported process. Cannot profile.");

		follow = prefs.attachMode == ATTACH_ALL_THREAD;
		if (delayS == 0)
			tids.push_back(pi.dwThreadId); // with all threads, the debugger adds the rest
		else
		{
			delay();
			if (cancelReq)
				return;
			ProcessInfo info = ProcessInfo::FindProcessById(pid);
			tids = threadsByAttachMode(info);
		}
		loadSymbols();
	}

	void attachTarget()
	{
		if (delayS > 0)
		{
			delay();
			if (cancelReq)
				return;
		}
		ProcessInfo info = ProcessInfo::FindProcessById(pid);
		if (explicitThreads)
		{
			for (DWORD tid : tids)
			{
				auto it = std::find_if(info.threads.begin(), info.threads.end(),
									   [tid](const ThreadInfo& t) { return t.getID() == tid; });
				if (it == info.threads.end())
					throw SleepyException(L"Thread " + std::to_wstring(tid) + L" does not belong to process " +
										  std::to_wstring(pid) + L".");
			}
		}
		else
		{
			tids = threadsByAttachMode(info);
			follow = prefs.attachMode == ATTACH_ALL_THREAD;
		}
		loadSymbols();
	}

	SleepyState sample()
	{
		// With all threads, a debugger reports the ones the target starts later.
		Debugger *debugger = follow && pid ? new Debugger(pid) : nullptr;
		pt = std::make_unique<ProfilerThread>(pid, tids, sym.get(), debugger);
		pt->launch(THREAD_PRIORITY_TIME_CRITICAL);
		setState(SLEEPY_SAMPLING);

		for (;;)
		{
			bool ended = pt->waitFor(20);
			{
				std::lock_guard<std::mutex> lock(mutex);
				samples = pt->getSampleProgress();
				elapsed = pt->getDuration();
				threadsRunning = pt->getNumThreadsRunning();
			}
			if (samples != notifiedSamples && GetTickCount64() - lastNotify >= 250)
			{
				notifiedSamples = samples;
				changed();
			}
			if (ended || pt->getDone() || pt->getFailed() || cancelReq)
				break;
			pt->setPaused(paused);
			if (stopReq || threadsRunning <= 0 || (limitS > 0 && elapsed >= limitS))
				break;
		}
		pt->commitSuicide();
		if (cancelReq)
		{
			pt->cancel();
			pt->join();
			return SLEEPY_CANCELLED;
		}

		setState(SLEEPY_SAVING);
		int shown = -1;
		std::wstring shownStage;
		for (;;)
		{
			int permilleNow;
			std::wstring stage;
			pt->getSymbolsProgress(&permilleNow, &stage);
			if (permilleNow != shown || stage != shownStage)
			{
				shown = permilleNow;
				shownStage = stage;
				{
					std::lock_guard<std::mutex> lock(mutex);
					permille = permilleNow;
					text = stage;
				}
				changed();
			}
			if (pt->getDone() || pt->getFailed())
				break;
			if (cancelReq)
				pt->cancel();
			// A cancelled thread ends without setting either flag.
			if (pt->waitFor(20))
				break;
		}
		pt->join();

		if (cancelReq)
			return SLEEPY_CANCELLED;
		if (pt->getFailed() || !pt->getDone())
			return SLEEPY_FAILED;
		resultPath = pt->getFilename();
		enforce(!resultPath.empty(), "There was a problem creating the profile data.");
		return SLEEPY_DONE;
	}

	void run()
	{
		SleepyState final = SLEEPY_FAILED;
		std::wstring error;
		try
		{
			if (launch)
				startTarget();
			else
				attachTarget();
			final = cancelReq ? SLEEPY_CANCELLED : sample();
		}
		catch (const SleepyException& e)
		{
			error = e.wwhat();
		}
		catch (const std::exception& e)
		{
			error = utf8ToWide(e.what());
		}
		catch (...)
		{
			error = L"Unknown error";
		}

		if (launch && process)
			TerminateProcess(process.get(), 0);
		pt.reset(); // keeps the result file only if the capture finished
		sym.reset();
		if (final == SLEEPY_FAILED && error.empty())
			error = L"The capture failed; see the log.";
		{
			std::lock_guard<std::mutex> lock(mutex);
			state = final;
			text = final == SLEEPY_FAILED ? error : L"";
			permille = -1;
		}
		changed();
	}
};

namespace {

SleepyErr startSession(SleepySession *s, SleepyNotifyFn notify, void *ctx, SleepySession **out)
{
	std::unique_ptr<SleepySession> session(s);
	session->notify = notify;
	session->notifyCtx = ctx;
	session->worker = std::thread([s] { s->run(); });
	*out = session.release();
	return SLEEPY_OK;
}

}

extern "C" {

SleepyErr sleepy_session_launch(const SleepyLaunchOptions *options, SleepyNotifyFn notify, void *ctx,
								SleepySession **out)
{
	return guard([&] {
		if (!options || !out)
			throw ApiError(SLEEPY_ERR_INVALID, L"Missing arguments");
		auto s = std::make_unique<SleepySession>();
		s->launch = true;
		s->commandLine = wstr(options->command_line);
		s->workingDir = wstr(options->working_dir);
		if (s->commandLine.empty())
			throw ApiError(SLEEPY_ERR_INVALID, L"No command line");
		if (options->delay_s < 0 || options->time_limit_s == 0 || options->time_limit_s < -1)
			throw ApiError(SLEEPY_ERR_INVALID, L"Capture time must be at least 1 second.");
		s->delayS = options->delay_s;
		s->limitS = options->time_limit_s;
		return startSession(s.release(), notify, ctx, out);
	});
}

SleepyErr sleepy_session_attach(const SleepyAttachOptions *options, SleepyNotifyFn notify, void *ctx,
								SleepySession **out)
{
	return guard([&] {
		if (!options || !out || !options->pid)
			throw ApiError(SLEEPY_ERR_INVALID, L"Missing arguments");
		if (options->delay_s < 0 || options->time_limit_s == 0 || options->time_limit_s < -1)
			throw ApiError(SLEEPY_ERR_INVALID, L"Capture time must be at least 1 second.");
		if (options->thread_count < 0 || (options->thread_count > 0 && !options->threads))
			throw ApiError(SLEEPY_ERR_INVALID, L"Invalid thread list");
		auto s = std::make_unique<SleepySession>();
		s->pid = options->pid;
		s->delayS = options->delay_s;
		s->limitS = options->time_limit_s;
		s->follow = options->follow_new_threads;
		s->explicitThreads = options->thread_count > 0;
		s->tids.assign(options->threads, options->threads + options->thread_count);
		return startSession(s.release(), notify, ctx, out);
	});
}

void sleepy_session_status(SleepySession *s, SleepyStatus *out)
{
	std::lock_guard<std::mutex> lock(s->mutex);
	s->statusText = s->text;
	*out = SleepyStatus{};
	out->state = s->state;
	out->pid = s->pid;
	out->samples = s->samples;
	out->elapsed_s = s->elapsed;
	out->threads_running = s->threadsRunning;
	out->time_limit_s = s->limitS;
	out->paused = s->paused;
	out->progress_permille = s->permille;
	out->text = str(s->statusText);
}

void sleepy_session_pause(SleepySession *s, bool paused)
{
	s->paused = paused;
}

void sleepy_session_stop(SleepySession *s)
{
	s->stopReq = true;
}

void sleepy_session_cancel(SleepySession *s)
{
	s->cancelReq = true;
}

void sleepy_session_skip_delay(SleepySession *s)
{
	s->skipReq = true;
}

SleepyErr sleepy_session_open_result(SleepySession *s, bool collapse_os, SleepyProgressFn progress,
									 void *ctx, SleepyCapture **out)
{
	return guard([&] {
		{
			std::lock_guard<std::mutex> lock(s->mutex);
			if (s->state != SLEEPY_DONE || s->opened)
				throw ApiError(SLEEPY_ERR_STATE, L"The session has no result to open");
		}
		SleepyErr err = sleepy_capture_open(str(s->resultPath), collapse_os, progress, ctx, out);
		if (err == SLEEPY_OK)
		{
			capture_own_file(*out);
			s->opened = true;
		}
		return err;
	});
}

SleepyErr sleepy_session_save_result(SleepySession *s, SleepyStr path)
{
	return guard([&] {
		{
			std::lock_guard<std::mutex> lock(s->mutex);
			if (s->state != SLEEPY_DONE || s->opened)
				throw ApiError(SLEEPY_ERR_STATE, L"The session has no result to save");
		}
		wenforce(CopyFileW(s->resultPath.c_str(), wstr(path).c_str(), FALSE), L"Could not save profile data");
		return SLEEPY_OK;
	});
}

void sleepy_session_free(SleepySession *s)
{
	if (!s)
		return;
	s->cancelReq = true;
	if (s->worker.joinable())
		s->worker.join();
	if (!s->opened && s->state == SLEEPY_DONE && !s->resultPath.empty())
		DeleteFileW(s->resultPath.c_str());
	delete s;
}

}
