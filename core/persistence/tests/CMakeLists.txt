# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

# Persistence test suite. No JUCE, no audio device: it runs in the
# `domain-only` preset like the domain suite.
#
# It launches itself as a child process, so the binary has two jobs and its
# own main(). Measuring persistence means closing a process and opening
# another one; a loader called twice in one process proves nothing.
add_executable(daw_persistence_tests
    PersistenceTestMain.cpp
    PersistenceTestSupport.cpp
    ProjectStoreTests.cpp
    CrashFuzzTests.cpp)

target_link_libraries(daw_persistence_tests PRIVATE daw::persistence doctest::doctest)
# The corpus: one project written by each schema's own build.
target_compile_definitions(daw_persistence_tests PRIVATE
    DAW_PROJECT_CORPUS="${CMAKE_CURRENT_SOURCE_DIR}/corpus"
    DAW_WORDS="${PROJECT_SOURCE_DIR}/core/domain/anglais.txt")
daw_set_warnings(daw_persistence_tests)

doctest_discover_tests(daw_persistence_tests
    TEST_PREFIX "persistence."
    ADD_LABELS 0
    # A case that ran nothing fails: under ctest on Windows a name outside ASCII reached
    # doctest in the ANSI code page, and its case passed without running.
    PROPERTIES FAIL_REGULAR_EXPRESSION "test cases:[ ]+0[ ]")
