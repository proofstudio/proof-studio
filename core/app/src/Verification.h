// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "CrashGuard.h"
#include "LevelMonitor.h"
#include "PlaybackProbe.h"
#include "RollWindow.h"
#include "SampleWindow.h"
#include "SongExporter.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/generation/Generator.h"
#include "daw/domain/live/Router.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/engine/AudioOutputKeeper.h"
#include "daw/engine/AudioSettings.h"
#include "daw/ui/TitleBarView.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/WorkspaceView.h"
#include "daw/ui/model/CopilotHost.h"
#include "daw/ui/model/History.h"
#include "daw/ui/model/PositionReadoutHost.h"
#include "daw/ui/model/ProjectObserver.h"
#include "daw/ui/model/ProofDesk.h"
#include "daw/ui/model/RollScaleHost.h"
#include "daw/ui/model/SampleHost.h"
#include "daw/ui/model/Selection.h"
#include "daw/ui/model/SuiteHost.h"
#include "daw/ui/model/TransportClock.h"
#include "daw/ui/model/WorkspaceHost.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <tracktion_engine/tracktion_engine.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace daw::engine
{
class ContentStore;
class LiveInputPlugin;
} // namespace daw::engine

namespace daw::persistence
{
class ProjectStore;
} // namespace daw::persistence

namespace daw::ui
{
class GenerationPanel;
class CanvasPanel;
class FluxPanel;
} // namespace daw::ui

namespace daw::app
{

class PluginRack;

class LivePlay;
class BusSession;
class KitSession;
class SoundService;
class TerminalSession;
class GuideView;
class MixSession;
class StemSession;
class ApiKey;
class DirectionSession;
class BaseSession;
class VoiceInput;
class StallWatch;

// Where in a beat the first bar of the list is loud: its kick strikes on
// every beat and is gone before the next — at 90 BPM, the master's 300 ms
// peak falls under -60 dBFS from 0.75 of a beat to the next strike. A meter
// read there is the music, not a silent playback: the silent readings
// of five --verify-lecture runs all sat between 0.55 and 0.65 s, the end of
// the first beat. So a reading meant to hear the bar is the
// last one taken between these two places of a beat.
inline constexpr double loudFromBeat = 0.2;
inline constexpr double loudToBeat = 0.55;

// The checks a person would run on the real binary, run by the binary itself.
//
// Launched with --verify <folder>, the application builds its window as usual
// and then plays the verification list through the same doors a person uses:
// mouse events sent to the channel rack and the playlist, clicks on the PAT,
// SONG and "+ Pattern" buttons of the transport, Ctrl+Z through the view, a sentence typed to
// the real copilot. It never reaches into a panel to call a private method.
//
// What it cannot do is listen through the speakers. It renders the Edit
// offline instead, after every step that should change the sound, and counts
// where the notes start: the same measurement the engine tests make, on the
// project the window shows. Each step leaves a snapshot of the window and, when
// it rendered, the WAV it listened to — so a person can look and listen after
// the fact, in the order of the list.
//
// Three runs, one per command-line flag:
//   --verify         the list, on an empty project, ending with the state kept
//   --verify-reopen  the same project reopened by a new process: same state,
//                    same history depth
//   --verify-legacy  a project older than the patterns: it plays where it
//                    always did
//   --verify-fluidite  how long the interface takes to paint, on an empty
//                    project it fills first
//   --verify-stems   the stem separator with a real model, on known sources
//   --verify-lecture the list up to its meters, then the first bar looped
//                    and stopped sixty times, after four kinds of action:
// how often the song plays and is not heard
class Verification final : private juce::Timer, private juce::ChangeListener
{
public:
    enum class Run
    {
        list,
        reopen,
        legacy,
        file,
        canvas,
        canvasLoad,
        gestures,
        captures,
        fluidity,
        mix,
        playback,
        stems,
        play,
        audio,
        flux,
        kit,
        voice,
        key,
        rights,
        crash,
        recovery,
        services,
        demoBuild,
        demo,
        refusal,
        proof,
        opening,
        browser,
        guide,
        transcription,
        sons,
        chant,
        quality,
        endurance,
        report,
        mcp,
        terminal,
        assistant,
        copilot,
        english
    };

    struct Wiring
    {
        domain::CommandBus& bus;
        const domain::ProjectState& state;
        ui::WorkspaceView& view;
        ui::History& history;
        ui::CopilotHost& copilot;
        ui::Selection& selection;
        const ui::TransportClock& clock;
        const ui::Tokens& tokens;
        tracktion::Edit& edit;
        ui::SampleHost& samples;
        LevelMonitor& levels;

        // The whole window: the title bar above the workspace. Snapshots are
        // taken of it, and the File shortcuts are pressed on it.
        juce::DocumentWindow& window;
        juce::Component& shell;
        ui::TitleBarView& titleBar;

