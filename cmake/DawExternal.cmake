# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

# Third-party code from external/ (git submodules, pinned commits).
include_guard(GLOBAL)

set(DAW_EXTERNAL_DIR "${PROJECT_SOURCE_DIR}/external")

foreach(dep JUCE/CMakeLists.txt tracktion_engine/CMakeLists.txt clap/CMakeLists.txt
        vst3sdk/CMakeLists.txt BLAKE3/c/CMakeLists.txt)
    if(NOT EXISTS "${DAW_EXTERNAL_DIR}/${dep}")
        message(FATAL_ERROR
            "external/${dep} is missing. Run ./scripts/bootstrap-submodules.sh, "
            "or configure with -DDAW_BUILD_APP=OFF to build the domain only.")
    endif()
endforeach()

# --- Our fixes to JUCE and Tracktion ------------------------------------------
# Applied to the submodules' files at configure time (docs/correctifs): the
# pinned commits stay JUCE's and Tracktion's own, which every clone and the CI
# fetch from GitHub, and each fix is said in its patch. Applied once; a patch
# that no longer applies, after a submodule moved, stops the configuration
# instead of building without it. .gitmodules ignores the submodules' modified
# files, so the repository reads clean. git apply runs with core.autocrlf set to
# input, whatever the machine says: JUCE keeps its files in CRLF and our patches
# are kept in LF, and git apply matches them only through autocrlf; under false
# (Linux, or Git for Windows set « as is ») the JUCE patch was refused.
#   JUCE: juce-modificateurs.patch  a key message read Shift, Ctrl and Alt as
#                                   they were when it was handled, not when it
#                                   was posted
#   JUCE: juce-wasapi-questions.patch  the questions put to Windows' audio
#                                   service counted, for the log of each start
#   JUCE: juce-wasapi-partage.patch  in the shared and low latency modes, a
#                                   card no longer asks its rates (Windows' mix
#                                   gives them), nor channel counts above 7.1
#                                   and the mix's own; the list of cards read
# once
#   JUCE: juce-fermeture-carte.patch  a device is closed on a thread of its
#                                   own, waited 100 ms at most: a Bluetooth
#                                   headset's close froze the message thread
# for good
#   JUCE: juce-pause-pilote.patch   the 1.5 s pause of a switch of driver,
#                                   on the message thread, only for
# DirectSound and ASIO
#   JUCE: juce-dialogue-proprietaire.patch  Windows' file dialog owned by
#                                   the window of the FileChooser's parent:
#                                   unowned, on a thread of its own, it went
# behind Proof
#   tracktion_engine: tracktion-4osc-retrigger.patch  4OSC past 32 voices kept
#                                   a stolen voice sounding
#   tracktion_engine: tracktion-tables-verrou.patch  a lock around the cache of
#                                   the oscillators' tables, which Proof makes on
# threads of its own
#   tracktion_engine: tracktion-rendu-fils.patch  a render may say how many
#                                   worker threads it takes: the song measured
#                                   in the background renders on its own thread,
#                                   below normal, not on the audio's realtime
# pool
#   tracktion_engine: tracktion-sampler-glide.patch  the sampler glides: a
#                                   note-on at the sample of a Portamento
#                                   Control (CC 84) takes the sound that rings
#                                   last to its pitch over Portamento Time
#                                   (CC 5); without them, not one sample
# changes
foreach(fix "JUCE:juce-modificateurs.patch" "JUCE:juce-wasapi-questions.patch" "JUCE:juce-wasapi-partage.patch"
        "JUCE:juce-fermeture-carte.patch" "JUCE:juce-pause-pilote.patch" "JUCE:juce-dialogue-proprietaire.patch"
        "tracktion_engine:tracktion-4osc-retrigger.patch" "tracktion_engine:tracktion-tables-verrou.patch"
        "tracktion_engine:tracktion-rendu-fils.patch" "tracktion_engine:tracktion-sampler-glide.patch")
    string(REPLACE ":" ";" fix "${fix}")
    list(GET fix 0 submodule)
    list(GET fix 1 patch)
    set(patchFile "${PROJECT_SOURCE_DIR}/docs/correctifs/${patch}")
    execute_process(
        COMMAND git -c core.autocrlf=input -C "${DAW_EXTERNAL_DIR}/${submodule}" apply --reverse --check "${patchFile}"
        RESULT_VARIABLE alreadyApplied OUTPUT_QUIET ERROR_QUIET)
    if(NOT alreadyApplied EQUAL 0)
        execute_process(COMMAND git -c core.autocrlf=input -C "${DAW_EXTERNAL_DIR}/${submodule}" apply "${patchFile}"
            RESULT_VARIABLE applied)
        if(NOT applied EQUAL 0)
            message(FATAL_ERROR "docs/correctifs/${patch} no longer applies to external/${submodule}")
        endif()
        message(STATUS "${submodule}: ${patch} applied")
    endif()
endforeach()

# --- JUCE ------------------------------------------------------------------
add_subdirectory("${DAW_EXTERNAL_DIR}/JUCE" "${CMAKE_BINARY_DIR}/external/JUCE" EXCLUDE_FROM_ALL)

# --- Tracktion Engine --------------------------------------------------------
# Only the modules folder: the repository root would add its own JUCE copy
# (modules/juce) and all examples.
add_subdirectory("${DAW_EXTERNAL_DIR}/tracktion_engine/modules"
    "${CMAKE_BINARY_DIR}/external/tracktion" EXCLUDE_FROM_ALL)

# --- CLAP (header-only) ------------------------------------------------------
add_library(daw_clap_sdk INTERFACE)
target_include_directories(daw_clap_sdk SYSTEM INTERFACE "${DAW_EXTERNAL_DIR}/clap/include")
add_library(daw::clap_sdk ALIAS daw_clap_sdk)

# --- BLAKE3 ------------------------------------------------------------------
# Content addressing for plugin state blobs: the digest is the key, so two
# identical states are stored once and a damaged blob is detected on read.
#
# SIMD is pinned to the intrinsics path on purpose. The default on x86-64 is
# hand-written assembly, which would add the MASM language on Windows and make
# the build depend on one more assembler; the intrinsics path hashes a plugin
# state in well under a millisecond, which is all this project asks of it.
set(BLAKE3_SIMD_TYPE "x86-intrinsics" CACHE STRING "" FORCE)
set(BLAKE3_USE_TBB OFF CACHE BOOL "" FORCE)
set(BLAKE3_FETCH_TBB OFF CACHE BOOL "" FORCE)
set(BLAKE3_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory("${DAW_EXTERNAL_DIR}/BLAKE3/c" "${CMAKE_BINARY_DIR}/external/BLAKE3" EXCLUDE_FROM_ALL)

# --- VST3 SDK (interfaces only) ---------------------------------------------
# JUCE compiles VST3 hosting with its own embedded copy of the SDK. This target
# exposes the official SDK headers for project code that needs them directly.
add_library(daw_vst3_sdk INTERFACE)
target_include_directories(daw_vst3_sdk SYSTEM INTERFACE "${DAW_EXTERNAL_DIR}/vst3sdk")
add_library(daw::vst3_sdk ALIAS daw_vst3_sdk)
