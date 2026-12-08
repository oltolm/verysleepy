# dbghelpdr.dll: Dr. MinGW's mgwhelp with dwarfstack, libdwarf and libiberty's demangler
# (see each directory's VERSION). It answers DWARF and PE symbols itself and forwards the rest
# of the dbghelp interface to Microsoft's dbghelp, imported as dbghelpms.dll. 64-bit only.

set(libdwarf "${CMAKE_CURRENT_SOURCE_DIR}/../libdwarf")
set(dwarfstack "${CMAKE_CURRENT_SOURCE_DIR}/../dwarfstack")
set(libiberty "${CMAKE_CURRENT_SOURCE_DIR}/../libiberty")

add_library(dwarf STATIC
  ${libdwarf}/dwarf_abbrev.c
  ${libdwarf}/dwarf_alloc.c
  ${libdwarf}/dwarf_debuglink.c
  ${libdwarf}/dwarf_debugnames.c
  ${libdwarf}/dwarf_die_deliv.c
  ${libdwarf}/dwarf_dsc.c
  ${libdwarf}/dwarf_error.c
  ${libdwarf}/dwarf_fill_in_attr_form.c
  ${libdwarf}/dwarf_find_sigref.c
  ${libdwarf}/dwarf_fission_to_cu.c
  ${libdwarf}/dwarf_form.c
  ${libdwarf}/dwarf_frame.c
  ${libdwarf}/dwarf_generic_init.c
  ${libdwarf}/dwarf_gnu_index.c
  ${libdwarf}/dwarf_groups.c
  ${libdwarf}/dwarf_harmless.c
  ${libdwarf}/dwarf_init_finish.c
  ${libdwarf}/dwarf_leb.c
  ${libdwarf}/dwarf_line.c
  ${libdwarf}/dwarf_lname_version.c
  ${libdwarf}/dwarf_loc.c
  ${libdwarf}/dwarf_loclists.c
  ${libdwarf}/dwarf_lvn_name.c
  ${libdwarf}/dwarf_macro5.c
  ${libdwarf}/dwarf_memcpy_swap.c
  ${libdwarf}/dwarf_names.c
  ${libdwarf}/dwarf_query.c
  ${libdwarf}/dwarf_ranges.c
  ${libdwarf}/dwarf_rnglists.c
  ${libdwarf}/dwarf_safe_strcpy.c
  ${libdwarf}/dwarf_secname_ck.c
  ${libdwarf}/dwarf_seekr.c
  ${libdwarf}/dwarf_setup_sections.c
  ${libdwarf}/dwarf_string.c
  ${libdwarf}/dwarf_str_offsets.c
  ${libdwarf}/dwarf_tied.c
  ${libdwarf}/dwarf_tsearchhash.c
  ${libdwarf}/dwarf_util.c
  ${libdwarf}/dwarf_xu_index.c
)
target_include_directories(dwarf PUBLIC ${libdwarf})
target_compile_definitions(dwarf PUBLIC LIBDWARF_BUILD LIBDWARF_STATIC)
target_compile_options(dwarf PRIVATE -w)
# zlib's uncompress() for .zdebug_* sections.
target_link_libraries(dwarf PRIVATE miniz)

add_library(dwarfstack STATIC
  ${dwarfstack}/src/dwst-file.c
  ${dwarfstack}/mgwhelp/dwarf_pe.c
)
target_compile_definitions(dwarfstack PRIVATE DW_TSHASHTYPE=uintptr_t "UNUSEDARG=__attribute__((unused))"
  PUBLIC DWST_STATIC)
target_include_directories(dwarfstack PRIVATE ${dwarfstack}/mgwhelp PUBLIC ${dwarfstack}/include)
target_compile_options(dwarfstack PRIVATE -w)
target_link_libraries(dwarfstack PRIVATE dwarf)

add_library(libiberty STATIC ${libiberty}/cp-demangle.c)
target_compile_definitions(libiberty PRIVATE HAVE_STDLIB_H HAVE_STRING_H)
target_compile_options(libiberty PRIVATE -w)
target_include_directories(libiberty PUBLIC ${libiberty})

# The forwarded half: an import library naming dbghelpms.dll rather than dbghelp.dll, as a
# dbghelp.dll beside sleepy would shadow the OS copy for the whole process (dbgeng among others).
set(dbghelpms_implib "${CMAKE_CURRENT_BINARY_DIR}/libdbghelpms.a")
add_custom_command(
  OUTPUT ${dbghelpms_implib}
  COMMAND ${CMAKE_DLLTOOL} --dllname dbghelpms.dll --input-def ${CMAKE_CURRENT_SOURCE_DIR}/dbghelp.def
          --output-lib ${dbghelpms_implib}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/dbghelp.def
  COMMENT "Generating the import library for dbghelpms.dll"
  VERBATIM
)
add_custom_target(dbghelpms_implib DEPENDS ${dbghelpms_implib})

add_library(mgwhelp SHARED mgwhelp64.def dwarf_find.c dwarf_pe.c mgwhelp.c version.rc)
add_dependencies(mgwhelp dbghelpms_implib)
set_target_properties(mgwhelp PROPERTIES C_STANDARD 23 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF PREFIX "")
target_compile_definitions(mgwhelp PRIVATE
  UNICODE
  WIN32_LEAN_AND_MEAN
  _WIN32_WINNT=0x0601
  WINVER=0x0601
  PSAPI_VERSION=2
  PACKAGE_VERSION_MAJOR=0
  PACKAGE_VERSION_MINOR=9
  PACKAGE_VERSION_PATCH=13
)
target_compile_options(mgwhelp PRIVATE -Wall -Wextra -fsanitize=bounds -fsanitize-undefined-trap-on-error)
target_link_options(mgwhelp PRIVATE -static -static-libgcc)
target_link_libraries(mgwhelp PRIVATE sleepybase dwarf libiberty ${dbghelpms_implib} dwarfstack)
