# Runs region-tidy (thirdparty/region-tidy) over this project's own C files, as a build's
# compile_commands.json lists them. The build's region-tidy and region-tidy-suggest targets run it:
#
#   cmake -D REGION_TIDY=<exe> -D CLANG=<clang> -D SOURCE_DIR=<checkout> -D BUILD_DIR=<build>
#         [-D MODE=suggest] [-D FIXES=<yaml>] -P cmake/region-tidy.cmake
#
# MODE check, the default, runs the region checks and fails on a warning. MODE suggest reports the
# marks unmarked fields want, merged across files, and writes them to FIXES, if given, for
# clang-apply-replacements.

if(NOT MODE)
  set(MODE check)
endif()

if(NOT EXISTS "${BUILD_DIR}/compile_commands.json")
  message(FATAL_ERROR "region-tidy: ${BUILD_DIR} has no compile_commands.json "
    "(CMAKE_EXPORT_COMPILE_COMMANDS)")
endif()

file(READ "${BUILD_DIR}/compile_commands.json" commands)
string(JSON count LENGTH "${commands}")
math(EXPR last "${count} - 1")
set(files)
set(entries "")

foreach(i RANGE ${last})
  string(JSON file GET "${commands}" ${i} file)
  file(TO_CMAKE_PATH "${file}" file)
  string(FIND "${file}" "${SOURCE_DIR}/" inside)
  string(FIND "${file}" "${SOURCE_DIR}/thirdparty/" vendored)

  if(file MATCHES "\\.c$" AND inside EQUAL 0 AND NOT vendored EQUAL 0 AND NOT file IN_LIST files)
    list(APPEND files "${file}")
    string(JSON entry GET "${commands}" ${i})

    if(NOT entries STREQUAL "")
      string(APPEND entries ",\n")
    endif()

    string(APPEND entries "${entry}")
  endif()
endforeach()

# region-tidy runs every command a database has for a file; a file several targets build is
# checked once, with its first.
set(database "${BUILD_DIR}/region-tidy-database")
file(WRITE "${database}/compile_commands.json" "[\n${entries}\n]\n")

# region-tidy parses with the Clang it links, whose headers are where that clang has them; its
# DLLs are beside it.
execute_process(
  COMMAND "${CLANG}" -print-resource-dir
  OUTPUT_VARIABLE resource
  OUTPUT_STRIP_TRAILING_WHITESPACE
  COMMAND_ERROR_IS_FATAL ANY
)
cmake_path(GET CLANG PARENT_PATH bin)
set(ENV{PATH} "${bin};$ENV{PATH}")

# This project's names for what the checker knows: see thirdparty/region-tidy/RegionCheck.cpp.
set(options
  "{key: regions.ProjectRoot, value: '${SOURCE_DIR}'}"
  "{key: regions-unmarked.ProjectRoot, value: '${SOURCE_DIR}'}"
  "{key: regions-stale.ProjectRoot, value: '${SOURCE_DIR}'}"
  "{key: VendorDirectory, value: thirdparty}"
  "{key: ArenaType, value: Arena}"
  "{key: ScopeType, value: ArenaScope}"
  "{key: ScratchBegin, value: scratch_begin}"
  "{key: EmptyingFunctions, value: arena_release}"
  "{key: UnmarkedIsOwner, value: true}"
  "{key: regions.InMark, value: 'REGION_IN({})'}"
  "{key: regions.HostMark, value: REGION_HOST}"
)
cmake_host_system_information(RESULT cores QUERY NUMBER_OF_LOGICAL_CORES)
set(parse
  "--extra-arg=-resource-dir=${resource}"
  --extra-arg=-Wno-unknown-warning-option
  -p "${database}"
  -j "${cores}"
)

if(MODE STREQUAL "check")
  set(checks "--checks=-*,regions,regions-unmarked,regions-stale" "--warnings-as-errors=regions*")
elseif(MODE STREQUAL "suggest")
  set(checks "--checks=-*,regions")
  set(suggestions "${BUILD_DIR}/region-tidy-suggestions")
  file(REMOVE_RECURSE "${suggestions}")
  list(APPEND options
    "{key: regions.Suggest, value: true}"
    "{key: regions.SuggestionsDirectory, value: '${suggestions}'}"
  )
else()
  message(FATAL_ERROR "region-tidy: MODE is check or suggest, not ${MODE}")
endif()

# What each file's calls give the functions other files define: a run reads what the last one
# wrote and writes what it learns, until one writes what it read. That run's report stands.
set(given "${BUILD_DIR}/region-tidy-given")
file(REMOVE_RECURSE "${given}")
file(MAKE_DIRECTORY "${given}")
list(APPEND options
  "{key: regions.GivenDirectory, value: '${given}/read'}"
  "{key: regions.LearnedDirectory, value: '${given}/written'}"
  "{key: regions-stale.GivenDirectory, value: '${given}/read'}"
  "{key: regions-stale.LearnedDirectory, value: '${given}/written'}"
)
list(JOIN options ", " joined)

foreach(pass RANGE 1 8)
  file(REMOVE_RECURSE "${given}/written")
  execute_process(
    COMMAND "${REGION_TIDY}" --quiet ${checks} "--config={CheckOptions: [${joined}]}" ${parse} ${files}
    OUTPUT_FILE "${given}/report"
    ERROR_FILE "${given}/report"
    RESULT_VARIABLE result
  )

  foreach(side read written)
    file(GLOB learned "${given}/${side}/*.given")
    set(${side} "")

    foreach(one IN LISTS learned)
      file(READ "${one}" text)
      string(APPEND ${side} "${text}")
    endforeach()
  endforeach()

  if(written STREQUAL read)
    break()
  endif()

  file(REMOVE_RECURSE "${given}/read")
  file(RENAME "${given}/written" "${given}/read")
endforeach()

execute_process(COMMAND "${CMAKE_COMMAND}" -E cat "${given}/report")

if(NOT result EQUAL 0)
  message(FATAL_ERROR "region-tidy: the region checks failed")
endif()

if(MODE STREQUAL "suggest")
  set(merge "${REGION_TIDY}" "--merge-suggestions=${suggestions}")

  if(FIXES)
    list(APPEND merge "--export-fixes=${FIXES}")
  endif()

  execute_process(COMMAND ${merge} COMMAND_ERROR_IS_FATAL ANY)
endif()
