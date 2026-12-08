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
#include "stringutils.h"

std::string wideToUtf8(const std::wstring& wideString)
{
	int len = WideCharToMultiByte(CP_UTF8, 0, wideString.c_str(), wideString.size(), nullptr, 0,
								  nullptr, nullptr);
	std::string utf8String;
	utf8String.resize(len);
	WideCharToMultiByte(CP_UTF8, 0, wideString.c_str(), wideString.size(), utf8String.data(), len,
						nullptr, nullptr);
	return utf8String;
}

std::wstring utf8ToWide(const std::string& utf8String)
{
	int len = MultiByteToWideChar(CP_UTF8, 0, utf8String.c_str(), utf8String.size(), nullptr, 0);
	std::wstring wideString;
	wideString.resize(len);
	MultiByteToWideChar(CP_UTF8, 0, utf8String.c_str(), utf8String.size(), wideString.data(), len);
	return wideString;
}
