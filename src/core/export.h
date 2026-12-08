#pragma once

#include <string>
#include <unordered_set>
#include "database.h"

// Each export writes UTF-8 to `path` and throws SleepyException if the file can't be written.
// The exports honour the database's root and thread filter.

void exportCsv(Database& database, const std::wstring& path);

// `collapseOSCalls` and `filtered` (addresses of hidden functions) are the view's settings.
// `progress` may be null; it is called with done = symbols handled so far.
void exportCallgrind(Database& database, const std::wstring& path, bool collapseOSCalls,
                     const std::unordered_set<Database::Address>& filtered,
                     DatabaseProgress progress, void *progressCtx);

void exportSpeedscope(Database& database, const std::wstring& path);

void exportFlamegraph(Database& database, const std::wstring& path);
