#include "export.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <type_traits>
#include <vector>
#include "appinfo.h"
#include "version.h"
#include "../utils/container.h"
#include "../utils/except.h"
#include "../utils/stringutils.h"

// UTF-8 text output. Text mode turns \n into \r\n (CSV, JSON); binary mode leaves it.
class Utf8Out
{
public:
	Utf8Out(const std::wstring& path, bool binary)
		: file(std::filesystem::path(path), binary ? (std::ios::out | std::ios::binary) : std::ios::out)
	{
		if (!file)
			throw SleepyException(L"Could not export profile data.");
	}

	void Flush()
	{
		file.flush();
		if (!file)
			throw SleepyException(L"Could not export profile data.");
	}

	Utf8Out& operator<<(const char *s) { file << s; return *this; }
	Utf8Out& operator<<(const std::string& s) { file << s; return *this; }
	Utf8Out& operator<<(char c) { file << c; return *this; }
	Utf8Out& operator<<(const std::wstring& s) { file << wideToUtf8(s); return *this; }
	Utf8Out& operator<<(const wchar_t *s) { return *this << std::wstring(s); }

	Utf8Out& operator<<(wchar_t c)
	{
		// Keep a high surrogate until its pair arrives.
		if (c >= 0xD800 && c < 0xDC00)
		{
			pending = c;
			return *this;
		}
		std::wstring s;
		if (pending)
			s += pending;
		pending = 0;
		s += c;
		return *this << s;
	}

	template<typename T>
	typename std::enable_if<std::is_integral<T>::value, Utf8Out&>::type operator<<(T i)
	{
		file << i;
		return *this;
	}

	Utf8Out& operator<<(double d)
	{
		char buf[64];
		snprintf(buf, sizeof(buf), "%g", d);
		file << buf;
		return *this;
	}

	void Write64(unsigned long long i) { file << i; }

private:
	std::ofstream file;
	wchar_t pending = 0;
};

void exportCsv(Database& database, const std::wstring& path)
{
	Utf8Out txt(path, false);
	txt << L"Name,";
	txt << L"Exclusive secs,";
	txt << L"Inclusive secs,";
	txt << L"% Exclusive,";
	txt << L"% Inclusive,";
	txt << L"Module,";
	txt << L"Source File,";
	txt << L"Source Line\n";
	double totalCount = database.getMainList().totalcount;
	for (const Database::Item &item : database.getMainList().items)
	{
		writeQuote(txt, item.symbol->procname, '"'); txt << ",";
		txt << item.exclusive << ",";
		txt << item.inclusive << ",";
		txt << (totalCount > 0 ? item.exclusive * 100.0 / totalCount : 0.0) << ",";
		txt << (totalCount > 0 ? item.inclusive * 100.0 / totalCount : 0.0) << ",";
		writeQuote(txt, database.getModuleName(item.symbol->module), '"'); txt << ",";
		writeQuote(txt, database.getFileName(item.symbol->sourcefile), '"'); txt << ",";
		txt << database.getAddrInfo(item.symbol->address)->sourceline << "\n";
	}
	txt.Flush();
}

