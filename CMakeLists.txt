cmake_minimum_required(VERSION 3.21)

if(POLICY CMP0207)
  cmake_policy(SET CMP0207 NEW)
endif()
if(POLICY CMP0225)
  cmake_policy(SET CMP0225 NEW)
endif()

project(
  verysleepy
  VERSION 0.91.0
  LANGUAGES C CXX
)

set(VERYSLEEPY_APPNAME "Very Sleepy")
set(VERYSLEEPY_VENDOR "Oleg Tolmatcev")
set(VERYSLEEPY_APPURL "https://github.com/oltolm/verysleepy")
set(VERYSLEEPY_GITURL "https://github.com/oltolm/verysleepy")
set(VERYSLEEPY_FORMAT_VERSION "0.92")
set(VERYSLEEPY_BUILD_NUMBER "$ENV{GITHUB_RUN_NUMBER}" CACHE STRING "Sequential build number")

if(VERYSLEEPY_BUILD_NUMBER STREQUAL "")
  set(VERYSLEEPY_BUILD_NUMBER "0")
endif()

if(NOT VERYSLEEPY_BUILD_NUMBER MATCHES "^[0-9]+$")
  message(FATAL_ERROR "VERYSLEEPY_BUILD_NUMBER must be numeric.")
endif()

math(EXPR VERYSLEEPY_FILE_VERSION_MAJOR "${VERYSLEEPY_BUILD_NUMBER} / 65536")
math(EXPR VERYSLEEPY_FILE_VERSION_MINOR "${VERYSLEEPY_BUILD_NUMBER} % 65536")
set(VERYSLEEPY_FILE_VERSION_PATCH 0)

configure_file("src/appinfo.h.in" "${PROJECT_BINARY_DIR}/src/appinfo.h" @ONLY)

find_program(CCACHE ccache)

if(CCACHE)
  set(CMAKE_C_COMPILER_LAUNCHER ccache)
  set(CMAKE_CXX_COMPILER_LAUNCHER ccache)
endif()

# miniz 3.1.2 (thirdparty/miniz/VERSION): .sleepy zip reading and writing.
add_library(miniz STATIC thirdparty/miniz/miniz.c)
target_include_directories(miniz PUBLIC thirdparty/miniz)
target_compile_options(miniz PRIVATE -w)

