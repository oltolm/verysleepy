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
  "{key: RewindFunctions, value: 'arena_reset:0:1\;arena_release:0'}"
  "{key: MarkFunctions, value: 'arena_mark:0'}"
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

# The facts in a directory's .given files that changed from another's, by the check that reads
# them and the name of the function they are about, `regions.name` or `stale.name`: each line is
# `kind<TAB>name...`, G and E the regions check's, M, W, R and O regions-stale's.
function(changed_facts before after out)
  foreach(side before after)
    file(GLOB learned "${${side}}/*.given")
    set(names_${side} "")

    foreach(one IN LISTS learned)
      file(STRINGS "${one}" lines)

      foreach(line IN LISTS lines)
        if(line MATCHES "^([A-Z])\t([^\t]+)")
          set(kind "${CMAKE_MATCH_1}")
          set(name "${CMAKE_MATCH_2}")

          if(kind STREQUAL "G" OR kind STREQUAL "E")
            set(name "regions.${name}")
          else()
            set(name "stale.${name}")
          endif()

          string(APPEND ${side}_${name} "${line}\n")
          list(APPEND names_${side} "${name}")
        endif()
      endforeach()
    endforeach()
  endforeach()

  set(names ${names_before} ${names_after})
  list(REMOVE_DUPLICATES names)
  set(changed "")

  foreach(name IN LISTS names)
    if(NOT "${before_${name}}" STREQUAL "${after_${name}}")
      list(APPEND changed "${name}")
    endif()
  endforeach()

  set(${out} "${changed}" PARENT_SCOPE)
endfunction()

# The files whose .uses in dir name one of the functions changed: `F<TAB>path`, then the names
# whose facts the file read, a -stale.uses regions-stale's and a .uses the regions check's.
function(files_reading dir changed_list out)
  file(GLOB uses "${dir}/*.uses")
  set(hit "")

  foreach(one IN LISTS uses)
    file(STRINGS "${one}" lines)
    list(POP_FRONT lines first)
    string(REGEX REPLACE "^F\t" "" path "${first}")

    if(one MATCHES "-stale\\.uses$")
      set(check stale)
    else()
      set(check regions)
    endif()

    foreach(name IN LISTS lines)
      if("${check}.${name}" IN_LIST ${changed_list})
        string(TOLOWER "${path}" path)
        list(APPEND hit "${path}")
        break()
      endif()
    endforeach()
  endforeach()

  set(again "")

  foreach(file IN LISTS files)
    string(TOLOWER "${file}" lower)

    if(lower IN_LIST hit)
      list(APPEND again "${file}")
    endif()
  endforeach()

  set(${out} "${again}" PARENT_SCOPE)
endfunction()

# What each file's calls give the functions other files define, and what those do: a run reads
# what the last one wrote and writes what it learns. After the first, a run takes only the
# files that read a fact the last one changed; the others keep their output and their report,
# which hold while nothing they read changes. When no fact changes, the reports stand.
set(given "${BUILD_DIR}/region-tidy-given")
set(reports "${BUILD_DIR}/region-tidy-reports")
file(REMOVE_RECURSE "${given}" "${reports}")
file(MAKE_DIRECTORY "${given}/read" "${given}/written")
list(APPEND options
  "{key: regions.GivenDirectory, value: '${given}/read'}"
  "{key: regions.LearnedDirectory, value: '${given}/written'}"
  "{key: regions-stale.GivenDirectory, value: '${given}/read'}"
  "{key: regions-stale.LearnedDirectory, value: '${given}/written'}"
)
list(JOIN options ", " joined)
set(run ${files})

foreach(pass RANGE 1 8)
  execute_process(
    COMMAND "${REGION_TIDY}" --quiet ${checks} "--config={CheckOptions: [${joined}]}" ${parse}
            "--reports=${reports}" ${run}
    OUTPUT_FILE "${given}/report"
    ERROR_FILE "${given}/report"
    RESULT_VARIABLE result
  )
  changed_facts("${given}/read" "${given}/written" changed)

  if(NOT changed)
    break()
  endif()

  files_reading("${given}/written" changed run)

  if(NOT run)
    break()
  endif()

  file(REMOVE_RECURSE "${given}/read")
  file(COPY "${given}/written/" DESTINATION "${given}/read")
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