void exportCallgrind(Database& database, const std::wstring& path, bool collapseOSCalls,
                     const std::unordered_set<Database::Address>& filtered,
                     DatabaseProgress progress, void *progressCtx)
{
	Utf8Out txt(path, true);

	// Prepare a set of symbols that are skipped (either due to filtering or collapsing)
	std::unordered_set<const Database::Symbol*> skippedSymbols;
	const bool skipCollapse = collapseOSCalls, skipFilter = !filtered.empty();
	if (skipCollapse || skipFilter)
		for (Database::Symbol::ID n=0;n<database.getSymbolCount();n++)
		{
			const Database::Symbol *symbol = database.getSymbol(n);
			bool isSkipped = (skipCollapse && (symbol->isCollapseFunction || symbol->isCollapseModule))
			              || (skipFilter   && set_get(filtered, symbol->address));
			if (isSkipped) skippedSymbols.insert(symbol);
		}
	const bool skipAny = !skippedSymbols.empty();
	const Database::Symbol* currentRoot = database.getRoot();

	txt << "# callgrind format\n";
	txt << "event: t : Microseconds Spent Total\n";
	txt << "event: ps : Microseconds Spent Per Second\n";
	txt << "events: t ps\n";

	double statsDuration = 1.f;
	for (const auto & stat : database.stats)
	{
		if (stat.find(L"Filename: ") == 0) txt << "cmd: "  << (stat.c_str() + 8+2) << "\n";
		if (stat.find(L"Date: "    ) == 0) txt << "desc: " << (stat.c_str() + 4+2) << "\n";
		if (stat.find(L"Duration: ") == 0) std::wistringstream(stat.c_str() + 8+2) >> statsDuration;
	}

	// The included stacks of each symbol, in one pass: asking for them symbol by symbol
	// rescanned every stack each time and took a minute on large captures (R64).
	std::vector<std::vector<const Database::CallStack*>> stacksBySymbol(database.getSymbolCount());
	{
		std::vector<bool> seen(database.getSymbolCount());
		for (const Database::CallStack* callstack : database.getIncludedCallstacks())
		{
			for (const Database::Symbol* s : callstack->symbols)
				if (!seen[s->id])
				{
					seen[s->id] = true;
					stacksBySymbol[s->id].push_back(callstack);
				}
			for (const Database::Symbol* s : callstack->symbols)
				seen[s->id] = false;
		}
	}

	typedef std::pair<unsigned, const Database::Symbol*> LineChildPair;
	std::map<std::wstring, size_t> mapOb, mapFl, mapFn;
	std::map<unsigned, double> selfCostLines;
	std::map<LineChildPair, double> childCost_SampleCounts;
	std::map<LineChildPair, unsigned> childCost_CallCounts;
	const int symbolTotal = std::max(1, static_cast<int>(database.getSymbolCount()));
	for (Database::Symbol::ID n=0;n<database.getSymbolCount();n++)
	{
		if (progress && !progress(progressCtx, L"Writing callgrind file...", static_cast<int>(n), symbolTotal))
			throw SleepyException("Cancelled by the user.");
		const Database::Symbol *symbol = database.getSymbol(n);
		const bool symbolSkipped = (skipAny && set_get(skippedSymbols, symbol));

		selfCostLines.clear();
		childCost_SampleCounts.clear();
		childCost_CallCounts.clear();
		for (const Database::CallStack* callstack : stacksBySymbol[n])
		{
			for (size_t i=0, callstackCount=callstack->addresses.size(), callstackTop=callstackCount-1; i<callstackCount; i++)
			{
				const Database::AddrInfo* addrinfo = database.getAddrInfo(callstack->addresses[i]);
				if (addrinfo->symbol == currentRoot) callstackCount = i + 1; // Stop handling the callstack after the root
				if (addrinfo->symbol != symbol) continue; // We are only interested in the current symbol
				if (symbolSkipped)
				{
					// Continue on this call if on the top of the callstack or if the caller is skipped as well
					if (i == callstackTop) continue;
					if (set_get(skippedSymbols, database.getAddrInfo(callstack->addresses[i + 1])->symbol)) continue;
				}
				const Database::AddrInfo* callee = (i ? database.getAddrInfo(callstack->addresses[i - 1]) : NULL);
				if (!callee || (symbolSkipped && set_get(skippedSymbols, callee->symbol)))
				{
					// If at the bottom of stack or both caller and callee are getting skipped, output as self cost
					selfCostLines[addrinfo->sourceline] += database.getFilteredSampleCount(callstack->samples);
				}
				else if (i < callstackTop || callee->symbol != symbol) // Ignore root recursion
				{
					const LineChildPair key(addrinfo->sourceline, callee->symbol);
					childCost_SampleCounts[key] += database.getFilteredSampleCount(callstack->samples);
					childCost_CallCounts[key]++;
				}
			}
		}

		// Don't write this symbol if there is no sample or childcall associated with it (filtered)
		if (selfCostLines.empty() && childCost_SampleCounts.empty()) continue;

		struct CallgrindHelper // Inline helper functions for writing callgrind output files
		{
			static inline std::wstring ConvertFilename(std::wstring str)
			{
				// Convert \ path separators to / for QCachegrind
				std::replace(str.begin(), str.end(), '\\', '/');
				return str;
			}
			static inline void WriteName(Utf8Out& txt, std::map<std::wstring, size_t>& map, const char* key, const std::wstring& str, bool isFilename = false)
			{
				// If string was already seen before, just output the index, otherwise add a new entry to the ID mapping table
				auto it = map.find(str);
				if(it == map.end())
				{
					txt << key << "=(";
					txt.Write64(map[str] = 1 + map.size());
					txt << ") " << (isFilename ? ConvertFilename(str) : str) << "\n";
				}
				else
				{
					txt << key << "=(";
					txt.Write64(it->second);
					txt << ")" << "\n";
				}
			}
			static inline void WriteEvents(Utf8Out& txt, unsigned sourceline, double count, double statsDuration)
			{
				txt << sourceline << " "; // Source code line number
				txt.Write64(count*1000000.0+0.499999999); // Microseconds Spent Total
				txt << " ";
				txt.Write64(statsDuration > 0 ? count*1000000.0/statsDuration+0.499999999 : 0); // Microseconds Spent Per Second
				txt << "\n";
			}
		};

		txt << "\n";
		CallgrindHelper::WriteName(txt, mapOb, "ob", database.getModuleName(symbol->module));
		CallgrindHelper::WriteName(txt, mapFl, "fl", database.getFileName(symbol->sourcefile), true);
		CallgrindHelper::WriteName(txt, mapFn, "fn", symbol->procname);

		for (const auto &pair : selfCostLines)
			CallgrindHelper::WriteEvents(txt, pair.first, pair.second, statsDuration);

		for (const auto &childcall_samplecount : childCost_SampleCounts)
		{
			const LineChildPair& key = childcall_samplecount.first;
			CallgrindHelper::WriteName(txt, mapOb, "cob", database.getModuleName(key.second->module));
			CallgrindHelper::WriteName(txt, mapFl, "cfl", database.getFileName(key.second->sourcefile), true);
			CallgrindHelper::WriteName(txt, mapFn, "cfn", key.second->procname);
			txt << "calls=" << childCost_CallCounts[key] << " " << database.getAddrInfo(key.second->address)->sourceline << "\n";
			CallgrindHelper::WriteEvents(txt, key.first, childcall_samplecount.second, statsDuration);
		}
	}
	txt.Flush();
}

