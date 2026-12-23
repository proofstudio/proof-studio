# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

# core/ui — everything the screen is made of.
#
#   daw_ui_workspace  the manifests, the layout arithmetic, the history log,
#                     the playlist's pattern previews and waveform peaks.
#                     Pure C++20, no
#                     JUCE: it is the only part of the interface with a right
#                     answer, so it is the part a test can pin down. Always
#                     built, always tested.
#
#   daw_ui            tokens, look and feel, panels, layout host. Needs JUCE.
#                     An INTERFACE library: its sources compile inside the
#                     consuming app target, so JUCE module code is compiled
#                     exactly once (no duplicate symbols).

add_library(daw_ui_workspace STATIC
    src/workspace/WorkspaceManifest.cpp
    src/workspace/LayoutTree.cpp
    src/history/HistoryLog.cpp
    src/model/AutomationEditing.cpp
    src/model/EffectChoices.cpp
    src/model/CanvasBands.cpp
    src/model/ViewFraming.cpp
    src/model/WindowSnap.cpp
    src/model/ListScroll.cpp
    src/model/CopilotRequest.cpp
    src/model/DoorRequest.cpp
    src/model/Gestures.cpp
    src/model/FnKeys.cpp
    src/model/MixSummary.cpp
    src/model/Guide.cpp
    src/model/FirstMelody.cpp
    src/model/GhostProposal.cpp
    src/model/Inserts.cpp
    src/model/LaneEditing.cpp
    src/model/Motion.cpp
    src/model/GlassVeil.cpp
    src/model/ZoneProposal.cpp
    src/model/NoteArrows.cpp
    src/model/NoteClipboard.cpp
    src/model/NewProject.cpp
    src/model/PatternCopy.cpp
    src/model/PatternFit.cpp
    src/model/PatternPreviews.cpp
    src/model/PromptReader.cpp
    src/model/ProofActions.cpp
    src/model/RollScale.cpp
    src/model/TransformProposal.cpp
    src/model/SampleSearch.cpp
    src/model/StepBrush.cpp
    src/model/SuiteCount.cpp
    src/model/TempoEditing.cpp
    src/model/TokenTable.cpp
    src/model/ToolRow.cpp
    src/model/TrackColours.cpp
    src/model/WaveformPeaks.cpp
    src/model/SampleTuning.cpp
    src/model/TerminalScreen.cpp
    src/model/TerminalFolder.cpp
    src/model/Assistants.cpp)
add_library(daw::ui_workspace ALIAS daw_ui_workspace)

# libvterm 0.3.3 (MIT), copied as it is into external/libvterm: the reader of escape sequences
# behind the « Terminal » page. Third-party C: built without the project's warnings.
set(DAW_VTERM_DIR "${PROJECT_SOURCE_DIR}/external/libvterm")
add_library(daw_vterm STATIC
    ${DAW_VTERM_DIR}/src/encoding.c
    ${DAW_VTERM_DIR}/src/keyboard.c
    ${DAW_VTERM_DIR}/src/mouse.c
    ${DAW_VTERM_DIR}/src/parser.c
    ${DAW_VTERM_DIR}/src/pen.c
    ${DAW_VTERM_DIR}/src/screen.c
    ${DAW_VTERM_DIR}/src/state.c
    ${DAW_VTERM_DIR}/src/unicode.c
    ${DAW_VTERM_DIR}/src/vterm.c)
