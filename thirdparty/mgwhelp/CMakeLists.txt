# dbghelpdr.dll: Dr. MinGW's mgwhelp with dwarfstack, libdwarf and libiberty's demangler
# (see each directory's VERSION). It answers DWARF and PE symbols itself and forwards the rest
# of the dbghelp interface to Microsoft's dbghelp, imported as dbghelpms.dll. 64-bit only.

set(libdwarf "${CMAKE_CURRENT_SOURCE_DIR}/../libdwarf")
set(dwarfstack "${CMAKE_CURRENT_SOURCE_DIR}/../dwarfstack")
set(libiberty "${CMAKE_CURRENT_SOURCE_DIR}/../libiberty")

# The libraries are built as Dr. MinGW builds them: without its options for mgwhelp below.
add_compile_options(-w)

add_library(dwarf STATIC
  ${libdwarf}/dwarf_64machoread.c
  ${libdwarf}/dwarf_abbrev.c
  ${libdwarf}/dwarf_alloc.c
  ${libdwarf}/dwarf_arange.c
  ${libdwarf}/dwarf_crc.c
  ${libdwarf}/dwarf_crc32.c
  ${libdwarf}/dwarf_debugaddr.c
  ${libdwarf}/dwarf_debuglink.c
  ${libdwarf}/dwarf_debugnames.c
  ${libdwarf}/dwarf_debug_sup.c
  ${libdwarf}/dwarf_die_deliv.c
  ${libdwarf}/dwarf_dsc.c
  ${libdwarf}/dwarf_elfread.c
  ${libdwarf}/dwarf_elf_load_headers.c
  ${libdwarf}/dwarf_elf_rel_detector.c
  ${libdwarf}/dwarf_error.c
  ${libdwarf}/dwarf_fill_in_attr_form.c
  ${libdwarf}/dwarf_find_sigref.c
  ${libdwarf}/dwarf_fission_to_cu.c
  ${libdwarf}/dwarf_form.c
  ${libdwarf}/dwarf_form_class_names.c
  ${libdwarf}/dwarf_frame.c
  ${libdwarf}/dwarf_frame2.c
  ${libdwarf}/dwarf_frame_cfa_read.c
  ${libdwarf}/dwarf_gdbindex.c
  ${libdwarf}/dwarf_generic_init.c
  ${libdwarf}/dwarf_global.c
  ${libdwarf}/dwarf_gnu_index.c
  ${libdwarf}/dwarf_groups.c
  ${libdwarf}/dwarf_harmless.c
  ${libdwarf}/dwarf_init_finish.c
  ${libdwarf}/dwarf_leb.c
  ${libdwarf}/dwarf_line.c
  ${libdwarf}/dwarf_lname_version.c
  ${libdwarf}/dwarf_loc.c
  ${libdwarf}/dwarf_local_malloc.c
  ${libdwarf}/dwarf_locationop_read.c
  ${libdwarf}/dwarf_loclists.c
  ${libdwarf}/dwarf_lvn_name.c
  ${libdwarf}/dwarf_machoread.c
  ${libdwarf}/dwarf_macro.c
  ${libdwarf}/dwarf_macro5.c
  ${libdwarf}/dwarf_memcpy_swap.c
  ${libdwarf}/dwarf_names.c
  ${libdwarf}/dwarf_object_detector.c
  ${libdwarf}/dwarf_object_read_common.c
  ${libdwarf}/dwarf_peread.c
  ${libdwarf}/dwarf_print_lines.c
  ${libdwarf}/dwarf_query.c
  ${libdwarf}/dwarf_ranges.c
  ${libdwarf}/dwarf_rnglists.c
  ${libdwarf}/dwarf_safe_arithmetic.c
  ${libdwarf}/dwarf_safe_strcpy.c
  ${libdwarf}/dwarf_secname_ck.c
  ${libdwarf}/dwarf_seekr.c
  ${libdwarf}/dwarf_setup_sections.c
  ${libdwarf}/dwarf_string.c
  ${libdwarf}/dwarf_stringsection.c
  ${libdwarf}/dwarf_str_offsets.c
  ${libdwarf}/dwarf_tied.c
  ${libdwarf}/dwarf_tsearchhash.c
  ${libdwarf}/dwarf_util.c
  ${libdwarf}/dwarf_xu_index.c
)
target_include_directories(dwarf PUBLIC ${libdwarf})
target_compile_definitions(dwarf PUBLIC LIBDWARF_BUILD LIBDWARF_STATIC)
# zlib's uncompress() for .zdebug_* sections.
target_link_libraries(dwarf PRIVATE miniz)

add_library(dwarfstack STATIC
  ${dwarfstack}/src/dwst-exception-dialog.c
  ${dwarfstack}/src/dwst-exception.c
  ${dwarfstack}/src/dwst-file.c
  ${dwarfstack}/src/dwst-location.c
  ${dwarfstack}/src/dwst-process.c
  ${dwarfstack}/mgwhelp/dwarf_pe.c
)
target_compile_definitions(dwarfstack PRIVATE DW_TSHASHTYPE=uintptr_t "UNUSEDARG=__attribute__((unused))"
  PUBLIC DWST_STATIC)
target_include_directories(dwarfstack PRIVATE ${dwarfstack}/mgwhelp PUBLIC ${dwarfstack}/include)
target_link_libraries(dwarfstack PRIVATE dwarf dbghelp gdi32)

add_library(libiberty STATIC ${libiberty}/cp-demangle.c)
target_compile_definitions(libiberty PRIVATE HAVE_STDLIB_H HAVE_STRING_H)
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

add_library(mgwhelp SHARED mgwhelp64.def dwarf_find.cpp dwarf_pe.cpp mgwhelp.cpp version.rc)
add_dependencies(mgwhelp dbghelpms_implib)
target_compile_features(mgwhelp PRIVATE cxx_std_17)
target_compile_definitions(mgwhelp PRIVATE
  UNICODE
  WIN32_LEAN_AND_MEAN
  _WIN32_WINNT=0x0601
  WINVER=0x0601
  PSAPI_VERSION=2
  __USE_MINGW_ANSI_STDIO=0
  HAVE_WIN64=1
  PACKAGE_VERSION_MAJOR=0
  PACKAGE_VERSION_MINOR=9
  PACKAGE_VERSION_PATCH=13
)
target_compile_options(mgwhelp PRIVATE -fno-strict-aliasing -fstack-protector-all)
set_target_properties(mgwhelp PROPERTIES PREFIX "")
target_link_options(mgwhelp PRIVATE -static -static-libgcc -static-libstdc++)
target_link_libraries(mgwhelp PRIVATE dwarf libiberty ${dbghelpms_implib} dwarfstack)
