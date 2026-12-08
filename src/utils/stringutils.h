/*=====================================================================
stringutils.cpp
---------------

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

#include <windows.h>
#include <string>

// `Stream` is any wide output stream.
template<typename Stream>
void writeQuote(Stream& stream, const std::wstring& s, wchar_t escape = '\\')
{
	stream << '"';
	for (size_t i = 0; i < s.length(); i++)
	{
		wchar_t c = s[i];
		if (c == escape || c == '"')
			stream << escape;
		stream << c;
	}
	stream << '"';
}

std::string wideToUtf8(const std::wstring& wideString);
std::wstring utf8ToWide(const std::string& utf8tring);