static inline std::string pad(int indent)
{
	return std::string(indent * 4, ' ');
}

static void writeJsonString(Utf8Out& stream, const std::wstring& value)
{
	stream << '"';
	for (wchar_t c : value)
	{
		if (c == L'\\' || c == L'"')
			stream << L'\\' << c;
		else if (c < 0x20)
		{
			char buf[8];
			snprintf(buf, sizeof(buf), "\\u%04X", static_cast<unsigned>(c));
			stream << buf;
		}
		else
			stream << c;
	}
	stream << '"';
}

void exportSpeedscope(Database& database, const std::wstring& path)
{
	Utf8Out txt(path, false);
	int indent = 0;
	txt << "{\n";
	indent++;
	txt << pad(indent)
		<< "\"$schema\": \"https://www.speedscope.app/file-format-schema.json\",\n";
	txt << pad(indent) << "\"name\": ";
	writeJsonString(txt, database.filename);
	txt << ",\n";
	txt << pad(indent) << "\"exporter\": \"" << APPNAME << "@" << VERSION << "\",\n";
	txt << pad(indent) << "\"shared\": {\n";
	indent++;
	txt << pad(indent) << "\"frames\": [\n";
	indent++;
	auto& list = database.getMainList();
	bool firstItem = true;
	for (const Database::Item& item : list.items)
	{
		if (firstItem)
			firstItem = false;
		else
			txt << ",\n";
		auto *addrInfo = database.getAddrInfo(item.symbol->address);
		txt << pad(indent) << "{\n";
		indent++;
		txt << pad(indent) << "\"name\": ";
		writeJsonString(txt, item.symbol->procname);
		txt << ",\n";
		txt << pad(indent) << "\"file\": ";
		writeJsonString(txt, database.getFileName(item.symbol->sourcefile));
		txt << ",\n";
		txt << pad(indent) << "\"line\": " << addrInfo->sourceline << "\n";
		indent--;
		txt << pad(indent) << "}"; // end of frame
	}
	txt << "\n";
	indent--;
	txt << pad(indent) << "]\n"; // end of frames
	indent--;
	txt << pad(indent) << "},\n"; // end of shared
	txt << pad(indent) << "\"profiles\": [\n";
	indent++;
	txt << pad(indent) << "{\n";
	indent++;
	txt << pad(indent) << "\"type\": \"sampled\",\n";
	txt << pad(indent) << "\"name\": ";
	writeJsonString(txt, database.filename);
	txt << ",\n";
	txt << pad(indent) << "\"unit\": \"seconds\",\n";
	txt << pad(indent) << "\"startValue\": 0,\n";
	txt << pad(indent) << "\"endValue\": " << database.duration << ",\n";
	txt << pad(indent) << "\"samples\": [\n";
	indent++;
	bool firstCstk = true;
	auto includedCallstacks = database.getIncludedCallstacks();
	for (const auto *callstack : includedCallstacks)
	{
		if (firstCstk)
			firstCstk = false;
		else
			txt << ",\n";
		txt << pad(indent) << "[\n";
		indent++;
		// With a root set, the stack ends at the root, as it does in the views.
		size_t top = callstack->symbols.size();
		if (const Database::Symbol *root = database.getRoot())
			for (size_t i = 0; i < callstack->symbols.size(); ++i)
				if (callstack->symbols[i] == root)
				{
					top = i + 1;
					break;
				}
		bool firstSym = true;
		// Speedscope orders a sample from the root to the leaf, whereas
		// callstack.symbols starts at the leaf.
		for (size_t i = top; i-- > 0;)
		{
			if (firstSym)
				firstSym = false;
			else
				txt << ",\n";
			txt << pad(indent) << callstack->symbols[i]->id;
		}
		txt << "\n";
		indent--;
		txt << pad(indent) << "]"; // end of sample
	}
	txt << "\n";
	indent--;
	txt << pad(indent) << "],\n"; // end of samples
	txt << pad(indent) << "\"weights\": [\n";
	indent++;
	firstCstk = true;
	for (const auto *callstack : includedCallstacks)
	{
		if (firstCstk)
			firstCstk = false;
		else
			txt << ",\n";
		txt << pad(indent) << database.getFilteredSampleCount(callstack->samples);
	}
	txt << "\n";
	indent--;
	txt << pad(indent) << "]\n"; // end of weights
	indent--;
	txt << pad(indent) << "}\n"; // end of profile
	indent--;
	txt << pad(indent) << "]\n"; // end of profiles
	indent--;
	txt << pad(indent) << "}\n"; // end of file
	txt.Flush();
}

