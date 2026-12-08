/*=====================================================================
Database.cpp
------------

Copyright (C) Nicholas Chapman
Copyright (C) Richard Mitton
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
#include "database.h"

#include "../utils/stringutils.h"
#include <windows.h>
#include <memory>
#include <set>
#include <sstream>
#include <algorithm>
#include "miniz.h"
#include "appinfo.h"
#include "../utils/container.h"
#include "../utils/except.h"
#include "../utils/log.h"
#include "latesymbolinfo.h"


StringSet osModules(L"osmodules.txt",false);
StringSet osFunctions(L"osfunctions.txt",true);

bool IsOsFunction(const std::wstring& proc)
{
	return osFunctions.Contains(proc.c_str());
}

void AddOsFunction(const std::wstring& proc)
{
	osFunctions.Add(proc.c_str());
}

void RemoveOsFunction(const std::wstring& proc)
{
	osFunctions.Remove(proc.c_str());
}

bool IsOsModule(const std::wstring& mod)
{
	return osModules.Contains(mod.c_str());
}

void AddOsModule(const std::wstring& mod)
{
	osModules.Add(mod.c_str());
}

void RemoveOsModule(const std::wstring& mod)
{
	osModules.Remove(mod.c_str());
}

// The lines of a UTF-8 text entry; \n, \r and \r\n each end a line.
struct TextLines
{
	const std::string &text;
	size_t pos = 0;

	explicit TextLines(const std::string &text) : text(text) {}

	bool eof() const { return pos >= text.size(); }

	std::wstring readLine()
	{
		size_t end = pos;
		while (end < text.size() && text[end] != '\n' && text[end] != '\r')
			end++;
		std::wstring line = utf8ToWide(text.substr(pos, end - pos));
		pos = end;
		if (pos < text.size() && text[pos++] == '\r' && pos < text.size() && text[pos] == '\n')
			pos++;
		return line;
	}
};

// Reports a stage to the progress callback and ends it on destruction.
struct ProgressStage
{
	DatabaseProgress func;
	void *ctx;
	int total;

	ProgressStage(DatabaseProgress func, void *ctx, const wchar_t *message, int total)
		: func(func), ctx(ctx), total(total)
	{
		update(0, message);
	}

	~ProgressStage()
	{
		if (func)
			func(ctx, nullptr, -1, total);
	}

	void update(int done, const wchar_t *message = nullptr, int stageTotal = -1)
	{
		if (func && !func(ctx, message, done, stageTotal < 0 ? total : stageTotal))
			throw SleepyException("Cancelled by the user.");
	}
};

Database::Database()
	: has_minidump(false), duration(0), currentRoot(nullptr)
{
	late_sym_info = new LateSymbolInfo();
}

Database::~Database()
{
	clear();
	delete late_sym_info;
}

void Database::clear()
{
	symbols.clear();
	files.clear();
	filemap.clear();
	modules.clear();
	modulemap.clear();
	addrinfo.clear();
	threadNames.clear();
	callstacks.clear();
	stats.clear();
	filename.clear();
	duration = 0;
	currentRoot = nullptr;
	mainList.items.clear();
	mainList.totalcount = 0;
	has_minidump = false;
}

void Database::reload(bool collapseOSCalls, bool loadMinidump)
{
	loadFromPath(profilepath, collapseOSCalls, loadMinidump);
}

void Database::loadFromPath(const std::wstring& _profilepath, bool collapseOSCalls, bool loadMinidump)
{
	if (_profilepath != profilepath)
		late_sym_info->unloadMinidump();
	// Callers re-apply the thread list's selection; reload() keeps it.
	filterThreads.clear();
	profilepath = _profilepath;
	clear();

	std::unique_ptr<FILE, int (*)(FILE *)> input(_wfopen(profilepath.c_str(), L"rb"), fclose);
	enforce(input != nullptr, "Input stream error opening profile data.");

	struct ZipReader
	{
		mz_zip_archive zip = {};
		~ZipReader() { mz_zip_reader_end(&zip); }
	} reader;
	mz_zip_archive &zip = reader.zip;
	enforce(mz_zip_reader_init_cfile(&zip, input.get(), 0, 0), "ZIP error opening profile data.");

	// Get all the entries in the archive.
	std::map<std::string, mz_uint> entries;
	for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip); i++)
	{
		mz_zip_archive_file_stat stat;
		enforce(mz_zip_reader_file_stat(&zip, i, &stat), "ZIP error opening profile data.");
		entries.emplace(stat.m_filename, i);
	}

	// Check the version number required.
	bool versionFound = false;
	for (const auto& item : entries)
	{
		const std::string& name = item.first;

		if (name.size() >= 17 && name.compare(0, 8, "Version ") == 0 &&
			name.compare(name.size() - 9, 9, " required") == 0)
		{
			versionFound = true;
			std::string ver = name.substr(8, name.size() - (8 + 9));
			enforce(ver == FORMAT_VERSION,
					L"Cannot load capture file: " + utf8ToWide(name));
		}
	}
	enforce(versionFound, "Unrecognized capture file");

	// Process the entries in order.
	auto readRequiredEntry = [&](const char *name, const char* error) {
		auto entry = entries.find(name);
		enforce(entry != entries.end(), error);
		size_t size;
		std::unique_ptr<void, void (*)(void *)> data(
			mz_zip_reader_extract_to_heap(&zip, entry->second, &size, 0), mz_free);
		enforce(data != nullptr, error);
		return std::string((const char *)data.get(), size);
	};
	// The minidump goes first: loadSymbols looks names up in it.
	auto minidump = entries.find("minidump.dmp");
	if (minidump != entries.end())
	{
		has_minidump = true;
		if (loadMinidump)
		{
			wchar_t dir[MAX_PATH + 1], dumppath[MAX_PATH];
			FILE *out = nullptr;
			if (GetTempPathW(_countof(dir), dir) && GetTempFileNameW(dir, L"sl", 0, dumppath))
				out = _wfopen(dumppath, L"wb");
			bool extracted = out && mz_zip_reader_extract_to_cfile(&zip, minidump->second, out, 0);
			if (out)
				fclose(out);
			if (extracted)
				this->loadMinidump(dumppath);
			else if (out)
				DeleteFileW(dumppath);
		}
	}
	{
		std::string text = readRequiredEntry("Symbols.txt", ".sleepy file is missing symbol data");
		loadSymbols(text);
	}
	{
		std::string text = readRequiredEntry("Callstacks.txt", ".sleepy file is missing callstack data");
		loadCallstacks(text,collapseOSCalls);
	}
	{
		std::string text = readRequiredEntry("Threads.txt", ".sleepy file is missing thread data");
		loadThreads(text);
	}
	{
		std::string text = readRequiredEntry("Stats.txt", ".sleepy file is missing capture metadata");
		loadStats(text);
	}

	// Warn the user about extra entries.
	std::set<std::string> standard_entries { "Symbols.txt", "Callstacks.txt", "Threads.txt", "Stats.txt", "minidump.dmp" };
	for (const auto& item : entries)
	{
		auto& name = item.first;
		if ( standard_entries.find(name) != standard_entries.end() ) continue;
		else if (name.compare(0, 8, "Version ") == 0) continue;

		core_log(CORE_LOG_WARNING, L"Other fluff found in capture file (%ls)\n", utf8ToWide(name).c_str());
	}

	setRoot(NULL);
}

// Windows progress bar is limited to 0x10000 max.
static const __int64 kMaxProgress = 0x8000LL;

// read symbol table
void Database::loadSymbols(const std::string &text)
{
	TextLines str(text);

	ProgressStage stage(progress, progressCtx, L"Loading symbols...", kMaxProgress+1);

	std::unordered_map<std::wstring, const Symbol*> locsymbols;

	bool warnedDupAddress = false;
	while (!str.eof())
	{
		std::wstring line = str.readLine();
		if (line.empty())
			break;

		std::wistringstream stream(line);

		Address addr;
		stream >> std::hex >> addr >> std::dec;

		std::wstring sourcefilename, modulename, procname;

		bool inserted;
		AddrInfo &info = map_emplace(addrinfo, addr, &inserted);
		::readQuote(stream, modulename);
		::readQuote(stream, procname);
		::readQuote(stream, sourcefilename);
		stream >> info.sourceline;
		if (!inserted)
		{
			if (!warnedDupAddress)
				core_log(CORE_LOG_WARNING, L"Duplicate address in symbol list:\nAddress: %#llx\nSymbol: %ls", addr, procname.c_str());
			warnedDupAddress = true;
			continue;
		}
		enforce(stream.eof(), L"Trailing data in line: " + line);

		// Late symbol lookup
		late_sym_info->filterSymbol(addr, modulename, procname, sourcefilename, info.sourceline);

		// Convert filename and module strings to a numeric IDs
		FileID   fileid   = map_string(files  , filemap  , sourcefilename);
		ModuleID moduleid = map_string(modules, modulemap, modulename    );

		// Build a key string for grouping addresses belonging to the same symbol
		std::wostringstream locstream;
		locstream << modulename << '/' << sourcefilename << '/' << procname;
		std::wstring loc = locstream.str();

		// Create a new symbol entry, or lookup the existing one, based on the key
		const Symbol *&sym = map_emplace(locsymbols, loc, &inserted);
		if (inserted) // new symbol, judging by its location?
		{
			Symbol *newsym = new Symbol;
			newsym->id                 = symbols.size();
			newsym->address            = addr;
			newsym->procname           = procname;
			newsym->sourcefile         = fileid;
			newsym->module             = moduleid;
			newsym->isCollapseFunction = osFunctions.Contains(procname  .c_str());
			newsym->isCollapseModule = osModules.Contains(modulename.c_str());
			sym = symbols.emplace_back(newsym).get();
		}

		info.symbol = sym;

		if (!str.eof())
			stage.update(kMaxProgress * str.pos / text.size());
	}

	// The unordered_map destructor takes a very long time to run.
	stage.update(kMaxProgress, L"Tidying things up...");
}

static void addSamplesInfo(std::map<Database::ThreadID, double> &dst, std::map<Database::ThreadID, double> const &src)
{
	for (auto &s : src)
		dst[s.first] += s.second;
}

static void addSamplesInfo(std::map<Database::ThreadID, double> &dst, std::map<Database::ThreadID, double> const &src, std::vector<Database::ThreadID> const &filterThreads)
{
	if (filterThreads.empty())
		addSamplesInfo(dst, src);
	else
	{
		for (Database::ThreadID tid : filterThreads)
		{
			auto it = src.find(tid);
			if (it != src.end())
				dst[tid] += it->second;
		}
	}
}

static double getSampleCount(std::map<Database::ThreadID, double> const &samples, std::vector<Database::ThreadID> const &filterThreads)
{
	double count = 0;
	if (filterThreads.empty())
	{
		for (auto &sample : samples)
			count += sample.second;
	}
	else
	{
		for (auto tid : filterThreads)
		{
			auto it = samples.find(tid);
			if (it != samples.end())
				count += it->second;
		}
	}
	return count;
}

// read callstacks
void Database::loadCallstacks(const std::string &text,bool collapseKernelCalls)
{
	TextLines str(text);

	ProgressStage stage(progress, progressCtx, L"Loading callstacks...", kMaxProgress);

	while (!str.eof())
	{
		std::wstring lineAddr = str.readLine();
		std::wstring lineSamples = str.readLine();
		if (lineAddr.empty() || lineSamples.empty())
			break;

		std::wistringstream streamAddr(lineAddr);

		CallStack callstack;
		AddrInfo *topAddrInfo = NULL;

		int depth = 0;
		while (true)
		{
			Address addr;
			streamAddr >> std::hex >> addr >> std::dec;
			if (!streamAddr)
				break;
			enforce(addrinfo.count(addr) != 0, "Malformed capture: a call stack uses an address that has no symbol.");

			if (depth == 0)
			{
				// AA: 20210821: Reconstruct data that used to be in IPCounts.txt
				topAddrInfo = &addrinfo.at(addr);
			}

			if (collapseKernelCalls && addrinfo.at(addr).symbol->isCollapseFunction)
				callstack.addresses.clear();

			callstack.addresses.push_back(addr);
			++depth;
		}
		enforce(depth > 0, "Malformed capture: a call stack has no addresses.");

		std::wistringstream streamSamples(lineSamples);
		while (true)
		{
			ThreadID tid;
			double count;
			if (!(streamSamples >> tid))
				break;

			if (!(streamSamples >> count))
				break;

			callstack.samples.insert(std::make_pair(tid, count));
		}

		if (topAddrInfo)
		{
			addSamplesInfo(topAddrInfo->samples, callstack.samples);
		}

		if (collapseKernelCalls)
		{
			if (callstack.addresses.size() >= 2 && addrinfo.at(callstack.addresses[0]).symbol->isCollapseModule)
			{
				do
				{
					if (!addrinfo.at(callstack.addresses[1]).symbol->isCollapseModule)
						break;
					callstack.addresses.erase(callstack.addresses.begin());
				}
				while (callstack.addresses.size() >= 2);
			}
		}

		callstack.symbols.resize(callstack.addresses.size());
		for (size_t i=0; i<callstack.addresses.size(); i++)
			callstack.symbols[i] = addrinfo.at(callstack.addresses[i]).symbol;

		callstacks.emplace_back(std::move(callstack));

		if (!str.eof())
			stage.update(kMaxProgress * str.pos / text.size());
	}

	struct Pred
	{
		bool operator () (const CallStack &a, const CallStack &b)
		{
			if (a.addresses.size() != b.addresses.size())
				return a.addresses.size() < b.addresses.size();

			return a.addresses < b.addresses;
		}
	};

	// Sort and filter repeating callstacks
	{
		stage.update(0, L"Sorting...", 0);

		std::stable_sort(callstacks.begin(), callstacks.end(), Pred());

		stage.update(0, L"Filtering...");

		std::vector<CallStack> filtered;
		const auto total = callstacks.size();
		for (size_t i = 0; i < total; ++i)
		{
			if (i % 256 == 0)
				stage.update(kMaxProgress * i / total);

			auto& item = callstacks[i];
			if (!filtered.empty() && filtered.back().addresses == item.addresses)
				addSamplesInfo(filtered.back().samples, item.samples);
			else
				filtered.emplace_back(std::move(item));
		}

		std::swap(filtered, callstacks);
	}
}

void Database::loadThreads(const std::string &text)
{
	TextLines str(text);

	ProgressStage stage(progress, progressCtx, L"Loading threads...", kMaxProgress);

	while (!str.eof())
	{
		std::wstring lineTid = str.readLine();
		std::wstring lineName = str.readLine();
		if (lineTid.empty() || lineName.empty())
			break;

		std::wistringstream streamTid(lineTid);

		ThreadID tid;
		streamTid >> tid;

		threadNames[tid] = lineName;

		if (!str.eof())
			stage.update(kMaxProgress * str.pos / text.size());
	}
}

void Database::loadStats(const std::string &text)
{
	TextLines str(text);

	stats.clear();

	while(!str.eof())
	{
		std::wstring line = str.readLine();
		if (line.empty())
			break;

		// Everything after the first space.
		size_t space = line.find(L' ');
		std::wstring value = space == std::wstring::npos ? L"" : line.substr(space + 1);

		if (line.compare(0, 9, L"Filename:") == 0)
			filename = value;
		else if (line.compare(0, 9, L"Duration:") == 0)
		{
			wchar_t *end;
			double parsed = wcstod(value.c_str(), &end);
			if (end != value.c_str() && *end == L'\0')
				duration = parsed;
		}

		stats.push_back(line);
	}
}

void Database::setRoot(const Database::Symbol *root)
{
	currentRoot = root;
	scanMainList();
}

bool Database::includeCallstack(const CallStack &callstack) const
{
	if (currentRoot && std::find(callstack.symbols.begin(), callstack.symbols.end(), currentRoot) == callstack.symbols.end())
		return false;
	if (filterThreads.size())
	{
		double count = getFilteredSampleCount(callstack.samples);
		if (count == 0)
			return false;
	}
	return true;
}

void Database::scanMainList()
{
	std::vector<double> exclusive(symbols.size()), inclusive(symbols.size());

	ProgressStage stage(progress, progressCtx, L"Scanning profile database...", (int)callstacks.size());

	mainList.items.clear();
	mainList.items.reserve(symbols.size());
	mainList.totalcount = 0;

	Symbol::ID currentRootID = currentRoot ? currentRoot->id : -1;

	int done = 0;
	// One buffer, cleared after each stack, rather than a symbol-table-sized one per stack.
	std::vector<bool> seen(symbols.size());
	for (const auto& callstack : callstacks)
	{
		// Only use call stacks that include the current root
		if (!includeCallstack(callstack))
			continue;

		double iSampleCount = getFilteredSampleCount(callstack.samples);
		exclusive[callstack.symbols[0]->id] += iSampleCount;
		for (auto symbol : callstack.symbols)
		{
			Symbol::ID id = symbol->id;

			// we filter out duplicates, to avoid getting funny numbers when
			// using recursive functions.
			if (!seen[id])
			{
				inclusive[id] += iSampleCount;
				seen[id] = true;
			}
			if (id == currentRootID) break;       // Stop handling the call stack if we encounter the root
		}
		for (auto symbol : callstack.symbols)
			seen[symbol->id] = false;
		mainList.totalcount += iSampleCount;

		stage.update(done++);
	}

	for (Symbol::ID id = 0; id < symbols.size(); ++id)
	{
		Item item;
		item.symbol = symbols[id].get();
		item.address = item.symbol->address;
		item.exclusive = exclusive[id];
		item.inclusive = inclusive[id];
		mainList.items.push_back(item);
	}
}

std::vector<const Database::CallStack*> Database::getCallstacksContaining(const Database::Symbol *symbol) const
{
	std::vector<const CallStack *> ret;
	for (const auto& callstack : callstacks)
	{
		// Only use call stacks that include the current root
		if (!includeCallstack(callstack))
			continue;

		// Only include callstacks that have our symbol in.
		for (size_t n = 0; n < callstack.symbols.size(); n++)
		{
			if (callstack.symbols[n] == symbol)
			{
				ret.push_back(&callstack);
				break;
			}
		}
	}
	return ret;
}

std::vector<const Database::CallStack*> Database::getIncludedCallstacks() const
{
	std::vector<const CallStack*> included;
	for (const auto& callstack : callstacks)
		if (includeCallstack(callstack))
			included.push_back(&callstack);
	return included;
}

Database::List Database::getCallers(const Database::Symbol *symbol) const
{
	List list;
	std::map<Address, double> counts;
	for (const auto& callstack : callstacks)
	{
		// Only use call stacks that include the current root
		if (!includeCallstack(callstack))
			continue;

		// Only include callstacks that have our symbol in.
		for (size_t n = 0; n + 1 < callstack.symbols.size(); n++)
		{
			const Symbol *s = callstack.symbols[n];
			if (s == currentRoot) break;       // Stop handling the call stack if we encounter the root
			if (s == symbol)
			{
				Address caller = callstack.addresses[n + 1];

				double iSampleCount = getFilteredSampleCount(callstack.samples);
				counts[caller] += iSampleCount;
				list.totalcount += iSampleCount;
				break; // Stop walking the stack to avoid getting funny numbers for recursive functions
			}
		}
	}

	for (auto i = counts.begin(); i != counts.end(); ++i)
	{
		Item item;
		item.address = i->first;
		item.symbol = addrinfo.at(item.address).symbol;
		item.inclusive = i->second;
		item.exclusive = i->second;
		list.items.push_back(item);
	}

	return list;
}

Database::List Database::getCallees(const Database::Symbol *symbol) const
{
	List list;
	std::map<const Symbol *, double> counts;
	for (const auto& callstack : callstacks)
	{
		// Only use call stacks that include the current root
		if (!includeCallstack(callstack))
			continue;

		double callstackCost = getFilteredSampleCount(callstack.samples);

		// Only include callstacks that have our symbol in.
		for (size_t n = 1; n < callstack.symbols.size(); n++)
		{
			// Frames above the root are outside the profile, even when the root is the leaf.
			if (callstack.symbols[n - 1] == currentRoot)
				break;
			if (callstack.symbols[n] == symbol)
			{
				const Symbol *callee = callstack.symbols[n - 1];
				counts[callee] += callstackCost;
				list.totalcount += callstackCost;
				break; // Stop walking the stack to avoid getting funny numbers for recursive functions
			}
			if (callstack.symbols[n] == currentRoot)
				break; // Stop handling the call stack if we encounter the root
		}
	}

	for (auto i = counts.begin(); i != counts.end(); ++i)
	{
		Item item;
		item.symbol = i->first;
		item.address = item.symbol->address;
		item.inclusive = i->second;
		item.exclusive = i->second;
		list.items.push_back(item);
	}

	return list;
}

Database::SymbolSamples Database::getSymbolSamples(const Symbol *symbol) const
{
	SymbolSamples samples;
	samples.symbol = symbol;

	for (const auto& callstack : callstacks)
	{
		// Only use call stacks that include the current root
		if (!includeCallstack(callstack))
			continue;

		// Only include callstacks that have our symbol in.
		for (size_t n = 0; n < callstack.symbols.size(); n++)
		{
			if (callstack.symbols[n] == symbol)
			{
				if (n == 0)
					addSamplesInfo(samples.exclusive, callstack.samples, filterThreads);
				addSamplesInfo(samples.inclusive, callstack.samples, filterThreads);
				break; // Stop walking the stack to avoid getting funny numbers for recursive functions
			}
			if (callstack.symbols[n] == currentRoot)
				break; // Stop handling the call stack if we encounter the root
		}
	}

	samples.totalcount = getFilteredSampleCount(samples.inclusive);

	return samples;
}

void Database::loadMinidump(const std::wstring &dumppath)
{
	try
	{
		late_sym_info->loadMinidump(dumppath, true);
	}
	catch (SleepyException &e)
	{
		core_log(CORE_LOG_ERROR, L"%ls\n", e.wwhat().c_str());
		// The copy is only deleted with a session that opened; close what did, then delete it.
		late_sym_info->unloadMinidump();
		DeleteFileW(dumppath.c_str());
		// Continue loading database
	}
}

std::vector<double> Database::getLineCounts(FileID sourcefile)
{
	std::vector<double> linecounts;

	// From the leaves of the included call stacks, so the root and the thread filter
	// apply as they do to Exclusive in the lists.
	for (const auto& callstack : callstacks)
	{
		if (callstack.addresses.empty() || !includeCallstack(callstack))
			continue;
		const AddrInfo &leaf = addrinfo.at(callstack.addresses[0]);
		if (leaf.symbol->sourcefile != sourcefile)
			continue;
		unsigned sourceline = leaf.sourceline;
		if (linecounts.size() <= size_t(sourceline))
			linecounts.resize(size_t(sourceline)+1);
		linecounts[sourceline] += getFilteredSampleCount(callstack.samples);
	}

	return linecounts;
}

double Database::getFilteredSampleCount(std::map<ThreadID, double> const &samples) const
{
	return getSampleCount(samples, filterThreads);
}

void Database::setFilterThreads(std::vector<ThreadID> const &threads)
{
	filterThreads = threads;
	std::sort(filterThreads.begin(), filterThreads.end());
	scanMainList();
}

