// A dbghelp DLL's answers for committed test modules (tests/dbghelp), compared with the
// expected files beside them. Every address of the modules' code, through the functions
// dbghelpdr.dll implements itself: names, lines and inline frames, wide and narrow, then
// unloading and reloading elsewhere, and UnDecorateSymbolName. Then that lookups leave no memory
// behind: mgwhelp keeps a module's DWARF for the process's life, so repeated passes over the
// same code must not grow it.
//
// dbghelptest DLL MODULES-DIR [--update]
//   --update writes the expected files instead of comparing.
#include <windows.h>
#include <dbghelp.h>
#include <psapi.h>
#include <shellapi.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#undef SymUnloadModule

#define DEFER(fn) __attribute__((cleanup(fn)))

#define CHECK(cond) \
	do { \
		if (!(cond)) { \
			fprintf(stderr, "%s:%d: check failed: %s (GetLastError %lu)\n", __FILE__, __LINE__, #cond, GetLastError()); \
			exit(1); \
		} \
	} while (0)

static struct {
	BOOL (WINAPI *SymInitialize)(HANDLE, PCSTR, BOOL);
	BOOL (WINAPI *SymInitializeW)(HANDLE, PCWSTR, BOOL);
	BOOL (WINAPI *SymCleanup)(HANDLE);
	DWORD (WINAPI *SymSetOptions)(DWORD);
	DWORD64 (WINAPI *SymLoadModuleEx)(HANDLE, HANDLE, PCSTR, PCSTR, DWORD64, DWORD, PMODLOAD_DATA, DWORD);
	DWORD64 (WINAPI *SymLoadModuleExW)(HANDLE, HANDLE, PCWSTR, PCWSTR, DWORD64, DWORD, PMODLOAD_DATA, DWORD);
	BOOL (WINAPI *SymUnloadModule)(HANDLE, DWORD);
	BOOL (WINAPI *SymUnloadModule64)(HANDLE, DWORD64);
	BOOL (WINAPI *SymFromAddr)(HANDLE, DWORD64, PDWORD64, PSYMBOL_INFO);
	BOOL (WINAPI *SymFromAddrW)(HANDLE, DWORD64, PDWORD64, PSYMBOL_INFOW);
	BOOL (WINAPI *SymGetLineFromAddr64)(HANDLE, DWORD64, PDWORD, PIMAGEHLP_LINE64);
	BOOL (WINAPI *SymGetLineFromAddrW64)(HANDLE, DWORD64, PDWORD, PIMAGEHLP_LINEW64);
	DWORD (WINAPI *UnDecorateSymbolName)(PCSTR, PSTR, DWORD, DWORD);
	DWORD (WINAPI *UnDecorateSymbolNameW)(PCWSTR, PWSTR, DWORD, DWORD);
	DWORD (WINAPI *SymAddrIncludeInlineTrace)(HANDLE, DWORD64);
	BOOL (WINAPI *SymQueryInlineTrace)(HANDLE, DWORD64, DWORD, DWORD64, DWORD64, LPDWORD, LPDWORD);
	BOOL (WINAPI *SymFromInlineContext)(HANDLE, DWORD64, ULONG, PDWORD64, PSYMBOL_INFO);
	BOOL (WINAPI *SymFromInlineContextW)(HANDLE, DWORD64, ULONG, PDWORD64, PSYMBOL_INFOW);
	BOOL (WINAPI *SymGetLineFromInlineContext)(HANDLE, DWORD64, ULONG, DWORD64, PDWORD, PIMAGEHLP_LINE64);
	BOOL (WINAPI *SymGetLineFromInlineContextW)(HANDLE, DWORD64, ULONG, DWORD64, PDWORD, PIMAGEHLP_LINEW64);
} d;

#define IMPORT(m, name) CHECK((d.name = (typeof(d.name))(void (*)(void))GetProcAddress(m, #name)) != NULL)

// Not processes: dbghelp keeps symbols per handle, and these name no process to read.
static HANDLE const wide = (HANDLE)(UINT_PTR)0x5157;
static HANDLE const narrow = (HANDLE)(UINT_PTR)0x5141;

static const char *modules[] = { "dw64", "dw64-dwarf4", "dw64-nodwarf", "dw64-stripped", "dw32", "dw32-nodwarf" };

#define NAME_MAX_LEN 512

typedef struct {
	SYMBOL_INFOW info;
	WCHAR rest[NAME_MAX_LEN];
} SymW;

typedef struct {
	SYMBOL_INFO info;
	char rest[NAME_MAX_LEN];
} SymA;

static void close_file(FILE **f) { if (*f) fclose(*f); }
static void free_argv(wchar_t ***argv) { if (*argv) LocalFree(*argv); }

static void utf8(const wchar_t *w, char *out, int size)
{
	if (WideCharToMultiByte(CP_UTF8, 0, w, -1, out, size, NULL, NULL) == 0)
		snprintf(out, size, "<conversion failed>");
}

static void acp(const wchar_t *w, char *out, int size)
{
	if (WideCharToMultiByte(CP_ACP, 0, w, -1, out, size, NULL, NULL) == 0)
		snprintf(out, size, "<conversion failed>");
}

// Appends to a record; the record is cut short rather than overflowed.
static void put(char *rec, size_t size, const char *fmt, ...)
{
	size_t used = strlen(rec);
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(rec + used, size - used, fmt, ap);
	va_end(ap);
}

// One symbol answer: name, start (as an offset in the module) and tag, or the error. The
// displacement is printed only when it doesn't lead from the address to the start, so that a
// run of addresses in one function has one line.
static void put_symw(char *rec, size_t size, BOOL ok, const SymW *s, DWORD64 disp, DWORD64 addr, DWORD64 base)
{
	if (!ok) {
		put(rec, size, " sym-(%lu)", GetLastError());
		return;
	}
	char name[NAME_MAX_LEN * 3];
	utf8(s->info.Name, name, sizeof name);
	put(rec, size, " %s@%llx tag%lu", name, s->info.Address - base, s->info.Tag);
	if (s->info.ModBase != base)
		put(rec, size, " modbase:%llx", s->info.ModBase);
	if (s->info.Address != addr - disp)
		put(rec, size, " disp:%llx", disp);
	if (s->info.NameLen != wcslen(s->info.Name))
		put(rec, size, " namelen:%lu", s->info.NameLen);
}

static void put_linew(char *rec, size_t size, BOOL ok, const IMAGEHLP_LINEW64 *l, DWORD disp, DWORD64 addr,
	DWORD64 base)
{
	if (!ok) {
		put(rec, size, " line-(%lu)", GetLastError());
		return;
	}
	char file[MAX_PATH * 3];
	utf8(l->FileName, file, sizeof file);
	put(rec, size, " %s:%lu@%llx", file, l->LineNumber, l->Address - base);
	if (l->Address != addr - disp)
		put(rec, size, " disp:%lx", disp);
}

// The narrow answers on the other handle must be the wide ones converted.
static void compare_a(char *rec, size_t size, const char *what, BOOL okw, const SymW *sw, DWORD64 dw, BOOL oka,
	const SymA *sa, DWORD64 da)
{
	if (okw != oka) {
		put(rec, size, " %s-A-ok:%d", what, oka);
		return;
	}
	if (!okw)
		return;
	char name[NAME_MAX_LEN * 3];
	acp(sw->info.Name, name, sizeof name);
	if (strcmp(name, sa->info.Name) != 0 || dw != da || sw->info.Address != sa->info.Address ||
		sw->info.Tag != sa->info.Tag || sw->info.ModBase != sa->info.ModBase || sa->info.NameLen != strlen(sa->info.Name))
		put(rec, size, " %s-A:%s+%llx", what, sa->info.Name, da);
}

static void compare_line_a(char *rec, size_t size, const char *what, BOOL okw, const IMAGEHLP_LINEW64 *lw, DWORD dw,
	BOOL oka, const IMAGEHLP_LINE64 *la, DWORD da)
{
	if (okw != oka) {
		put(rec, size, " %s-A-ok:%d", what, oka);
		return;
	}
	if (!okw)
		return;
	char file[MAX_PATH * 3];
	acp(lw->FileName, file, sizeof file);
	if (strcmp(file, la->FileName) != 0 || lw->LineNumber != la->LineNumber || dw != da || lw->Address != la->Address)
		put(rec, size, " %s-A:%s:%lu+%lx", what, la->FileName, la->LineNumber, da);
}

// Everything the DLL says about one address, on one line.
static void describe(char *rec, size_t size, DWORD64 addr, DWORD64 base)
{
	rec[0] = 0;
	SymW sw = { .info = { .SizeOfStruct = sizeof(SYMBOL_INFOW), .MaxNameLen = NAME_MAX_LEN } };
	SymA sa = { .info = { .SizeOfStruct = sizeof(SYMBOL_INFO), .MaxNameLen = NAME_MAX_LEN } };
	DWORD64 dw = 0, da = 0;
	BOOL okw = d.SymFromAddrW(wide, addr, &dw, &sw.info);
	put_symw(rec, size, okw, &sw, dw, addr, base);
	BOOL oka = d.SymFromAddr(narrow, addr, &da, &sa.info);
	compare_a(rec, size, "sym", okw, &sw, dw, oka, &sa, da);

	IMAGEHLP_LINEW64 lw = { .SizeOfStruct = sizeof lw };
	IMAGEHLP_LINE64 la = { .SizeOfStruct = sizeof la };
	DWORD ldw = 0, lda = 0;
	BOOL lokw = d.SymGetLineFromAddrW64(wide, addr, &ldw, &lw);
	put_linew(rec, size, lokw, &lw, ldw, addr, base);
	BOOL loka = d.SymGetLineFromAddr64(narrow, addr, &lda, &la);
	compare_line_a(rec, size, "line", lokw, &lw, ldw, loka, &la, lda);

	DWORD inlines = d.SymAddrIncludeInlineTrace(wide, addr);
	if (d.SymAddrIncludeInlineTrace(narrow, addr) != inlines)
		put(rec, size, " inlines-A-differ");
	if (inlines == 0)
		return;
	DWORD ctx = 0, index = 0;
	if (!d.SymQueryInlineTrace(wide, addr, 0, addr, addr, &ctx, &index)) {
		put(rec, size, " | query-(%lu)", GetLastError());
		return;
	}
	put(rec, size, " | %lu inline, ctx %lx index %lu", inlines, ctx, index);
	// One past the last inline frame too: the outermost function is not an inline context.
	for (DWORD i = 0; i <= inlines; i++) {
		ULONG c = ctx + i;
		put(rec, size, " [%lu]", i);
		sw = (SymW){ .info = { .SizeOfStruct = sizeof(SYMBOL_INFOW), .MaxNameLen = NAME_MAX_LEN } };
		sa = (SymA){ .info = { .SizeOfStruct = sizeof(SYMBOL_INFO), .MaxNameLen = NAME_MAX_LEN } };
		okw = d.SymFromInlineContextW(wide, addr, c, &dw, &sw.info);
		put_symw(rec, size, okw, &sw, dw, addr, base);
		oka = d.SymFromInlineContext(narrow, addr, c, &da, &sa.info);
		compare_a(rec, size, "isym", okw, &sw, dw, oka, &sa, da);
		lw = (IMAGEHLP_LINEW64){ .SizeOfStruct = sizeof lw };
		la = (IMAGEHLP_LINE64){ .SizeOfStruct = sizeof la };
		lokw = d.SymGetLineFromInlineContextW(wide, addr, c, base, &ldw, &lw);
		put_linew(rec, size, lokw, &lw, ldw, addr, base);
		loka = d.SymGetLineFromInlineContext(narrow, addr, c, base, &lda, &la);
		compare_line_a(rec, size, "iline", lokw, &lw, ldw, loka, &la, lda);
	}
	// A start context naming an inline frame of the same address is kept.
	if (inlines > 1) {
		DWORD kept = 0, kept_index = 0;
		BOOL ok = d.SymQueryInlineTrace(wide, addr, ctx + 1, addr, addr, &kept, &kept_index);
		put(rec, size, " | from ctx+1: %d %lx %lu", ok, kept, kept_index);
	}
}

// The module's sections, read from the file.
typedef struct {
	DWORD rva, size, characteristics;
	char name[9];
} Section;

static int read_sections(const wchar_t *path, Section *out, int max, DWORD *image_size)
{
	FILE *f DEFER(close_file) = _wfopen(path, L"rb");
	CHECK(f);
	IMAGE_DOS_HEADER dos;
	CHECK(fread(&dos, sizeof dos, 1, f) == 1 && dos.e_magic == IMAGE_DOS_SIGNATURE);
	CHECK(fseek(f, dos.e_lfanew, SEEK_SET) == 0);
	DWORD sig;
	IMAGE_FILE_HEADER fh;
	CHECK(fread(&sig, sizeof sig, 1, f) == 1 && sig == IMAGE_NT_SIGNATURE);
	CHECK(fread(&fh, sizeof fh, 1, f) == 1);
	WORD magic;
	CHECK(fread(&magic, sizeof magic, 1, f) == 1);
	if (magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
		IMAGE_OPTIONAL_HEADER64 oh;
		CHECK(fseek(f, -(long)sizeof magic, SEEK_CUR) == 0 && fread(&oh, sizeof oh, 1, f) == 1);
		*image_size = oh.SizeOfImage;
	} else {
		IMAGE_OPTIONAL_HEADER32 oh;
		CHECK(fseek(f, -(long)sizeof magic, SEEK_CUR) == 0 && fread(&oh, sizeof oh, 1, f) == 1);
		*image_size = oh.SizeOfImage;
	}
	CHECK(fseek(f, dos.e_lfanew + 4 + sizeof fh + fh.SizeOfOptionalHeader, SEEK_SET) == 0);
	CHECK(fh.NumberOfSections <= max);
	for (int i = 0; i < fh.NumberOfSections; i++) {
		IMAGE_SECTION_HEADER sh;
		CHECK(fread(&sh, sizeof sh, 1, f) == 1);
		out[i] = (Section){ sh.VirtualAddress, sh.Misc.VirtualSize, sh.Characteristics, { 0 } };
		memcpy(out[i].name, sh.Name, 8);
	}
	return fh.NumberOfSections;
}

static bool load(const wchar_t *path, DWORD64 base, DWORD size, FILE *f)
{
	DWORD64 got = d.SymLoadModuleExW(wide, NULL, path, NULL, base, size, NULL, 0);
	DWORD err = got ? 0 : GetLastError();
	char path_a[MAX_PATH * 3];
	acp(path, path_a, sizeof path_a);
	DWORD64 got_a = d.SymLoadModuleEx(narrow, NULL, path_a, NULL, base, size, NULL, 0);
	DWORD err_a = got_a ? 0 : GetLastError();
	fprintf(f, "load at %llx: %s (%lu)%s\n", base, got == base ? "ok" : "failed", err,
		(got == base) == (got_a == base) && err == err_a ? "" : " narrow differs");
	return got == base;
}

// Prints a line per run of addresses with the same answers.
static void walk(FILE *f, const Section *sec, int count, DWORD64 base, DWORD image_size)
{
	static char rec[8192], prev[8192];
	for (int i = 0; i < count; i++) {
		if (!(sec[i].characteristics & IMAGE_SCN_MEM_EXECUTE))
			continue;
		fprintf(f, "section %s %lx-%lx\n", sec[i].name, sec[i].rva, sec[i].rva + sec[i].size);
		prev[0] = 1;
		prev[1] = 0;
		for (DWORD rva = sec[i].rva; rva < sec[i].rva + sec[i].size; rva++) {
			describe(rec, sizeof rec, base + rva, base);
			if (strcmp(rec, prev) != 0) {
				fprintf(f, "%lx:%s\n", rva, rec);
				memcpy(prev, rec, sizeof rec);
			}
		}
	}
	// Outside the code: data (not the debug sections), the headers, past the image.
	for (int i = 0; i < count; i++)
		if (!(sec[i].characteristics & (IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_DISCARDABLE))) {
			describe(rec, sizeof rec, base + sec[i].rva, base);
			fprintf(f, "%s %lx:%s\n", sec[i].name, sec[i].rva, rec);
		}
	describe(rec, sizeof rec, base, base);
	fprintf(f, "header 0:%s\n", rec);
	describe(rec, sizeof rec, base + image_size + 0x100, base);
	fprintf(f, "past the image %lx:%s\n", image_size + 0x100, rec);
}

static void dump_module(const wchar_t *dir, const char *name, FILE *f)
{
	wchar_t path[MAX_PATH];
	swprintf(path, MAX_PATH, L"%ls\\%hs.dll", dir, name);
	Section sec[32];
	DWORD image_size = 0;
	int count = read_sections(path, sec, 32, &image_size);
	fprintf(f, "module %s.dll, image size %lx\n", name, image_size);

	// Not the module's preferred base, which mgwhelp has to account for.
	DWORD64 base = 0x30000000;
	CHECK(d.SymInitializeW(wide, dir, FALSE));
	char dir_a[MAX_PATH * 3];
	acp(dir, dir_a, sizeof dir_a);
	CHECK(d.SymInitialize(narrow, dir_a, FALSE));
	if (load(path, base, image_size, f))
		walk(f, sec, count, base, image_size);

	// Unloaded, nothing is left; loaded elsewhere, the same code answers there.
	DWORD64 first = 0;
	for (int i = 0; i < count && !first; i++)
		if (sec[i].characteristics & IMAGE_SCN_MEM_EXECUTE)
			first = sec[i].rva + 0x10;
	char rec[8192];
	BOOL unloaded = d.SymUnloadModule64(wide, base);
	BOOL unloaded_a = d.SymUnloadModule(narrow, (DWORD)base);
	describe(rec, sizeof rec, base + first, base);
	fprintf(f, "unloaded %d %d, %llx:%s\n", unloaded, unloaded_a, first, rec);
	DWORD64 moved = 0x7ff612340000;
	if (load(path, moved, image_size, f)) {
		describe(rec, sizeof rec, moved + first, moved);
		fprintf(f, "moved %llx:%s\n", first, rec);
	}
	CHECK(d.SymCleanup(wide));
	CHECK(d.SymCleanup(narrow));
}

enum { STEADY_PASSES = 5, STEADY_SLACK = 64 * 1024 };

// The first pass builds what lookups keep; the passes after it must leave private bytes where
// they were, give or take STEADY_SLACK.
static bool steady(const wchar_t *dir, const char *name)
{
	wchar_t path[MAX_PATH];
	swprintf(path, MAX_PATH, L"%ls\\%hs.dll", dir, name);
	Section sec[32];
	DWORD image_size = 0;
	int count = read_sections(path, sec, 32, &image_size);
	DWORD64 base = 0x30000000;
	CHECK(d.SymInitializeW(wide, dir, FALSE));
	char dir_a[MAX_PATH * 3], path_a[MAX_PATH * 3];
	acp(dir, dir_a, sizeof dir_a);
	acp(path, path_a, sizeof path_a);
	CHECK(d.SymInitialize(narrow, dir_a, FALSE));
	CHECK(d.SymLoadModuleExW(wide, NULL, path, NULL, base, image_size, NULL, 0) == base);
	CHECK(d.SymLoadModuleEx(narrow, NULL, path_a, NULL, base, image_size, NULL, 0) == base);

	PROCESS_MEMORY_COUNTERS_EX before = { .cb = sizeof before }, after = { .cb = sizeof after };
	char rec[8192];
	for (int pass = 0; pass <= STEADY_PASSES; pass++) {
		if (pass == 1)
			CHECK(K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&before, sizeof before));
		for (int i = 0; i < count; i++)
			if (sec[i].characteristics & IMAGE_SCN_MEM_EXECUTE)
				for (DWORD rva = sec[i].rva; rva < sec[i].rva + sec[i].size; rva++)
					describe(rec, sizeof rec, base + rva, base);
	}
	CHECK(K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&after, sizeof after));
	CHECK(d.SymCleanup(wide));
	CHECK(d.SymCleanup(narrow));

	long long grown = (long long)after.PrivateUsage - (long long)before.PrivateUsage;
	if (grown > STEADY_SLACK) {
		fprintf(stderr, "%s.dll: lookups grew private bytes by %lld over %d passes\n", name, grown, STEADY_PASSES);
		return false;
	}
	return true;
}

