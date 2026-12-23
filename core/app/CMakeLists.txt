# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

juce_add_gui_app(daw_app
    PRODUCT_NAME "Proof Studio"
    COMPANY_NAME "Proof Studio"
    BUNDLE_ID "com.dawia.app"
    VERSION "${PROJECT_VERSION}"
    MICROPHONE_PERMISSION_ENABLED TRUE
    NEEDS_CURL FALSE
    NEEDS_WEB_BROWSER FALSE)

# The product is Proof Studio; the executable keeps its working name:
# scripts and shortcuts name it.
set_target_properties(daw_app PROPERTIES OUTPUT_NAME "DAW IA")

# The icon, at every size Windows asks for, drawn by scripts/marque.cmd from
# assets/marque: the executable's, hence its window's, the taskbar's and the
# Start menu's.
target_sources(daw_app PRIVATE resources/proof.rc)
# The segment heap of Windows, merged into the manifest by the linker.
target_sources(daw_app PRIVATE resources/proof.manifest)

target_sources(daw_app PRIVATE
    src/Main.cpp
    src/About.cpp
    src/CrashGuard.cpp
    src/ProcessTree.cpp
    src/ApiKey.cpp
    src/MainWindow.cpp
    src/AppShellView.cpp
    src/WaitCardView.cpp
    src/NextCardView.cpp
    src/CopilotBridge.cpp
    src/McpDoor.cpp
    src/VerificationMcp.cpp
    src/TerminalSession.cpp
    src/VerificationTerminal.cpp
    src/VerificationCopilot.cpp
    src/GuideView.cpp
    src/DisplayMode.cpp
    src/Listening.cpp
    src/PluginWindow.cpp
    src/RollWindow.cpp
    src/SampleWindow.cpp
    src/PluginRack.cpp
    src/EditClock.cpp
    src/LevelMonitor.cpp
    src/LivePlay.cpp
    src/SoundCard.cpp
    src/StallWatch.cpp
    src/KitSession.cpp
    src/BusSession.cpp
    src/RawKeyboard.cpp
    src/TakeRecorder.cpp
    src/AudioTake.cpp
    src/MidiKeyboards.cpp
    src/MixComparison.cpp
    src/MixFile.cpp
    src/BeatFile.cpp
    src/MixOnce.cpp
    src/AskOnce.cpp
    src/MixSession.cpp
    src/SongMeasure.cpp
    src/TransportSync.cpp
    src/PlaybackProbe.cpp
    src/NativeWindow.cpp
    src/OpeningWindow.cpp
    src/NativeAudio.cpp
    src/Microphone.cpp
    src/NotesService.cpp
    src/ProcessOutput.cpp
    src/SoundService.cpp
    src/VoiceService.cpp
    src/VoiceInput.cpp
    src/QuitWatchdog.cpp
    src/Verification.cpp
    src/VerificationKit.cpp
    src/VerificationBrowser.cpp
    src/VerificationVoice.cpp
    src/VerificationKey.cpp
    src/VerificationRefusal.cpp
    src/VerificationRights.cpp
    src/VerificationCrash.cpp
    src/DemoProject.cpp
    src/Installed.cpp
    src/VerificationDemo.cpp
    src/VerificationAutomation.cpp
    src/VerificationFluidity.cpp
    src/VerificationForm.cpp
    src/VerificationGeneration.cpp
    src/VerificationZone.cpp
    src/VerificationRetouches.cpp
    src/VerificationCanvas.cpp
    src/VerificationParcours.cpp
    src/VerificationGestures.cpp
    src/VerificationGuide.cpp
    src/VerificationSuite.cpp
    src/VerificationSample.cpp
    src/VerificationTools.cpp
    src/VerificationHand.cpp
    src/VerificationMenus.cpp
    src/VerificationMagnet.cpp
    src/VerificationCaptures.cpp
    src/VerificationAudit.cpp
    src/VerificationEnglish.cpp
    src/VerificationDirection.cpp
    src/AuditSheetView.cpp
    src/VerificationEffects.cpp
    src/VerificationLearning.cpp
    src/VerificationMix.cpp
    src/VerificationProof.cpp
    src/VerificationFrontDoor.cpp
    src/VerificationMelody.cpp
    src/VerificationOpening.cpp
    src/VerificationQuality.cpp
    src/VerificationEndurance.cpp
    src/VerificationStems.cpp
    src/VerificationTranscription.cpp
    src/VerificationChant.cpp
    src/VerificationSounds.cpp
    src/VerificationPlayback.cpp
    src/VerificationAudio.cpp
    src/VerificationFlux.cpp
    src/VerificationLive.cpp
    src/VerificationTiming.cpp
    src/VerificationWindows.cpp
    src/VerificationScreen.cpp
    src/VerificationFinish.cpp
    src/VerificationPile.cpp
    src/NativeWindowFacts.cpp
    src/SampleLibrary.cpp
    src/SamplePreview.cpp
    src/SongExporter.cpp
    src/StemSeparation.cpp
    src/StemSession.cpp
    src/StemSinging.cpp
    src/ChantProcess.cpp
    src/DirectionSession.cpp
    src/BaseSession.cpp
    src/WorkspaceSwitch.cpp
    src/TesterReport.cpp
    src/VerificationReport.cpp)

target_include_directories(daw_app PRIVATE src)