        juce::File folder;
        // The engine's settings this process plays with: <folder>/reglages-machine, or --reglages when the
        // run was given one (the checks read the folder Proof writes, not one beside it).
        juce::File settings;
        Run run{Run::list};

        // Called once the report is written, on the message thread.
        std::function<void(bool passed)> finished;

        // What the File menu does once its dialog has answered.
        std::function<bool(const juce::File&)> newProjectAt;
        std::function<bool(const juce::File&)> openProjectAt;
        std::function<bool(const juce::File&)> saveAsTo;
        std::function<juce::String()> lastRefusal;

        // Fichier > Exporter...: its dialog is answered like any other; the
        // files it writes land in the run's folder, not behind a save dialog.
        SongExporter* exporter{nullptr};

        // The instrument of the intermittent "no effect during playback":
        // its state is written next to every failed check, and every refusal
        // the bus made during a step is written in that step.
        const PlaybackProbe* probe{nullptr};

        // What the panels hear when the project changes. The fluidity run
        // hands its pending message over within an image, the way the
        // message loop would between two moves of the hand.
        ui::ProjectObserver* project{nullptr};

        // The mix by the AI: --verify-mix drives it, by the rules only.
        MixSession* mix{nullptr};

        // The workspace switch, asked by identifier the way a shortcut or the
        // copilot would ask: a workspace reserved for workshops is refused.
        ui::WorkspaceHost* workspaces{nullptr};

        // The sound card kept open: --verify-lecture loses it on purpose.
        engine::AudioOutputKeeper* output{nullptr};

        // The stem separator: --verify-stems drives it with the fast model.
        StemSession* stems{nullptr};

        // Playing live and recording: --verify-jeu presses the keys.
        LivePlay* live{nullptr};
        domain::live::Router* router{nullptr};

        // The sound card's settings: --verify-audio drives the window.
        engine::AudioSettings* audio{nullptr};

        // The kit: --verify-kit indexes a library it builds.
        KitSession* kit{nullptr};
        // The smart buses: --verify-flux tries and keeps one.
        BusSession* buses{nullptr};

        // The push-to-talk: --verify-voix holds its key, plays files
        // where the microphone would be, and reads what the store kept.
        VoiceInput* voice{nullptr};
        engine::ContentStore* store{nullptr};
        // --voix-micro-reel: opens this machine's microphone too, to measure
        // that the output does not change when it opens.
        bool realMicrophone{false};

        // The API key: --verify-cle types one in Fichier > Clé d'API,
        // in an entry of the vault of its own, and looks for it on the disk.
        ApiKey* apiKey{nullptr};
        std::function<juce::String()> keySaid;
        // The singer's key: --verify-cle pastes a line in Fichier > Génération > Clé de RunPod,
        // in an entry of the vault of its own too.
        struct SingerKey
        {
            juce::String said;    // what the last box did
            juce::String held;    // the key Proof holds now
            juce::String vault;   // the key Windows keeps
            juce::String point;   // the setting chant.point
            bool on{false};       // the setting chant.on
            bool folder{false};   // the setting chant.dossier names a folder
            juce::File settings;  // the file those settings are written in
            juce::String atStart; // the key a Proof started now would hold
            bool persons{false};  // the vault's entry is the person's, not the check's own
        };
        std::function<SingerKey()> singerKey;
        std::function<void()> forgetSingerKey; // what a killed run left: its entry, chant.point, chant.on
        juce::File projectFolder;
        // The direction by references: --verify-droits asks it once.
        DirectionSession* direction{nullptr};

