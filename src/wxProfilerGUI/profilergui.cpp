/*=====================================================================
profilergui.cpp
---------------
File created by ClassTemplate on Sun Mar 13 18:16:34 2005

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
#include "profilergui.h"
#include <wx/checkbox.h>
#include <wx/cmdline.h>
#include <wx/image.h>
#include <wx/textctrl.h>
#include <wx/mstream.h>
#include <wx/apptrait.h>
#include <wx/msgdlg.h>
#include <memory>

#include "threadpicker.h"
#include "capturewin.h"
#include "mainwin.h"
#include "persistentlistctrl.h"
#include "../utils/dbginterface.h"
#include "../profiler/processinfo.h"
#include "../profiler/profilerthread.h"
#include "../profiler/debugger.h"
#include "../utils/osutils.h"
#include <wx/progdlg.h>
#include <wx/stdpaths.h>
#include <wx/filedlg.h>
#include <wx/scopeguard.h>
#include <wx/stopwatch.h>
#include <wx/timer.h>
#include <wx/log.h>
#include <wx/msgout.h>
#include "../profiler/symbolinfo.h"
#include "aboutdlg.h"
#include "../utils/except.h"
#include "appinfo.h"
#include <limits>

static const wxCmdLineEntryDesc g_cmdLineDesc[] =
{
	{ wxCMD_LINE_SWITCH, "h", "", "Displays help on the command line parameters.",          wxCMD_LINE_VAL_NONE, wxCMD_LINE_OPTION_HELP },
	{ wxCMD_LINE_SWITCH, "?", "", "",                                                       wxCMD_LINE_VAL_NONE, wxCMD_LINE_OPTION_HELP | wxCMD_LINE_HIDDEN },
	{ wxCMD_LINE_OPTION, "r", "", "Runs an executable and profiles it.",                    wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL|wxCMD_LINE_NEEDS_SEPARATOR },
	{ wxCMD_LINE_OPTION, "a", "", "Attaches to a process (by its PID) and profiles it.",    wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL|wxCMD_LINE_NEEDS_SEPARATOR },
	{ wxCMD_LINE_OPTION, "i", "", "Loads an existing profile from a file.",                 wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL|wxCMD_LINE_NEEDS_SEPARATOR },
	{ wxCMD_LINE_OPTION, "o", "", "Saves the captured profile to the given file.",          wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL|wxCMD_LINE_NEEDS_SEPARATOR },
	{ wxCMD_LINE_OPTION, "d", "", "Waits N seconds before beginning capture.",              wxCMD_LINE_VAL_NUMBER, wxCMD_LINE_PARAM_OPTIONAL },
	{ wxCMD_LINE_OPTION, "t", "", "Stops capturing automatically after N seconds time.",    wxCMD_LINE_VAL_NUMBER, wxCMD_LINE_PARAM_OPTIONAL },
	{ wxCMD_LINE_SWITCH, "q", "", "Quiet mode (no error messages will be shown).",          wxCMD_LINE_VAL_NONE, 0 },
	{wxCMD_LINE_SWITCH, "", "wine", "Use Wine DbgHelp.", wxCMD_LINE_VAL_NONE, 0 },
	{wxCMD_LINE_SWITCH, "", "mingw", "Use Dr. MinGW DbgHelp.", wxCMD_LINE_VAL_NONE, 0 },
	{ wxCMD_LINE_SWITCH, "mt", "", "When attaching a process, profiles only main thread.",  wxCMD_LINE_VAL_NONE, 0 },
	{ wxCMD_LINE_SWITCH, "mbt", "", "When attaching a process, profiles only most busy thread.",    wxCMD_LINE_VAL_NONE, 0 },
	{ wxCMD_LINE_OPTION, "thread", "", "Profiles the specified thread(s) in the process, multiple threads must be in a comma-delimited list without spaces (See /a for specifying the process ID). Examples: `/thread:2124` or `/thread:8086,24601,42`",    wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL|wxCMD_LINE_NEEDS_SEPARATOR },

	{ wxCMD_LINE_OPTION, "minidump", "", "capture a minidump after N seconds time.",        wxCMD_LINE_VAL_NUMBER, wxCMD_LINE_PARAM_OPTIONAL },
	{ wxCMD_LINE_OPTION, "samplerate", "", "set the sample rate speed",                     wxCMD_LINE_VAL_NUMBER, wxCMD_LINE_PARAM_OPTIONAL },
	{ wxCMD_LINE_SWITCH, "cpuonly", "", "Counts only CPU time: weights each sample by how long the thread ran.", wxCMD_LINE_VAL_NONE, 0 },
	{ wxCMD_LINE_OPTION, "symsearchpath", "", "Specify the symbol search path.",            wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL|wxCMD_LINE_NEEDS_SEPARATOR },
	{ wxCMD_LINE_OPTION, "symcachedir", "", "Specify the directory to use for the symbol cache.", wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL|wxCMD_LINE_NEEDS_SEPARATOR },
	{ wxCMD_LINE_SWITCH, "usesymserver", "", "Use a symbol server.",                        wxCMD_LINE_VAL_NONE, wxCMD_LINE_SWITCH_NEGATABLE },
	{ wxCMD_LINE_OPTION, "symserver", "", "Specify the symbol server path/URL.",            wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL|wxCMD_LINE_NEEDS_SEPARATOR },

	{ wxCMD_LINE_PARAM, NULL, NULL, "Loads an existing profile from a file.",               wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL},

	wxCMD_LINE_DESC_END
};

wxIcon sleepy_icon;
std::wstring cmdline_load, cmdline_save, cmdline_run, cmdline_attach;
long cmdline_delay = 0;
long cmdline_timeout = -1;  // -1 means profile until cancelled
std::vector<DWORD> cmdline_thread_ids;
std::vector<std::wstring> tmp_files;
Prefs prefs;
#ifdef SLEEPY_CONSOLE
// wxGUIAppTraits probes for stderr by attaching to the parent console. The
// console build is already attached, so that probe fails and wxWidgets uses
// dialogs instead. Install console output before wxConfig is constructed: it
// can log during static initialization, before the application exists.
struct ConsoleOutputInitializer
{
	ConsoleOutputInitializer()
	{
		delete wxMessageOutput::Set(new wxMessageOutputStderr);
		delete wxLog::SetActiveTarget(new wxLogStderr);
	}
} consoleOutputInitializer;
#endif
wxConfig config(_T(APPNAME), _T(VENDOR));

ProfilerGUI::ProfilerGUI()
{
	initialized = false;
	captureWin = NULL;
	InitSysInfo();
}


wxIMPLEMENT_APP(ProfilerGUI);

class ProfilerAppTraits : public wxGUIAppTraits
{
	virtual void SetLocale()
	{
		// wxWidgets, Y U futz with locale? Why?!
		// leave it alone dammit!
	}
};

wxAppTraits *ProfilerGUI::CreateTraits()
{
	return new ProfilerAppTraits;
}

void CleanupTempFiles()
{
	for (std::wstring& s : tmp_files)
	{
		DeleteFile(s.c_str());
	}
	tmp_files.clear();
}

void ProfilerGUI::ShowAboutBox()
{
	AboutDlg dlg;
	dlg.ShowModal();
}

wxString ProfilerGUI::PromptOpen(wxWindow *parent)
{
	wxFileDialog dlg(parent, "Open File", "", "", _T(APPNAME) L" Profiles (*.sleepy)|*.sleepy",
		wxFD_OPEN);
	if (dlg.ShowModal() != wxID_CANCEL)
		return dlg.GetPath();
	else
		return wxEmptyString;
}

/// Returns the path to the profile archive, or an empty string
/// if profiling was aborted by the user.
std::wstring ProfilerGUI::LaunchProfiler(std::unique_ptr<AttachInfo> info)
{
	// AA: 20210822 if we're attaching to all threads, launch a debugger to update the threads
	Debugger *debugger = NULL;
	if (info->attach_all_threads)
	{
		if (info->process_id)
			debugger = new Debugger(info->process_id);
	}

	//------------------------------------------------------------------------
	// create the profiler thread
	//------------------------------------------------------------------------
	// DE: 20090325 attaches to a specific list of threads
	auto profilerthread = std::make_unique<ProfilerThread>(info->process_id, info->thread_ids,
														   info->sym_info.get(), debugger);

	//------------------------------------------------------------------------
	//start the profiler thread
	//------------------------------------------------------------------------
	bool aborted = false;
	{
		if (!captureWin->IsShown())
			captureWin->BeginSession();
		captureWin->Show();

		profilerthread->launch(THREAD_PRIORITY_TIME_CRITICAL);

		wxStopWatch stopwatch;
		stopwatch.Start();

		class : public wxTimer
		{
		public:
			bool fired;
			void Notify() { fired = true; }
		} timer;
		timer.fired = false;
		timer.Start(100);

		while (true)
		{
			wxYieldIfNeeded();

			if (timer.fired)
			{
				timer.fired = false;

				std::wstring status = profilerthread->getStatus();
				int numSamples = profilerthread->getSampleProgress();
				int numThreads = profilerthread->getNumThreadsRunning();
				int timeout = info->limit_profile_time;
				double elapsed = profilerthread->getDuration();

				if (status.empty())
				{
					if (timeout == -1)
						status = wxString::Format(L"%i samples, %.1fs elapsed, %i threads running",
												  numSamples, elapsed, numThreads);
					else
						status =
							wxString::Format(L"%i samples, %.1fs/%ds elapsed, %i threads running",
											 numSamples, elapsed, timeout, numThreads);
				}

				double progress = timeout == -1 ? std::numeric_limits<double>::quiet_NaN() : (elapsed / timeout);

				if (!captureWin->UpdateProgress(status, progress))
					break;

				if (progress >= 1)
					break;
			}

			profilerthread->setPaused(captureWin->Paused());

			if (profilerthread->getNumThreadsRunning() <= 0)
				break;

			// The worker stops by itself on an error.
			if (profilerthread->getDone() || profilerthread->getFailed())
				break;

			WaitMessage(); // in lieu of a wxWaitForEvent
		}
		aborted = captureWin->Cancelled();
		captureWin->Hide();
	}

	profilerthread->commitSuicide();
	wxLog::FlushActive();

	if (aborted)
	{
		profilerthread->cancel();
		profilerthread->join();
		return std::wstring();
	}

	{
		wxProgressDialog dlg(APPNAME, "Waiting for symbol query to start...", 1000, NULL,
			wxPD_APP_MODAL | wxPD_AUTO_HIDE | wxPD_CAN_ABORT);

		while (true)
		{
			int permille;
			std::wstring stage;
			profilerthread->getSymbolsProgress(&permille, &stage);
			if (profilerthread->getDone() || profilerthread->getFailed())
				break;
			if (!dlg.Update(permille, stage))
				profilerthread->cancel();
			// A cancelled thread ends without setting either flag.
			if (profilerthread->waitFor(100))
				break;
		}
		profilerthread->join();
	}

	bool failed = profilerthread->getFailed() || !profilerthread->getDone();
	std::wstring output_filename = profilerthread->getFilename();

	if (failed)
		return std::wstring();

	enforce(!output_filename.empty(), "There was a problem creating the profile data.");

	tmp_files.push_back(output_filename);
	atexit(CleanupTempFiles);

	return output_filename;
}

AttachInfo::AttachInfo()
{
	attach_all_threads = true;
	sym_info = NULL;
	limit_profile_time = cmdline_timeout;
}

AttachInfo::~AttachInfo() = default;

static DWORD getMostBusyThread(ProcessInfo& process_info)
{
	int max = -1;
	DWORD mostBusy = 0;
	for (auto& thread_info : process_info.threads)
	{
		thread_info.recalcUsage(0);
		if (max < thread_info.totalCpuTimeMs)
		{
			max = thread_info.totalCpuTimeMs;
			mostBusy = thread_info.getID();
		}
	}

	return mostBusy;
}

static bool getAttachToAllThreads()
{
	return prefs.attachMode == ATTACH_ALL_THREAD;
}

static std::vector<DWORD> getThreadsByAttachMode(ProcessInfo& process_info)
{
	std::vector<DWORD> thread_ids;

	if (process_info.threads.empty())
		return thread_ids;

	switch (prefs.attachMode)
	{
	case ATTACH_MAIN_THREAD:
		thread_ids.push_back(process_info.threads.front().getID());
		return thread_ids;

	case ATTACH_MOST_BUSY_THREAD:
	{
		DWORD mostBusy = getMostBusyThread(process_info);
		if (mostBusy)
			thread_ids.push_back(mostBusy);
		return thread_ids;
	}

	default: // all thread
		thread_ids.reserve(process_info.threads.size());
		for (auto& thread_info : process_info.threads)
		{
			thread_ids.push_back(thread_info.getID());
		}
		return thread_ids;
	}
}

namespace {

// A process created with DEBUG_ONLY_THIS_PROCESS stops at a breakpoint once the loader
// has mapped its static imports. Waiting for that is how we know the module list is
// worth reading: sampled a few milliseconds after CreateProcess it holds little more
// than the executable and ntdll, so symbols come out missing whole modules and the
// stack walker has no unwind data for the rest.
// A 32-bit target stops twice: first in the 64-bit loader, which has mapped only the
// WoW64 layer, then in the 32-bit one with STATUS_WX86_BREAKPOINT. Only the second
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
			// It died during startup (a missing DLL, say); no breakpoint is coming.
			ContinueDebugEvent(dbgEvent.dwProcessId, dbgEvent.dwThreadId, DBG_CONTINUE);
			return false;
		}

		ContinueDebugEvent(dbgEvent.dwProcessId, dbgEvent.dwThreadId, DBG_CONTINUE);
	}
	return false;
}

// Hand the target back to itself: it has to outlive the debugging session, and we only
// wanted to be its debugger for as long as it took to start up.
void releaseFromLoaderBreakpoint(const DEBUG_EVENT& dbgEvent, DWORD process_id)
{
	DebugSetProcessKillOnExit(FALSE);
	ContinueDebugEvent(dbgEvent.dwProcessId, dbgEvent.dwThreadId, DBG_CONTINUE);
	DebugActiveProcessStop(process_id);
}

}

std::unique_ptr<AttachInfo> ProfilerGUI::RunProcess(const std::wstring& run_cmd,
													const std::wstring& run_cwd)
{
	STARTUPINFO si = {};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi = {};

	std::wstring run_cmd_dup = run_cmd; // CreateProcess lpCommandLine must be mutable

	// A process started under a debugger gets the debug heap for life, which slows it
	// down and shows up in the profile. The child inherits this; an explicit setting wins.
	if (!GetEnvironmentVariableW(L"_NO_DEBUG_HEAP", NULL, 0))
		SetEnvironmentVariableW(L"_NO_DEBUG_HEAP", L"1");

	wenforce(CreateProcess( NULL, &run_cmd_dup[0], NULL, NULL, FALSE, DEBUG_ONLY_THIS_PROCESS, NULL, run_cwd.size() ? run_cwd.c_str() : NULL, &si, &pi ), "CreateProcess");

	// Hold the new process until its imports are mapped, then stop debugging it. Without
	// this the module list below is read while the loader is still working.
	// Nothing below needs these, but CreateProcess handed them to us, so they are ours
	// to close. Taking them before the call only ever wrapped the null they start as.
	handle_ptr process_handle(pi.hProcess);
	handle_ptr thread_handle(pi.hThread);

	// Until we return it, nothing else will end the target if we fail.
	wxScopeGuard terminateOnFailure = wxMakeGuard(TerminateProcess, pi.hProcess, 1);

	DEBUG_EVENT loaderEvent = {};
	if (waitForLoaderBreakpoint(loaderEvent, !Is64BitProcess(pi.hProcess)))
		releaseFromLoaderBreakpoint(loaderEvent, pi.dwProcessId);
	else
		DebugActiveProcessStop(pi.dwProcessId);

	if (!CanProfileProcess(pi.hProcess))
	{
		throw SleepyException(L"Unsupported process. Cannot profile.");
	}

	std::unique_ptr<AttachInfo> output(new AttachInfo);
	output->process_id = pi.dwProcessId;

	if (cmdline_delay == 0)
	{
		// Only the main thread exists yet; with all threads, the debugger adds the rest.
		output->thread_ids.push_back(pi.dwThreadId);
		output->attach_all_threads = getAttachToAllThreads();
	}
	else
	{
		int total = static_cast<int>(cmdline_delay * 1000);
		wxProgressDialog progressdlg(APPNAME, "Waiting...",
			total, theMainWin,
			wxPD_APP_MODAL|wxPD_AUTO_HIDE|wxPD_CAN_SKIP|wxPD_CAN_ABORT);
		DWORD start = GetTickCount();

		while (true)
		{
			wxYieldIfNeeded();
			DWORD elapsed = GetTickCount() - start;
			if (elapsed >= static_cast<DWORD>(total))
				break;
			int remaining = total - static_cast<int>(elapsed);
			progressdlg.Update(static_cast<int>(elapsed));
			if (progressdlg.WasCancelled())
				throw SleepyException(L"User abort");
			if (progressdlg.WasSkipped())
				break;
			Sleep(std::min(remaining, 100));
		}

		// Re-query process information to learn about new threads that have since spawned
		ProcessInfo process_info = ProcessInfo::FindProcessById(pi.dwProcessId);
		output->thread_ids = getThreadsByAttachMode(process_info);
		output->attach_all_threads = getAttachToAllThreads();
	}

	output->sym_info = std::make_unique<SymbolInfo>();
	TryLoadSymbols(output.get());
	terminateOnFailure.Dismiss();
	return output;
}

std::unique_ptr<AttachInfo> ProfilerGUI::AttachToProcess(const std::wstring& processId)
{
	DWORD processId_dw;
	try
	{
		processId_dw = std::stoul(processId);
	}
	catch (const std::exception&)
	{
		throw SleepyException(L"Not valid process id: " + processId);
	}
	ProcessInfo process_info = ProcessInfo::FindProcessById(processId_dw);
	auto attach_info = std::make_unique<AttachInfo>();
	attach_info->process_id = process_info.getID();
	if (!cmdline_thread_ids.empty())
	{
		for (DWORD tid : cmdline_thread_ids)
		{
			auto thread = std::find_if(process_info.threads.begin(), process_info.threads.end(),
				[tid](const ThreadInfo& candidate) { return candidate.getID() == tid; });
			if (thread == process_info.threads.end())
				throw SleepyException(wxString::Format(L"Thread %lu does not belong to process %lu.", tid, processId_dw).wc_string());
			if (std::find(attach_info->thread_ids.begin(), attach_info->thread_ids.end(), tid) == attach_info->thread_ids.end())
				attach_info->thread_ids.push_back(tid);
		}
		attach_info->attach_all_threads = false;
	}
	else
	{
		attach_info->thread_ids = getThreadsByAttachMode(process_info);
		attach_info->attach_all_threads = getAttachToAllThreads();
	}
	attach_info->sym_info = std::make_unique<SymbolInfo>();

	TryLoadSymbols(attach_info.get());
	return attach_info;
}

void ProfilerGUI::TryLoadSymbols(AttachInfo* output)
{
	// Load up the debug info for it.
	// This can fail initially, because it turns out that you can't query information
	// about a process until that process has registered itself fully with CSRSS.
	// So we wait a little and try again. I'm not sure what the correct solution is,
	// I think possibly monitoring for debug events might be the way to go.
	int retry = 100;
	while (retry--)
	{
		Sleep(10);
		try
		{
			// loadSymbols is single use: it asserts it has not opened the process yet.
			// Retrying on the same object would add to the half built module list the
			// failed attempt left behind, against a process handle dbghelp knows nothing
			// about. Start from a fresh one every time.
			output->sym_info = std::make_unique<SymbolInfo>();
			output->sym_info->loadSymbols(output->process_id, false);
			break;
		}
		catch (...)
		{
			if (retry == 0)
				throw;
		}
	}
}

void ProfilerGUI::LoadProfileData(const std::wstring &filename)
{
	auto database = std::make_unique<Database>();
	database->loadFromPath(filename, config.Read("MainWinCollapseOS", 1) != 0, false);

	MainWin *frame = new MainWin(wxString::Format("%s - %s", APPNAME, filename), filename, database.get());
	database.release(); // MainWin owns the database after construction.
	frame->Show(TRUE);
	frame->Update();
	frame->Raise();
	frame->reset();
}

/// Returns the path to the profile archive, or an empty string
/// if the user quit the application.
std::wstring ProfilerGUI::ObtainProfileData()
{
	while (true)
	{
		std::unique_ptr<ThreadPicker> threadpicker(new ThreadPicker);
		int mode = threadpicker->ShowModal();
		wxLog::FlushActive();

		switch (mode)
		{
		case ThreadPicker::QUIT:
			return std::wstring();

		case ThreadPicker::OPEN:
			return threadpicker->open_filename;

		case ThreadPicker::ATTACH:
			{
			// The picker's timers sample the target through dbghelp, which must not
			// run beside the capture, so it goes before the capture starts.
			std::unique_ptr<AttachInfo> info = std::move(threadpicker->attach_info);
			threadpicker.reset();
			return LaunchProfiler(std::move(info));
			}

		case ThreadPicker::RUN:
			const std::wstring run_filename = threadpicker->run_filename;
			const std::wstring run_cwd = threadpicker->run_cwd;
			// The picker's "Profile for set time" applies to a launch as it does to an attach.
			const int run_limit = threadpicker->time_check->IsChecked() &&
										  threadpicker->time_ctrl->GetValidator()->TransferFromWindow()
									  ? threadpicker->time_value
									  : -1;
			threadpicker.reset();

			// Create the window before we create the process,
			// so we don't steal focus from it.
			captureWin->BeginSession();
			captureWin->Show();

			std::unique_ptr<AttachInfo> info;
			try
			{
				info = RunProcess(run_filename, run_cwd);
			}
			catch (SleepyException &e)
			{
				captureWin->Hide();
				wxLogError("%ls\n", e.wwhat());
				wxMessageBox(L"Error: " + e.wwhat(), L"Profiler Error", wxOK | wxCENTRE);
				continue;
			}

			info->limit_profile_time = run_limit;
			handle_ptr process_handle(OpenProcess(PROCESS_ALL_ACCESS, FALSE, info->process_id));
			wxScopeGuard sgTerm = wxMakeGuard(TerminateProcess, process_handle.get(), 0);
			wxUnusedVar(sgTerm);
			return LaunchProfiler(std::move(info));
		}
	}
}

bool ProfilerGUI::OnInit()
{
#ifndef _DEBUG
	if (getenv("SLEEPY_SILENT_CRASH"))
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#ifdef _MSC_VER
	else
		cbStartup();
#endif
#endif

	wxInitAllImageHandlers();
	try
	{
		EnableDebugPrivilege();

		sleepy_icon = wxICON(sleepy);

		// Make a default cache in their user directory.
		wxString symCache = wxStandardPaths::Get().GetUserLocalDataDir();

		prefs.symSearchPath.SetConfigValue(config.Read("SymbolSearchPath", ""));
		prefs.useSymServer.SetConfigValue(config.Read("UseSymbolServer", 1) != 0);
		prefs.symServer.SetConfigValue(config.Read("SymbolServer", "https://msdl.microsoft.com/download/symbols"));
		prefs.symCacheDir.SetConfigValue(config.Read("SymbolCache", symCache));
		prefs.useWinePref = config.Read("UseWine", (long)0) != 0;
		prefs.appearance = (Theme)config.ReadLong("Appearance", System);
		prefs.useWinePref = config.Read("UseWine", (long)0) != 0;
		prefs.saveMinidump.SetConfigValue(config.Read("SaveMinidump", -1));
		prefs.throttle.SetConfigValue(prefs.ValidateThrottle(config.Read("SpeedThrottle", 100)));

#if wxCHECK_VERSION(3, 3, 0)
		switch (prefs.appearance)
		{
		case Light:
			SetAppearance(Appearance::Light);
			break;
		case Dark:
			SetAppearance(Appearance::Dark);
			break;
		case System:
			SetAppearance(Appearance::System);
			break;
		}
#endif

		m_fileHistory.Load(config);

		captureWin = new CaptureWin();

		if (!wxApp::OnInit())
			return false;

		InitializeGuiPersistence();

		return true;
	}
	catch (SleepyException &e)
	{
		wxLogError("%ls\n", e.wwhat());
	}
	catch (std::exception &e)
	{
		wxLogError("%s\n", e.what());
	}
	return false;
}

bool ProfilerGUI::OnExceptionInMainLoop()
{
	throw;
}

bool ProfilerGUI::ProcessIdle()
{
	bool result = wxApp::ProcessIdle();
	HandleInit();
	return result;
}

void ProfilerGUI::HandleInit()
{
	if (initialized)
		return;

	initialized = true;

	SetExitOnFrameDelete(false);

	int status = 0;
	try
	{
		if (Run())
		{
			SetExitOnFrameDelete(true);
			return;
		}
	}
	catch (SleepyException &e)
	{
		wxLogError("%ls\n", e.wwhat());
		status = 1;
	}
	wxEventLoop::GetActive()->Exit(status);
}

namespace {

// dbghelp's own diagnostics (we set SYMOPT_DEBUG) reach us through g_symLog, which
// only the thread picker installs. Command line runs have no picker, so everything
// dbghelp reported about which modules loaded, and why they did not, was discarded.
// Just log it; where it ends up is the log target's business, and command line runs
// set that to stderr.
void cmdlineSymLogCallback(const wchar_t *text)
{
	wxLogMessage(L"%s", text);
}

// wxLogStderr also copies every message to wxMessageOutputDebug in GUI apps,
// which on Windows writes it to stderr a second time.
class CmdlineLog : public wxLogStderr
{
protected:
	void DoLogText(const wxString& msg) override
	{
		wxMessageOutputStderr::Output(msg);
	}
};

}

/// Returns true if a frame is still active.
bool ProfilerGUI::Run()
{
	if (!dbgHelpInit(prefs.UseWine()))
		return false;

	// Explicitly create and set the default logger, so other threads use it.
	// Otherwise, wxWidgets will create a default logger on request,
	// but only by the request of the main thread.
	// Log messages for other threads will be discarded.
	// note : logger was already created inside ProcessIdle that was called before Run, need to delete it
	const bool from_cmdline = !cmdline_run.empty() || !cmdline_attach.empty();
	if (from_cmdline)
		delete wxLog::SetActiveTarget(new CmdlineLog);
	else
		delete wxLog::SetActiveTarget(new wxLogGui);

	std::wstring filename;

	if (from_cmdline)
		g_symLog = cmdlineSymLogCallback;

	if (!cmdline_run.empty())
	{
		std::unique_ptr<AttachInfo> info(RunProcess(cmdline_run, L""));
		handle_ptr process_handle(OpenProcess(PROCESS_ALL_ACCESS, FALSE, info->process_id));
		wxScopeGuard sgTerm = wxMakeGuard(TerminateProcess, process_handle.get(), 0);
		wxUnusedVar(sgTerm);
		filename = LaunchProfiler(std::move(info));
	}
	else if (!cmdline_attach.empty())
	{
		// /d: give the target time to warm up before the capture starts.
		Sleep(static_cast<DWORD>(cmdline_delay) * 1000);
		std::unique_ptr<AttachInfo> info(AttachToProcess(cmdline_attach));
		filename = LaunchProfiler(std::move(info));
	}
	else if (!cmdline_load.empty())
		filename = cmdline_load;
	else
	{
		filename = ObtainProfileData();
		if (filename.empty())
			return false; // Profiling was aborted
	}

	if (!cmdline_save.empty())
	{
		wenforce(CopyFile(filename.c_str(), cmdline_save.c_str(), FALSE), "Saving profile data");
		return false;	// No GUI, just save and exit
	}

	LoadProfileData(filename);
	return true;
}

int ProfilerGUI::OnExit()
{
	config.Write("SymbolSearchPath", prefs.symSearchPath.GetConfigValue());
	config.Write("UseSymbolServer", prefs.useSymServer.GetConfigValue());
	config.Write("SymbolServer", prefs.symServer.GetConfigValue());
	config.Write("SymbolCache", prefs.symCacheDir.GetConfigValue());
	config.Write("UseWine", prefs.useWinePref);
	config.Write("Appearance", (long)prefs.appearance);
	config.Write("SaveMinidump", prefs.saveMinidump.GetConfigValue());
	config.Write("SpeedThrottle", prefs.throttle.GetConfigValue());

	m_fileHistory.Save(config);

	return wxApp::OnExit();
}

void ProfilerGUI::OnInitCmdLine(wxCmdLineParser& parser)
{
	//parser.DisableLongOptions();
	parser.SetDesc(g_cmdLineDesc);
	parser.SetSwitchChars("/-");
#ifdef SLEEPY_CONSOLE
	// Command line errors go to stderr, not a dialog.
	delete wxLog::SetActiveTarget(new CmdlineLog);
#endif
}

bool ProfilerGUI::OnCmdLineParsed(wxCmdLineParser& parser)
{
	wxString param;
	long long_param;

	// command line options that override saved setting, will not replace
	//   the data in the saved config.

	if (parser.Found("q"))
		wxLog::EnableLogging(false);

	if (parser.Found("r") && parser.Found("i"))
	{
		parser.Usage();
		return false;
	}
	if (parser.Found("r") && parser.Found("a"))
	{
		wxLogError("/r and /a cannot be used together.");
		return false;
	}
	if (parser.Found("thread") && !parser.Found("a"))
	{
		wxLogError("/thread needs /a to say which process the threads belong to.");
		return false;
	}

	if (parser.Found("i", &param))
		cmdline_load = param;
	if (parser.GetParamCount())
		cmdline_load = parser.GetParam(0);
	if (parser.Found("o", &param))
		cmdline_save = param;
	if (parser.Found("d", &cmdline_delay))
	{
		if (cmdline_delay < 0 || cmdline_delay > std::numeric_limits<int>::max() / 1000)
		{
			wxLogError("Delay must be between 0 and %d seconds.",
				std::numeric_limits<int>::max() / 1000);
			return false;
		}
	}
	else
		cmdline_delay = 0;
	if (parser.Found("t", &cmdline_timeout))
	{
		if (cmdline_timeout < 1)
		{
			wxLogError("Capture time must be at least 1 second.");
			return false;
		}
	}
	else
		cmdline_timeout = -1;
	if (parser.Found("r", &param))
		cmdline_run = param;
	if (parser.Found("a", &param))
		cmdline_attach = param;
	if (parser.Found("thread", &param))
	{
		auto tids_str = wxSplit(param,',');
		for (const auto& tid_str : tids_str)
		{
			long tid;
			if (!tid_str.ToLong(&tid) || tid <= 0)
			{
				// Profiling a different set of threads than asked for would mislead.
				wxLogError("Malformed thread ID in /thread option: \"%s\"", tid_str);
				return false;
			}
			cmdline_thread_ids.push_back(tid);
		}
	}
	if (parser.Found("minidump",&long_param))
		prefs.saveMinidump.Override(long_param);
	if (parser.Found("samplerate",&long_param))
		prefs.throttle.Override(prefs.ValidateThrottle(long_param));
	if (parser.Found("cpuonly"))
		prefs.cpuOnly = true;
	if (parser.Found("wine"))
		prefs.useWineSwitch = true;
	if (parser.Found("mingw"))
		prefs.useMingwSwitch = true;
	if (parser.Found("mt"))
		prefs.attachMode = ATTACH_MAIN_THREAD;
	if (parser.Found("mbt"))
		prefs.attachMode = ATTACH_MOST_BUSY_THREAD;
	if (parser.Found("symsearchpath", &param))
		prefs.symSearchPath.Override(param);
	if (parser.Found("symcachedir", &param))
		prefs.symCacheDir.Override(param);
	if (auto state = parser.FoundSwitch("usesymserver"))
		prefs.useSymServer.Override(state == wxCMD_SWITCH_ON);
	if (parser.Found("symserver", &param))
		prefs.symServer.Override(param);

	return true;
}

wxFileHistory *ProfilerGUI::getFileHistory()
{
	return &m_fileHistory;
}