static void dump_undecorate(FILE *f)
{
	static const wchar_t *names[] = {
		L"_ZN2dw4utilEi", L"_ZN2dw4utilEd", L"_ZN2dw3BoxIiEplERKS1_", L"_ZNK2dw3BoxIdE3getEv",
		L"_ZN2dw5twiceIiEET_S1_", L"_ZN12_GLOBAL__N_16hiddenEi", L"_ZZ8dw_entryENKUliE_clEi",
		L"_ZN2dw7Counter4stepEi", L"dw_entry", L"_ZwTerminateProcess@8", L"_Z", L"",
		L"?util@dw@@YAHH@Z", L"_Z4\U0001F600v",
	};
	static const DWORD flags[] = { UNDNAME_COMPLETE, UNDNAME_NAME_ONLY, UNDNAME_NO_ARGUMENTS };
	static const DWORD lengths[] = { 256, 12, 2, 1 };
	for (size_t n = 0; n < sizeof names / sizeof *names; n++) {
		char name[256];
		utf8(names[n], name, sizeof name);
		bool ascii = true;
		for (const wchar_t *c = names[n]; *c; c++)
			ascii &= *c < 0x80;
		for (size_t k = 0; k < sizeof flags / sizeof *flags; k++)
			for (size_t l = 0; l < sizeof lengths / sizeof *lengths; l++) {
				WCHAR out[256];
				wmemset(out, L'#', 256);
				DWORD len = d.UnDecorateSymbolNameW(names[n], out, lengths[l], flags[k]);
				char text[1024] = "-";
				if (len)
					utf8(out, text, sizeof text);
				fprintf(f, "\"%s\" flags %lx room %lu: %lu \"%s\"", name, flags[k], lengths[l], len, text);
				if (ascii) {
					char out_a[256];
					memset(out_a, '#', sizeof out_a - 1);
					out_a[sizeof out_a - 1] = 0;
					DWORD len_a = d.UnDecorateSymbolName(name, out_a, lengths[l], flags[k]);
					char want[1024] = "";
					if (len)
						acp(out, want, sizeof want);
					if (len_a != len || (len && strcmp(out_a, want) != 0))
						fprintf(f, " narrow: %lu \"%.*s\"", len_a, len_a ? (int)strlen(out_a) : 1, len_a ? out_a : "-");
				}
				fprintf(f, "\n");
			}
	}
}