        // A crash and what follows: --verify-plantage crashes on
        // purpose; --verify-reprise reads what the last session left.
        std::function<std::optional<CrashGuard::Previous>()> previousSession;
        std::function<void(bool bypass)> reopenAfterCrash;
        std::function<juce::File()> reopenAsked;
        // --verify-services kills the copilot's process.
        std::function<void()> killCopilot;
        // --verify-demo: the voice's test set, from the repository (--materiel).
        juce::File material;
        // The project's journal, whose writes a
        // step refuses on purpose; the heartbeat, run now; and the question
        // asked at closing while actions wait.
        std::function<persistence::ProjectStore*()> projectStore;
        std::function<void()> heartbeat;
        std::function<bool()> askBeforeQuit;
        // The question asked at closing while an export runs.
        std::function<bool()> askAboutExport;
        // The project this process was handed over from, and the
        // readable copy made of it, once asked for.
        juce::File refusedProject;
        std::function<juce::File()> readableCopy;
        // The plugins and their windows: --verify-jeu plays an isolated
        // instrument with its host's window in front.
        PluginRack* rack{nullptr};
        // The repository's CLAP plugin that crashes on demand (--plugin-essai):
        // --verify-jeu crashes it in its host, in the session.
        juce::File testPlugin;
        // What the piano roll's « Gamme » kept for this machine.
        ui::RollScaleHost* rollScale{nullptr};
        // The big window of the piano roll.
        RollWindows* rollWindows{nullptr};
        // The pages of the samples.
        SampleWindows* sampleWindows{nullptr};
        // The Proof panel: what is chosen, and what was kept.
        ui::ProofDesk* proof{nullptr};
        // The suite in grey: its switch, and its count read back from the disk.
        ui::SuiteHost* suite{nullptr};
        std::function<std::string(const std::string&)> suiteSetting;
        // The transport's position in bars or in time, kept for this machine.
        ui::PositionReadoutHost* positionReadout{nullptr};
        // The front door: the song read, the base prepared.
        BaseSession* base{nullptr};
        // « Montre-moi »: the ring and the card over the window.
        GuideView* guide{nullptr};
        // The sounds Proof generates: --verify-sons drives the fake model.
        SoundService* sounds{nullptr};
        // Claude's door: the file it wrote; --verify-mcp plays Claude on it.
        std::function<juce::File()> mcpFile;
        // The shell of the « Terminal » page: --verify-terminal drives it.
        TerminalSession* terminal{nullptr};
    };

    explicit Verification(Wiring wiring);
    ~Verification() override;

    Verification(const Verification&) = delete;
    Verification& operator=(const Verification&) = delete;
    Verification(Verification&&) = delete;
    Verification& operator=(Verification&&) = delete;

    void start();

private:
    struct Step
    {
        std::string title;
        std::function<void()> act;

        // Polled until true, or until the step times out.
        std::function<bool()> ready;
        double timeoutMs{4000.0};
    };

    // What an offline render sounded like: how long, and at which steps a
    // note started.
    struct Heard
    {
        double seconds{0.0};
        std::vector<int> onsets;
        std::vector<float> onsetLevels; // RMS of the sixteenth each onset starts in
    };

    void timerCallback() override;

    // Every reading of the master meter while recordingMaster_ is set, at the
    // rate the meters are refreshed: what the copilot reads is one of them.
    // While recordingPlayback_ is set, each reading taken as the transport
    // plays, with the position it was taken at (--verify-lecture). While
    // recordingStrips_ is set, every strip's reading, with its position
    // (the meters of --verify).
    void changeListenerCallback(juce::ChangeBroadcaster* source) override;

    void buildList();

    // (VerificationLive.cpp): playing live and recording, without a
    // keyboard plugged in.
    struct PlayRun;
    void buildPlay();
    void buildHostedPlay();
    void buildHostedCrash(std::shared_ptr<PlayRun> run);
    // The repository's CLAP plugin (--plugin-essai), read, laid isolated on a channel of its own, and
    // a note played through its host until the channel sounds. Also the blank machine's test
    // (--verify-demo in Windows Sandbox): the host had been missing from three installers.
    struct HostedRun;
    std::shared_ptr<HostedRun> addTestPluginPlaying();

    // (VerificationAudio.cpp): the « Audio » window on this card.
    struct AudioRun;
    void buildAudio();
    void buildPassingCard(const std::shared_ptr<AudioRun>& run);

    // (VerificationFlux.cpp): the effects from the mixer's strip, and
    // the audio flux.
    struct FluxRun;
    void buildFlux();
    void buildMixerStrips(); // the strips kept by identity, at the end of buildFlux
    void addFluxWindow(const std::shared_ptr<FluxRun>& run);
    // The ways to put an effect, by the hand (VerificationEffects.cpp).
    void addEffectSteps();

    // (VerificationBrowser.cpp): the browser's table by the hand.
    void buildBrowser();

    // (VerificationKit.cpp): the kit, on a library built here.
    struct KitRun;
    void buildKit();
    // « Remplacer ce son », in VerificationKit.cpp too: its gestures at the end of
    // --verify-proof, on a library built there; the pattern rendered before and after, in --verify-kit.
    void addReplaceSteps();
    void addReplaceRenderSteps(const std::shared_ptr<KitRun>& run);

