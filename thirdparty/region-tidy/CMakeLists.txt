# region-tidy, the region checker (CODING 5): its own project, built with
# the clang it checks for, against that clang's libraries.
#
#   cmake -S third_party/region-tidy -B build/region-tidy -G Ninja \
#         -DCMAKE_CXX_COMPILER=C:/msys64/clang64/bin/clang++.exe
#   cmake --build build/region-tidy
cmake_minimum_required(VERSION 3.20)
project(region-tidy CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Clang REQUIRED CONFIG)

add_executable(region-tidy main.cpp Project.cpp RegionCheck.cpp StaleCheck.cpp)
target_include_directories(region-tidy PRIVATE ${CLANG_INCLUDE_DIRS}
                                            ${LLVM_INCLUDE_DIRS})
target_compile_options(region-tidy PRIVATE -fno-rtti -Wall -Wextra)
target_link_libraries(region-tidy PRIVATE clangTidyMain clangTidy clangTidyUtils)

include(CTest)

if(BUILD_TESTING)
    set(REGION_TIDY_TEST_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/test/project")
    set(REGION_TIDY_TEST_CONFIG
        "--config={CheckOptions: [{key: regions-unmarked.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}]}")

    add_test(NAME root_checks_inside
        COMMAND region-tidy "--checks=-*,regions-unmarked"
                "${REGION_TIDY_TEST_CONFIG}"
                "${REGION_TIDY_TEST_ROOT}/unmarked.c" -- -std=c11)
    set_tests_properties(root_checks_inside PROPERTIES
        PASS_REGULAR_EXPRESSION "does not say where it points")

    add_test(NAME batch_checks_arena
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}]}"
                "${REGION_TIDY_TEST_ROOT}/batch_wrong.c" -- -std=c11)
    set_tests_properties(batch_checks_arena PROPERTIES
        PASS_REGULAR_EXPRESSION "marked as in.*but is made")

    # A scope on the arena a field is kept in is reported; one on an arena
    # nothing is kept in is not.
    add_test(NAME scope_checks_kept
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}]}"
                "${REGION_TIDY_TEST_ROOT}/scope_wrong.c" -- -std=c11)
    set_tests_properties(scope_checks_kept PROPERTIES
        PASS_REGULAR_EXPRESSION "scope_wrong.c:28:[0-9]+: warning: a scratch scope on .*'owner.log' is kept"
        FAIL_REGULAR_EXPRESSION "scope_wrong.c:37:")

    add_test(NAME provenance_checks_instances
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}]}"
                "${REGION_TIDY_TEST_ROOT}/provenance_wrong.c" -- -std=c11)
    set_tests_properties(provenance_checks_instances PROPERTIES
        PASS_REGULAR_EXPRESSION "provenance_wrong.c:33:19: warning:.*'to.arena'.*'from.arena'"
        FAIL_REGULAR_EXPRESSION "provenance_wrong.c:37:")

    add_test(NAME provenance_checks_conditional_join
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}]}"
                "${REGION_TIDY_TEST_ROOT}/provenance_wrong.c" -- -std=c11)
    set_tests_properties(provenance_checks_conditional_join PROPERTIES
        PASS_REGULAR_EXPRESSION "provenance_wrong.c:49:19: warning:.*context.*tick")

    add_test(NAME provenance_checks_branch_join
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}]}"
                "${REGION_TIDY_TEST_ROOT}/provenance_wrong.c" -- -std=c11)
    set_tests_properties(provenance_checks_branch_join PROPERTIES
        PASS_REGULAR_EXPRESSION "provenance_wrong.c:66:19: warning:.*context.*tick")

    add_test(NAME provenance_rejects_unknown
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}]}"
                "${REGION_TIDY_TEST_ROOT}/provenance_wrong.c" -- -std=c11)
    set_tests_properties(provenance_rejects_unknown PROPERTIES
        PASS_REGULAR_EXPRESSION "provenance_wrong.c:25:19: warning: cannot place memory stored in 'value'")

    # A marked local is held to its mark at each value given it.
    add_test(NAME provenance_checks_marked_local
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}]}"
                "${REGION_TIDY_TEST_ROOT}/provenance_wrong.c" -- -std=c11)
    set_tests_properties(provenance_checks_marked_local PROPERTIES
        PASS_REGULAR_EXPRESSION "provenance_wrong.c:76:[0-9]+: warning: 'value' says it points into.*context.*tick")

    # An element of a marked array field is where the mark says.
    add_test(NAME provenance_places_marked_element
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}]}"
                "${REGION_TIDY_TEST_ROOT}/provenance_wrong.c" -- -std=c11)
    set_tests_properties(provenance_places_marked_element PROPERTIES
        PASS_REGULAR_EXPRESSION "provenance_wrong.c:25:"
        FAIL_REGULAR_EXPRESSION "provenance_wrong.c:89:")

    # A literal's fields are stores, checked as assignments are.
    set(REGION_TIDY_LITERAL
        "--config={CheckOptions: [{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}]}"
        "${REGION_TIDY_TEST_ROOT}/literal_wrong.c" -- -std=c11)

    add_test(NAME literal_checks_instances
        COMMAND region-tidy "--checks=-*,regions" ${REGION_TIDY_LITERAL})
    set_tests_properties(literal_checks_instances PROPERTIES
        PASS_REGULAR_EXPRESSION "literal_wrong.c:41:[0-9]+: warning:.*'to.arena'.*'from.arena'"
        FAIL_REGULAR_EXPRESSION "literal_wrong.c:(4[5-9]|5[0-2]):")

    add_test(NAME literal_rejects_unknown
        COMMAND region-tidy "--checks=-*,regions" ${REGION_TIDY_LITERAL})
    set_tests_properties(literal_rejects_unknown PROPERTIES
        PASS_REGULAR_EXPRESSION "literal_wrong.c:57:[0-9]+: warning: cannot place memory stored in 'value'")

    add_test(NAME literal_checks_nested
        COMMAND region-tidy "--checks=-*,regions" ${REGION_TIDY_LITERAL})
    set_tests_properties(literal_checks_nested PROPERTIES
        PASS_REGULAR_EXPRESSION "literal_wrong.c:65:[0-9]+: warning:.*context.*tick")

    add_test(NAME literal_hands_out_scratch
        COMMAND region-tidy "--checks=-*,regions" ${REGION_TIDY_LITERAL})
    set_tests_properties(literal_hands_out_scratch PROPERTIES
        PASS_REGULAR_EXPRESSION "literal_wrong.c:74:[0-9]+: warning: hands what a scratch scope holds out through 'h'")

    add_test(NAME literal_local_unchecked
        COMMAND region-tidy "--checks=-*,regions" ${REGION_TIDY_LITERAL})
    set_tests_properties(literal_local_unchecked PROPERTIES
        PASS_REGULAR_EXPRESSION "literal_wrong.c:41:"
        FAIL_REGULAR_EXPRESSION "literal_wrong.c:8[0-9]:")

    # A field in the arena a handle beside it names.
    set(REGION_TIDY_HANDLE
        "--config={CheckOptions: [{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}]}"
        "${REGION_TIDY_TEST_ROOT}/handle_wrong.c" -- -std=c11)

    add_test(NAME handle_checks_source
        COMMAND region-tidy "--checks=-*,regions" ${REGION_TIDY_HANDLE})
    set_tests_properties(handle_checks_source PROPERTIES
        PASS_REGULAR_EXPRESSION "handle_wrong.c:39:[0-9]+: warning: 'items' is in the region 'g.arena' names, but is given memory in the param:other's region"
        FAIL_REGULAR_EXPRESSION "handle_wrong.c:(1[0-9]|2[0-9]|3[0-4]):")

    add_test(NAME handle_joins_arms
        COMMAND region-tidy "--checks=-*,regions" ${REGION_TIDY_HANDLE})
    set_tests_properties(handle_joins_arms PROPERTIES
        PASS_REGULAR_EXPRESSION "handle_wrong.c:50:[0-9]+: warning: 'items' is in one of")

    # A parameter of a function only this file calls is what its callers
    # give it.
    set(REGION_TIDY_GIVEN
        "--config={CheckOptions: [{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}]}"
        "${REGION_TIDY_TEST_ROOT}/given_wrong.c" -- -std=c11)

    add_test(NAME given_from_callers
        COMMAND region-tidy "--checks=-*,regions" ${REGION_TIDY_GIVEN})
    set_tests_properties(given_from_callers PROPERTIES
        PASS_REGULAR_EXPRESSION "given_wrong.c:30:[0-9]+: warning: 'items' is in the region 'g.arena' names, but is given memory in one of"
        FAIL_REGULAR_EXPRESSION "given_wrong.c:(17|59):")

    add_test(NAME given_not_when_escaping
        COMMAND region-tidy "--checks=-*,regions" ${REGION_TIDY_GIVEN})
    set_tests_properties(given_not_when_escaping PROPERTIES
        PASS_REGULAR_EXPRESSION "given_wrong.c:44:[0-9]+: warning: 'items' is in the region 'g.arena' names, but is given memory in the param:a's region")

    # The context, named.
    add_test(NAME vocabulary_context
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}, {key: ContextType, value: world}]}"
                "${REGION_TIDY_TEST_ROOT}/context.c" -- -std=c11)
    set_tests_properties(vocabulary_context PROPERTIES
        PASS_REGULAR_EXPRESSION "context.c:25:[0-9]+: warning: 'kept' is in the context's region, but is given memory in the tick's region"
        FAIL_REGULAR_EXPRESSION "context.c:19:")

    # A store into a local struct, checked where the struct is copied to.
    set(REGION_TIDY_LOCAL
        "--config={CheckOptions: [{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}]}"
        "${REGION_TIDY_TEST_ROOT}/local_wrong.c" -- -std=c11)

    add_test(NAME local_checked_when_copied
        COMMAND region-tidy "--checks=-*,regions" ${REGION_TIDY_LOCAL})
    set_tests_properties(local_checked_when_copied PROPERTIES
        PASS_REGULAR_EXPRESSION "local_wrong.c:25:[0-9]+: warning: 'value' is in the region 'to.arena' owns, but is given memory in the region 'from.arena' owns"
        FAIL_REGULAR_EXPRESSION "local_wrong.c:(35|66):")

    add_test(NAME local_through_local
        COMMAND region-tidy "--checks=-*,regions" ${REGION_TIDY_LOCAL})
    set_tests_properties(local_through_local PROPERTIES
        PASS_REGULAR_EXPRESSION "local_wrong.c:44:[0-9]+: warning: 'value' is in the context's region, but is given memory in the param:tick's region")

    add_test(NAME local_returned
        COMMAND region-tidy "--checks=-*,regions" ${REGION_TIDY_LOCAL})
    set_tests_properties(local_returned PROPERTIES
        PASS_REGULAR_EXPRESSION "local_wrong.c:57:[0-9]+: warning: 'value' is in the context's region, but is given memory in the param:tick's region")

    # What other files' calls give a function: learned in one run, used in
    # the next.
    set(REGION_TIDY_GIVEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/given")
    set(REGION_TIDY_CROSS "{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}, {key: regions.GivenDirectory, value: '${REGION_TIDY_GIVEN_DIR}'}")

    add_test(NAME cross_learn
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [${REGION_TIDY_CROSS}, {key: regions.LearnOnly, value: true}]}"
                "${REGION_TIDY_TEST_ROOT}/cross/a.c" "${REGION_TIDY_TEST_ROOT}/cross/b.c" -- -std=c11)
    set_tests_properties(cross_learn PROPERTIES
        FIXTURES_SETUP given
        FAIL_REGULAR_EXPRESSION "warning:")

    add_test(NAME cross_given
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [${REGION_TIDY_CROSS}]}"
                "${REGION_TIDY_TEST_ROOT}/cross/a.c" -- -std=c11)
    set_tests_properties(cross_given PROPERTIES
        FIXTURES_REQUIRED given
        PASS_REGULAR_EXPRESSION "cross/a.c:14:[0-9]+: warning: 'items' is in the region 'g.arena' names, but is given memory in the param:a's region"
        FAIL_REGULAR_EXPRESSION "cross/a.c:7:")

    # Written elsewhere: a run does not read back what it learns, even from
    # a file it ran earlier; the next run does.
    set(REGION_TIDY_LEARNED_DIR "${CMAKE_CURRENT_BINARY_DIR}/learned")

    add_test(NAME learned_not_read_back
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}, {key: regions.GivenDirectory, value: '${REGION_TIDY_LEARNED_DIR}/read'}, {key: regions.LearnedDirectory, value: '${REGION_TIDY_LEARNED_DIR}/written'}]}"
                "${REGION_TIDY_TEST_ROOT}/cross/b.c" "${REGION_TIDY_TEST_ROOT}/cross/a.c" -- -std=c11)
    set_tests_properties(learned_not_read_back PROPERTIES
        FIXTURES_SETUP learned
        PASS_REGULAR_EXPRESSION "cross/a.c:7:")

    add_test(NAME learned_read_next
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}, {key: regions.GivenDirectory, value: '${REGION_TIDY_LEARNED_DIR}/written'}]}"
                "${REGION_TIDY_TEST_ROOT}/cross/a.c" -- -std=c11)
    set_tests_properties(learned_read_next PROPERTIES
        FIXTURES_REQUIRED learned
        PASS_REGULAR_EXPRESSION "cross/a.c:14:"
        FAIL_REGULAR_EXPRESSION "cross/a.c:7:")

    # regions-stale: a pointer into a container's storage, read after the
    # storage may have moved.
    set(REGION_TIDY_STALE
        "--config={CheckOptions: [{key: regions-stale.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}]}"
        "${REGION_TIDY_TEST_ROOT}/stale_wrong.c" -- -std=gnu11)

    add_test(NAME stale_after_push
        COMMAND region-tidy "--checks=-*,regions-stale" ${REGION_TIDY_STALE})
    set_tests_properties(stale_after_push PROPERTIES
        PASS_REGULAR_EXPRESSION "stale_wrong.c:22:[0-9]+: warning: 'first' may point into the storage 'list->items' had before it moved"
        FAIL_REGULAR_EXPRESSION "stale_wrong.c:(31|40|114):")

    add_test(NAME stale_local_list
        COMMAND region-tidy "--checks=-*,regions-stale" ${REGION_TIDY_STALE})
    set_tests_properties(stale_local_list PROPERTIES
        PASS_REGULAR_EXPRESSION "stale_wrong.c:51:[0-9]+: warning: 'top' may point into the storage 'list.items'")

    add_test(NAME stale_through_calls
        COMMAND region-tidy "--checks=-*,regions-stale" ${REGION_TIDY_STALE})
    set_tests_properties(stale_through_calls PROPERTIES
        PASS_REGULAR_EXPRESSION "stale_wrong.c:75:[0-9]+: warning: 'first'.*stale_wrong.c:83:[0-9]+: warning: 's'.*stale_wrong.c:92:[0-9]+: warning: 's'")

    add_test(NAME stale_on_one_path
        COMMAND region-tidy "--checks=-*,regions-stale" ${REGION_TIDY_STALE})
    set_tests_properties(stale_on_one_path PROPERTIES
        PASS_REGULAR_EXPRESSION "stale_wrong.c:103:[0-9]+: warning: 'first'")

    # A pointer into arena memory, read after the arena may have been rewound.
    set(REGION_TIDY_REWIND
        "--config={CheckOptions: [{key: regions-stale.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}, {key: RewindFunctions, value: 'arena_reset:0:1;arena_release:0'}, {key: MarkFunctions, value: 'arena_mark:0'}]}"
        "${REGION_TIDY_TEST_ROOT}/rewind_wrong.c" -- -std=gnu11)

    add_test(NAME rewind_after_reset
        COMMAND region-tidy "--checks=-*,regions-stale" ${REGION_TIDY_REWIND})
    set_tests_properties(rewind_after_reset PROPERTIES
        PASS_REGULAR_EXPRESSION "rewind_wrong.c:24:[0-9]+: warning: 'p' may point into '\\*a', rewound since"
        FAIL_REGULAR_EXPRESSION "rewind_wrong.c:(42|58|85|113):")

    add_test(NAME rewind_to_mark
        COMMAND region-tidy "--checks=-*,regions-stale" ${REGION_TIDY_REWIND})
    set_tests_properties(rewind_to_mark PROPERTIES
        PASS_REGULAR_EXPRESSION "rewind_wrong.c:33:[0-9]+: warning: 'p'.*rewind_wrong.c:50:[0-9]+: warning: 'p'")

    add_test(NAME rewind_scope_end
        COMMAND region-tidy "--checks=-*,regions-stale" ${REGION_TIDY_REWIND})
    set_tests_properties(rewind_scope_end PROPERTIES
        PASS_REGULAR_EXPRESSION "rewind_wrong.c:70:[0-9]+: warning: 'p'.*note: '\\*a' may be rewound where 's' goes out of scope")

    add_test(NAME rewind_string
        COMMAND region-tidy "--checks=-*,regions-stale" ${REGION_TIDY_REWIND})
    set_tests_properties(rewind_string PROPERTIES
        PASS_REGULAR_EXPRESSION "rewind_wrong.c:96:[0-9]+: warning: 's.chars'.*rewind_wrong.c:105:[0-9]+: warning: 's.chars'")

    # A container's storage, in the arena its arena handle must point to.
    set(REGION_TIDY_ARENA_LIST
        "--config={CheckOptions: [{key: regions-stale.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}, {key: RewindFunctions, value: 'arena_reset:0:1;arena_release:0'}, {key: MarkFunctions, value: 'arena_mark:0'}]}"
        "${REGION_TIDY_TEST_ROOT}/arena_list_wrong.c" -- -std=gnu11)

    add_test(NAME rewind_list
        COMMAND region-tidy "--checks=-*,regions-stale" ${REGION_TIDY_ARENA_LIST})
    set_tests_properties(rewind_list PROPERTIES
        PASS_REGULAR_EXPRESSION "arena_list_wrong.c:33:[0-9]+: warning: 'p' may point into '\\*a'.*arena_list_wrong.c:44:[0-9]+: warning: 'p'.*arena_list_wrong.c:52:[0-9]+: warning: 'p' may point into '\\*xs->arena'"
        FAIL_REGULAR_EXPRESSION "arena_list_wrong.c:(74|85|93|109):")

    add_test(NAME rewind_table_init
        COMMAND region-tidy "--checks=-*,regions-stale" ${REGION_TIDY_ARENA_LIST})
    set_tests_properties(rewind_table_init PROPERTIES
        PASS_REGULAR_EXPRESSION "arena_list_wrong.c:62:[0-9]+: warning: 'p' may point into '\\*a'")

    set(REGION_TIDY_ALIAS_DIR "${CMAKE_CURRENT_BINARY_DIR}/alias-given")
    set(REGION_TIDY_ALIAS
        "--config={CheckOptions: [{key: regions-stale.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}, {key: RewindFunctions, value: 'arena_reset:0:1'}, {key: regions-stale.GivenDirectory, value: '${REGION_TIDY_ALIAS_DIR}'}]}")

    add_test(NAME alias_learn
        COMMAND region-tidy "--checks=-*,regions-stale" ${REGION_TIDY_ALIAS}
                "${REGION_TIDY_TEST_ROOT}/alias/table.c" -- -std=c11)
    set_tests_properties(alias_learn PROPERTIES
        FIXTURES_SETUP alias_given
        FAIL_REGULAR_EXPRESSION "warning:")

    add_test(NAME alias_given
        COMMAND region-tidy "--checks=-*,regions-stale" ${REGION_TIDY_ALIAS}
                "${REGION_TIDY_TEST_ROOT}/alias/use.c" -- -std=c11)
    set_tests_properties(alias_given PROPERTIES
        FIXTURES_REQUIRED alias_given
        PASS_REGULAR_EXPRESSION "alias/use.c:10:[0-9]+: warning: 'p' may point into '\\*a'")

    # What other files' functions do: learned in one run, used in the next.
    set(REGION_TIDY_STALE_DIR "${CMAKE_CURRENT_BINARY_DIR}/stale-given")

    add_test(NAME stale_cross_learn
        COMMAND region-tidy "--checks=-*,regions-stale"
                "--config={CheckOptions: [{key: regions-stale.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}, {key: regions-stale.GivenDirectory, value: '${REGION_TIDY_STALE_DIR}'}]}"
                "${REGION_TIDY_TEST_ROOT}/stale/a.c" -- -std=c11)
    set_tests_properties(stale_cross_learn PROPERTIES
        FIXTURES_SETUP stale_given
        FAIL_REGULAR_EXPRESSION "warning:")

    add_test(NAME stale_cross_given
        COMMAND region-tidy "--checks=-*,regions-stale"
                "--config={CheckOptions: [{key: regions-stale.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}, {key: regions-stale.GivenDirectory, value: '${REGION_TIDY_STALE_DIR}'}]}"
                "${REGION_TIDY_TEST_ROOT}/stale/b.c" -- -std=c11)
    set_tests_properties(stale_cross_given PROPERTIES
        FIXTURES_REQUIRED stale_given
        PASS_REGULAR_EXPRESSION "stale/b.c:9:[0-9]+: warning: 'first' may point into the storage 'list->items'")

    add_test(NAME root_ignores_outside
        COMMAND region-tidy "--checks=-*,regions-unmarked"
                "--warnings-as-errors=regions*"
                "--config={CheckOptions: [{key: regions-unmarked.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}/elsewhere'}]}"
                "${REGION_TIDY_TEST_ROOT}/unmarked.c" -- -std=c11)

    add_test(NAME root_ignores_third_party
        COMMAND region-tidy "--checks=-*,regions-unmarked"
                "--warnings-as-errors=regions*" "${REGION_TIDY_TEST_CONFIG}"
                "${REGION_TIDY_TEST_ROOT}/third_party/unmarked.c" -- -std=c11)

    # A project's own names (vocabulary.c): its arena type, held by value
    # too, its scope struct and its scratch.
    set(REGION_TIDY_VOCABULARY
        "{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}, {key: regions-unmarked.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}, {key: ArenaType, value: Arena}, {key: ScopeType, value: ArenaScope}, {key: ScratchBegin, value: scratch_begin}")

    # Suggest: a mark for each unmarked field whose stores agree.
    add_test(NAME suggest_own_region
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [${REGION_TIDY_VOCABULARY}, {key: regions.Suggest, value: true}]}"
                "${REGION_TIDY_TEST_ROOT}/vocabulary.c" -- -std=c11)
    set_tests_properties(suggest_own_region PROPERTIES
        PASS_REGULAR_EXPRESSION "vocabulary.c:27:[0-9]+: warning: 'name' in 'model' points into its struct's own region 'arena': mark it NG_IN\\(arena\\)")

    add_test(NAME suggest_owner
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [${REGION_TIDY_VOCABULARY}, {key: regions.Suggest, value: true}]}"
                "${REGION_TIDY_TEST_ROOT}/vocabulary.c" -- -std=c11)
    set_tests_properties(suggest_owner PROPERTIES
        PASS_REGULAR_EXPRESSION "vocabulary.c:30:[0-9]+: warning: 'tail' in 'model' points into wherever its holder is")

    add_test(NAME suggest_disagreement
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [${REGION_TIDY_VOCABULARY}, {key: regions.Suggest, value: true}]}"
                "${REGION_TIDY_TEST_ROOT}/vocabulary.c" -- -std=c11)
    set_tests_properties(suggest_disagreement PROPERTIES
        PASS_REGULAR_EXPRESSION "vocabulary.c:29:[0-9]+: warning: stores into 'label' in 'model' do not agree")

    # A literal's fields are stores too.
    add_test(NAME suggest_literal_own_region
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [${REGION_TIDY_VOCABULARY}, {key: regions.Suggest, value: true}]}"
                "${REGION_TIDY_TEST_ROOT}/vocabulary.c" -- -std=c11)
    set_tests_properties(suggest_literal_own_region PROPERTIES
        PASS_REGULAR_EXPRESSION "vocabulary.c:71:[0-9]+: warning: 'first' in 'pair' points into its struct's own region 'arena'")

    add_test(NAME suggest_literal_owner
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [${REGION_TIDY_VOCABULARY}, {key: regions.Suggest, value: true}]}"
                "${REGION_TIDY_TEST_ROOT}/vocabulary.c" -- -std=c11)
    set_tests_properties(suggest_literal_owner PROPERTIES
        PASS_REGULAR_EXPRESSION "vocabulary.c:72:[0-9]+: warning: 'second' in 'pair' points into wherever its holder is")

    # Beside an arena handle: in the arena it names.
    add_test(NAME suggest_handle
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [${REGION_TIDY_VOCABULARY}, {key: regions.Suggest, value: true}]}"
                "${REGION_TIDY_TEST_ROOT}/vocabulary.c" -- -std=c11)
    set_tests_properties(suggest_handle PROPERTIES
        PASS_REGULAR_EXPRESSION "vocabulary.c:98:[0-9]+: warning: 'items' in 'list' points into the arena its 'arena' points to: mark it NG_IN\\(arena\\)")

    # Each file's suggestions written, then merged: a field's stores from
    # every file that sees them, reported once.
    set(REGION_TIDY_MERGED "${CMAKE_CURRENT_BINARY_DIR}/merged")

    add_test(NAME merge_collect
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [${REGION_TIDY_VOCABULARY}, {key: regions.Suggest, value: true}, {key: regions.SuggestionsDirectory, value: '${REGION_TIDY_MERGED}'}]}"
                "${REGION_TIDY_TEST_ROOT}/merge/a.c" "${REGION_TIDY_TEST_ROOT}/merge/b.c" -- -std=c11)
    set_tests_properties(merge_collect PROPERTIES
        FIXTURES_SETUP merged
        FAIL_REGULAR_EXPRESSION "warning:")

    add_test(NAME merge_disagrees
        COMMAND region-tidy "--merge-suggestions=${REGION_TIDY_MERGED}")
    set_tests_properties(merge_disagrees PROPERTIES
        FIXTURES_REQUIRED merged
        PASS_REGULAR_EXPRESSION "merge/shared.h:10:[0-9]+: warning: stores into 'label' in 'shared' do not agree")

    add_test(NAME merge_suggests
        COMMAND region-tidy "--merge-suggestions=${REGION_TIDY_MERGED}"
                "--export-fixes=${REGION_TIDY_MERGED}.yaml")
    set_tests_properties(merge_suggests PROPERTIES
        FIXTURES_REQUIRED merged
        FIXTURES_SETUP merged_fixes
        PASS_REGULAR_EXPRESSION "merge/shared.h:9:[0-9]+: warning: 'name' in 'shared' points into its struct's own region 'arena': mark it NG_IN\\(arena\\)")

    add_test(NAME merge_exports_fixes
        COMMAND ${CMAKE_COMMAND} -E cat "${REGION_TIDY_MERGED}.yaml")
    set_tests_properties(merge_exports_fixes PROPERTIES
        FIXTURES_REQUIRED merged_fixes
        PASS_REGULAR_EXPRESSION "ReplacementText: ' NG_IN\\(arena\\)'")

    # -j: the files split across runs, and what two runs both report
    # printed once.
    add_test(NAME jobs_split
        COMMAND region-tidy -j 2 "--checks=-*,regions"
                "--config={CheckOptions: [{key: regions.ProjectRoot, value: '${REGION_TIDY_TEST_ROOT}'}]}"
                "${REGION_TIDY_TEST_ROOT}/provenance_wrong.c" "${REGION_TIDY_TEST_ROOT}/literal_wrong.c" -- -std=c11)
    set_tests_properties(jobs_split PROPERTIES
        PASS_REGULAR_EXPRESSION "provenance_wrong.c:33:.*literal_wrong.c:41:")

    add_test(NAME jobs_print_once
        COMMAND region-tidy -j 2 "--checks=-*,regions"
                "--config={CheckOptions: [${REGION_TIDY_VOCABULARY}, {key: regions.Suggest, value: true}]}"
                "${REGION_TIDY_TEST_ROOT}/merge/a.c" "${REGION_TIDY_TEST_ROOT}/merge/b.c" -- -std=c11)
    set_tests_properties(jobs_print_once PROPERTIES
        PASS_REGULAR_EXPRESSION "merge/shared.h:9:"
        FAIL_REGULAR_EXPRESSION "merge/shared.h:9:.*merge/shared.h:9:")

    # The scope struct and the scratch are scopes: their memory stays in.
    add_test(NAME vocabulary_scope_struct
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [${REGION_TIDY_VOCABULARY}]}"
                "${REGION_TIDY_TEST_ROOT}/vocabulary.c" -- -std=c11)
    set_tests_properties(vocabulary_scope_struct PROPERTIES
        PASS_REGULAR_EXPRESSION "vocabulary.c:65:[0-9]+: warning: hands what a scratch scope holds out through 'h'")

    add_test(NAME vocabulary_scratch_begin
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [${REGION_TIDY_VOCABULARY}]}"
                "${REGION_TIDY_TEST_ROOT}/vocabulary.c" -- -std=c11)
    set_tests_properties(vocabulary_scratch_begin PROPERTIES
        PASS_REGULAR_EXPRESSION "vocabulary.c:91:[0-9]+: warning: hands what a scratch scope holds out through 'h'")

    # UnmarkedIsOwner: an unmarked field is its holder's, and checked so.
    add_test(NAME unmarked_is_owner_checks
        COMMAND region-tidy "--checks=-*,regions"
                "--config={CheckOptions: [${REGION_TIDY_VOCABULARY}, {key: UnmarkedIsOwner, value: true}]}"
                "${REGION_TIDY_TEST_ROOT}/vocabulary.c" -- -std=c11)
    set_tests_properties(unmarked_is_owner_checks PROPERTIES
        PASS_REGULAR_EXPRESSION "vocabulary.c:54:[0-9]+: warning: 'head' is in the param:a's region, but is given memory in the param:b's region"
        FAIL_REGULAR_EXPRESSION "vocabulary.c:(2[6-9]|3[0-9]|4[0-9]):")

    add_test(NAME unmarked_is_owner_quiet
        COMMAND region-tidy "--checks=-*,regions-unmarked"
                "--warnings-as-errors=regions*"
                "--config={CheckOptions: [${REGION_TIDY_VOCABULARY}, {key: UnmarkedIsOwner, value: true}]}"
                "${REGION_TIDY_TEST_ROOT}/vocabulary.c" -- -std=c11)
endif()
