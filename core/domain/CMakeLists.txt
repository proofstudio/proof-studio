# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

add_library(daw_domain STATIC
    src/BlobRef.cpp
    src/BuildInfo.cpp
    src/Ids.cpp
    src/Numbers.cpp
    src/Result.cpp
    src/Timestamp.cpp
    src/Tr.cpp
    src/Value.cpp
    src/command/CommandBus.cpp
    src/command/CommandEnvelope.cpp
    src/command/CommandGroup.cpp
    src/command/CommandQueue.cpp
    src/command/CommandRegistry.cpp
    src/command/Provenance.cpp
    src/copilot/MixingReadiness.cpp
    src/copilot/NotesWriting.cpp
    src/copilot/DoorTools.cpp
    src/copilot/Applied.cpp
    src/copilot/PluginParameters.cpp
    src/copilot/SongReading.cpp
    src/copilot/StateView.cpp
    src/copilot/Tools.cpp
    src/copilot/Usage.cpp
    src/stems/Laying.cpp
    src/transcription/Laying.cpp
    src/midi/Midi.cpp
    src/live/Router.cpp
    src/live/Timeline.cpp
    src/live/TypingKeyboard.cpp
    src/live/Take.cpp
    src/live/Inputs.cpp
    src/rights/Rights.cpp
    src/voice/PushToTalk.cpp
    src/live/AudioAdvice.cpp
    src/flux/Graph.cpp
    src/flux/Picture.cpp
    src/sound/Pitch.cpp
    src/sample/SampleEdit.cpp
    src/kit/Features.cpp
    src/kit/Choice.cpp
    src/kit/Replace.cpp
    src/kit/Generate.cpp
    src/kit/Loop.cpp
    src/humanize/Humanize.cpp
    src/lyrics/Lyrics.cpp
    src/buses/Kind.cpp
    src/buses/Shared.cpp
    src/direction/Reading.cpp
    src/direction/Direction.cpp
    src/direction/Arrangement.cpp
    src/base/Drums.cpp
    src/base/Base.cpp
    src/base/Beat.cpp
    src/base/BeatReading.cpp
    src/commands/DirectionCommands.cpp
    src/generation/Constraints.cpp
    src/generation/Continuation.cpp
    src/generation/Form.cpp
    src/generation/Generator.cpp
    src/generation/Harmony.cpp
    src/generation/Learning.cpp
    src/generation/Phrase.cpp
    src/generation/Transform.cpp
    src/tidy/Roles.cpp
    src/generation/StyleModel.cpp
    src/commands/AddNote.cpp
    src/commands/AutomationCommands.cpp
    src/commands/NoteCommands.cpp
    src/commands/NoteEditCommands.cpp
    src/commands/LaneCommands.cpp
    src/commands/PatternCommands.cpp
    src/commands/SampleCommands.cpp
    src/commands/CreateMidiClip.cpp
    src/commands/MixCommands.cpp
    src/commands/PluginCommands.cpp
    src/commands/SetTrackVolume.cpp
    src/commands/TempoCommands.cpp
    src/commands/TrackCommands.cpp
    src/commands/TransportCommands.cpp
    src/project/ProjectState.cpp
    src/project/Automation.cpp
    src/project/InternalEffects.cpp
    src/project/PatternNames.cpp
    src/mix/Echo.cpp
    src/mix/Limiter.cpp
    src/mix/Measurement.cpp
    src/mix/Reverb.cpp
    src/mix/Decision.cpp
    src/serialization/Json.cpp)
add_library(daw::domain ALIAS daw_domain)

target_include_directories(daw_domain PUBLIC include)
target_compile_features(daw_domain PUBLIC cxx_std_20)
target_compile_definitions(daw_domain PRIVATE
    DAW_VERSION_STRING="${PROJECT_VERSION}")

# PRIVATE, and only used by src/serialization/Json.cpp: nlohmann appears in no
# header, so nothing outside this library ever sees it.
target_link_libraries(daw_domain PRIVATE nlohmann_json::nlohmann_json)

daw_set_warnings(daw_domain)

# Rule 3: must be the last call, after every target_link_libraries on daw_domain.
daw_forbid_ui_dependencies(daw_domain)

# A machine's tools, never in the application, built where their sources are:
# the generator replayed on the bench of notes, « Arranger comme la référence » on a frozen set, and what a
# sound measures by Proof's own code.
function(daw_add_tool target source)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/${source}")
        return()
    endif()
    add_executable(${target} tools/${source})
    target_link_libraries(${target} PRIVATE daw_domain)
    daw_set_warnings(${target})
    daw_forbid_ui_dependencies(${target})
endfunction()

daw_add_tool(daw_notes_bench NotesBench.cpp)
daw_add_tool(daw_arrangement_bench ArrangementBench.cpp)
daw_add_tool(daw_sons_mesure SoundsMeasure.cpp)