    struct VoiceRun;
    void buildVoice();
    void buildKey();                                              // VerificationKey.cpp
    void buildRights();                                           // VerificationRights.cpp
    void buildMcp();                                              // VerificationMcp.cpp
    void buildMcpProd(const std::function<std::string()>& token); // the same file: a whole drill by the door
    void buildTerminal();                                         // VerificationTerminal.cpp
    void buildAssistant();                                        // the same file: the AI in it
    // The fake AI of --verify-ia, found from then on by the terminal of this check; what the terminal shows.
    void installAssistant(const juce::String& name, const juce::String& kind);
    [[nodiscard]] bool terminalShows(const std::string& text) const;
    void buildCopilot();      // VerificationCopilot.cpp
    void buildCrash();        // VerificationCrash.cpp
    void buildRecovery();     // VerificationCrash.cpp
    void buildServices();     // VerificationCrash.cpp
    void buildDemo();         // DemoProject.cpp
    void buildDemoWalk();     // VerificationDemo.cpp
    void buildRefusal();      // VerificationRefusal.cpp
    void buildProof();        // VerificationProof.cpp
    void buildGuide();        // VerificationGuide.cpp
    void addFrontDoorSteps(); // VerificationFrontDoor.cpp, at the head of buildProof
    void addMelodySteps();    // VerificationMelody.cpp, after « Ton premier beat »
    void buildOpening();      // VerificationOpening.cpp
    void buildQuality();      // VerificationQuality.cpp
    void buildEndurance();    // VerificationEndurance.cpp
    void buildReport();       // VerificationReport.cpp
    // An offline render of the Edit as it plays, read back; and the type of
    // the last command the journal holds.
    [[nodiscard]] juce::AudioBuffer<float> renderNamed(const std::string& name);
    [[nodiscard]] std::string lastCommandType() const;
    [[nodiscard]] engine::LiveInputPlugin* liveInputOf(const domain::TrackId& track) const;
    void buildReopen();
    void buildLegacy();
    void buildFile();
    // The alert window on screen whose title holds `text`, if one is.
    [[nodiscard]] static juce::AlertWindow* alertSaying(const juce::String& text);
    // The texts of a component that its font cuts (VerificationCaptures.cpp).
    [[nodiscard]] std::vector<std::string> cutTexts(juce::Component& component) const;
    void buildCanvas();
    void buildGestures();
    // A window of another process takes the foreground; the step after it finds
    // Proof in front again and the report saying so.
    [[nodiscard]] std::vector<Step> intrusionSteps(const std::string& where);
    void buildCaptures();
    void buildEnglish(); // VerificationEnglish.cpp
    // VerificationAudit.cpp: every page at two sizes, the controls in their states, the menus,
    // the dialogs and the windows of Proof, for the audit.
    void addAuditSteps();
    // (VerificationDirection.cpp): the band, the play button and its light, the backdrop, reduced motion.
    void addDirectionSteps();
    void buildCanvasLoad();

    // (VerificationFluidity.cpp): repaints timed on a filled project,
    // the canvas and the mixer whole, and sixty images of an internal window
    // dragged over the canvas. Median and 95th percentile.
    void buildFluidity();

    // (VerificationMix.cpp): the mix by the AI on known signals, without
    // a key — measures against the numbers the signals must give, the guards,
    // before and after at equal loudness, one entry by the copilot, Ctrl+Z to
    // the byte, a strip refused, a cancel, a reference.
    void buildMix();
    void buildStems();
    void buildTranscription();
    void buildSounds(); // VerificationSounds.cpp
    void buildChant();  // VerificationChant.cpp

    // (VerificationPlayback.cpp): the silent playback,
    // reproduced. Seventy-five cycles of the looped first bar, each after one
    // of five actions — nothing, an offline render of the live Edit, a
    // command, a sample auditioned, the sound card lost — and when one is
    // silent, the audio path described twice, half a second apart. The report
    // ends on the count per action.
    void addPlaybackCycles();

    // (VerificationWindows.cpp), at the end of --verify-canvas: a window
    // dragged lands on an edge, a shared edge moves both windows, the rack
    // and the history scroll.
    void addWindowSteps();

    // (VerificationScreen.cpp), at the end of --verify-gestes: Proof's cursors out of the
    // canvas, a click in a menu's shadow.
    void addScreenSteps();
    // Whether a sheet of F1 is showing in `root` (a window that is not a page: the sample's, the big roll's).
    [[nodiscard]] static bool showsSheet(juce::Component& root);
    // (VerificationFinish.cpp), after the screen's steps of --verify-gestes: the
    // gestures no other pass plays.
    void addFinishSteps();
    // The stack folded over the roll, a hit written in its rows (VerificationPile.cpp).
    void addPileSteps();

    // The meters, live and rendered, and the copilot reading them. Part of
    // the list, after the samples: a project with a sampler channel and a
    // clip on a companion track is the one that has something to measure.
    void addMeterSteps();

    // The mixer: F10, a bus, a route, a fader, a solo while playing, the
    // readiness check, and all of it undone.
    void addMixerSteps();

    // Ctrl + click, Ctrl+C, Ctrl+V, Ctrl+B in the canvas, in PAT.
    void addClipboardSteps();

