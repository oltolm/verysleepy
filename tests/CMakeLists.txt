# Capture tests: profile tests/spinsleep.cpp with sleepy.com and check the per-thread
# totals in the capture. Run with: ctest --test-dir <build dir> --output-on-failure
# Each run passes --test-settings: its settings go to a test key, removed at exit, not the user's.

add_executable(spinsleep spinsleep.cpp)
# Frame names come from the target's symbols; keep them and keep the loops real.
target_compile_options(spinsleep PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang>:-g -O1>)

# Loaded by spinsleep's plugin thread during the capture.
add_library(spinlib SHARED spinlib.cpp)
set_target_properties(spinlib PROPERTIES PREFIX "")
target_compile_options(spinlib PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang>:-g -O1>)
add_dependencies(spinsleep spinlib)

add_executable(capturetest capturetest.cpp)
target_compile_features(capturetest PRIVATE cxx_std_17)
target_compile_definitions(capturetest PRIVATE UNICODE _UNICODE)
target_link_libraries(capturetest PRIVATE miniz)

set(SLEEPY_TEST $<TARGET_FILE:capturetest> --sleepy $<TARGET_FILE:sleepy_com> --arg --test-settings)
set(CAPTURE_TEST ${SLEEPY_TEST} --target $<TARGET_FILE:spinsleep> --arg /t:3)

# Without /cpuonly every live thread is sampled for the whole capture.
foreach(mode run attach)
  add_test(NAME ${mode}_all_threads COMMAND ${CAPTURE_TEST} --mode ${mode}
    --out ${mode}_all_threads.sleepy
    --share spin=0.8..1.1 --share half=0.8..1.1 --share sleep1=0.8..1.1
    --share blocked=0.8..1.1 --share main=0.8..1.1 --share late=0.4..1.1
    --frame spin=spin --frame half=half --frame late=spinUnnamed
    # R32: plugin spins in a DLL loaded during the capture; the walk must get through it.
    --share plugin=0.15..1.1 --chain plugin=pluginSpin/callPlugin
    --module pluginSpin=spinlib --module callPlugin=spinsleep)

  # With /cpuonly a thread counts only while it runs. How much the busy threads get
  # depends on the machine's load, so compare them with spin rather than the duration.
  add_test(NAME ${mode}_cpuonly COMMAND ${CAPTURE_TEST} --mode ${mode} --arg /cpuonly
    --out ${mode}_cpuonly.sleepy
    --share spin=0.3..1.1 --ratio half/spin=0.3..0.8 --ratio sleep1/spin=0..0.05
    --ratio blocked/spin=0..0.05 --ratio main/spin=0..0.05 --ratio late/spin=0.3..1.1)
endforeach()

add_test(NAME run_main_thread COMMAND ${CAPTURE_TEST} --mode run --arg /mt
  --out run_main_thread.sleepy --only main --share main=0.8..1.1)

# A target that exits at once ends the run quickly. Whether it is gone before its
# symbols load (an error) or just after (an empty capture) is a race, so any exit code.
add_test(NAME run_target_exits COMMAND ${SLEEPY_TEST} --target $<TARGET_FILE:spinsleep> --target-args exit
  --mode run --out run_target_exits.sleepy --exit any --timeout 20)

# /flamegraph with /o writes folded stacks for flamegraph.pl instead of the profile file.
add_test(NAME run_flamegraph COMMAND ${CAPTURE_TEST} --mode run --arg /flamegraph
  --out run_flamegraph.txt --folded spin --folded half)

# /i with /o and /flamegraph converts a saved profile to folded stacks without capturing.
add_test(NAME convert_flamegraph COMMAND ${SLEEPY_TEST} --mode none
  --convert ${CMAKE_CURRENT_SOURCE_DIR}/golden/capture.sleepy
  --arg /flamegraph --out convert_flamegraph.txt --folded spin --folded half --timeout 60)

# The same with /i and /o naming one file: refused, and the profile is left alone.
add_test(NAME convert_flamegraph_same_file COMMAND ${SLEEPY_TEST} --mode same-file
  --convert ${CMAKE_CURRENT_SOURCE_DIR}/golden/capture.sleepy
  --arg /flamegraph --out convert_flamegraph_same_file.sleepy --exit 1 --timeout 60)

