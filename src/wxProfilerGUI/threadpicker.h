/*=====================================================================
threadpicker.h
--------------
File created by ClassTemplate on Sun Mar 20 17:12:56 2005

Copyright (C) Nicholas Chapman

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

#include <memory>
#include <vector>
#include <wx/evtloop.h>
#include <wx/frame.h>

// DE: 20090325 Include for list to pick thread(s)

// What the picker hands over for an attach.
struct AttachInfo
{
	unsigned pid = 0;
	std::vector<unsigned> threads;
	bool follow = false; // also profile threads the target starts later
	int limit = -1;      // seconds; -1: until stopped
};

class LogView;
class ProcessList;
class wxCheckBox;
class wxListEvent;
class wxTextCtrl;
class ThreadList;

class wxModalFrame : public wxFrame
{
public:
	wxModalFrame() { m_evtLoop = NULL; m_retCode = -1; }
	wxModalFrame(wxWindow *parent, wxWindowID id, const wxString& title)
		: wxFrame(parent, id, title)
	{
		m_evtLoop = NULL; m_retCode = -1;
		modal = false;
	}

	int ShowModal()
	{
		modal = true;
		Show();

		m_evtLoop = new wxModalEventLoop(this);
		m_evtLoop->Run();
		delete m_evtLoop;
		m_evtLoop = NULL;

		Hide();
		return m_retCode;
	}

	void EndModal(int retCode)
	{
		modal = false;
		m_retCode = retCode;
		m_evtLoop->Exit();
	}

	bool IsModal() const { return modal; }

protected:
	wxModalEventLoop *m_evtLoop;
	int m_retCode;
	bool modal;
};

class ThreadPicker : public wxModalFrame
{
public:
	enum Mode { QUIT, OPEN, ATTACH, RUN };

	ThreadPicker();
	virtual ~ThreadPicker();

	bool TryAttachToProcess(bool allThreads);
	void AttachToProcess(bool allThreads);
	void UpdateSorting();

	void OnOpen(wxCommandEvent& event);
	void OnClose(wxCloseEvent& event);
	void OnQuit(wxCommandEvent& event);
	void OnRefresh(wxCommandEvent& event);
	void OnOptions(wxCommandEvent& event);
	void OnDownload(wxCommandEvent& event);
	void OnLaunchExe(wxCommandEvent& event);
	void OnDocumentation(wxCommandEvent& event);
	void OnSupport(wxCommandEvent& event);
	void OnAbout(wxCommandEvent& event);
	void OnAttachProfiler(wxCommandEvent& event);
	void OnAttachProfilerAll(wxCommandEvent& event);
	void OnDoubleClicked(wxListEvent& event);
	void OnTimeCheck(wxCommandEvent& event);

	AttachInfo attach_info;
	std::wstring run_filename, run_cwd, open_filename;
	LogView *log;
	wxCheckBox *time_check;
	wxTextCtrl *time_ctrl;
	int time_value;

private:
	ProcessList* processlist;

	// DE: 20090325 Include for list to pick thread(s)
	ThreadList *threadlist;
	wxMenu *m_recent;

	void OnMRUFile(wxCommandEvent& event);

	DECLARE_EVENT_TABLE()
};
