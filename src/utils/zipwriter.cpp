#include "zipwriter.h"

ZipWriter::~ZipWriter()
{
	if (writing)
		mz_zip_writer_end(&zip);
	if (file)
		fclose(file);
}

bool ZipWriter::open(const std::wstring& path)
{
	file = _wfopen(path.c_str(), L"wb");
	ok = file != nullptr && mz_zip_writer_init_cfile(&zip, file, 0);
	writing = ok;
	return ok;
}

bool ZipWriter::putNextEntry(const std::string& entryName)
{
	if (!finishEntry())
		return false;
	name = entryName;
	data.clear();
	inEntry = true;
	return ok;
}

bool ZipWriter::write(const void *buffer, size_t size)
{
	if (!ok || !inEntry)
		return false;
	data.append((const char *)buffer, size);
	return true;
}

bool ZipWriter::addFile(const std::string& entryName, FILE *stream)
{
	if (!finishEntry())
		return false;
	_fseeki64(stream, 0, SEEK_END);
	uint64_t size = _ftelli64(stream);
	_fseeki64(stream, 0, SEEK_SET);
	ok = mz_zip_writer_add_cfile(&zip, entryName.c_str(), stream, size, nullptr, nullptr, 0,
								 MZ_DEFAULT_LEVEL, nullptr, 0, nullptr, 0);
	return ok;
}

bool ZipWriter::finishEntry()
{
	if (!inEntry)
		return ok;
	inEntry = false;
	ok = ok && mz_zip_writer_add_mem(&zip, name.c_str(), data.data(), data.size(), MZ_DEFAULT_LEVEL);
	data.clear();
	return ok;
}

bool ZipWriter::close()
{
	if (!file)
		return false;
	finishEntry();
	ok = ok && mz_zip_writer_finalize_archive(&zip);
	if (writing)
		mz_zip_writer_end(&zip);
	writing = false;
	if (fclose(file) != 0)
		ok = false;
	file = nullptr;
	return ok;
}