# 32-bit targets, when a 32-bit MinGW compiler is installed (MSYS2: mingw-w64-i686-gcc).
# Look beside the 64-bit compiler's MSYS2 environment (<root>/ucrt64/bin -> <root>/mingw32/bin).
get_filename_component(msys_root "${CMAKE_CXX_COMPILER}" DIRECTORY)
get_filename_component(msys_root "${msys_root}/../.." ABSOLUTE)
find_program(VERYSLEEPY_X86_CXX i686-w64-mingw32-g++ HINTS "${msys_root}/mingw32/bin")
if(VERYSLEEPY_X86_CXX)
  get_filename_component(x86_bin "${VERYSLEEPY_X86_CXX}" DIRECTORY)
  set(x86_dir "${CMAKE_CURRENT_BINARY_DIR}/x86")
  # The compiler needs its own bin directory on PATH; -static keeps the target from
  # needing it at run time.
  add_custom_command(
    OUTPUT "${x86_dir}/spinsleep.exe" "${x86_dir}/spinlib.dll"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${x86_dir}"
    COMMAND ${CMAKE_COMMAND} -E env "PATH=${x86_bin}" "${VERYSLEEPY_X86_CXX}" -g -O1 -static
            -o "${x86_dir}/spinsleep.exe" "${CMAKE_CURRENT_SOURCE_DIR}/spinsleep.cpp"
    COMMAND ${CMAKE_COMMAND} -E env "PATH=${x86_bin}" "${VERYSLEEPY_X86_CXX}" -g -O1 -static -shared
            -o "${x86_dir}/spinlib.dll" "${CMAKE_CURRENT_SOURCE_DIR}/spinlib.cpp"
    DEPENDS spinsleep.cpp spinlib.cpp
    COMMENT "Building the 32-bit test target"
    VERBATIM)
  add_custom_target(spinsleep_x86 ALL DEPENDS "${x86_dir}/spinsleep.exe" "${x86_dir}/spinlib.dll")

  # R31: under /r a 32-bit target is held until its own loader has run, so its
  # modules are all there when symbols load.
  foreach(mode run attach)
    add_test(NAME ${mode}_x86 COMMAND ${SLEEPY_TEST} --target "${x86_dir}/spinsleep.exe" --arg /t:3
      --mode ${mode} --out ${mode}_x86.sleepy
      --share spin=0.8..1.1 --share half=0.8..1.1 --share plugin=0.15..1.1
      --frame spin=spin --frame sleep1=sleep1 --frame blocked=blocked
      --chain plugin=pluginSpin/callPlugin --module pluginSpin=spinlib --module callPlugin=spinsleep)
  endforeach()
endif()

# R05: a zero time limit is rejected, on stderr rather than in a dialog that would
# block an unattended run (the short timeout catches the dialog).
add_test(NAME rejects_zero_time_limit COMMAND ${SLEEPY_TEST} --mode none --arg /t:0 --out unused.sleepy
  --exit 255 --timeout 15)

# R41, R43: options that would profile something other than what was asked for.
add_test(NAME rejects_malformed_thread COMMAND ${SLEEPY_TEST} --mode none --arg /a:1 --arg /thread:1234,
  --out unused.sleepy --exit 255 --timeout 15)
add_test(NAME rejects_thread_without_attach COMMAND ${SLEEPY_TEST} --target $<TARGET_FILE:spinsleep> --mode run
  --arg /thread:1234 --out unused.sleepy --exit 255 --timeout 15)
add_test(NAME rejects_run_with_attach COMMAND ${SLEEPY_TEST} --target $<TARGET_FILE:spinsleep> --mode run
  --arg /a:1 --out unused.sleepy --exit 255 --timeout 15)

# Each test profiles a busy target; running them side by side skews the shares.
get_property(capture_tests DIRECTORY PROPERTY TESTS)
set_tests_properties(${capture_tests} PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)

