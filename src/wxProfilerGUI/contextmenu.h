#pragma once

#include "database.h"
#include <vector>

class wxListView;

/// Show a right-click menu for a given wxListCtrl.
/// sym is the focused row's symbol; selection holds the selected rows' symbol addresses.
void FunctionMenu(wxListView *list, Database *database, const Database::Symbol *sym,
				  const std::vector<Database::Address> &selection);