static bool read_file(const wchar_t *path, char **data, long *len)
{
	FILE *f DEFER(close_file) = _wfopen(path, L"rb");
	if (!f)
		return false;
	fseek(f, 0, SEEK_END);
	*len = ftell(f);
	fseek(f, 0, SEEK_SET);
	*data = malloc(*len + 1);
	return *data && fread(*data, 1, *len, f) == (size_t)*len;
}

// Reports the first line that differs.
static bool same(const wchar_t *got_path, const wchar_t *want_path)
{
	char *got = NULL, *want = NULL;
	long gl = 0, wl = 0;
	if (!read_file(got_path, &got, &gl) || !read_file(want_path, &want, &wl)) {
		fprintf(stderr, "cannot read %ls or %ls\n", got_path, want_path);
		return false;
	}
	bool equal = gl == wl && memcmp(got, want, gl) == 0;
	if (!equal) {
		long line = 1, i = 0;
		while (i < gl && i < wl && got[i] == want[i])
			line += got[i++] == '\n';
		long gs = i, ws = i;
		while (gs > 0 && got[gs - 1] != '\n')
			gs--;
		while (ws > 0 && want[ws - 1] != '\n')
			ws--;
		long ge = gs, we = ws;
		while (ge < gl && got[ge] != '\n')
			ge++;
		while (we < wl && want[we] != '\n')
			we++;
		fprintf(stderr, "%ls differs at line %ld\n  got:  %.*s\n  want: %.*s\n", want_path, line, (int)(ge - gs),
			got + gs, (int)(we - ws), want + ws);
	}
	free(got);
	free(want);
	return equal;
}

