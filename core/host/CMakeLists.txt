# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

# daw-plugin-host — one plugin in a process of its own.
# JUCE for VST3, the project's CLAP format,
# no Tracktion: a plugin that crashes takes this process down, never Proof.

juce_add_gui_app(daw_plugin_host
    PRODUCT_NAME "daw-plugin-host"
    COMPANY_NAME "Proof Studio"
    VERSION "${PROJECT_VERSION}"
    NEEDS_CURL FALSE
    NEEDS_WEB_BROWSER FALSE)

set_target_properties(daw_plugin_host PROPERTIES OUTPUT_NAME "daw-plugin-host")

target_sources(daw_plugin_host PRIVATE
    src/HostApplication.cpp
    src/Host.cpp
    src/EditorWindow.cpp
    # Proof's frame around the plugin's window: the same file as Proof's.
    ${PROJECT_SOURCE_DIR}/core/ui/src/FramedWindow.cpp
    # The language of the screen, for the frame's two bubbles.
    ${PROJECT_SOURCE_DIR}/core/domain/src/Tr.cpp
    # Where its window opens, beside its case: pure geometry, the same as Proof's.
    ${PROJECT_SOURCE_DIR}/core/ui/src/model/WindowSnap.cpp
    # The CLAP host is ours; it knows nothing of Tracktion.
    ${PROJECT_SOURCE_DIR}/core/engine/src/ClapPluginFormat.cpp
    ${PROJECT_SOURCE_DIR}/core/engine/src/clap/ClapPluginEditor.cpp
    ${PROJECT_SOURCE_DIR}/core/engine/src/clap/ClapPluginInstance.cpp)

target_include_directories(daw_plugin_host PRIVATE
    src
    ${PROJECT_SOURCE_DIR}/core/ui/include
    ${PROJECT_SOURCE_DIR}/core/engine/include
    ${PROJECT_SOURCE_DIR}/core/engine/src
    ${PROJECT_SOURCE_DIR}/core/domain/include) # Tr.h: a text marked, said by Proof in its language

target_compile_definitions(daw_plugin_host PRIVATE
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:daw_plugin_host,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:daw_plugin_host,JUCE_VERSION>"
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_LADSPA=0
    JUCE_STRICT_REFCOUNTEDPOINTER=1
    JUCE_MODAL_LOOPS_PERMITTED=1)

target_link_libraries(daw_plugin_host PRIVATE
    daw::isolation
    daw::clap_sdk
    daw_ui_fonts_data
    daw_ui_words_data
    juce::juce_audio_processors
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags)

if(MSVC)
    set_property(TARGET daw_plugin_host PROPERTY MSVC_DEBUG_INFORMATION_FORMAT "Embedded")
    target_link_options(daw_plugin_host PRIVATE "$<$<CONFIG:Release>:/DEBUG;/OPT:REF;/OPT:ICF>")
endif()

# Beside Proof's executable, where it looks for its plugins' host. The engine
# tests are given its path instead (core/engine/tests).
add_custom_command(TARGET daw_plugin_host POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:daw_app>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:daw_plugin_host>" "$<TARGET_FILE_DIR:daw_app>"
    VERBATIM)

daw_use_utf8_sources(daw_plugin_host)
