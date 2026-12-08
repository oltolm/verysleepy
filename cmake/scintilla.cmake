# Scintilla and Lexilla for the Source view of verysleepy-ng: pinned releases downloaded at configure
# time into the build directory (nothing is vendored) and built as static libraries from their
# sources, with their own makefiles left alone. Lexilla is cut down to the C++ lexer. A second
# configure finds the archives and the extracted trees and downloads nothing.
#
# Defines the targets scintilla and lexilla; linking them brings their include directories.

set(SCINTILLA_VERSION 5.7.0)
set(SCINTILLA_SHA256 3c295e5d84694b35e5cb7094b78fad617fcc0287390935e381ec2b66d09bb32e)
set(LEXILLA_VERSION 5.6.0)
set(LEXILLA_SHA256 141f6b226e537205ae42ebbc847d912884aff7b6dc3a0b2b63a1225348ac2fb9)

set(SCINTILLA_DEPS_DIR "${PROJECT_BINARY_DIR}/_deps/scintilla")
file(MAKE_DIRECTORY "${SCINTILLA_DEPS_DIR}")

# Downloads <zip>, checks its hash, extracts it to <dir>/<zip name> once. The sentinel file
# marks a complete extraction.
foreach(dep SCINTILLA LEXILLA)
  string(TOLOWER "${dep}" name)
  string(REPLACE "." "" digits "${${dep}_VERSION}")
  set(zip "${SCINTILLA_DEPS_DIR}/${name}${digits}.zip")
  set(${dep}_DIR "${SCINTILLA_DEPS_DIR}/${name}-${${dep}_VERSION}")

  if(NOT EXISTS "${${dep}_DIR}/.extracted")
    file(
      DOWNLOAD "https://www.scintilla.org/${name}${digits}.zip" "${zip}"
      EXPECTED_HASH SHA256=${${dep}_SHA256}
      TLS_VERIFY ON
      STATUS status
    )
    list(GET status 0 status_code)

    if(NOT status_code EQUAL 0)
      file(REMOVE "${zip}")
      message(FATAL_ERROR "Downloading ${name}${digits}.zip failed: ${status}")
    endif()

    file(REMOVE_RECURSE "${${dep}_DIR}")
    file(ARCHIVE_EXTRACT INPUT "${zip}" DESTINATION "${${dep}_DIR}")
    file(WRITE "${${dep}_DIR}/.extracted" "")
  endif()
endforeach()

set(SCINTILLA_ROOT "${SCINTILLA_DIR}/scintilla")
set(LEXILLA_ROOT "${LEXILLA_DIR}/lexilla")

# Lexilla's catalogue with only the C++ lexer: one "extern" line and one table line per lexer; all
# but lmCPP go. The kept lines are hidden behind a marker while the others are removed.
file(READ "${LEXILLA_ROOT}/src/Lexilla.cxx" catalogue)
string(REPLACE "extern const LexerModule lmCPP;" "extern const LexerModule KEEP_CPP;" catalogue "${catalogue}")
string(REPLACE "&lmCPP," "&KEEP_CPP," catalogue "${catalogue}")
string(REGEX REPLACE "extern const LexerModule lm[A-Za-z0-9_]+;\r?\n" "" catalogue "${catalogue}")
string(REGEX REPLACE "\t\t&lm[A-Za-z0-9_]+,\r?\n" "" catalogue "${catalogue}")
string(REPLACE "KEEP_CPP" "lmCPP" catalogue "${catalogue}")

set(LEXILLA_CATALOGUE "${SCINTILLA_DEPS_DIR}/Lexilla-cpp-only.cxx")
set(old "")

if(EXISTS "${LEXILLA_CATALOGUE}")
  file(READ "${LEXILLA_CATALOGUE}" old)
endif()

if(NOT old STREQUAL catalogue)
  file(WRITE "${LEXILLA_CATALOGUE}" "${catalogue}")
endif()

file(GLOB scintilla_core "${SCINTILLA_ROOT}/src/*.cxx")
add_library(
  scintilla STATIC
  ${scintilla_core}
  "${SCINTILLA_ROOT}/win32/HanjaDic.cxx"
  "${SCINTILLA_ROOT}/win32/PlatWin.cxx"
  "${SCINTILLA_ROOT}/win32/ListBox.cxx"
  "${SCINTILLA_ROOT}/win32/SurfaceGDI.cxx"
  "${SCINTILLA_ROOT}/win32/SurfaceD2D.cxx"
  "${SCINTILLA_ROOT}/win32/ScintillaWin.cxx"
)
target_include_directories(
  scintilla PRIVATE
  "${SCINTILLA_ROOT}/src"
  "${SCINTILLA_ROOT}/win32"
)
target_include_directories(scintilla SYSTEM PUBLIC "${SCINTILLA_ROOT}/include")

file(GLOB lexilla_lib "${LEXILLA_ROOT}/lexlib/*.cxx")
add_library(
  lexilla STATIC
  ${lexilla_lib}
  "${LEXILLA_ROOT}/lexers/LexCPP.cxx"
  "${LEXILLA_CATALOGUE}"
)
target_include_directories(lexilla PRIVATE "${LEXILLA_ROOT}/lexlib")
target_include_directories(lexilla SYSTEM PUBLIC "${LEXILLA_ROOT}/include")
target_link_libraries(lexilla PUBLIC scintilla)

# Their sources are not ours: no warnings, and the same flags as their own makefiles use.
foreach(target scintilla lexilla)
  set_target_properties(${target} PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
  target_compile_options(${target} PRIVATE -w)
  target_compile_definitions(${target} PRIVATE NDEBUG)
endforeach()

target_compile_definitions(lexilla PRIVATE LEXILLA_NO_EXPORT)