int main(void)
{
	int argc;
	wchar_t **argv DEFER(free_argv) = CommandLineToArgvW(GetCommandLineW(), &argc);
	if (!argv || argc < 3 || argc > 4 || (argc == 4 && wcscmp(argv[3], L"--update") != 0)) {
		fprintf(stderr, "usage: dbghelptest DLL MODULES-DIR [--update]\n");
		return 2;
	}
	bool update = argc == 4;
	wchar_t dir[MAX_PATH];
	CHECK(GetFullPathNameW(argv[2], MAX_PATH, dir, NULL));

	// The altered search path, for dbghelpms.dll beside it, wants backslashes.
	wchar_t dll[MAX_PATH];
	CHECK(GetFullPathNameW(argv[1], MAX_PATH, dll, NULL));
	HMODULE m = LoadLibraryExW(dll, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
	CHECK(m);
	IMPORT(m, SymInitialize);
	IMPORT(m, SymInitializeW);
	IMPORT(m, SymCleanup);
	IMPORT(m, SymSetOptions);
	IMPORT(m, SymLoadModuleEx);
	IMPORT(m, SymLoadModuleExW);
	IMPORT(m, SymUnloadModule);
	IMPORT(m, SymUnloadModule64);
	IMPORT(m, SymFromAddr);
	IMPORT(m, SymFromAddrW);
	IMPORT(m, SymGetLineFromAddr64);
	IMPORT(m, SymGetLineFromAddrW64);
	IMPORT(m, UnDecorateSymbolName);
	IMPORT(m, UnDecorateSymbolNameW);
	IMPORT(m, SymAddrIncludeInlineTrace);
	IMPORT(m, SymQueryInlineTrace);
	IMPORT(m, SymFromInlineContext);
	IMPORT(m, SymFromInlineContextW);
	IMPORT(m, SymGetLineFromInlineContext);
	IMPORT(m, SymGetLineFromInlineContextW);
	d.SymSetOptions(SYMOPT_UNDNAME | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);

	wchar_t temp[MAX_PATH], out[MAX_PATH];
	GetTempPathW(MAX_PATH, temp);
	swprintf(out, MAX_PATH, L"%lsvs-dbghelptest-%lu", temp, GetCurrentProcessId());
	CHECK(CreateDirectoryW(out, NULL));

	int bad = 0, files = 0;
	for (size_t i = 0; i <= sizeof modules / sizeof *modules; i++) {
		bool last = i == sizeof modules / sizeof *modules;
		wchar_t got[MAX_PATH], want[MAX_PATH];
		swprintf(got, MAX_PATH, L"%ls\\%hs.txt", update ? dir : out, last ? "undecorate" : modules[i]);
		swprintf(want, MAX_PATH, L"%ls\\%hs.txt", dir, last ? "undecorate" : modules[i]);
		{
			FILE *f DEFER(close_file) = _wfopen(got, L"wb");
			CHECK(f);
			if (last)
				dump_undecorate(f);
			else
				dump_module(dir, modules[i], f);
		}
		files++;
		if (!update) {
			bad += !same(got, want);
			DeleteFileW(got);
		}
	}
	RemoveDirectoryW(out);
	if (bad) {
		fprintf(stderr, "dbghelptest: %d of %d file(s) differ\n", bad, files);
		return 1;
	}
	if (!update) {
		int grew = 0;
		for (size_t i = 0; i < sizeof modules / sizeof *modules; i++)
			grew += !steady(dir, modules[i]);
		if (grew) {
			fprintf(stderr, "dbghelptest: %d module(s) grew\n", grew);
			return 1;
		}
	}
	printf(update ? "dbghelptest: expected files written\n" : "dbghelptest: ok\n");
	return 0;
}