void exportFlamegraph(Database& database, const std::wstring& path)
{
	Utf8Out txt(path, true); // flamegraph.pl strips only \n, so no CRLF.
	std::map<std::wstring, double> foldedStacks;

	// Folded stack format:
	// root;mid;leaf count
	// The stack is bottom-to-top, semicolon-separated, with an integer
	// weight.  A sample count is a duration in seconds, written here in
	// milliseconds, since the Firefox Profiler creates a sample per unit.
	for (const auto *callstack : database.getIncludedCallstacks())
	{
		double count = database.getFilteredSampleCount(callstack->samples);
		if (count <= 0.0 || callstack->symbols.empty())
			continue;

		// With a root set, the stack ends at the root, as it does in the views.
		size_t top = callstack->symbols.size();
		if (const Database::Symbol *root = database.getRoot())
			for (size_t i = 0; i < callstack->symbols.size(); ++i)
				if (callstack->symbols[i] == root)
				{
					top = i + 1;
					break;
				}

		std::wstring folded;
		for (size_t i = top; i-- > 0;)
		{
			if (!folded.empty())
				folded += L';';

			std::wstring name = callstack->symbols[i]->procname;
			for (auto& c : name)
			{
				if (c == L';')
					c = L':';
				else if (c == L'\n' || c == L'\r')
					c = L' ';
			}
			folded += name;

			if (i == 0)
				break;
		}

		foldedStacks[folded] += count;
	}

	// Round the running total rather than each stack, so the exported total matches the
	// views: /cpuonly weights are fractions of a sample, and rounding each stack on its
	// own lost every one under half a millisecond.
	double exactTotal = 0;
	long long exportedTotal = 0;
	for (const auto& entry : foldedStacks)
	{
		exactTotal += entry.second * 1000.0;
		long long exportedCount = std::llround(exactTotal) - exportedTotal;
		if (exportedCount <= 0)
			continue;
		exportedTotal += exportedCount;

		txt << entry.first << " " << exportedCount << "\n";
	}

	txt.Flush();
}