target_include_directories(daw_vterm SYSTEM PUBLIC ${DAW_VTERM_DIR}/include)
set_target_properties(daw_vterm PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
if(MSVC)
    target_compile_options(daw_vterm PRIVATE /W0 /utf-8)
    target_compile_definitions(daw_vterm PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(daw_vterm PRIVATE -w)
endif()

target_include_directories(daw_ui_workspace PUBLIC include)
target_link_libraries(daw_ui_workspace PUBLIC daw::domain PRIVATE daw_vterm)
daw_set_warnings(daw_ui_workspace)

if(NOT DAW_BUILD_APP)
    return()
endif()

juce_add_binary_data(daw_ui_tokens_data
    HEADER_NAME DawTokensData.h
    NAMESPACE DawTokensData
    SOURCES tokens/tokens.json)

# The typefaces travel with the binary: neither family is installed on a stock
# Windows, and a family JUCE cannot resolve falls back to the system sans
# without telling anyone. Both are SIL Open Font License 1.1; the licences sit
# next to the files.
juce_add_binary_data(daw_ui_fonts_data
    HEADER_NAME DawFontsData.h
    NAMESPACE DawFontsData
    SOURCES
        fonts/HostGrotesk-Regular.ttf
        fonts/HostGrotesk-SemiBold.ttf
        fonts/JetBrainsMono-Regular.ttf
        fonts/JetBrainsMono-Medium.ttf)

# The brand (assets/marque, drawn by scripts/marque.cmd): the word « proof »
# at the head of « À propos », the logo, and the mark of the title bar.
juce_add_binary_data(daw_ui_brand_data
    HEADER_NAME DawBrandData.h
    NAMESPACE DawBrandData
    SOURCES
        marque/proof-mot.png
        marque/proof-icone-256.png
        ${CMAKE_CURRENT_SOURCE_DIR}/../../assets/marque/proof-icone-32.svg)

# Every manifest travels in the binary like the tokens: a workspace that
# depends on a file found next to the executable is a workspace that disappears
# the day the application is installed somewhere else.
file(GLOB DAW_WORKSPACES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../workspaces/*.json)
juce_add_binary_data(daw_ui_workspaces_data
    HEADER_NAME DawWorkspacesData.h
    NAMESPACE DawWorkspacesData
    SOURCES ${DAW_WORKSPACES})

# The English of every text, read once at launch.
juce_add_binary_data(daw_ui_words_data
    HEADER_NAME DawWordsData.h
    NAMESPACE DawWordsData
    SOURCES ../domain/anglais.txt)

add_library(daw_ui INTERFACE)
add_library(daw::ui ALIAS daw_ui)

target_sources(daw_ui INTERFACE
    src/Tokens.cpp
    src/FrameTicker.cpp
    src/ProgressRing.cpp
    src/Skeleton.cpp
    src/Typography.cpp
    src/DawLookAndFeel.cpp
    src/MenuWindow.cpp
    src/Glass.cpp
    src/GlassTooltipWindow.cpp
    src/DialogLayout.cpp
    src/GalleryView.cpp
    src/Workspaces.cpp
    src/PanelRegistry.cpp
    src/PlayKey.cpp
    src/WorkspaceView.cpp
    src/RadialMenu.cpp
    src/PageWindow.cpp
    src/TitleBarView.cpp
    src/Icons.cpp
    src/FramedWindow.cpp
    src/FrameLook.cpp
    src/EffectPickerView.cpp
    src/model/History.cpp
    src/model/ProjectObserver.cpp
    src/model/Selection.cpp
    src/model/PatternEditing.cpp
    src/model/StyleLearning.cpp
    src/model/StyleSource.cpp
    src/model/DoorSamples.cpp
    src/panels/PlaceholderPanel.cpp
    src/panels/AboutPanel.cpp
    src/panels/TransportPanel.cpp
    src/panels/TrackListPanel.cpp
    src/panels/GenerationPanel.cpp
    src/panels/ChannelRackPanel.cpp
    src/panels/CanvasPanel.cpp
    src/panels/CanvasTempoLane.cpp
    src/panels/CanvasZone.cpp
    src/panels/CanvasGuide.cpp
    src/panels/CanvasProof.cpp
    src/panels/CanvasSuite.cpp
    src/panels/CanvasDepartures.cpp
    src/panels/CanvasTools.cpp
    src/panels/CanvasAutomationLane.cpp
    src/panels/CanvasPanelNotes.cpp
    src/panels/CanvasBandGeneration.cpp
    src/panels/InsertSlots.cpp
    src/panels/MixerPanel.cpp
    src/panels/MixProposalView.cpp
    src/panels/BrowserPanel.cpp
    src/panels/PluginChainPanel.cpp
    src/panels/TerminalPanel.cpp
    src/panels/HistoryPanel.cpp
    src/panels/AudioPanel.cpp
    src/panels/InternalEffectPanel.cpp
    src/panels/FluxPanel.cpp
    src/panels/KitPanel.cpp
    src/panels/BusPanel.cpp
    src/panels/DirectionPanel.cpp
    src/panels/CopilotPanel.cpp
    src/panels/ReplaceView.cpp
    src/panels/SamplePanel.cpp)

target_include_directories(daw_ui INTERFACE include)

target_link_libraries(daw_ui INTERFACE
    daw::domain
    daw_ui_workspace
    daw_ui_tokens_data
    daw_ui_fonts_data
    daw_ui_brand_data
    daw_ui_workspaces_data
    daw_ui_words_data
    juce::juce_events
    juce::juce_gui_basics)