    // A click on a sample of the browser plays it, and nothing else.
    void addAuditionSteps();
    void clickBrowserSample(const juce::String& name);
    [[nodiscard]] juce::Point<int> rackChannel(int row) const;
    [[nodiscard]] ui::FluxPanel* fluxPanel() const;
    [[nodiscard]] juce::Component* mixerStrip(const domain::TrackId& id) const;
    [[nodiscard]] double renderedMasterPeakDb(const std::string& name);

    // The tempo and the signature readouts: wheel, menu, typing, and the
    // tempo lane "Automatiser le tempo" opens in the playlist.
    void addTempoSteps();

    // The browser: one click opens a folder, the search finds "kick house"
    // and what is close to it.
    void addSearchSteps();

    // The velocity lane: a click, a crescendo drawn in one stroke and heard,
    // a stroke limited to the picked notes.
    void addVelocitySteps();

    // The rack without its grid: "+ Instrument", rename, remove, and a click
    // where the steps were that writes nothing.
    void addRackSteps();

    // The pattern chosen in the transport, the channel in the rack.
    void addWorkflowSteps();

    // The middle button drags the canvas, not the notes.
    void addNavigationSteps();

    // Fichier > Exporter..., in the four formats, read back and measured.
    void addExportSteps();
    void openExportDialog();

    // The automation (VerificationAutomation.cpp). The copilot's
    // fade-out, the right-click on a slider, points laid with the mouse, each
    // heard window by window on a render; then the disorder: the tempo
    // changed under the points, undo and redo while the song plays.
    void addAutomationSteps();

    // Generation in a band of the canvas (VerificationGeneration.cpp). A
    // range in the band, Ctrl+G, constraints typed, variants, the disorder --
    // reject, generate twice, change pattern, undo something else, generate
    // while the song plays -- with the project unmoved throughout; then Tab,
    // and the render: attacks and pitches.
    void addGenerationSteps();

    // The form. Four bars on a fresh channel: AABA deduced and shown,
    // bars 1, 2 and 4 on one rhythm and bar 3 on another, on screen and once
    // written; "boucle" and "libre" understood.
    void addFormSteps();

    // The generator learns from the person, in the verification's own
    // folder: the base first, the generator's notes teaching nothing, the
    // person's eighths learned and measured, the save, the menu, forgetting.
    void addLearningSteps();

    // The zone of the playlist over three lines named Accords, Basse and
    // Mélodie. Alt + drag, Ctrl+G, one prompt; three parts in the roles the
    // names say, each on its line and its track; heard before being written;
    // Tab is one entry, and one Ctrl+Z takes the three away.
    void addZoneSteps();
    void addRetouchSteps();

    // The canvas (VerificationCanvas.cpp). F4, a block framed at the
    // scale of notes, a note written and moved in a band, the other block of
    // the pattern lit and showing it; then the repaint of a loaded project
    // at three scales and during a pan.
    void addCanvasSteps();
    void addParcoursSteps();
    // The gestures of the canvas played through the window (VerificationGestures.cpp):
    // the defects a hand met, each reproduced first.
    void addGestureSteps();
    // The suite in grey, at the end of the gestures: VerificationSuite.cpp.
    void addSuiteSteps();
    // The page of a sample: its gestures, and « Accorder en do » in the Proof panel.
    void addSampleSteps();
    void addMenuSteps();
    void addMagnetSteps();
    void
    menuUnderPointer(juce::Component& target, juce::Point<int> at, const std::string& what, bool alt = false);
    void addSampleProofSteps();
    void addToolSteps();

    // The canvas on a loaded project, its repaint measured at three
    // scales and during a pan. Its own run (--verify-canvas-charge): laying
    // a thousand clips in the engine takes minutes in a debug build.
    void addCanvasLoadSteps();

    // A render of the Edit as it plays, kept whole in memory, and its level
    // window by window between two beats of the song: the RMS of each
    // channel, in dB.
    struct Rendered
    {
        juce::AudioBuffer<float> audio;
        double sampleRate{0.0};
    };
    struct Window
    {
        double fromBeats{0.0};
        double leftDb{0.0};
        double rightDb{0.0};
        [[nodiscard]] double meanDb() const;
    };
    [[nodiscard]] Rendered render(const std::string& name);
    [[nodiscard]] std::vector<Window>
    windowsOf(const Rendered& rendered, double fromBeats, double toBeats, double windowBeats) const;
    [[nodiscard]] double songEndBeats() const;
    [[nodiscard]] std::vector<int> kickVelocities() const;
    [[nodiscard]] juce::TreeViewItem* browserItem(const juce::File& file) const;
    void clickBrowserItem(juce::TreeViewItem& item);
    [[nodiscard]] juce::TextEditor* browserSearch() const;
    // The open menu's enabled item that says exactly `name` (or, with `beginning`, the one item whose text
    // begins with it: a text that carries a value, « Supprimer « Pattern 2 »… »), reached by the arrow keys:
    // an item added above it no longer moves the choice (« Les gestes » made --verify-cle open
    // F1). Fails the step when no item says it, or when two do. Never by rank: juce::String's int
    // constructor is explicit, so chooseMenuItem(2) does not compile.
    void chooseMenuItem(const juce::String& name, bool beginning = false);
    void answerDialog(const juce::String& field, const juce::String& typed);
    // The transport's field open in place: `typed`, then Entrée
    // (keep) or Échap.
    [[nodiscard]] juce::TextEditor* fieldInPlace();
    void answerInPlace(const juce::String& typed, bool keep);

