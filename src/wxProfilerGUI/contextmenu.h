#pragma once

#include <vector>

class wxListView;

/// Show a right-click menu for a given wxListCtrl.
/// address is any address of the focused row's function; selection holds the selected
/// rows' function addresses.
void FunctionMenu(wxListView *list, unsigned long long address,
				  const std::vector<unsigned long long> &selection);