# What the GUI and the core build on (src/base, C23).
add_library(sleepybase STATIC src/base/base.c src/base/handover.c)
set_target_properties(sleepybase PROPERTIES C_STANDARD 23 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_options(sleepybase PRIVATE -Wall -Wextra -fsanitize=bounds -fsanitize-undefined-trap-on-error)
target_include_directories(sleepybase PUBLIC src/base src/core)

# The core (src/core, C23), with the C API (src/core/sleepyapi.h) that the GUI and tests use.
add_library(sleepycore STATIC
  src/core/capture.c
  src/core/core.c
  src/core/export.c
  src/core/picker.c
  src/core/sampler.c
  src/core/session.c
  src/core/symbols.c
)
set_target_properties(sleepycore PROPERTIES C_STANDARD 23 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_options(sleepycore PRIVATE -Wall -Wextra -fsanitize=bounds -fsanitize-undefined-trap-on-error)
target_compile_definitions(sleepycore PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN)
target_include_directories(sleepycore PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/core"
  PRIVATE "${PROJECT_BINARY_DIR}/src")
target_link_libraries(sleepycore PUBLIC sleepybase dbgeng winmm miniz)

execute_process(
  COMMAND git rev-parse --short HEAD
  OUTPUT_VARIABLE GIT_SHORT_SHA
  OUTPUT_STRIP_TRAILING_WHITESPACE
  ERROR_QUIET
  RESULT_VARIABLE GIT_REV_PARSE_RESULT
  WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
)

set(VERYSLEEPY_VERSION "${VERYSLEEPY_BUILD_NUMBER}")
set(GIT_VERSION_DIRTY 0)

if(GIT_REV_PARSE_RESULT EQUAL 0 AND NOT GIT_SHORT_SHA STREQUAL "")
  if(VERYSLEEPY_BUILD_NUMBER STREQUAL "0")
    set(VERYSLEEPY_VERSION "local-g${GIT_SHORT_SHA}")
  else()
    string(APPEND VERYSLEEPY_VERSION "-g${GIT_SHORT_SHA}")
  endif()
elseif(VERYSLEEPY_BUILD_NUMBER STREQUAL "0")
  set(VERYSLEEPY_VERSION "local")
endif()

execute_process(
  COMMAND git diff --quiet --ignore-cr-at-eol --ignore-submodules=dirty
  RESULT_VARIABLE GIT_DIFF_RESULT
  ERROR_QUIET
  WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
)

if(GIT_DIFF_RESULT EQUAL 1)
  set(GIT_VERSION_DIRTY 1)
  string(APPEND VERYSLEEPY_VERSION "-dirty")
endif()

configure_file("src/version.h.in" "${PROJECT_BINARY_DIR}/src/version.h" @ONLY)

add_subdirectory(thirdparty/mgwhelp)

# sleepy loads mgwhelp under the name it is shipped as, so stage a copy beside the
# executable whenever it is rebuilt. The install rule renames it the same way. This
# is driven by the output file rather than a POST_BUILD on sleepy, because sleepy
# does not relink when mgwhelp alone changes, and the stale copy left behind then
# gets loaded instead of the one just built.
set(VERYSLEEPY_STAGED_MGWHELP "${PROJECT_BINARY_DIR}/dbghelpdr.dll")
add_custom_command(
  OUTPUT "${VERYSLEEPY_STAGED_MGWHELP}"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "$<TARGET_FILE:mgwhelp>" "${VERYSLEEPY_STAGED_MGWHELP}"
  DEPENDS "$<TARGET_FILE:mgwhelp>"
  COMMENT "Staging mgwhelp as dbghelpdr.dll"
  VERBATIM
)
add_custom_target(stage_mgwhelp ALL DEPENDS "${VERYSLEEPY_STAGED_MGWHELP}")

# The GUI (src/gui, C23; see proto/PORT.md). The C++ runtime and winpthread are linked
# statically, so the exe needs only Windows DLLs and the dbghelp files staged beside it.
include(cmake/scintilla.cmake)

# Compiled once; linked as the GUI program and as a console one.
add_library(sleepy-objs OBJECT
  src/gui/app.c
  src/gui/autopilot.c
  src/gui/autoviews.c
  src/gui/autoprofile.c
  src/gui/clay.c
  src/gui/cmdline.c
  src/gui/complete.c
  src/gui/dialogs.c
  src/gui/dock.c
  src/gui/fiber.c
  src/gui/filedlg.c
  src/gui/layout.c
  src/gui/logview.c
  src/gui/menu.c
  src/gui/open.c
  src/gui/options.c
  src/gui/profile.c
  src/gui/settings.c
  src/gui/source.c
  src/gui/statusbar.c
  src/gui/theme.c
  src/gui/ui.c
  src/gui/views.c
)
set_target_properties(sleepy-objs PROPERTIES C_STANDARD 23 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_options(sleepy-objs PRIVATE -Wall -Wextra -fsanitize=bounds -fsanitize-undefined-trap-on-error)
target_include_directories(sleepy-objs PRIVATE thirdparty/clay "${PROJECT_BINARY_DIR}/src")
target_link_libraries(sleepy-objs PRIVATE sleepybase sleepycore lexilla scintilla)

# sleepy.exe is the GUI subsystem build; sleepy.com is the console one, which cmd finds first
# (PATHEXT lists .com before .exe) and waits for: its output redirects, and a target it
# launches inherits its console and our standard handles along with it.
add_executable(sleepy WIN32 src/gui/sleepy.rc)
add_executable(sleepy_com src/gui/sleepy.rc)
set_target_properties(sleepy_com PROPERTIES OUTPUT_NAME "sleepy" SUFFIX ".com")
foreach(target sleepy sleepy_com)
  set_target_properties(${target} PROPERTIES LINKER_LANGUAGE CXX RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
  target_include_directories(${target} PRIVATE "${PROJECT_BINARY_DIR}/src")
  target_link_options(${target} PRIVATE -static -static-libstdc++ -static-libgcc)
  target_link_libraries(${target} PRIVATE sleepy-objs sleepybase sleepycore lexilla scintilla comctl32 dwmapi gdi32
    imm32 uxtheme ole32 oleaut32 oleacc uuid shell32 advapi32 user32)
  add_dependencies(${target} stage_mgwhelp)
endforeach()
# dbghelpdr.dll imports dbghelpms.dll, and dbghelp finds symsrv.dll, srcsrv.dll and
# symsrv.yes beside itself, so stage them next to the executable as well.
add_custom_command(
  TARGET sleepy POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${PROJECT_SOURCE_DIR}/dbghelp_x64/dbghelpms.dll"
          "${PROJECT_SOURCE_DIR}/dbghelp_x64/symsrv.dll"
          "${PROJECT_SOURCE_DIR}/dbghelp_x64/srcsrv.dll"
          "${PROJECT_SOURCE_DIR}/dbghelp_x64/symsrv.yes"
          "${PROJECT_BINARY_DIR}"
  COMMENT "Staging dbghelp runtime files"
  VERBATIM
)
enable_testing()
add_subdirectory(tests)

# region-tidy (thirdparty/region-tidy), the region checker: a clang-tidy built against an LLVM
# with its CMake package, MSYS2's clang64 beside this toolchain or the toolchain's own, with that
# LLVM's clang++. Neither target is in the default build. region-tidy runs the checks over the
# project's C files and fails on a warning; region-tidy-suggest reports the marks unmarked fields
# want and writes them to region-tidy-fixes.yaml for clang-apply-replacements.
get_filename_component(VERYSLEEPY_TOOLCHAIN_BIN "${CMAKE_C_COMPILER}" DIRECTORY)
find_path(REGION_TIDY_LLVM_DIR LLVMConfig.cmake
  HINTS "${VERYSLEEPY_TOOLCHAIN_BIN}/../../clang64/lib/cmake/llvm"
        "${VERYSLEEPY_TOOLCHAIN_BIN}/../lib/cmake/llvm"
  NO_DEFAULT_PATH
)

if(REGION_TIDY_LLVM_DIR)
  get_filename_component(REGION_TIDY_LLVM "${REGION_TIDY_LLVM_DIR}/../../.." ABSOLUTE)
  include(ExternalProject)
  ExternalProject_Add(region-tidy-build
    SOURCE_DIR "${PROJECT_SOURCE_DIR}/thirdparty/region-tidy"
    BINARY_DIR "${PROJECT_BINARY_DIR}/region-tidy"
    CMAKE_ARGS "-DCMAKE_CXX_COMPILER=${REGION_TIDY_LLVM}/bin/clang++${CMAKE_EXECUTABLE_SUFFIX}"
               "-DLLVM_DIR=${REGION_TIDY_LLVM}/lib/cmake/llvm"
               "-DClang_DIR=${REGION_TIDY_LLVM}/lib/cmake/clang"
               -DCMAKE_BUILD_TYPE=Release
    INSTALL_COMMAND ""
    BUILD_ALWAYS ON
    EXCLUDE_FROM_ALL ON
  )
  set(REGION_TIDY_RUN "${CMAKE_COMMAND}"
    -D "REGION_TIDY=${PROJECT_BINARY_DIR}/region-tidy/region-tidy${CMAKE_EXECUTABLE_SUFFIX}"
    -D "CLANG=${REGION_TIDY_LLVM}/bin/clang${CMAKE_EXECUTABLE_SUFFIX}"
    -D "SOURCE_DIR=${PROJECT_SOURCE_DIR}"
    -D "BUILD_DIR=${PROJECT_BINARY_DIR}"
  )
  add_custom_target(region-tidy
    COMMAND ${REGION_TIDY_RUN} -P "${PROJECT_SOURCE_DIR}/cmake/region-tidy.cmake"
    DEPENDS region-tidy-build
    USES_TERMINAL
    VERBATIM
  )
  add_custom_target(region-tidy-suggest
    COMMAND ${REGION_TIDY_RUN} -D MODE=suggest -D "FIXES=${PROJECT_BINARY_DIR}/region-tidy-fixes.yaml"
            -P "${PROJECT_SOURCE_DIR}/cmake/region-tidy.cmake"
    DEPENDS region-tidy-build
    USES_TERMINAL
    VERBATIM
  )
endif()

set(VERYSLEEPY_PACKAGE_FILE_NAME "verysleepy-${VERYSLEEPY_VERSION}-x64")

# Linked statically: no runtime DLLs to ship but dbghelp's.
install(TARGETS sleepy sleepy_com RUNTIME DESTINATION .)

# dbghelpdr.dll parses DWARF and PE exports itself and forwards everything else,
# CodeView/PDB included, to a real dbghelp. It imports that under the private name
# dbghelpms.dll (see thirdparty/mgwhelp/CMakeLists.txt) rather than
# dbghelp.dll, because a dbghelp.dll here would shadow the OS one for the whole
# process and dbgeng.dll, which sleepy.exe imports, fails to load against an older
# copy. dbghelp finds these beside itself: symsrv.dll for the symbol server,
# srcsrv.dll for the source server, and symsrv.yes to accept the server EULA up
# front rather than prompting.
install(
  FILES
    "${PROJECT_SOURCE_DIR}/dbghelp_x64/dbghelpms.dll"
    "${PROJECT_SOURCE_DIR}/dbghelp_x64/symsrv.dll"
    "${PROJECT_SOURCE_DIR}/dbghelp_x64/srcsrv.dll"
    "${PROJECT_SOURCE_DIR}/dbghelp_x64/symsrv.yes"
  DESTINATION .
)

install(
  FILES
    "${PROJECT_SOURCE_DIR}/license.txt"
    "${PROJECT_SOURCE_DIR}/osfunctions.txt"
    "${PROJECT_SOURCE_DIR}/osmodules.txt"
  DESTINATION .
)

install(
  FILES "$<TARGET_FILE:mgwhelp>"
  DESTINATION .
  RENAME dbghelpdr.dll
)

install(FILES "${PROJECT_BINARY_DIR}/dbghelpw.dll" DESTINATION . OPTIONAL)
install(FILES "${PROJECT_BINARY_DIR}/dbghelpw_wow64.dll" DESTINATION . OPTIONAL)

set(CPACK_GENERATOR "NSIS")
set(CPACK_PACKAGE_VENDOR "${VERYSLEEPY_VENDOR}")
set(CPACK_PACKAGE_NAME "verysleepy")
set(CPACK_PACKAGE_VERSION_MAJOR "${VERYSLEEPY_FILE_VERSION_MAJOR}")
set(CPACK_PACKAGE_VERSION_MINOR "${VERYSLEEPY_FILE_VERSION_MINOR}")
set(CPACK_PACKAGE_VERSION_PATCH "${VERYSLEEPY_FILE_VERSION_PATCH}")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "${VERYSLEEPY_APPNAME}")
set(CPACK_PACKAGE_EXECUTABLES "sleepy" "${VERYSLEEPY_APPNAME}")
set(CPACK_CREATE_DESKTOP_LINKS "sleepy")
set(CPACK_NSIS_EXECUTABLES_DIRECTORY ".")
set(CPACK_PACKAGE_DIRECTORY "${PROJECT_BINARY_DIR}/packages")
set(CPACK_PACKAGE_FILE_NAME "${VERYSLEEPY_PACKAGE_FILE_NAME}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${VERYSLEEPY_APPNAME} profiler")
set(CPACK_PACKAGE_HOMEPAGE_URL "${VERYSLEEPY_APPURL}")
set(CPACK_RESOURCE_FILE_LICENSE "${PROJECT_SOURCE_DIR}/license.txt")
# Both of these name the product, not the build: CPACK_NSIS_PACKAGE_NAME becomes the
# installer title and, through it, the default start menu folder, and DISPLAY_NAME is
# what Add/Remove Programs lists. The build goes in DisplayVersion beside it, which is
# where Windows expects to find it and otherwise only ever read 0.0.0.
set(CPACK_NSIS_DISPLAY_NAME "${VERYSLEEPY_APPNAME}")
set(CPACK_NSIS_PACKAGE_NAME "${VERYSLEEPY_APPNAME}")
set(CPACK_PACKAGE_VERSION "${VERYSLEEPY_VERSION}")
set(CPACK_NSIS_CONTACT "${VERYSLEEPY_VENDOR}")
set(CPACK_NSIS_URL_INFO_ABOUT "${VERYSLEEPY_APPURL}")
set(CPACK_NSIS_HELP_LINK "${VERYSLEEPY_APPURL}")
set(CPACK_NSIS_INSTALL_ROOT "$PROGRAMFILES64")
set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
set(CPACK_NSIS_INSTALLED_ICON_NAME "sleepy.exe")
set(CPACK_NSIS_MUI_ICON "${PROJECT_SOURCE_DIR}/src/res/sleepy.ico")
set(CPACK_NSIS_MUI_UNIICON "${PROJECT_SOURCE_DIR}/src/res/sleepy.ico")
set(CPACK_NSIS_MUI_FINISHPAGE_RUN "sleepy.exe")
string(CONCAT CPACK_NSIS_DEFINES
  "VIProductVersion \\\"${VERYSLEEPY_FILE_VERSION_MAJOR}.${VERYSLEEPY_FILE_VERSION_MINOR}.${VERYSLEEPY_FILE_VERSION_PATCH}.${GIT_VERSION_DIRTY}\\\"\n"
  "VIAddVersionKey \\\"ProductName\\\" \\\"${VERYSLEEPY_APPNAME}\\\"\n"
  "VIAddVersionKey \\\"ProductVersion\\\" \\\"${VERYSLEEPY_VERSION}\\\"\n"
  "VIAddVersionKey \\\"CompanyName\\\" \\\"${VERYSLEEPY_VENDOR}\\\"\n"
  "VIAddVersionKey \\\"FileDescription\\\" \\\"${VERYSLEEPY_APPNAME} installer\\\"\n"
  "VIAddVersionKey \\\"FileVersion\\\" \\\"${VERYSLEEPY_VERSION}\\\"\n"
  "VIAddVersionKey \\\"OriginalFilename\\\" \\\"${VERYSLEEPY_PACKAGE_FILE_NAME}.exe\\\"\n"
  "Target amd64-unicode"
)

# set(CPACK_NSIS_EXECUTABLE_PRE_ARGUMENTS "\\\"XTarget amd64-unicode\\\"")
include(CPack)
