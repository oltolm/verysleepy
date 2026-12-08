#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include "miniz.h"

// Writes a zip archive with deflated entries. Each entry is buffered until the next one starts.
class ZipWriter
{
public:
	ZipWriter() = default;
	~ZipWriter();
	ZipWriter(const ZipWriter&) = delete;
	ZipWriter& operator=(const ZipWriter&) = delete;

	bool open(const std::wstring& path);
	bool putNextEntry(const std::string& name);
	bool write(const void *data, size_t size);
	// Adds the rest of a file as an entry, without buffering it.
	bool addFile(const std::string& name, FILE *stream);
	// Writes the central directory and closes the file.
	bool close();

private:
	bool finishEntry();

	mz_zip_archive zip = {};
	FILE *file = nullptr;
	bool ok = true;
	bool inEntry = false;
	bool writing = false;
	std::string name;
	std::string data;
};