    // The playlist on a song longer than the screen: scroll, zoom, follow.
    void addPlaylistViewSteps();

    // What the blocks show: previews built only when notes change, waveforms
    // measured once per sample and off the message thread.
    void addPreviewSteps();
    static void writeSong(const juce::File& file, double seconds);
    [[nodiscard]] engine::StripLevel levelOf(const std::string& strip) const;
    [[nodiscard]] static engine::StripLevel levelIn(const std::vector<engine::StripLevel>& levels,
                                                    const std::string& strip);
    void add(std::string title,
             std::function<void()> act,
             std::function<bool()> ready = {},
             double timeoutMs = 4000.0);

    void check(bool passed, const std::string& what);
    void note(const std::string& what);
    void snapshot(const std::string& name);
    // An onset is a sixteenth louder than `floor` times the loudest one, and
    // than the sixteenth before it.
    [[nodiscard]] Heard listen(const std::string& name, double beatsPerMinute, float floor = 0.25f);
    void finish();

    // --- the doors a person uses
    [[nodiscard]] juce::Component* panel(const char* id) const;
    [[nodiscard]] juce::Button* button(juce::Component& root, const juce::String& text) const;
    void press(const juce::String& text);
    void click(juce::Component& target,
               juce::Point<int> at,
               bool right = false,
               bool shift = false,
               bool ctrl = false);
    void drag(juce::Component& target,
              juce::Point<int> from,
              juce::Point<int> to,
              bool ctrl = false,
              bool middle = false,
              bool shift = false,
              bool alt = false,
              bool right = false);

    // A short burst and silence, as a WAV file: a drum hit an onset detector
    // cannot miss.
    void doubleClick(juce::Component& target, juce::Point<int> at);
    // The pointer passing over a point, no button held: what lights the
    // blocks of a pattern, and where Ctrl+V pastes.
    static void hoverAt(juce::Component& target, juce::Point<int> at);
    void doubleClickCaption();

    static void writeHit(const juce::File& file, double seconds);
    void key(const juce::KeyPress& press);

    // The hand through the window. The events go to the
    // window's peer, the way Windows hands them over: the component under the
    // pointer, the count of clicks and the keyboard focus are JUCE's own, not
    // the verification's. A key goes where the focus is, or nowhere.
    [[nodiscard]] juce::Component* underHand(juce::Component& target, juce::Point<int> at) const;
    void handMove(juce::Component& target, juce::Point<int> at, juce::ModifierKeys mods = {});
    void handClick(juce::Component& target,
                   juce::Point<int> at,
                   juce::ModifierKeys mods = {},
                   juce::Point<int> shake = {});
    void handDoubleClick(juce::Component& target, juce::Point<int> at);
    // Pressed, `whileHeld` runs with the button down, then the hand is lifted without moving.
    void handHold(juce::Component& target, juce::Point<int> at, const std::function<void()>& whileHeld);
    void handDrag(juce::Component& target,
                  juce::Point<int> from,
                  juce::Point<int> to,
                  juce::ModifierKeys mods = {});
    bool handKey(const juce::KeyPress& press, juce::Component* in = nullptr);

    // Real keys, by their places, through Windows (SendInput), in one go: Raw
    // Input reads them on the keyboard's thread, and the window in front
    // receives them, as from the keyboard. Sent only
    // when a window of this process is in front: they would type into another.
    struct RealKey
    {
        int scanCode{0};
        bool extended{false};
        bool down{false};
    };
    static bool pressReal(const std::vector<RealKey>& keys);
    // Whether the window in front is the one that holds this component.
    [[nodiscard]] static bool windowInFront(const juce::Component& component);
    // This window put in front, restored first if reduced: true once Windows
    // has it there.
    static bool bringToFront(juce::Component& window);
    // Before each step of a run shown on the screen, from the first, and of
    // any run once it has played the hand: a window of
    // Proof in front, taken back from another process and said; or, while
    // Windows refuses, false, said once, and the step waits; refused 10 min
    // in a row, the run stops there, not probant.
    bool inFront();

