# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 Samy B and contributors

# Domain test suite. Runs without JUCE, without Tracktion and without an audio
# device, so it stays fast enough to be run on every save.
add_executable(daw_domain_tests
    TestMain.cpp
    BuildInfoTests.cpp
    ValueTests.cpp
    IdsTests.cpp
    ProjectStateTests.cpp
    PluginStateTests.cpp
    SerializationRoundTripTests.cpp
    CommandBusTests.cpp
    UndoRedoTests.cpp
    CoalescingTests.cpp
    GroupTests.cpp
    CommandQueueTests.cpp
    CopilotAppliedTests.cpp
    CopilotParameterTests.cpp
    CopilotViewTests.cpp
    ReplayTests.cpp
    ProvenanceTests.cpp
    TrackCommandTests.cpp
    NoteCommandTests.cpp
    NoteEditCommandTests.cpp
    LaneEditingTests.cpp
    LaneTests.cpp
    MotionTests.cpp
    GlassVeilTests.cpp
    ReachTests.cpp
    InternalEffectsTests.cpp
    MixEchoTests.cpp
    MixLimiterTests.cpp
    MixMeasurementTests.cpp
    MixReverbTests.cpp
    MixDecisionTests.cpp
    SongReadingTests.cpp
    PatternTests.cpp
    RoleTests.cpp
    ZoneProposalTests.cpp
    SampleTests.cpp
    SampleEditTests.cpp
    TempoCommandTests.cpp
    TransportTests.cpp
    ThreadingTests.cpp
    WorkspaceLayoutTests.cpp
    HistoryLogTests.cpp
    PreviewTests.cpp
    MixTests.cpp
    MixingReadinessTests.cpp
    CopilotUsageTests.cpp
    StemLayingTests.cpp
    StemResearchTests.cpp
    TranscriptionLayingTests.cpp
    MidiTests.cpp
    DirectionReadingTests.cpp
    DirectionTests.cpp
    DirectionArrangementTests.cpp
    BaseTests.cpp
    BeatTests.cpp
    PatternLengthRepeatTests.cpp
    DirectionGenerationTests.cpp
    NoteClipboardTests.cpp
    TempoEditingTests.cpp
    AutomationTests.cpp
    AutomationEditingTests.cpp
    CanvasTests.cpp
    ViewFramingTests.cpp
    WindowSnapTests.cpp
    ListScrollTests.cpp
    KnobTurnTests.cpp
    SampleSearchTests.cpp
    CopilotRequestTests.cpp
    NotesWritingTests.cpp
    DoorToolsTests.cpp
    FormTests.cpp
    NumbersTests.cpp
    EnglishPhrasesTests.cpp
    TrTests.cpp
    SuiteTests.cpp
    GenerationTests.cpp
    GhostProposalTests.cpp
    LearningTests.cpp
    PhraseTests.cpp
    PromptReaderTests.cpp
    TokenTableTests.cpp
    TrackColoursTests.cpp
    PatternLengthTests.cpp
    InsertLabelTests.cpp
    MixInsertTests.cpp
    MixSummaryTests.cpp
    StepBrushTests.cpp
    NewProjectTests.cpp
    PatternCopyTests.cpp
    PatternNamesTests.cpp
    GesturesTests.cpp
    KeyAnswerTests.cpp
    SingerLineTests.cpp
    GuideTests.cpp
    TerminalScreenTests.cpp
    TerminalFolderTests.cpp
    AssistantsTests.cpp
    FirstMelodyTests.cpp
    EffectChoicesTests.cpp
    TransformTests.cpp
    ProofActionsTests.cpp
    LiveRouterTests.cpp
    TypingKeyboardTests.cpp
    TakeTests.cpp
    LiveInputsTests.cpp
    PushToTalkTests.cpp
    RightsTests.cpp
    AudioAdviceTests.cpp
    FluxGraphTests.cpp
    FluxPictureTests.cpp
    KitTests.cpp
    ReplaceTests.cpp
    KitGenerationTests.cpp
    KitLoopTests.cpp
    HumanizeTests.cpp
    LyricsTests.cpp
    SharedBusTests.cpp
    PluginKindTests.cpp
    RollScaleTests.cpp
    ToolRowTests.cpp
    NoteArrowsTests.cpp
    MagnetTests.cpp
    CommandFuzzTests.cpp)

target_link_libraries(daw_domain_tests PRIVATE daw::domain daw::ui_workspace doctest::doctest)
daw_set_warnings(daw_domain_tests)

# The manifests the application embeds, read from disk by the one test that
# checks the shipped beatmaker layout.
target_compile_definitions(daw_domain_tests PRIVATE
    DAW_WORDS="${PROJECT_SOURCE_DIR}/core/domain/anglais.txt"
    DAW_WORKSPACES_DIR="${PROJECT_SOURCE_DIR}/workspaces"
    # The tokens the interface ships, each read back through the table.
    DAW_TOKENS_FILE="${PROJECT_SOURCE_DIR}/core/ui/tokens/tokens.json"
    # The style model the corpus pipeline writes from its own test corpus: the
    # contract between services/harmony and the generator, pinned on both sides.
    DAW_SERVICES_FIXTURES="${PROJECT_SOURCE_DIR}/services/tests/fixtures"
    # The frozen bench of « Fais-moi un beat », which the rules' reader is judged by.
    DAW_BEAT_BENCH="${PROJECT_SOURCE_DIR}/services/bench/beat/phrases-v1.json")

# One ctest entry per TEST_CASE, so a failure names the case, not the binary.
doctest_discover_tests(daw_domain_tests
    TEST_PREFIX "domain."
    ADD_LABELS 0
    # A case that ran nothing fails: under ctest on Windows a name outside ASCII reached
    # doctest in the ANSI code page, and its case passed without running.
    PROPERTIES FAIL_REGULAR_EXPRESSION "test cases:[ ]+0[ ]")