# The GUI's base layer (arenas, strings, containers) and its command line, on their own.
add_executable(basetest basetest.c ${PROJECT_SOURCE_DIR}/src/base/base.c ${PROJECT_SOURCE_DIR}/src/gui/cmdline.c)
set_target_properties(basetest PROPERTIES C_STANDARD 23 C_STANDARD_REQUIRED ON)
target_include_directories(basetest PRIVATE ${PROJECT_SOURCE_DIR}/src/gui ${PROJECT_SOURCE_DIR}/src/core)
target_compile_definitions(basetest PRIVATE UNICODE _UNICODE)
target_compile_options(basetest PRIVATE -Wall -Wextra -fsanitize=bounds -fsanitize-undefined-trap-on-error)
add_test(NAME gui_base COMMAND basetest)

# The immediate-mode widget layer, with the fiber dispatcher it runs on.
add_executable(uitest WIN32 uitest.c ${PROJECT_SOURCE_DIR}/src/base/base.c ${PROJECT_SOURCE_DIR}/src/gui/fiber.c
  ${PROJECT_SOURCE_DIR}/src/gui/ui.c ${PROJECT_SOURCE_DIR}/src/gui/clay.c)
set_target_properties(uitest PROPERTIES C_STANDARD 23 C_STANDARD_REQUIRED ON)
target_include_directories(uitest PRIVATE ${PROJECT_SOURCE_DIR}/src/gui ${PROJECT_SOURCE_DIR}/src/core
  ${PROJECT_SOURCE_DIR}/thirdparty/clay)
target_compile_definitions(uitest PRIVATE UNICODE _UNICODE)
target_compile_options(uitest PRIVATE -Wall -Wextra -fsanitize=bounds -fsanitize-undefined-trap-on-error)
target_link_options(uitest PRIVATE -mconsole)
target_link_libraries(uitest PRIVATE comctl32 uxtheme ole32 gdi32 user32)
add_test(NAME gui_ui COMMAND uitest)

# The C API, called from C. It sits beside dbghelpdr.dll, which it loads by name.
add_executable(apitest apitest.c)
set_target_properties(apitest PROPERTIES
  C_STANDARD 23 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
target_compile_options(apitest PRIVATE -Wall -Wextra -fsanitize=bounds -fsanitize-undefined-trap-on-error)
target_link_libraries(apitest PRIVATE sleepycore)
add_dependencies(apitest spinsleep sleepy stage_mgwhelp)
add_test(NAME api_c COMMAND apitest $<TARGET_FILE:spinsleep>)
set_tests_properties(api_c PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE)

# The capture model's results for a fixed capture (golden/capture.sleepy): every query and the
# exports, compared with golden/*. After a deliberate change, run it with --update and review the diff.
add_executable(goldentest goldentest.c)
set_target_properties(goldentest PROPERTIES
  C_STANDARD 23 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF
  RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
target_compile_options(goldentest PRIVATE -Wall -Wextra -fsanitize=bounds -fsanitize-undefined-trap-on-error)
target_link_libraries(goldentest PRIVATE sleepycore)
add_dependencies(goldentest stage_mgwhelp)
add_test(NAME golden COMMAND goldentest ${CMAKE_CURRENT_SOURCE_DIR}/golden/capture.sleepy
  ${CMAKE_CURRENT_SOURCE_DIR}/golden)

# dbghelpdr.dll's answers for the committed modules in dbghelp/ (rebuilt by dbghelp/build.ps1),
# compared with dbghelp/*.txt. After a deliberate change, run it with --update and review the diff.
add_executable(dbghelptest dbghelptest.c)
set_target_properties(dbghelptest PROPERTIES C_STANDARD 23 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
target_compile_options(dbghelptest PRIVATE -Wall -Wextra -fsanitize=bounds -fsanitize-undefined-trap-on-error)
add_dependencies(dbghelptest sleepy stage_mgwhelp)
add_test(NAME dbghelp COMMAND dbghelptest ${PROJECT_BINARY_DIR}/dbghelpdr.dll ${CMAKE_CURRENT_SOURCE_DIR}/dbghelp)