    // The real pointer, put in the far corner of the screen. A menu opened
    // « at the mouse » appears under it, Windows tells the new window the
    // pointer is there, and the item under it is lit: the keys that choose by
    // position (chooseMenuItem) then count from that item, not from the first.
    // Which item it was depended on where the pointer happened to be.
    void parkPointer();

    // Types the words in a generation window and presses Enter, then waits
    // until the prompt is read. With the copilot's process connected, the
    // reading goes through it and answers later, on the message thread: a
    // step that read the screen in the same call read the previous gesture.
    void prompt(ui::GenerationPanel& bar, const juce::String& words);

    // Writes notes on a channel the way a person does: the channel clicked in
    // the rack, then in PAT a click per note in its band of the canvas.
    void writeNotes(int row, const std::vector<double>& beats);
    // In PAT, a point of the band of a track in the canvas, on a pitch its
    // band shows, brought into sight; and Shift + drag over beats of the
    // pattern in that band, the zone of generation. True when the
    // zone is the one asked.
    [[nodiscard]] std::optional<juce::Point<int>>
    bandPoint(ui::CanvasPanel& view, domain::TrackId track, double beats);
    bool takeBandRange(ui::CanvasPanel& view, domain::TrackId track, double fromBeats, double toBeats);
    // What the panels hear of a change after a pause of a hand, heard at once:
    // the project's and the selection's news delivered.
    void settle();
    // Where a pitch at a beat of a block's band is drawn, brought into sight
    // first with the wheel when the band is off the page, below or aside.
    [[nodiscard]] std::optional<juce::Point<int>> noteInSight(
        ui::CanvasPanel& view, domain::PlacementId placement, domain::TrackId track, double beats, int pitch);
    // The same point where a click writes: the piano roll of the track
    // unfolded first, by a double-click in its band, when it is not.
    [[nodiscard]] std::optional<juce::Point<int>> writePoint(
        ui::CanvasPanel& view, domain::PlacementId placement, domain::TrackId track, double beats, int pitch);
    // Where a beat of a lane is, brought into sight first with the wheel the
    // way a person scrolls, when the view does not show it.
    [[nodiscard]] juce::Point<int> playlistBeat(int lane, double beats);
    void wheel(juce::Component& target,
               juce::Point<int> at,
               float deltaY,
               bool shift = false,
               bool ctrl = false,
               bool alt = false);

    [[nodiscard]] std::size_t depth() const { return bus_.undoDepth(); }

    domain::CommandBus& bus_;
    const domain::ProjectState& state_;
    ui::WorkspaceView& view_;
    ui::History& history_;
    ui::CopilotHost& copilot_;
    ui::Selection& selection_;
    const ui::TransportClock& clock_;
    const ui::Tokens& tokens_;
    tracktion::Edit& edit_;
    ui::SampleHost& samples_;
    LevelMonitor& levels_;
    juce::DocumentWindow& window_;
    juce::Component& shell_;
    ui::TitleBarView& titleBar_;
    juce::File folder_;
    juce::File settings_;
    Run run_;
    std::function<void(bool)> finished_;

    std::vector<Step> steps_;
    std::size_t current_{0};
    bool begun_{false};
    bool acted_{false};
    bool timedOut_{false};
    bool mouseTouched_{false}; // the real mouse moved once, before the first step on screen
    double shellSinceMs_{0.0}; // since when a notification of Windows has been over Proof
    static constexpr double shellAtMostMs = 600000.0;

    // Per step: whether the probe was already written after a failure, and
    // how many refusals the bus had made when the step began.
    bool probed_{false};
    std::size_t refusalsAtStart_{0};

    // The windows meant to be shown that Windows does not show, as last said
    // (a check that does not see a window shown says what Windows says).
    juce::String windowsUnseen_;
    int windowsUnseenTimes_{0};
    double startedAtMs_{0.0};
    int settle_{0};

    juce::StringArray report_;
    int passed_{0};
    int failed_{0};