# The plugins' host is built with the application, and copied beside
# it (core/host/CMakeLists.txt), where Proof looks for it.
add_dependencies(daw_app daw_plugin_host)

# Proof's drum sounds, beside the executable as the installer has them: the front door and
# the starting drums are not silent in a build of the repository. They are
# those of assets/sons-livres, copied whole: the folder emptied first, so no sound of before stays.
# The stamp lives in the folder: a folder taken away is made again.
set(daw_proof_sounds_folder "${CMAKE_CURRENT_BINARY_DIR}/daw_app_artefacts/$<CONFIG>/demo/sons/batterie")
file(GLOB daw_proof_sounds CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/assets/sons-livres/*.wav")
add_custom_command(
    OUTPUT "${daw_proof_sounds_folder}/fait.stamp"
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${daw_proof_sounds_folder}"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${PROJECT_SOURCE_DIR}/assets/sons-livres"
        "${daw_proof_sounds_folder}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${daw_proof_sounds_folder}/fait.stamp"
    DEPENDS ${daw_proof_sounds}
    VERBATIM)
add_custom_target(daw_proof_sounds DEPENDS "${daw_proof_sounds_folder}/fait.stamp")
add_dependencies(daw_app daw_proof_sounds)

# The instruments Proof ships: the piano, beside the executable as the installer has it
# (instruments\piano), where the engine looks for it. Copied whole, like the sounds; its manifest names
# every file and its sha256, which the engine checks before it plays one.
set(daw_proof_instruments_folder "${CMAKE_CURRENT_BINARY_DIR}/daw_app_artefacts/$<CONFIG>/instruments")
file(GLOB_RECURSE daw_proof_instruments CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/assets/instruments/*")
add_custom_command(
    OUTPUT "${daw_proof_instruments_folder}/fait.stamp"
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${daw_proof_instruments_folder}"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${PROJECT_SOURCE_DIR}/assets/instruments"
        "${daw_proof_instruments_folder}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${daw_proof_instruments_folder}/fait.stamp"
    DEPENDS ${daw_proof_instruments}
    VERBATIM)
add_custom_target(daw_proof_instruments DEPENDS "${daw_proof_instruments_folder}/fait.stamp")
add_dependencies(daw_app daw_proof_instruments)

# The commit this binary was built from, read at each build.
add_custom_target(daw_build_info
    COMMAND "${CMAKE_COMMAND}"
        -DSOURCE=${PROJECT_SOURCE_DIR}
        -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/generated/BuildInfo.h
        -P ${PROJECT_SOURCE_DIR}/cmake/DawBuildInfo.cmake
    BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/generated/BuildInfo.h
    VERBATIM)
add_dependencies(daw_app daw_build_info)
target_include_directories(daw_app PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)

# The drums in notes (ADTOF, for non-commercial use) only where its reader is here: without it, Proof says so.
set(DAW_DRUM_NOTES 0)
if(EXISTS "${PROJECT_SOURCE_DIR}/services/src/daw_services/transcription/adtof.py")
    set(DAW_DRUM_NOTES 1)
endif()

target_compile_definitions(daw_app PRIVATE
    DAW_DRUM_NOTES=${DAW_DRUM_NOTES}
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:daw_app,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:daw_app,JUCE_VERSION>"
    DAW_VERSION_LABEL="${DAW_VERSION_LABEL}"
    JUCE_WEB_BROWSER=0
    # WASAPI only: DirectSound was never offered, and its
    # WinMM wave driver is where --verify-flux crashed once, in memcpy.
    JUCE_DIRECTSOUND=0
    JUCE_USE_CURL=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_LADSPA=0
    JUCE_STRICT_REFCOUNTEDPOINTER=1
    JUCE_MODAL_LOOPS_PERMITTED=1
    # No time-stretcher in Tracktion: SoundTouch, its default once
    # compiled, is LGPL-2.1 - linked statically, it would oblige us to
    # ship what relinks it. The sample page renders its stretch
    # itself, with Signalsmith Stretch (MIT, SampleRender.cpp).
    TRACKTION_ENABLE_TIMESTRETCH_SOUNDTOUCH=0)

target_link_libraries(daw_app PRIVATE
    daw::domain
    daw::engine
    daw::persistence
    daw::ui
    tracktion::tracktion_core
    tracktion::tracktion_engine
    tracktion::tracktion_graph
    juce::juce_audio_devices
    juce::juce_audio_processors
    juce::juce_audio_utils
    juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

# JUCE and Tracktion sources compile inside this target, so project-level
# -Werror is not applied here. Warnings stay visible in the build log.

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_libraries(daw_app PRIVATE atomic)
endif()

# A crash's minidump is read with the program database of the build that
# wrote it: the Release executable gets one, beside it, and scripts/package.cmd
# keeps it next to the installer (never in it). The debug information stays
# embedded in each object (/Z7), as everywhere else: a shared compile-time
# database (/Zi) is what sccache cannot cache, and what the CI's parallel
# compilers fought over. /DEBUG turns off the linker's reductions; they are
# asked back.
if(MSVC)
    set_property(TARGET daw_app PROPERTY MSVC_DEBUG_INFORMATION_FORMAT "Embedded")
    target_link_options(daw_app PRIVATE "$<$<CONFIG:Release>:/DEBUG;/OPT:REF;/OPT:ICF>")
endif()

# Our own sources are UTF-8; see cmake/DawWarnings.cmake.
daw_use_utf8_sources(daw_app)