    // Carried from one step to the next.
    std::string savedState_;
    std::size_t savedDepth_{0};
    std::size_t transcriptBefore_{0};
    juce::File kit_;
    double audioStart_{0.0};
    juce::Rectangle<int> savedBounds_;
    std::string loudest_;
    std::vector<float> masterSeen_;
    double farBeats_{0.0};
    double tempoBefore_{0.0};
    int ringsBefore_{0}; // the Direction's rings painted before a reference is dropped
    double wheelAt_{0.0};
    Heard heardBefore_{};
    std::size_t tracksBefore_{0};
    SongExporter* exporter_{nullptr};
    juce::File exportsBefore_;
    double exportSeconds_{0.0};
    double exportRmsDb_{0.0};
    Rendered plain_{};
    double songEnd_{0.0};
    domain::AutomationLineId masterLine_{};
    domain::AutomationLineId panLine_{};
    std::string playedState_;
    std::string untouchedState_;
    std::size_t playedDepth_{0};
    double stepStartedMs_{0.0};
    std::size_t previewBuilds_{0};
    std::size_t measuredBefore_{0};
    bool watchTicks_{false};
    double lastTickMs_{0.0};
    double longestTickMs_{0.0};
    double measuringSince_{0.0};
    bool recordingMaster_{false};
    std::vector<std::pair<double, float>> playbackSeen_;
    bool recordingPlayback_{false};
    std::vector<std::pair<double, std::vector<engine::StripLevel>>> stripsSeen_;
    bool recordingStrips_{false};
    std::size_t droppedBefore_{0};
    std::function<bool(const juce::File&)> newProjectAt_;
    std::function<bool(const juce::File&)> openProjectAt_;
    std::function<bool(const juce::File&)> saveAsTo_;
    std::function<juce::String()> lastRefusal_;
    ApiKey* apiKey_{nullptr};
    std::function<juce::String()> keySaid_;
    std::function<Wiring::SingerKey()> singerKey_;
    std::function<void()> forgetSingerKey_;
    juce::File projectFolder_;
    juce::String fakeKey_;
    DirectionSession* direction_{nullptr};
    std::function<std::optional<CrashGuard::Previous>()> previousSession_;
    std::function<void(bool)> reopenAfterCrash_;
    std::function<juce::File()> reopenAsked_;
    std::function<void()> killCopilot_;
    juce::File material_;
    std::function<persistence::ProjectStore*()> projectStore_;
    std::function<void()> heartbeat_;
    std::function<bool()> askBeforeQuit_;
    std::function<bool()> askAboutExport_;
    juce::File refusedProject_;
    std::function<juce::File()> readableCopy_;
    PluginRack* rack_{nullptr};
    ui::RollScaleHost* rollScale_{nullptr};
    RollWindows* rollWindows_{nullptr};
    SampleWindows* sampleWindows_{nullptr};
    ui::ProofDesk* proof_{nullptr};
    ui::SuiteHost* suite_{nullptr};
    std::function<std::string(const std::string&)> suiteSetting_;
    ui::PositionReadoutHost* positionReadout_{nullptr};
    GuideView* guide_{nullptr};
    BaseSession* frontDoor_{nullptr};
    juce::File testPlugin_;
    const PlaybackProbe* probe_{nullptr};
    ui::ProjectObserver* project_{nullptr};
    MixSession* mix_{nullptr};
    StemSession* stems_{nullptr};
    ui::WorkspaceHost* workspaces_{nullptr};
    engine::AudioOutputKeeper* output_{nullptr};
    LivePlay* live_{nullptr};
    domain::live::Router* router_{nullptr};
    engine::AudioSettings* audio_{nullptr};
    KitSession* kitSession_{nullptr};
    SoundService* sounds_{nullptr};
    std::function<juce::File()> mcpFile_;
    TerminalSession* terminal_{nullptr};
    BusSession* busSession_{nullptr};
    VoiceInput* voice_{nullptr};
    engine::ContentStore* store_{nullptr};
    bool realMicrophone_{false};
    // The clock of the hand's events: two clicks a second apart are two
    // clicks, two within the double-click time are one double-click.
    juce::int64 handTime_{0};
    // The run has played the hand, so its steps are played with Proof in
    // front; the window of Proof last seen in front, the one brought back;
    // since when Windows refuses, 0 when it does not; how often the
    // foreground was taken back, and how long the steps waited for it in all.
    bool handPlayed_{false};
    juce::Component::SafePointer<juce::Component> lastFront_;
    double refusedSinceMs_{0.0};
    int frontTaken_{0};
    double frontWaitedMs_{0.0};
    // The steps left unplayed when Windows refused for too long.
    std::size_t unplayed_{0};
    // The test program of --verify-gestes that takes the foreground.
    std::unique_ptr<juce::ChildProcess> intruder_;

    // Cycles run and silent ones, per action before the play.
    std::map<std::string, int> cyclesByAction_;
    std::map<std::string, int> silentByAction_;
    // --verify-lecture: where the message thread stood when it stopped.
    std::unique_ptr<StallWatch> stallWatch_;
    int stalls_{0};
    // Plays whose meter was never read in a loud part of a beat: the message
    // thread late, not the sound.
    std::map<std::string, int> unreadByAction_;
    bool cycleSilent_{false};
    int reopenedBefore_{0};
    int historyScrolled_{0};

    // The generation.
    domain::TrackId leadTrack_{};
    std::string generationBaseline_;
    std::size_t generationDepth_{0};
    std::vector<domain::generation::GhostNote> firstGhosts_;
    std::vector<domain::generation::GhostNote> acceptedGhosts_;
};

} // namespace daw::app
