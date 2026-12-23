// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "Verification.h"

#include "ApiKey.h"
#include "BaseSession.h"
#include "MixSession.h"
#include "NativeWindow.h"
#include "PluginRack.h"
#include "RawKeyboard.h"
#include "StallWatch.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/MixCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/TempoCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/domain/serialization/Json.h"
#include "daw/engine/Export.h"
#include "daw/engine/MeterTap.h"
#include "daw/engine/Rendering.h"
#include "daw/persistence/ProjectStore.h"
#include "daw/ui/FrameTicker.h"
#include "daw/ui/Workspaces.h"
#include "daw/ui/model/PatternEditing.h"
#include "daw/ui/panels/AboutPanel.h"
#include "daw/ui/panels/BrowserPanel.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/ChannelRackPanel.h"
#include "daw/ui/panels/FluxPanel.h"
#include "daw/ui/panels/GenerationPanel.h"
#include "daw/ui/panels/MixerPanel.h"
#include "daw/ui/panels/TransportPanel.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <set>
#include <utility>

namespace daw::app
{
namespace
{

// The windows meant to be shown (visible, on the desktop) that Windows does
// not show, each with what Windows says of it; empty when all are shown.
juce::String windowsUnseen()
{
    juce::StringArray unseen;
    auto& desktop = juce::Desktop::getInstance();
    for (int index = 0; index < desktop.getNumComponents(); ++index)
    {
        auto* window = desktop.getComponent(index);
        if (window == nullptr || !window->isVisible())
            continue;
        auto* peer = window->getPeer();
        const auto state =
            peer != nullptr ? native::windowState(*peer) : juce::String::fromUTF8("sans fenêtre native");
        if (state != juce::String::fromUTF8("affichée"))
            unseen.add(juce::String::fromUTF8("« ") + window->getName() + juce::String::fromUTF8(" » ") +
                       state);
    }
    return unseen.joinIntoString(", ");
}

constexpr int tickMs = 120;

// Windows refusing the foreground this long, the run stops, not probant: a
// window that keeps it for good would hold the run and the screen.
constexpr double refusedAtMostMs = 10.0 * 60.0 * 1000.0;

// The runs shown on the screen, kept in front from their first step:
// their steps go through Windows (the hand, real keys, the
// menus of JUCE that close behind another window), or time repaints, which
// Windows hurries for the process in front (fluidite and canvas-charge, the
// lead's call; canvas-charge paints into an image, which no other window
// hides; fluidite also times the peer's own repaints and counts the screen's
// images). The exception: --verify-mix times the mixer's repaint too
// (VerificationMix.cpp, under 16 ms at the 95th percentile), and stays off the
// screen all the same. The others never take the
// foreground: they run beside the person, and beside a run on the screen. No
// default, and under MSVC a forgotten case is an error (C4062 is off by
// default; clang has -Wswitch-enum): a run added must be put on one side.
#if JUCE_MSVC
#pragma warning(push)
#pragma warning(error : 4062)
#endif
[[nodiscard]] bool shownOnScreen(Verification::Run run)
{
    using Run = Verification::Run;
    switch (run)
    {
    case Run::list:
    case Run::playback:
    case Run::crash:
    case Run::file:
    case Run::canvas:
    case Run::canvasLoad:
    case Run::gestures:
    case Run::captures:
    case Run::fluidity:
    case Run::flux:
    case Run::play:
    case Run::key:
    case Run::proof:
    case Run::copilot: // the cards, the field and the answer's buttons by the hand
    case Run::browser:
    case Run::guide:
    case Run::transcription:
    // Ctrl+L by the hand, the block chosen by a press on its head: a window over Proof would take that press.
    case Run::chant:
    case Run::english:
    // « Proches » opens a menu of JUCE, which closes while Proof is not in front; « Remplacer ce son » by the
    // hand, which checks what is under it on the screen. The application Claude in front made them fall
    // closing. Neither runs in the CI any more: only --verify-voix does.
    case Run::kit:
    case Run::sons:
        return true;
    case Run::reopen:
    case Run::legacy:
    case Run::mix:
    case Run::stems:
    case Run::audio:
    case Run::voice:
    case Run::rights:
    case Run::recovery:
    case Run::services:
    case Run::demoBuild:
    case Run::demo:
    case Run::refusal:
    case Run::opening:
    // No hand: its measures are its own (the opening, the stalls), a window taken to the front would change
    // them.
    case Run::quality:
    case Run::endurance:
    case Run::report:
    // Claude speaks to the door, and its box is answered by the check, not by a press on the screen.
    case Run::mcp:
    // The keys are given to the page itself; a hand would take the focus from it.
    case Run::terminal:
    case Run::assistant:
        return false;
    }
    return false;
}
#if JUCE_MSVC
#pragma warning(pop)
#endif

// Ticks left after a step is ready, so the window has painted what the step
// changed before it is photographed.
constexpr int settleTicks = 3;

constexpr double stepBeats = 0.25; // the rack's default resolution: sixteenths
constexpr int beatsPerBar = 4;

[[nodiscard]] juce::String fileSafe(const std::string& text)
{
    return juce::File::createLegalFileName(juce::String::fromUTF8(text.c_str())).replaceCharacter(' ', '-');
}

} // namespace

Verification::Verification(Wiring wiring)
    : bus_(wiring.bus)
    , state_(wiring.state)
    , view_(wiring.view)
    , history_(wiring.history)
    , copilot_(wiring.copilot)
    , selection_(wiring.selection)
    , clock_(wiring.clock)
    , tokens_(wiring.tokens)
    , edit_(wiring.edit)
    , samples_(wiring.samples)
    , levels_(wiring.levels)
    , window_(wiring.window)
    , shell_(wiring.shell)
    , titleBar_(wiring.titleBar)
    , folder_(std::move(wiring.folder))
    , settings_(std::move(wiring.settings))
    , run_(wiring.run)
    , finished_(std::move(wiring.finished))
    , newProjectAt_(std::move(wiring.newProjectAt))
    , openProjectAt_(std::move(wiring.openProjectAt))
    , saveAsTo_(std::move(wiring.saveAsTo))
    , lastRefusal_(std::move(wiring.lastRefusal))
    , probe_(wiring.probe)
    , project_(wiring.project)
    , mix_(wiring.mix)
    , stems_(wiring.stems)
    , workspaces_(wiring.workspaces)
    , output_(wiring.output)
    , live_(wiring.live)
    , router_(wiring.router)
    , audio_(wiring.audio)
    , kitSession_(wiring.kit)
    , sounds_(wiring.sounds)
    , mcpFile_(wiring.mcpFile)
    , terminal_(wiring.terminal)
    , busSession_(wiring.buses)
    , voice_(wiring.voice)
    , store_(wiring.store)
    , realMicrophone_(wiring.realMicrophone)
{
    // The hand of a verification moves no mouse: the wheel opened near an edge never moves the person's.
    view_.setPointerMoverForTest([](juce::Point<int>) {});
    exporter_ = wiring.exporter;
    apiKey_ = wiring.apiKey;
    keySaid_ = std::move(wiring.keySaid);
    singerKey_ = std::move(wiring.singerKey);
    forgetSingerKey_ = std::move(wiring.forgetSingerKey);
    projectFolder_ = std::move(wiring.projectFolder);
    direction_ = wiring.direction;
    previousSession_ = std::move(wiring.previousSession);
    reopenAfterCrash_ = std::move(wiring.reopenAfterCrash);
    reopenAsked_ = std::move(wiring.reopenAsked);
    killCopilot_ = std::move(wiring.killCopilot);
    projectStore_ = std::move(wiring.projectStore);
    heartbeat_ = std::move(wiring.heartbeat);
    askBeforeQuit_ = std::move(wiring.askBeforeQuit);
    askAboutExport_ = std::move(wiring.askAboutExport);
    rollScale_ = wiring.rollScale;
    rollWindows_ = wiring.rollWindows;
    sampleWindows_ = wiring.sampleWindows;
    proof_ = wiring.proof;
    suite_ = wiring.suite;
    suiteSetting_ = std::move(wiring.suiteSetting);
    positionReadout_ = wiring.positionReadout;
    frontDoor_ = wiring.base;
    guide_ = wiring.guide;
    refusedProject_ = wiring.refusedProject;
    readableCopy_ = std::move(wiring.readableCopy);
    rack_ = wiring.rack;
    testPlugin_ = wiring.testPlugin;
    material_ = std::move(wiring.material);
}

Verification::~Verification()
{
    ui::FrameTicker::holdStill(false);
    levels_.removeChangeListener(this);
    stopTimer();
    if (intruder_ != nullptr)
        static_cast<void>(intruder_->kill());
}

void Verification::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    if (source == &levels_ && recordingMaster_)
        masterSeen_.push_back(levelOf(engine::MeterTapPlugin::masterStrip.toStdString()).peakDb);
    if (source == &levels_ && recordingPlayback_ && clock_.isPlaying())
        playbackSeen_.emplace_back(clock_.positionBeats(),
                                   levelOf(engine::MeterTapPlugin::masterStrip.toStdString()).peakDb);
    if (source == &levels_ && recordingStrips_ && clock_.isPlaying())
        stripsSeen_.emplace_back(clock_.positionBeats(), levels_.levels());
}

void Verification::start()
{
    static_cast<void>(folder_.createDirectory());

    // The suite in grey off, the machine's setting left as it is: a note written by hand
    // in another step would show one after its pause. The suite's own steps switch it on and off.
    if (suite_ != nullptr)
        suite_->load(false, suite_->counts());

    // A step checks a zoom the moment the wheel turns: the screen is held
    // still, the glides and fades of the fluid mode wait. The
    // fluidity run lets them go for the step that proves them.
    ui::FrameTicker::holdStill(true);
    // A machine that asked Windows for no animation must not fail the steps that let them go.
    ui::FrameTicker::setReduced(false);

    // The hand and the rulers of the older passes were written for a canvas of 58 %
    // of the width. The table's default gives it 30 %, by choice:
    // those passes keep the width they measure, the browser's own pass, the
    // captures and the demonstration see the default. The demonstration runs on
    // small screens too, 1007 wide among them, where 17 % is under a page's
    // minimum and the browser covered the canvas.
    if (run_ != Run::browser && run_ != Run::captures && run_ != Run::demo && run_ != Run::english)
    {
        static_cast<void>(view_.setPageColumn("browser", 0.0, 0.17));
        static_cast<void>(view_.setPageColumn("canvas", 0.17, 0.58));
        static_cast<void>(view_.setPageColumn("channel_rack", 0.17, 0.58));
    }

    // No default, and under MSVC a run without its case is an error (C4062 is
    // off by default; clang has -Wswitch-enum), as for shownOnScreen.
#if JUCE_MSVC
#pragma warning(push)
#pragma warning(error : 4062)
#endif
    switch (run_)
    {
    case Run::list:
        buildList();
        break;
    case Run::reopen:
        buildReopen();
        break;
    case Run::legacy:
        buildLegacy();
        break;
    case Run::file:
        buildFile();
        break;
    case Run::canvas:
        buildCanvas();
        break;
    case Run::gestures:
        buildGestures();
        break;
    case Run::english:
        buildEnglish();
        break;
    case Run::captures:
        buildCaptures();
        break;
    case Run::canvasLoad:
        buildCanvasLoad();
        break;
    case Run::fluidity:
        buildFluidity();
        break;
    case Run::mix:
        buildMix();
        break;
    case Run::playback:
        buildList();
        break;
    case Run::stems:
        buildStems();
        break;
    case Run::transcription:
        buildTranscription();
        break;
    case Run::sons:
        buildSounds();
        break;
    case Run::chant:
        buildChant();
        break;
    case Run::play:
        buildPlay();
        break;
    case Run::audio:
        buildAudio();
        break;
    case Run::flux:
        buildFlux();
        break;
    case Run::kit:
        buildKit();
        break;
    case Run::guide:
        buildGuide();
        break;
    case Run::browser:
        buildBrowser();
        break;
    case Run::voice:
        buildVoice();
        break;
    case Run::key:
        buildKey();
        break;
    case Run::rights:
        buildRights();
        break;
    case Run::crash:
        buildCrash();
        break;
    case Run::recovery:
        buildRecovery();
        break;
    case Run::services:
        buildServices();
        break;
    case Run::demoBuild:
        buildDemo();
        break;
    case Run::demo:
        buildDemoWalk();
        break;
    case Run::refusal:
        buildRefusal();
        break;
    case Run::proof:
        buildProof();
        break;
    case Run::opening:
        buildOpening();
        break;
    case Run::quality:
        buildQuality();
        break;
    case Run::endurance:
        buildEndurance();
        break;
    case Run::report:
        buildReport();
        break;
    case Run::mcp:
        buildMcp();
        break;
    case Run::terminal:
        buildTerminal();
        break;
    case Run::assistant:
        buildAssistant();
        break;
    case Run::copilot:
        buildCopilot();
        break;
    }
#if JUCE_MSVC
#pragma warning(pop)
#endif

    report_.add(juce::String::fromUTF8("# Vérification — ") +
                juce::Time::getCurrentTime().toString(true, true));
    report_.add({});

    // A run that built no step would end on "0 passées, 0 en échec" and exit
    // as passed: it is a failure, and says so.
    if (steps_.empty())
        check(false, "la passe n'a bâti aucune étape : aucun cas de start() ne la construit");

    // --verify-proof took the key of its shell and paid a
    // call. Every run says last that it did not, unless --avec-cle asked for it: last, so that the
    // numbers of the steps cited elsewhere stay what they were.
    if (apiKey_ != nullptr)
        steps_.push_back(
            Step{"la clé de l'environnement n'est pas prise, sauf avec --avec-cle",
                 [this]
                 {
                     if (juce::JUCEApplicationBase::getCommandLineParameters().contains("--avec-cle"))
                     {
                         note("--avec-cle : la clé est prise, le modèle peut être appelé");
                         return;
                     }
                     check(apiKey_->source() != ApiKey::Source::environment,
                           "la variable DAW_IA_ANTHROPIC_API_KEY ignorée sans --avec-cle");
                     note(apiKey_->ignoredVariable() ? "la variable était là : ignorée"
                                                     : "la variable n'était pas là");
                 },
                 {},
                 4000.0});

    startTimer(tickMs);
}

void Verification::add(std::string title,
                       std::function<void()> act,
                       std::function<bool()> ready,
                       double timeoutMs)
{
    steps_.push_back(Step{std::move(title), std::move(act), std::move(ready), timeoutMs});
}

void Verification::timerCallback()
{
    // How long the message thread went without ticking, while a step is
    // watching for a freeze.
    if (watchTicks_)
    {
        const auto now = juce::Time::getMillisecondCounterHiRes();
        longestTickMs_ = std::max(longestTickMs_, now - lastTickMs_);
        lastTickMs_ = now;
    }

    if (current_ >= steps_.size())
    {
        stopTimer();
        finish();
        return;
    }

    auto& step = steps_[current_];

    if (const auto unseen = windowsUnseen(); unseen != windowsUnseen_)
    {
        windowsUnseen_ = unseen;
        if (unseen.isNotEmpty())
            ++windowsUnseenTimes_;
        note(unseen.isEmpty() ? std::string{"Windows affiche de nouveau toutes les fenêtres"}
                              : "Windows n'affiche pas : " + unseen.toStdString() +
                                    " ; au premier plan : " + native::foreground().toStdString());
    }

    // The window of Proof in front: the one brought back when another takes it.
    auto& desktop = juce::Desktop::getInstance();
    for (int index = 0; index < desktop.getNumComponents(); ++index)
        if (auto* window = desktop.getComponent(index); window != nullptr && windowInFront(*window))
            lastFront_ = window;

    if (!acted_)
    {
        if (!begun_)
        {
            report_.add({});
            report_.add("## " + juce::String(static_cast<int>(current_) + 1) + ". " +
                        juce::String::fromUTF8(step.title.c_str()));
            begun_ = true;
        }
        // A notification of Windows left on the screen takes the hand's clicks
        // until the machine is touched: the mouse moved a pixel and back, once.
        if (shownOnScreen(run_) && !mouseTouched_)
        {
            mouseTouched_ = true;
            const auto since = native::touchMouse();
            check(since >= 0 && since < 1000,
                  "la souris bougée d'un pixel et ramenée, comptée par Windows (dernière entrée il y a " +
                      std::to_string(since) + " ms)");
        }
        // One come since stays as well, the machine untouched: touched again, the step waits for it to
        // go; after 10 min the pass stops, not conclusive, rather than lose every click.
        if (auto* peer = window_.getPeer(); shownOnScreen(run_) && peer != nullptr)
        {
            const auto now = juce::Time::getMillisecondCounterHiRes();
            if (const auto over = native::shellOver(*peer); over.isNotEmpty())
            {
                if (shellSinceMs_ <= 0.0)
                {
                    shellSinceMs_ = now;
                    note("une fenêtre de Windows sur Proof : " + over.toStdString() +
                         " ; la souris bougée, l'étape attend qu'elle parte");
                }
                if (now - shellSinceMs_ < shellAtMostMs)
                {
                    static_cast<void>(native::touchMouse());
                    return;
                }
                check(false,
                      "une notification de Windows reste sur Proof depuis 10 min : la passe s'arrête, non "
                      "probante");
                unplayed_ = steps_.size() - current_;
                current_ = steps_.size();
                return;
            }
            else if (shellSinceMs_ > 0.0)
            {
                note("partie après " + juce::String((now - shellSinceMs_) / 1000.0, 1).toStdString() + " s");
                shellSinceMs_ = 0.0;
            }
        }
        if ((shownOnScreen(run_) || handPlayed_) && !inFront())
            return;
        acted_ = true;
        probed_ = false;
        refusalsAtStart_ = probe_ != nullptr ? probe_->refusalCount() : 0;
        settle_ = settleTicks;
        startedAtMs_ = juce::Time::getMillisecondCounterHiRes();
        StallWatch::context("étape " + std::to_string(current_ + 1) + " : " + step.title);
        if (step.act)
            step.act();
        return;
    }

    const auto waited = juce::Time::getMillisecondCounterHiRes() - startedAtMs_;
    if (step.ready && !step.ready() && waited < step.timeoutMs)
        return;

    if (step.ready && !step.ready() && !timedOut_)
    {
        timedOut_ = true;
        check(false, "l'étape n'a pas abouti en " + std::to_string(static_cast<int>(step.timeoutMs)) + " ms");
    }

    if (--settle_ > 0)
        return;

    // Whatever the bus refused during the step, even when every check passed:
    // a refusal nobody asserted on is how an action gets lost quietly.
    if (probe_ != nullptr && probe_->refusalCount() > refusalsAtStart_)
    {
        const auto& recent = probe_->recentRefusals();
        const auto count = std::min(probe_->refusalCount() - refusalsAtStart_, recent.size());
        for (auto line = recent.end() - static_cast<std::ptrdiff_t>(count); line != recent.end(); ++line)
            note("refus du bus : " + *line);
    }

    // Hours of steps: thousands of images, 200 to 300 ms of the message thread each.
    if (run_ != Run::endurance)
        snapshot(std::to_string(current_ + 1) + "-" + step.title);
    begun_ = false;
    acted_ = false;
    timedOut_ = false;
    ++current_;
}

bool Verification::inFront()
{
    const auto now = juce::Time::getMillisecondCounterHiRes();
    const auto waiting = refusedSinceMs_ > 0.0;
    const auto log = [this](const std::string& said)
    {
        juce::Logger::writeToLog(juce::String::fromUTF8(
            ("vérification, étape " + std::to_string(current_ + 1) + " : " + said).c_str()));
    };
    std::string said;
    if (RawKeyboard::proofInFront(false) && !window_.isMinimised())
    {
        if (!waiting)
            return true;
        said = "premier plan revenu à Proof";
    }
    else
    {
        const auto holder = native::foreground().toStdString();
        auto* last = lastFront_.getComponent();
        auto& target = last != nullptr && last->isVisible() ? *last : static_cast<juce::Component&>(window_);
        if (window_.isMinimised())
            window_.setMinimised(false);
        if (!bringToFront(target) || window_.isMinimised())
        {
            if (!waiting)
            {
                refusedSinceMs_ = now;
                said = "Windows refuse le premier plan, l'étape attend ; au premier plan : " + holder;
                note(said);
                log(said);
            }
            else if (now - refusedSinceMs_ >= refusedAtMostMs)
            {
                said = "Windows refuse le premier plan depuis 10 min : la passe s'arrête, non probante";
                check(false, said);
                log(said);
                frontWaitedMs_ += now - refusedSinceMs_;
                unplayed_ = steps_.size() - current_;
                current_ = steps_.size();
            }
            return false;
        }
        ++frontTaken_;
        said = "premier plan repris par la vérification ; au premier plan avant : " + holder;
    }
    if (waiting)
    {
        said += ", après " + juce::String((now - refusedSinceMs_) / 1000.0, 1).toStdString() + " s d'attente";
        frontWaitedMs_ += now - refusedSinceMs_;
        refusedSinceMs_ = 0.0;
        log(said);
    }
    note(said);
    return true;
}

// --- recording --------------------------------------------------------------

void Verification::check(bool passed, const std::string& what)
{
    (passed ? passed_ : failed_)++;
    report_.add(juce::String::fromUTF8(passed ? "- OK : " : "- **ÉCHEC** : ") +
                juce::String::fromUTF8(what.c_str()));

    // The first failure of a step carries the state it happened in: the
    // intermittent failures left nothing else to go on.
    if (!passed && !probed_ && probe_ != nullptr)
    {
        probed_ = true;
        note("état au premier échec : " + probe_->describe());
    }
    if (!passed)
        note("au premier plan : " + native::foreground().toStdString());
}

void Verification::note(const std::string& what)
{
    report_.add("- " + juce::String::fromUTF8(what.c_str()));
}

void Verification::snapshot(const std::string& name)
{
    // 200 to 300 ms of the message thread, the PNG encoded: --verify-lecture's guard counted them as the
    // application's stops during a play (step 523).
    StallWatch::excuse(true);
    const auto image = shell_.createComponentSnapshot(shell_.getLocalBounds(), true, 1.0f);
    const auto file = folder_.getChildFile(fileSafe(name) + ".png");
    static_cast<void>(file.deleteFile());

    juce::FileOutputStream stream{file};
    juce::PNGImageFormat png;
    if (stream.openedOk() && png.writeImageToStream(image, stream))
        report_.add("- capture : `" + file.getFileName() + "`");
    StallWatch::excuse(false);
}

Verification::Heard Verification::listen(const std::string& name, double beatsPerMinute, float floor)
{
    const auto file = folder_.getChildFile(fileSafe(name) + ".wav");
    static_cast<void>(file.deleteFile());

    Heard heard{};
    // As it plays: the freeze path of Tracktion's renderToFile unmutes
    // every track, and a muted track would be heard here.
    if (!engine::renderAsPlayed(edit_, file))
    {
        check(false, "le rendu hors ligne a échoué");
        return heard;
    }

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader{formats.createReaderFor(file)};
    if (reader == nullptr || reader->lengthInSamples <= 0)
    {
        check(false, "le rendu est vide");
        return heard;
    }

    juce::AudioBuffer<float> buffer{static_cast<int>(reader->numChannels),
                                    static_cast<int>(reader->lengthInSamples)};
    reader->read(&buffer, 0, buffer.getNumSamples(), 0, true, true);
    heard.seconds = static_cast<double>(buffer.getNumSamples()) / reader->sampleRate;

    // One window per sixteenth, the rack's own grid. A note starts where a
    // window is loud and the one before it was much quieter.
    const auto samplesPerStep =
        static_cast<int>(std::lround(60.0 / beatsPerMinute * stepBeats * reader->sampleRate));
    const auto steps = buffer.getNumSamples() / std::max(1, samplesPerStep);

    std::vector<float> levels;
    for (int step = 0; step < steps; ++step)
        levels.push_back(buffer.getRMSLevel(0, step * samplesPerStep, samplesPerStep));

    const auto loudest = levels.empty() ? 0.0f : *std::max_element(levels.begin(), levels.end());
    for (std::size_t step = 0; step < levels.size(); ++step)
    {
        const auto before = step == 0 ? 0.0f : levels[step - 1];
        // A tail only decays, so any rise above the window before is a new
        // note: a hat six decibels under a kick's tail still rises above it.
        if (levels[step] > loudest * floor && levels[step] > before * 1.25f)
        {
            heard.onsets.push_back(static_cast<int>(step));
            heard.onsetLevels.push_back(levels[step]);
        }
    }

    report_.add(juce::String::fromUTF8("- écoute : `") + file.getFileName() + "`, " +
                juce::String(heard.seconds, 2) + " s, " +
                juce::String(static_cast<int>(heard.onsets.size())) + " attaques");
    return heard;
}

void Verification::finish()
{
    // The drumkit folder was given to this machine's browser for the run, and
    // is taken back: the next run, and the person after it, find the browser
    // as it was.
    if (kit_ != juce::File{})
        samples_.removeFolder(kit_);

    // The sentinel: what held the message thread during the run, the verification's own
    // steps included, by total time.
    {
        const auto stops = StallWatch::counts();
        report_.add({});
        report_.add(juce::String::fromUTF8("## Le fil des messages"));
        report_.add(juce::String::fromUTF8("- arrêts de plus de 50 ms : ") + juce::String(stops.over50) +
                    juce::String::fromUTF8(", dont plus de 250 ms : ") + juce::String(stops.over250) +
                    juce::String::fromUTF8(" ; le pire ") + juce::String(stops.worstMs, 0) + " ms (" +
                    juce::String::fromUTF8(stops.worstContext.c_str()) + ")");
        report_.add(juce::String::fromUTF8(StallWatch::ranked().c_str()));
    }

    report_.add({});
    report_.add(juce::String::fromUTF8("## Résultat"));
    report_.add("- " + juce::String(passed_) + juce::String::fromUTF8(" vérifications passées, ") +
                juce::String(failed_) + juce::String::fromUTF8(" en échec"));
    // A window Windows did not show during the run: what was checked on
    // screen then proves nothing of the software.
    if (windowsUnseenTimes_ > 0)
        report_.add(
            juce::String::fromUTF8("- **Passage non probant à l'écran** : Windows n'a pas affiché une "
                                   "fenêtre ") +
            juce::String(windowsUnseenTimes_) +
            juce::String::fromUTF8(" fois (réduite ou cachée, voir les étapes)"));
    if (unplayed_ > 0)
        report_.add(
            juce::String::fromUTF8("- **Passage non probant à l'écran** : Windows a refusé le premier "
                                   "plan 10 min d'affilée, la passe s'est arrêtée ; ") +
            juce::String(static_cast<int>(unplayed_)) + juce::String::fromUTF8(" étapes non jouées"));
    if (frontTaken_ > 0 || frontWaitedMs_ > 0.0)
        report_.add(juce::String::fromUTF8("- Premier plan repris ") + juce::String(frontTaken_) +
                    juce::String::fromUTF8(" fois avant une étape, ") +
                    juce::String(frontWaitedMs_ / 1000.0, 1) +
                    juce::String::fromUTF8(" s d'attente en tout (voir les étapes)"));

    static_cast<void>(folder_.getChildFile("rapport.md").replaceWithText(report_.joinIntoString("\n")));

    if (run_ == Run::list)
    {
        const auto kept = domain::Value::object(
            {{"state", state_.toValue()}, {"undoDepth", domain::Value{static_cast<std::int64_t>(depth())}}});
        static_cast<void>(folder_.getChildFile("etat.json")
                              .replaceWithText(juce::String::fromUTF8(domain::json::write(kept).c_str())));
    }

    if (finished_)
        finished_(failed_ == 0);
}

// --- the doors a person uses -------------------------------------------------

juce::Component* Verification::panel(const char* id) const
{
    return view_.panel(id);
}

juce::Button* Verification::button(juce::Component& root, const juce::String& text) const
{
    if (auto* candidate = dynamic_cast<juce::Button*>(&root);
        candidate != nullptr && candidate->getButtonText() == text)
        return candidate;

    for (auto* child : root.getChildren())
    {
        if (auto* found = button(*child, text); found != nullptr)
            return found;
    }
    return nullptr;
}

void Verification::press(const juce::String& text)
{
    auto* found = button(view_, text);
    if (found == nullptr)
    {
        check(false, "aucun bouton « " + text.toStdString() + " »");
        return;
    }

    // What a click on the button ends in, without the click's own detour
    // through the message queue.
    if (found->onClick)
        found->onClick();
}

void Verification::doubleClick(juce::Component& target, juce::Point<int> at)
{
    const auto now = juce::Time::getCurrentTime();
    const auto position = at.toFloat();
    const juce::MouseEvent event{juce::Desktop::getInstance().getMainMouseSource(),
                                 position,
                                 juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier},
                                 juce::MouseInputSource::defaultPressure,
                                 0.0f,
                                 0.0f,
                                 0.0f,
                                 0.0f,
                                 &target,
                                 &target,
                                 now,
                                 position,
                                 now,
                                 2,
                                 false};
    target.mouseDoubleClick(event);
}

void Verification::click(juce::Component& target, juce::Point<int> at, bool right, bool shift, bool ctrl)
{
    // A button that cannot take the click drops it without a word: disabled,
    // hidden, or under a modal component. That is one way an action during
    // playback has "no effect", so it is said where it happens.
    if (auto* button = dynamic_cast<juce::Button*>(&target); button != nullptr)
    {
        std::string why;
        if (!button->isEnabled())
            why += " désactivé";
        // JUCE asks isVisible(), the component's own flag, not isShowing():
        // a button on a page behind another window still takes the click.
        if (!button->isVisible())
            why += " invisible";
        if (button->isCurrentlyBlockedByAnotherModalComponent())
        {
            auto* modal = juce::Component::getCurrentlyModalComponent();
            why += " sous un composant modal « " +
                   (modal != nullptr ? modal->getName().toStdString() : std::string{}) + " »";
        }
        if (!why.empty())
            note("clic sur « " + button->getButtonText().toStdString() + " » perdu :" + why);
    }

    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto now = juce::Time::getCurrentTime();

    auto held = juce::ModifierKeys{right ? juce::ModifierKeys::rightButtonModifier
                                         : juce::ModifierKeys::leftButtonModifier};
    if (shift)
        held = held.withFlags(juce::ModifierKeys::shiftModifier);
    if (ctrl)
        held = held.withFlags(juce::ModifierKeys::ctrlModifier);

    const auto position = at.toFloat();
    const juce::MouseEvent down{source,
                                position,
                                held,
                                juce::MouseInputSource::defaultPressure,
                                0.0f,
                                0.0f,
                                0.0f,
                                0.0f,
                                &target,
                                &target,
                                now,
                                position,
                                now,
                                1,
                                false};
    target.mouseDown(down);

    const juce::MouseEvent up{source,
                              position,
                              held.withoutMouseButtons(),
                              juce::MouseInputSource::defaultPressure,
                              0.0f,
                              0.0f,
                              0.0f,
                              0.0f,
                              &target,
                              &target,
                              now,
                              position,
                              now,
                              1,
                              false};
    target.mouseUp(up);
}

void Verification::drag(juce::Component& target,
                        juce::Point<int> from,
                        juce::Point<int> to,
                        bool ctrl,
                        bool middle,
                        bool shift,
                        bool alt,
                        bool right)
{
    if (right)
        parkPointer(); // a menu opened at the mouse appears under the real pointer
    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto now = juce::Time::getCurrentTime();
    const auto button =
        middle ? juce::ModifierKeys::middleButtonModifier
               : (right ? juce::ModifierKeys::rightButtonModifier : juce::ModifierKeys::leftButtonModifier);
    const auto held = juce::ModifierKeys{button | (ctrl ? juce::ModifierKeys::ctrlModifier : 0) |
                                         (shift ? juce::ModifierKeys::shiftModifier : 0) |
                                         (alt ? juce::ModifierKeys::altModifier : 0)};
    const auto start = from.toFloat();

    const juce::MouseEvent down{source,
                                start,
                                held,
                                juce::MouseInputSource::defaultPressure,
                                0.0f,
                                0.0f,
                                0.0f,
                                0.0f,
                                &target,
                                &target,
                                now,
                                start,
                                now,
                                1,
                                false};
    target.mouseDown(down);

    // Through every pixel in between, like a hand: a drag that jumped would
    // not prove that the moves in the middle merge into one entry.
    const auto distance = std::max(std::abs(to.x - from.x), std::abs(to.y - from.y));
    for (int index = 1; index <= distance; ++index)
    {
        const auto point = from.toFloat() +
                           (to - from).toFloat() * (static_cast<float>(index) / static_cast<float>(distance));
        const juce::MouseEvent moved{source,
                                     point,
                                     held,
                                     juce::MouseInputSource::defaultPressure,
                                     0.0f,
                                     0.0f,
                                     0.0f,
                                     0.0f,
                                     &target,
                                     &target,
                                     now,
                                     start,
                                     now,
                                     1,
                                     true};
        target.mouseDrag(moved);
    }

    const auto end = to.toFloat();
    const juce::MouseEvent up{source,
                              end,
                              held.withoutMouseButtons(),
                              juce::MouseInputSource::defaultPressure,
                              0.0f,
                              0.0f,
                              0.0f,
                              0.0f,
                              &target,
                              &target,
                              now,
                              start,
                              now,
                              1,
                              true};
    target.mouseUp(up);
}

void Verification::writeHit(const juce::File& file, double seconds)
{
    constexpr double rate = 44100.0;
    juce::AudioBuffer<float> buffer{1, static_cast<int>(seconds * rate)};
    buffer.clear();
    for (int index = 0; index < static_cast<int>(0.05 * rate); ++index)
        buffer.setSample(0, index, 0.8f * std::sin(static_cast<float>(index) * 0.2f));

    static_cast<void>(file.deleteFile());
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(
        stream,
        juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(1).withBitsPerSample(16));
    if (writer != nullptr)
        static_cast<void>(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
}

void Verification::key(const juce::KeyPress& press)
{
    static_cast<void>(view_.keyPressed(press));
}

void Verification::prompt(ui::GenerationPanel& bar, const juce::String& words)
{
    bar.field().setText(words, false);
    static_cast<void>(bar.field().keyPressed(juce::KeyPress{juce::KeyPress::returnKey}));
}

engine::StripLevel Verification::levelIn(const std::vector<engine::StripLevel>& levels,
                                         const std::string& strip)
{
    const auto found =
        std::find_if(levels.begin(),
                     levels.end(),
                     [&strip](const engine::StripLevel& level) { return level.strip == strip; });
    if (found != levels.end())
        return *found;

    engine::StripLevel silent{};
    silent.strip = strip;
    return silent;
}

engine::StripLevel Verification::levelOf(const std::string& strip) const
{
    return levelIn(levels_.levels(), strip);
}

void Verification::writeNotes(int row, const std::vector<double>& beats)
{
    // The channel chosen in the rack, then a click per note in the canvas in
    // PAT, on the channel's own pitch, in its band of the pattern edited.
    auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
    if (rack == nullptr || row < 0 || row >= static_cast<int>(state_.tracks().size()))
    {
        check(false, "le rack montre le canal " + std::to_string(row + 1));
        return;
    }
    click(*rack, rackChannel(row));

    // A person moves the mouse to the canvas after choosing the channel, and
    // the panels have long heard of the choice by then: a ChangeBroadcaster
    // speaks asynchronously. Here the next click comes at once, so the news is
    // delivered first.
    selection_.dispatchPendingMessages();

    // The song shows blocks; the pattern's notes are written in PAT, as a
    // person switches to it, and the song comes back with its view.
    const auto inSong = state_.transport().mode == domain::PlayMode::song;
    if (inSong)
    {
        press("PAT");
        settle();
    }
    if (auto* shown = panel("canvas"); shown == nullptr || !shown->isShowing())
        key(juce::KeyPress{juce::KeyPress::F5Key});

    if (auto* view = dynamic_cast<ui::CanvasPanel*>(panel("canvas")); view != nullptr)
    {
        const auto trackId = state_.tracks()[static_cast<std::size_t>(row)].id;
        const auto count = [this, trackId]
        {
            const auto* shown = state_.findPattern(selection_.pattern());
            const auto* clip = shown != nullptr ? shown->findClipForTrack(trackId) : nullptr;
            return clip != nullptr ? clip->notes.size() : std::size_t{0};
        };
        const auto before = count();
        const auto pitch = state_.tracks()[static_cast<std::size_t>(row)].channelPitch;
        // A click in the rack unfolds its channel's notes;
        // another channel's piano-roll left open is folded first.
        if (view->rollOpen() && view->rollTrack() != trackId)
        {
            view->closeRoll();
            settle();
        }

        // A pattern laid nowhere has no block in the canvas, which shows the
        // song in PAT as in SONG: its notes are written by
        // the commands a click in its band would send, one entry each, the
        // row opened with the first, and the report says so.
        if (!view->showsPattern())
        {
            for (const auto beat : beats)
            {
                domain::Note written{};
                written.id = domain::NoteId::generate();
                written.pitch = pitch;
                written.velocity = 100;
                written.startBeats = beat;
                written.lengthBeats = stepBeats;
                auto opened = ui::patternEditing::rowFor(state_, selection_.pattern(), trackId);
                auto commands = std::move(opened.opening);
                commands.push_back(std::make_unique<domain::AddNote>(opened.clipId, written));
                domain::GroupOptions group{};
                group.label = "écrire une note";
                static_cast<void>(bus_.executeGroup(std::move(commands), group));
            }
            note("écrire : le pattern n'est posé nulle part ; ses " + std::to_string(count() - before) +
                 " notes écrites par les commandes d'un clic");
            if (inSong)
            {
                press("SONG");
                settle();
            }
            return;
        }

        // At the scale of notes, where a click on a row writes: a view left
        // zoomed out by an earlier step is framed, as a hand would zoom in.
        if (!view->notesGrabbable())
            view->frameBlock(view->patternBlock());
        auto missing = 0;
        for (const auto beat : beats)
        {
            if (const auto at = writePoint(*view, view->patternBlock(), trackId, beat, pitch); at.has_value())
                click(*view, *at);
            else
                ++missing;
            // The first note reframes the band on what it plays and shows the
            // velocity strip: the canvas hears it before the next point is
            // asked, as it has long before a person's next click.
            settle();
        }
        // Folded again, and the whole song in sight: the steps that follow
        // find the canvas as SONG gave it back when the pattern was written
        // in a view of its own.
        view->closeRoll();
        view->showWholeSong();
        if (count() != before + beats.size())
            note("écrire dans la toile : " + std::to_string(count() - before) + " notes sur " +
                 std::to_string(beats.size()) + ", " + std::to_string(missing) + " hors de l'écran");
    }

    if (inSong)
    {
        press("SONG");
        settle();
    }
}

std::optional<juce::Point<int>>
Verification::bandPoint(ui::CanvasPanel& view, domain::TrackId track, double beats)
{
    // An empty band shows an octave over its channel's pitch: the hand goes
    // to its middle, away from the edges that stretch the band.
    const auto* owner = state_.findTrack(track);
    const auto own = owner != nullptr ? owner->channelPitch : 60;
    // Never on a note: Maj pressed on a note duplicates it.
    const auto* block = state_.findPlacement(view.patternBlock());
    const auto* pattern = block != nullptr ? state_.findPattern(block->patternId) : nullptr;
    const auto* row = pattern != nullptr ? pattern->findClipForTrack(track) : nullptr;
    const auto onNote = [row, beats](int pitch)
    {
        return row != nullptr && std::any_of(row->notes.begin(),
                                             row->notes.end(),
                                             [&](const domain::Note& note) {
                                                 return note.pitch == pitch && note.startBeats <= beats &&
                                                        beats < note.startBeats + note.lengthBeats;
                                             });
    };
    for (const auto pitch : {own + 6, own, 66, 60, 64, 72, 48})
    {
        if (!onNote(pitch) && view.notePointIn(view.patternBlock(), track, beats, pitch).has_value())
            return noteInSight(view, view.patternBlock(), track, beats, pitch);
    }
    return std::nullopt;
}

bool Verification::takeBandRange(ui::CanvasPanel& view,
                                 domain::TrackId track,
                                 double fromBeats,
                                 double toBeats)
{
    // The block of the pattern framed at the scale of notes, as a hand looks
    // before it takes a range (the view of the pattern alone was framed).
    if (view.showsPattern())
        view.frameBlock(view.patternBlock());
    const auto from = bandPoint(view, track, fromBeats + 0.01);
    // The point of a step is its middle: the last step of the range is the
    // one before toBeats.
    const auto last = bandPoint(view, track, toBeats - stepBeats);
    if (!from.has_value() || !last.has_value() || last->getX() <= from->getX())
        return false;
    // Along the row it started on: the drag stays in its band.
    drag(view, *from, {last->getX(), from->getY()}, false, false, true);
    const auto zone = view.bandZone();
    const auto taken = zone.has_value() && std::abs(zone->first - fromBeats) < 1e-9 &&
                       std::abs(zone->second - toBeats) < 1e-9;
    if (!taken)
        note("plage de la bande : de " + from->toString().toStdString() + " à " +
             last->toString().toStdString() + ", prise " +
             (zone.has_value() ? std::to_string(zone->first) + " à " + std::to_string(zone->second)
                               : std::string{"aucune"}) +
             ", grille " + view.timelineArea().toString().toStdString());
    return taken;
}

void Verification::settle()
{
    if (project_ != nullptr)
        project_->dispatchPendingMessages();
    selection_.dispatchPendingMessages();
    if (proof_ != nullptr)
        proof_->dispatchPendingMessages();
    if (frontDoor_ != nullptr)
        frontDoor_->dispatchPendingMessages();
}

std::optional<juce::Point<int>> Verification::noteInSight(
    ui::CanvasPanel& view, domain::PlacementId placement, domain::TrackId track, double beats, int pitch)
{
    // In PAT the canvas used to show the pattern alone, framed at the scale
    // of notes; it keeps the song, and the hand frames
    // the block it aims at, as a double-click on it does.
    if (state_.transport().mode == domain::PlayMode::pattern && !view.notesGrabbable() && !placement.isNil())
        view.frameBlock(placement);
    auto at = view.notePointIn(placement, track, beats, pitch);
    for (int notch = 0; notch < 400 && at.has_value() && !view.timelineArea().contains(*at); ++notch)
    {
        const auto area = view.timelineArea();
        if (at->getX() < area.getX() || at->getX() >= area.getRight())
            wheel(view, area.getCentre(), at->getX() >= area.getRight() ? -0.1f : 0.1f, true);
        else
            wheel(view, area.getCentre(), at->getY() >= area.getBottom() ? -0.1f : 0.1f);
        at = view.notePointIn(placement, track, beats, pitch);
    }
    return at;
}

std::optional<juce::Point<int>> Verification::writePoint(
    ui::CanvasPanel& view, domain::PlacementId placement, domain::TrackId track, double beats, int pitch)
{
    // A sampler's band is written in where it is.
    if (const auto* sampler = state_.findTrack(track); sampler != nullptr && sampler->sample.has_value())
        return noteInSight(view, placement, track, beats, pitch);

    if (!view.rollOpen() || view.rollTrack() != track)
    {
        // The double-click lands on the beat to write, on a row the band
        // shows: the zoom of the piano roll keeps it under the hand.
        const auto* owner = state_.findTrack(track);
        const auto own = owner != nullptr ? owner->channelPitch : 60;
        std::optional<juce::Point<int>> aim;
        for (const auto candidate : {pitch, own + 6, own, 60, 64, 72, 48, 36})
        {
            if (view.notePointIn(placement, track, beats, candidate).has_value())
            {
                aim = noteInSight(view, placement, track, beats, candidate);
                break;
            }
        }
        if (!aim.has_value())
            return std::nullopt;
        doubleClick(view, *aim);
        if (!view.rollOpen() || view.rollTrack() != track)
            return std::nullopt;
    }
    return noteInSight(view, placement, track, beats, pitch);
}

void Verification::hoverAt(juce::Component& target, juce::Point<int> at)
{
    const auto now = juce::Time::getCurrentTime();
    const auto position = at.toFloat();
    const juce::MouseEvent event{juce::Desktop::getInstance().getMainMouseSource(),
                                 position,
                                 juce::ModifierKeys{},
                                 juce::MouseInputSource::defaultPressure,
                                 0.0f,
                                 0.0f,
                                 0.0f,
                                 0.0f,
                                 &target,
                                 &target,
                                 now,
                                 position,
                                 now,
                                 0,
                                 false};
    target.mouseMove(event);
}

void Verification::wheel(
    juce::Component& target, juce::Point<int> at, float deltaY, bool shift, bool ctrl, bool alt)
{
    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto now = juce::Time::getCurrentTime();

    auto held = juce::ModifierKeys{};
    if (shift)
        held = held.withFlags(juce::ModifierKeys::shiftModifier);
    if (ctrl)
        held = held.withFlags(juce::ModifierKeys::ctrlModifier);
    if (alt)
        held = held.withFlags(juce::ModifierKeys::altModifier);

    const auto position = at.toFloat();
    const juce::MouseEvent event{source,
                                 position,
                                 held,
                                 juce::MouseInputSource::defaultPressure,
                                 0.0f,
                                 0.0f,
                                 0.0f,
                                 0.0f,
                                 &target,
                                 &target,
                                 now,
                                 position,
                                 now,
                                 0,
                                 false};

    juce::MouseWheelDetails details{};
    details.deltaX = 0.0f;
    details.deltaY = deltaY;
    details.isReversed = false;
    details.isSmooth = false;
    details.isInertial = false;
    target.mouseWheelMove(event, details);
}

juce::Point<int> Verification::playlistBeat(int lane, double beats)
{
    auto* view = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
    if (view == nullptr)
        return {};

    // A notch at a time, as a hand turns it.
    constexpr float notch = 0.25f;
    for (int turn = 0; turn < 400; ++turn)
    {
        const auto point = view->pointFor(lane, beats);
        const auto area = view->timelineArea();
        const auto centre = area.getCentre();

        if (point.getX() < area.getX() + 2)
            wheel(*view, centre, notch, true);
        else if (point.getX() >= area.getRight() - 2)
            wheel(*view, centre, -notch, true);
        else if (point.getY() < area.getY())
            wheel(*view, centre, notch);
        else if (point.getY() >= area.getBottom())
            wheel(*view, centre, -notch);
        else
            return point;
    }
    return view->pointFor(lane, beats);
}

// --- the list ------------------------------------------------------------------

void Verification::buildList()
{
    add("disposition",
        [this]
        {
            // Everything opens where the manifest says, whatever a previous
            // session left behind.
            for (const auto* id : {"canvas", "channel_rack", "history", "copilot"})
                static_cast<void>(view_.showPage(id, true));
            for (const auto* id : {"plugin_chain", "tracks"})
                static_cast<void>(view_.showPage(id, false));

            check(panel("transport") != nullptr && panel("transport")->isShowing(),
                  "le transport est dans la barre");
            for (const auto* id : {"canvas", "channel_rack", "history", "copilot"})
                check(panel(id) != nullptr && panel(id)->isShowing(),
                      std::string{"la page "} + id + " est ouverte");
            check(panel("piano_roll") == nullptr && panel("playlist") == nullptr,
                  "ni piano-roll ni playlist : la toile les remplace");
            check(button(view_, "PAT") != nullptr && button(view_, "PAT")->getToggleState(),
                  "PAT est allumé");
        });

    add("F5 ouvre la toile, F5 la referme",
        [this]
        {
            static_cast<void>(view_.showPage("canvas", false));
            key(juce::KeyPress{juce::KeyPress::F5Key});
            check(panel("canvas")->isShowing(), "F5 ouvre la toile");
            key(juce::KeyPress{juce::KeyPress::F5Key});
            check(!panel("canvas")->isShowing(), "F5 referme la toile, qui était devant");
            key(juce::KeyPress{juce::KeyPress::F5Key});
            check(panel("canvas")->isShowing(), "F5 la rouvre");
        });

    add(
        "deux pistes, un pattern qui ne se pose pas",
        [this]
        {
            // The tracks are made through the bus: the track list is not what
            // this list verifies.
            static_cast<void>(
                bus_.execute(std::make_unique<domain::AddTrack>(domain::TrackId::generate(), "Kick", 0.0)));
            static_cast<void>(
                bus_.execute(std::make_unique<domain::AddTrack>(domain::TrackId::generate(), "Hat", -6.0)));

            savedDepth_ = depth();
            press("+ Pattern");
        },
        [this] { return !state_.patterns().empty(); });

    add("le pattern existe, sans placement",
        [this]
        {
            check(state_.patterns().size() == 1, "un pattern");
            check(state_.arrangement().empty(), "aucune pose dans la playlist");
            check(depth() == savedDepth_ + 1, "une entrée d'historique");
            // « + Pattern » makes one bar; this walk is
            // written for four, as the pattern was.
            check(state_.patterns().size() == 1 && bus_.execute(std::make_unique<domain::SetPatternLength>(
                                                                    state_.patterns().front().id, 16.0))
                                                       .ok(),
                  "le pattern dure quatre mesures");
        });

    add("le mode pattern joue le pattern sans pose",
        [this]
        {
            writeNotes(0, {0.0, 1.0, 2.0, 3.0});

            const auto heard = listen("3-mode-pattern", 120.0);
            check(std::abs(heard.seconds - 8.0) < 0.2,
                  "le rendu dure la longueur du pattern, 8 s (16 temps)");
            check(heard.onsets == std::vector<int>{0, 4, 8, 12}, "quatre kicks, sur les pas 1, 5, 9, 13");
        });

    add("poser le pattern huit fois",
        [this]
        {
            // In PAT the canvas shows the pattern alone: blocks are laid on
            // the song, once the canvas has heard of it.
            press("SONG");
            check(state_.transport().mode == domain::PlayMode::song, "SONG est pris");
            settle();

            auto* playlist = panel("canvas");
            for (int index = 0; index < 8; ++index)
                click(*playlist, playlistBeat(0, 16.0 * index + 0.5));

            check(state_.arrangement().size() == 8, "huit poses");

            std::vector<double> starts;
            for (const auto& placement : state_.arrangement())
                starts.push_back(placement.startBeats);
            check(starts == std::vector<double>{0, 16, 32, 48, 64, 80, 96, 112}, "aux mesures 1, 5, 9 … 29");

            const auto heard = listen("4-chanson-huit-poses", 120.0);
            check(std::abs(heard.seconds - 64.0) < 0.3, "le morceau dure 32 mesures, 64 s");
            check(heard.onsets.size() == 32, "32 kicks : quatre par pose");
        });

    add(
        "en chanson, la lecture traverse la playlist",
        [this] { static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>())); },
        [this] { return clock_.positionBeats() > 3.0; },
        8000.0);

    add("LA preuve : une édition du pattern dans la toile, huit poses changées",
        [this]
        {
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            savedDepth_ = depth();

            writeNotes(1, {0.5, 1.5, 2.5, 3.5});

            check(state_.patterns().front().clips.size() == 2, "la ligne du Hat est ouverte dans le pattern");
            check(state_.arrangement().size() == 8, "toujours huit poses, aucune copiée");

            const auto heard = listen("5-preuve-hat-partout", 120.0);
            check(heard.onsets.size() == 64, "64 attaques : le hat s'entend dans les huit poses");

            bool everyLaying = true;
            for (int laying = 0; laying < 8; ++laying)
            {
                for (const auto step : {2, 6, 10, 14})
                {
                    if (std::find(heard.onsets.begin(), heard.onsets.end(), laying * 64 + step) ==
                        heard.onsets.end())
                        everyLaying = false;
                }
            }
            check(everyLaying, "aux mêmes pas dans chacune des huit poses");
        });

    add("Ctrl+Z retire le hat des huit poses",
        [this]
        {
            const auto lit = depth() - savedDepth_;
            note("quatre clics séparés = " + std::to_string(lit) +
                 " entrées d'historique (le premier ouvre la ligne du Hat dans la même) ; autant de Ctrl+Z");
            for (std::size_t index = 0; index < lit; ++index)
                key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});

            const auto heard = listen("5b-apres-ctrl-z", 120.0);
            check(heard.onsets.size() == 32, "de retour à 32 attaques, dans les huit poses à la fois");
        });

    add("glisser un bloc, en retirer un",
        [this]
        {
            savedState_ = domain::json::write(state_.toValue());
            savedDepth_ = depth();

            auto* playlist = panel("canvas");
            const auto fourth = state_.arrangement()[3].id;
            // Grabbed by its middle (its edges shorten it)
            // and let go eight beats further: the move snaps to the bar
            // as a whole, and eight beats is two bars with nothing to round.
            drag(*playlist, playlistBeat(0, 56.0), playlistBeat(0, 64.0));

            const auto* moved = state_.findPlacement(fourth);
            check(moved != nullptr && moved->startBeats == 56.0,
                  "le 4e bloc a suivi, à la mesure près (mesure 15)");
            check(depth() == savedDepth_ + 1, "un glissé = une seule entrée d'historique");

            bool othersStill = true;
            for (std::size_t index = 0; index < 8; ++index)
            {
                if (index != 3 && state_.arrangement()[index].startBeats != 16.0 * static_cast<double>(index))
                    othersStill = false;
            }
            check(othersStill, "les sept autres n'ont pas bougé");

            click(*playlist, playlistBeat(0, 16.0 * 6 + 2.0), true);
            check(state_.arrangement().size() == 7, "clic droit : le bloc disparaît");
            check(state_.patterns().size() == 1, "le pattern reste");
        });

    add("deux Ctrl+Z remettent tout en place",
        [this]
        {
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(domain::json::write(state_.toValue()) == savedState_,
                  "l'arrangement est identique, à l'octet près");
        });

    add("glisser un bloc vers le bas le range sur une nouvelle ligne, sans rien changer au son",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            savedState_ = domain::json::write(state_.toValue());
            savedDepth_ = depth();
            const auto before = listen("5c-avant-ligne", 120.0);
            const auto lines = state_.lanes().size();
            const auto second = state_.arrangement()[1].id;

            // Straight down, from the line of pattern 1 to the empty one under
            // it: the block keeps its beat and changes line.
            drag(*playlist, playlistBeat(0, 24.0), playlistBeat(static_cast<int>(lines), 24.0));

            check(state_.lanes().size() == lines + 1, "une ligne de plus, créée par le glissé");
            const auto* moved = state_.findPlacement(second);
            check(moved != nullptr && moved->laneId == state_.lanes().back().id,
                  "le 2e bloc est sur la nouvelle ligne");
            check(moved != nullptr && std::abs(moved->startBeats - 16.0) < 1e-9,
                  "à son temps, 16 : un glissé vertical ne décale pas");
            check(depth() == savedDepth_ + 1, "la ligne et le glissé : une seule entrée d'historique");

            const auto after = listen("5d-apres-ligne", 120.0);
            check(after.onsets == before.onsets, "les mêmes attaques aux mêmes pas : une ligne ne sonne pas");

            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(domain::json::write(state_.toValue()) == savedState_,
                  "Ctrl+Z : la ligne et le bloc reviennent, à l'octet près");
        });

    add("un deuxième pattern pour le copilote",
        [this]
        {
            press("+ Pattern");
            if (state_.patterns().size() == 2)
                static_cast<void>(bus_.execute(
                    std::make_unique<domain::SetPatternLength>(state_.patterns().back().id, 16.0)));
            writeNotes(1, {0.0, 0.5, 1.0, 1.5, 2.0, 2.5, 3.0, 3.5});
            check(state_.patterns().size() == 2, "deux patterns");
            check(state_.arrangement().size() == 8, "le pattern 2 n'est pas posé");
        });

    add(
        "le copilote est prêt",
        {},
        [this] { return copilot_.status() == ui::CopilotHost::Status::ready; },
        30000.0);

    add(
        "« répète le pattern 1 huit fois puis ajoute le pattern 2 »",
        [this]
        {
            check(copilot_.status() == ui::CopilotHost::Status::ready, "le copilote répond");
            savedState_ = domain::json::write(state_.toValue());
            savedDepth_ = depth();
            transcriptBefore_ = copilot_.transcript().size();
            copilot_.ask("répète le pattern 1 huit fois puis ajoute le pattern 2");
        },
        [this]
        {
            return copilot_.transcript().size() > transcriptBefore_ + 1 &&
                   copilot_.status() != ui::CopilotHost::Status::working;
        },
        120000.0);

    add("ce que le copilote a fait",
        [this]
        {
            const auto& lines = copilot_.transcript();
            if (!lines.empty())
                note("réponse : « " + lines.back().text + " »");

            check(depth() == savedDepth_ + 1, "une seule entrée d'historique");

            const auto& entries = history_.entries();
            const auto last = history_.cursor() > 0 ? &entries[history_.cursor() - 1] : nullptr;
            check(last != nullptr && last->actor == domain::Actor::copilot, "marquée copilote");

            const auto& first = state_.patterns()[0];
            const auto& second = state_.patterns()[1];
            const auto ofFirst = state_.placementsOf(first.id).size();
            const auto ofSecond = state_.placementsOf(second.id);
            note("poses du pattern 1 : " + std::to_string(ofFirst) +
                 ", du pattern 2 : " + std::to_string(ofSecond.size()));
            check(ofFirst >= 8, "le pattern 1 est posé au moins huit fois");
            check(ofSecond.size() == 1, "le pattern 2 est posé une fois");
            if (!ofSecond.empty())
            {
                double end = 0.0;
                for (const auto* placement : state_.placementsOf(first.id))
                    end = std::max(end, placement->startBeats + first.lengthBeats);
                check(ofSecond.front()->startBeats >= end - 0.001, "le pattern 2 vient après le pattern 1");
            }
            check(state_.patterns().size() == 2, "aucun pattern créé pour répéter");
        });

    add("un Ctrl+Z défait tout ce que le copilote a fait",
        [this]
        {
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(domain::json::write(state_.toValue()) == savedState_,
                  "l'arrangement d'avant la demande, à l'octet près");
            key(juce::KeyPress{'y', juce::ModifierKeys::ctrlModifier, 0});
            check(depth() == savedDepth_ + 1, "Ctrl+Y le refait");
        });

    add("PAT isole le pattern 2",
        [this]
        {
            selection_.selectPattern(state_.patterns()[1].id);
            press("PAT");
            check(state_.transport().mode == domain::PlayMode::pattern, "PAT est pris");
            check(state_.transport().auditionedPattern == state_.patterns()[1].id, "sur le pattern 2");

            const auto heard = listen("8-pat-pattern-2", 120.0);
            check(std::abs(heard.seconds - 8.0) < 0.2, "le rendu ne dure que le pattern, 8 s");
            check(heard.onsets == std::vector<int>({0, 2, 4, 6, 8, 10, 12, 14}),
                  "seuls les huit hats du pattern 2");

            press("SONG");
            check(state_.transport().mode == domain::PlayMode::song, "SONG ramène l'arrangement");
        });

    add("le tempo à 90",
        [this]
        {
            const auto before = listen("9a-tempo-120", 120.0);
            static_cast<void>(bus_.execute(std::make_unique<domain::SetTempoPointBpm>(
                domain::ProjectState::originTempoPointId(), 90.0)));
            const auto after = listen("9b-tempo-90", 90.0);

            check(std::abs(after.seconds - before.seconds * 120.0 / 90.0) < 0.5,
                  "le morceau s'allonge de 4/3 : " + std::to_string(before.seconds) + " s -> " +
                      std::to_string(after.seconds) + " s");
            check(after.onsets == before.onsets,
                  "chaque attaque reste sur son pas : aucun décalage entre les pistes");
        });

    add("renommer",
        [this]
        {
            static_cast<void>(
                bus_.execute(std::make_unique<domain::RenamePattern>(state_.patterns()[1].id, "Refrain")));
            note("le renommage passe par le bus : la boîte de dialogue de la playlist est modale, et une "
                 "vérification "
                 "automatique ne tape pas dedans");
        });

    add("le nouveau nom dans le rack, puis supprimer et rétablir",
        [this]
        {
            // Read a step later: the transport rebuilds its chooser when it
            // hears of the change, and it hears asynchronously.
            auto* transport = panel("transport");
            bool named = false;
            for (auto* child : transport->getChildren())
            {
                if (auto* chooser = dynamic_cast<juce::ComboBox*>(child); chooser != nullptr)
                {
                    for (int index = 0; index < chooser->getNumItems(); ++index)
                        named = named || chooser->getItemText(index) == "Refrain";
                }
            }
            check(named, "« Refrain » dans le sélecteur du transport");

            savedState_ = domain::json::write(state_.toValue());
            static_cast<void>(bus_.execute(std::make_unique<domain::RemovePattern>(state_.patterns()[1].id)));
            check(state_.patterns().size() == 1, "supprimé, avec ses poses");
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(domain::json::write(state_.toValue()) == savedState_, "Ctrl+Z le remet au même endroit");
        });

    // --- the additions -------------------------------------------------

    add(
        "Espace lance la lecture",
        [this] { key(juce::KeyPress{juce::KeyPress::spaceKey}); },
        [this] { return clock_.isPlaying(); },
        8000.0);

    add(
        "Espace l'arrête",
        [this]
        {
            check(clock_.isPlaying(), "la lecture tournait");
            key(juce::KeyPress{juce::KeyPress::spaceKey});
        },
        [this] { return !clock_.isPlaying(); },
        8000.0);

    add(
        "le navigateur montre un drumkit",
        [this]
        {
            // A drumkit of two samples, written here so the list needs nothing
            // from the machine it runs on.
            kit_ = folder_.getChildFile("drumkit");
            static_cast<void>(kit_.createDirectory());
            writeHit(kit_.getChildFile("Kick 808.wav"), 0.4);
            writeHit(kit_.getChildFile("Clap.wav"), 1.5);

            samples_.addFolder(kit_);
            auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser"));
            check(browser != nullptr && browser->isShowing(), "la page Navigateur est ouverte");
        },
        [this]
        {
            // Listed on another thread: the disk is never asked by the page.
            const auto folders = samples_.searchFolders();
            return folders != nullptr && folders->count(kit_.getFullPathName().toStdString()) != 0;
        },
        5000.0);

    add("ses deux samples sont dans la table, et se glissent",
        [this]
        {
            auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser"));
            if (browser == nullptr)
                return;

            // Found by its path, not by its rank: the browser shows every
            // folder this machine was given, and a run that stopped before
            // its end leaves its own behind.
            check(browserItem(kit_) != nullptr, "le dossier du drumkit est dans les places");
            check(browser->selectSound(kit_.getChildFile("Clap.wav")), "son dossier montre ses sons");
            samples_.stopAudition();
            check(browser->results().size() == 2, "ses deux samples y sont");
            check(browser->dragOf(0).toString().startsWith("sample:"), "un sample se glisse par son chemin");
        });

    add("déposer un sample sous les canaux du rack crée un canal sampler",
        [this]
        {
            auto* rack = dynamic_cast<juce::DragAndDropTarget*>(panel("channel_rack"));
            check(rack != nullptr, "le rack accepte un dépôt");
            if (rack == nullptr)
                return;

            const auto tracks = state_.tracks().size();
            savedDepth_ = depth();

            const auto below = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"))
                                   ->channelBounds(static_cast<int>(tracks) + 2)
                                   .getCentre();
            const juce::DragAndDropTarget::SourceDetails details{
                "sample:" + kit_.getChildFile("Kick 808.wav").getFullPathName(), panel("browser"), below};
            check(rack->isInterestedInDragSource(details), "un sample du navigateur l'intéresse");
            rack->itemDropped(details);

            check(state_.tracks().size() == tracks + 1, "un canal de plus");
            check(depth() == savedDepth_ + 1, "une seule entrée d'historique");
            const auto& added = state_.tracks().back();
            check(added.sample.has_value() && added.sample->name == "Kick 808.wav",
                  "le canal joue « Kick 808.wav »");
            check(added.name == "Kick 808", "nommé d'après le sample");
            if (added.sample.has_value())
                note("octets copiés dans le projet : " + std::to_string(added.sample->blob.byteCount) +
                     ", empreinte " + added.sample->blob.digest.substr(0, 12) + "…");
        });

    add("le canal sampler joue ses notes",
        [this]
        {
            // In pattern mode, on the pattern the rack shows.
            press("PAT");
            const auto row = static_cast<int>(state_.tracks().size()) - 1;

            const auto before = listen("20a-avant-sampler", 90.0);
            writeNotes(row, {0.25, 1.25, 2.25, 3.25});
            const auto after = listen("20b-canal-sampler", 90.0);

            bool heard = true;
            for (const auto step : {1, 5, 9, 13})
                heard =
                    heard && std::find(after.onsets.begin(), after.onsets.end(), step) != after.onsets.end();
            check(heard, "le sample s'entend sur les pas 2, 6, 10, 14 qu'on vient d'écrire");
            // The hats on the steps right after a sampler hit sit under its
            // tail and cannot be told apart by level; the ones that follow a
            // silent step can, and they must all still be there.
            bool hatsKept = true;
            for (const auto step : {0, 4, 8, 12})
                hatsKept = hatsKept &&
                           std::find(after.onsets.begin(), after.onsets.end(), step) != after.onsets.end();
            check(hatsKept,
                  "les hats du pattern sont toujours là : le sampler s'ajoute, il ne remplace rien");
            note("attaques avant : " + std::to_string(before.onsets.size()) +
                 ", après : " + std::to_string(after.onsets.size()) +
                 " ; un hat collé derrière un coup du sampler est sous sa queue");

            // Left in PAT on purpose: a sample dropped on the playlist must be
            // heard even when the rack was the last thing played.
        });

    add("déposer un sample sur la playlist pose un clip audio",
        [this]
        {
            auto* playlistPanel = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            check(playlistPanel != nullptr, "la playlist accepte un dépôt");
            if (playlistPanel == nullptr)
                return;

            double end = 0.0;
            for (const auto& placement : state_.arrangement())
                end = std::max(end,
                               placement.startBeats + state_.findPattern(placement.patternId)->lengthBeats);
            audioStart_ = end + 4.0;

            savedDepth_ = depth();
            const juce::DragAndDropTarget::SourceDetails details{
                "sample:" + kit_.getChildFile("Clap.wav").getFullPathName(),
                panel("browser"),
                playlistBeat(0, audioStart_ + 0.5)};
            playlistPanel->itemDropped(details);

            check(state_.audioClips().size() == 1, "un clip audio");
            check(depth() == savedDepth_ + 1, "une seule entrée d'historique : la piste et le clip ensemble");
            check(state_.transport().mode == domain::PlayMode::song,
                  "le dépôt passe en mode chanson : en PAT, le clip serait muet");
            if (!state_.audioClips().empty())
            {
                const auto& clip = state_.audioClips().front();
                check(clip.startBeats == audioStart_,
                      "posé à la mesure sous le pointeur, temps " + std::to_string(clip.startBeats));
                check(std::abs(clip.sample.seconds - 1.5) < 0.01, "il dure son sample : 1,5 s");
            }

            const auto heard = listen("21-clip-audio", 90.0);
            const auto step = static_cast<int>(std::lround(audioStart_ / stepBeats));
            check(std::find(heard.onsets.begin(), heard.onsets.end(), step) != heard.onsets.end(),
                  "le clap s'entend à son temps");
            check(heard.seconds >= audioStart_ * 60.0 / 90.0 + 1.4, "le rendu va jusqu'au bout du clap");
        });

    add("Ctrl + glisser sélectionne une zone",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            // The song as a whole: at the scale of notes Ctrl + drag catches
            // notes, here it is blocks that are picked.
            settle();
            playlist->showWholeSong();

            // From the empty space above the first lane? The lanes start right
            // under the ruler; the band starts in lane 0 before beat 0 is not
            // possible, so it starts on an empty spot of lane 1 and sweeps up
            // over the first two layings of pattern 1.
            // Both ends in sight before either is aimed at: bringing the
            // second into view must not move the first.
            static_cast<void>(playlistBeat(0, 1.0));
            const auto from = playlistBeat(1, 30.0);
            const auto to = playlistBeat(0, 1.0);
            drag(*playlist, from, to, true);

            check(playlist->selected().size() == 2,
                  "deux blocs pris dans la zone : " + std::to_string(playlist->selected().size()));
        });

    add("Ctrl + clic ajoute un bloc à la sélection, Ctrl + Maj + clic aussi",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            click(*playlist, playlistBeat(0, 32.0 + 2.0), false, false, true);
            check(playlist->selected().size() == 3, "Ctrl + clic : trois blocs sélectionnés");
            click(*playlist, playlistBeat(0, 32.0 + 2.0), false, false, true);
            check(playlist->selected().size() == 2, "un second Ctrl + clic le retire");
            click(*playlist, playlistBeat(0, 32.0 + 2.0), false, true, true);
            check(playlist->selected().size() == 3, "Ctrl + Maj + clic, l'ajoute aussi");
            click(*playlist, playlistBeat(0, 32.0 + 2.0), false, true, true);
            check(playlist->selected().size() == 2, "et le retire");
        });

    add("Ctrl+B duplique la sélection juste après elle",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            const auto placements = state_.arrangement().size();
            savedDepth_ = depth();
            static_cast<void>(playlist->keyPressed(juce::KeyPress{'b', juce::ModifierKeys::ctrlModifier, 0}));

            check(state_.arrangement().size() == placements + 2, "deux poses de plus");
            check(depth() == savedDepth_ + 1, "une seule entrée d'historique");

            // The selection covered beats 0 to 32; its copy starts at 32 and 48,
            // on top of the layings already there — a duplicate is a laying.
            int at32 = 0;
            int at48 = 0;
            for (const auto& placement : state_.arrangement())
            {
                at32 += placement.startBeats == 32.0 ? 1 : 0;
                at48 += placement.startBeats == 48.0 ? 1 : 0;
            }
            check(at32 >= 2 && at48 >= 2, "les copies commencent aux temps 32 et 48");
            check(playlist->selected().size() == 2,
                  "la sélection passe aux copies, prête pour un autre Ctrl+B");

            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(state_.arrangement().size() == placements, "un Ctrl+Z les retire toutes les deux");
        });

    add("Ctrl+C puis Ctrl+V colle à la tête de lecture",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            // The selection: the first laying only.
            click(*playlist, playlistBeat(0, 2.0));
            check(playlist->selected().size() == 1, "un bloc sélectionné au clic");

            static_cast<void>(playlist->keyPressed(juce::KeyPress{'c', juce::ModifierKeys::ctrlModifier, 0}));
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetPosition>(100.0)));

            const auto placements = state_.arrangement().size();
            static_cast<void>(playlist->keyPressed(juce::KeyPress{'v', juce::ModifierKeys::ctrlModifier, 0}));

            check(state_.arrangement().size() == placements + 1, "une pose de plus");
            const auto pasted =
                std::any_of(state_.arrangement().begin(),
                            state_.arrangement().end(),
                            [](const domain::Placement& placement) { return placement.startBeats == 100.0; });
            check(pasted, "au temps 100, là où est la tête");
        });

    add("Suppr retire la sélection, Ctrl+Z la rend",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            savedState_ = domain::json::write(state_.toValue());
            const auto placements = state_.arrangement().size();

            static_cast<void>(playlist->keyPressed(juce::KeyPress{juce::KeyPress::deleteKey}));
            check(state_.arrangement().size() == placements - 1, "le bloc collé est retiré");

            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(domain::json::write(state_.toValue()) == savedState_, "Ctrl+Z le remet, à l'octet près");
        });

    addAuditionSteps();
    addPlaylistViewSteps();
    addPreviewSteps();
    addClipboardSteps();

    // --verify-lecture stops here: the project is the one the meters of the
    // list play, built by the same steps, and the cycles take their place.
    if (run_ == Run::playback)
    {
        addPlaybackCycles();
        return;
    }

    addMeterSteps();
    addMixerSteps();
    addTempoSteps();
    addSearchSteps();
    addVelocitySteps();
    addRackSteps();
    addWorkflowSteps();
    addNavigationSteps();
    addExportSteps();
    addAutomationSteps();
    addGenerationSteps();
    addFormSteps();
    addLearningSteps();
    addZoneSteps();
    addCanvasSteps();
    addParcoursSteps();
    addGestureSteps();

    // --- the title bar -----------------------------------------------------------

    add("la barre de titre remplace celle du système",
        [this]
        {
            check(!window_.isUsingNativeTitleBar(), "plus de barre de titre Windows");
            check(titleBar_.isShowing(), "la barre de Proof Studio est affichée");
            check(titleBar_.projectName().isNotEmpty(),
                  "elle porte le nom du projet : « " + titleBar_.projectName().toStdString() + " »");

            int buttons = 0;
            juce::StringArray labels;
            for (auto* child : titleBar_.getChildren())
            {
                if (auto* button = dynamic_cast<juce::TextButton*>(child); button != nullptr)
                {
                    ++buttons;
                    labels.add(button->getButtonText());
                }
            }
            check(labels.contains("Fichier"), "le menu Fichier");
            check(labels.contains(juce::String::fromUTF8(u8"Fenêtres")), "« Fenêtres » près de Fichier");
            // The beatmaker alone: no switch to show. The window's buttons
            // have a component of their own since the band.
            check(buttons == 1 + 1, "Fichier, Fenêtres : aucun workspace à choisir");
            check(titleBar_.windowButtons().getNumChildComponents() == 3,
                  "réduire, agrandir, fermer à l'autre bout");

            bool transportSwitch = false;
            if (auto* transport = panel("transport"); transport != nullptr)
            {
                for (auto* child : transport->getChildren())
                {
                    if (auto* button = dynamic_cast<juce::TextButton*>(child); button != nullptr)
                        transportSwitch = transportSwitch || button->getButtonText() == "ProofProd";
                }
            }
            check(!transportSwitch, "le transport ne porte plus les workspaces");
        });

    add("Ctrl+S enregistre",
        [this]
        {
            static_cast<void>(shell_.keyPressed(juce::KeyPress{'s', juce::ModifierKeys::ctrlModifier, 0}));
            check(titleBar_.status() == juce::String(u8"enregistré"), "la barre dit « enregistré »");
        });

    add("double-clic sur la barre : agrandir, puis rendre sa taille",
        [this]
        {
            // On the caption, as Windows delivers it: the bar no
            // longer handles the double-click, the system does.
            const auto before = window_.getBounds();
            doubleClickCaption();
            check(window_.isFullScreen(), "la fenêtre est agrandie");
            savedBounds_ = before;
        });

    add("le second double-clic rend la taille d'avant",
        [this]
        {
            doubleClickCaption();
            check(!window_.isFullScreen(), "elle ne l'est plus");
            check(window_.getBounds() == savedBounds_, "et elle a repris sa place");
        });

    // The workspaces of presentation workshops are shown only by a launch
    // with --atelier. Nothing in a normal launch leads to them, neither the
    // bar nor a request by name.
    add("Les workspaces d'atelier ne sont pas dans la barre, ni demandables par leur nom",
        [this]
        {
            std::vector<std::string> ids, labels;
            for (const auto& manifest : ui::Workspaces::builtIn().all())
            {
                labels.push_back(manifest.label);
                if (manifest.workshop)
                    ids.push_back(manifest.id);
            }
            for (const auto& label : labels)
            {
                bool shown = false;
                for (auto* child : titleBar_.getChildren())
                    if (auto* button = dynamic_cast<juce::TextButton*>(child);
                        button != nullptr && button->getButtonText() == juce::String::fromUTF8(label.c_str()))
                        shown = true;
                check(!shown, "aucun bouton « " + label + " »");
            }

            check(workspaces_ != nullptr, "le changement de workspace est branché");
            if (workspaces_ == nullptr)
                return;

            check(workspaces_->available().size() == 1, "un seul workspace offert, le beatmaker");
            for (const auto& id : ids)
            {
                workspaces_->request(id);
                check(workspaces_->current() == "beatmaker", id + " demandé par son nom : refusé");
            }
            check(panel("transport") != nullptr, "le beatmaker est toujours affiché");
        });
}

void Verification::buildReopen()
{
    add("réouverture",
        [this]
        {
            const auto kept =
                domain::json::read(folder_.getChildFile("etat.json").loadFileAsString().toStdString());
            check(kept.ok(), "l'état gardé à la fermeture est lisible");
            if (!kept.ok())
                return;

            check(*kept.value().find("state") == state_.toValue(),
                  "même état après réouverture par un autre processus");
            check(kept.value().intAt("undoDepth").value() == static_cast<std::int64_t>(depth()),
                  "même profondeur d'historique : " + std::to_string(depth()));
            check(state_.transport().mode == domain::PlayMode::pattern, "rouvert en mode pattern");
        });

    add("elle sonne pareil",
        [this]
        {
            press("SONG");
            const auto heard = listen("11-rouvert", 90.0);
            check(heard.onsets.size() > 0, "le morceau rouvert sonne");
        });
}

// --verify-canvas: the canvas alone, on whatever project is open.
void Verification::buildCanvas()
{
    addCanvasSteps();
    // The canvas's own steps play no hand. The foreground
    // is taken back all the same, here before the first hand (Parcours).
    for (auto& step : intrusionSteps("avant la première main"))
        steps_.push_back(std::move(step));
    addParcoursSteps();
    addGestureSteps();
    addWindowSteps();
}

// A window of another process takes the foreground, as the application
// Claude, a terminal or the desktop may, and stays behind
// until the end; the step after it finds Proof in front again, and the report
// saying so. Started by this process while in front, Notepad may take it.
// shortcut: Windows 10's Notepad, one process of its own; where notepad.exe hands over to another
// process, kill() would leave its window open, and a test program of our own would replace it.
std::vector<Verification::Step> Verification::intrusionSteps(const std::string& where)
{
    auto taken = std::make_shared<int>(0);
    return {Step{"Premier plan : un programme d'essai, d'un autre processus, le prend " + where,
                 [this, taken]
                 {
                     *taken = frontTaken_;
                     if (intruder_ != nullptr)
                         static_cast<void>(intruder_->kill());
                     intruder_ = std::make_unique<juce::ChildProcess>();
                     check(intruder_->start("notepad.exe", 0), "le Bloc-notes de Windows est lancé");
                 },
                 [] { return !RawKeyboard::proofInFront(false); },
                 10000.0},
            Step{"Premier plan : repris par la vérification avant cette étape, et dit au rapport",
                 [this, taken]
                 {
                     // The line the report holds last, before any check of this step: under
                     // its title, what inFront() said of the foreground taken back.
                     const auto said = report_.isEmpty() ? juce::String{} : report_[report_.size() - 1];
                     check(frontTaken_ == *taken + 1, "repris une fois");
                     check(said.startsWith(juce::String::fromUTF8(
                               "- premier plan repris par la vérification ; au premier plan avant : ")) &&
                               said.contains(juce::String::fromUTF8("d'un autre processus")),
                           "dit sous cette étape, avec l'intrus");
                     check(RawKeyboard::proofInFront(false), "Proof est au premier plan");
                     check(intruder_ != nullptr && intruder_->isRunning(),
                           "le Bloc-notes est toujours ouvert, derrière");
                 }}};
}

// --verify-gestes: the gestures of the canvas alone, played through the
// window; also part of --verify-canvas and --verify.
void Verification::buildGestures()
{
    addGestureSteps();

    // Where the rack's steps begin, in the middle of the
    // gestures; the steps after it are played as before.
    const auto intrusion = intrusionSteps("au milieu des gestes");
    const auto rack = std::find_if(
        steps_.begin(), steps_.end(), [](const Step& step) { return step.title.starts_with("Rack :"); });
    steps_.insert(rack != steps_.end() ? rack
                                       : steps_.begin() + static_cast<std::ptrdiff_t>(steps_.size() / 2),
                  intrusion.begin(),
                  intrusion.end());
    addPileSteps();
    addScreenSteps();
    addFinishSteps();
}

// --verify-canvas-charge: the canvas on a loaded project, measured.
void Verification::buildCanvasLoad()
{
    addCanvasLoadSteps();
}

void Verification::buildLegacy()
{
    add("un projet des neuf premières semaines",
        [this]
        {
            check(state_.patterns().size() == 2, "deux patterns : celui du clip, celui du rack");
            check(state_.arrangement().size() == 2, "deux poses");
            press("SONG");

            // The clip starts at beat 8 with hits on its first four beats,
            // the pattern at beat 12 with the same: beats 8 to 15.
            const auto heard = listen("12-ancien-projet", 120.0);
            check(std::abs(heard.seconds - 8.0) < 0.2, "il dure jusqu'au temps 16, 8 s");
            check(heard.onsets == std::vector<int>({32, 36, 40, 44, 48, 52, 56, 60}),
                  "une attaque sur chaque temps de 8 à 15 : là où les clips commençaient");
        });
}

// A double-click on the title bar's caption, just right of the File button,
// delivered as Windows delivers it. Outside Windows, the window is maximised
// and restored the way the system would.
void Verification::doubleClickCaption()
{
    auto* peer = window_.getPeer();
    auto* file = button(titleBar_, "Fichier");
    if (peer == nullptr || file == nullptr)
    {
        check(false, "la fenêtre ou le bouton Fichier manque");
        return;
    }

    const auto gap = titleBar_.localPointToGlobal(
        juce::Point<int>{file->getRight() + tokens_.integer("space.sm"), file->getBounds().getCentreY()});
    if (!native::doubleClickCaption(*peer, gap))
        window_.setFullScreen(!window_.isFullScreen());
}

// The File menu and the window, past the dialogs: Windows' file dialog is not
// something a script can fill, so each step hands the function behind it the
// folder a person would have picked. The run ends on a real "Enregistrer
// sous", which closes this process and starts another on the copy.
juce::AlertWindow* Verification::alertSaying(const juce::String& text)
{
    auto& desktop = juce::Desktop::getInstance();
    for (int index = 0; index < desktop.getNumComponents(); ++index)
        if (auto* alert = dynamic_cast<juce::AlertWindow*>(desktop.getComponent(index));
            alert != nullptr && alert->getName().contains(text))
            return alert;
    return nullptr;
}

void Verification::buildFile()
{
    // --- « Exporter » clicked by the hand, and Windows'
    // dialog asked of Windows: shown, owned by Proof's window (so above it), in front; once closed, Proof's
    // window takes clicks again. Unowned, it went behind Proof, which waited for it unseen. The other
    // verifications write into a folder given in advance and never see it.
    // Not proven here: a dialog left behind by a race that no longer exists once it is owned.
    struct Exported
    {
        int formatId;
        const char* name;
        const char* title;
    };
    static constexpr Exported exported[] = {
        {SongExporter::wavFormatId, "le morceau en WAV", "Exporter"},
        {SongExporter::midiFormatId, "les notes en MIDI", "Exporter les notes"}};
    auto fixed = std::make_shared<std::optional<juce::File>>();
    auto errorBefore = std::make_shared<juce::String>();
    for (const auto& format : exported)
    {
        add(
            std::string{"Fichier > Exporter... pour "} + format.name + " : la boîte",
            [this, fixed, errorBefore, format]
            {
                if (exporter_ == nullptr)
                {
                    check(false, "l'export est branché");
                    return;
                }
                // The notes of PAT's pattern: « La boucle » exports them, none and the export says so
                // instead. A verification's project has none: a channel, its pattern and a note, in one
                // group; PAT on it.
                if (format.formatId == SongExporter::midiFormatId)
                {
                    const auto channel = domain::TrackId::generate();
                    const auto pattern = domain::PatternId::generate();
                    const auto row = domain::ClipId::generate();
                    domain::Note written{};
                    written.id = domain::NoteId::generate();
                    written.pitch = 60;
                    written.velocity = 100;
                    written.lengthBeats = 1.0;
                    std::vector<std::unique_ptr<domain::Command>> commands;
                    commands.push_back(std::make_unique<domain::AddTrack>(
                        channel, "Notes", 0.0, domain::TrackId::generate()));
                    commands.push_back(std::make_unique<domain::CreatePattern>(pattern, "Notes", 4.0));
                    commands.push_back(std::make_unique<domain::AddPatternTrack>(pattern, row, channel));
                    commands.push_back(std::make_unique<domain::AddNote>(row, written));
                    domain::GroupOptions group;
                    group.label = "une note à exporter";
                    check(bus_.executeGroup(std::move(commands), group).ok(),
                          "un canal, son pattern, une note");
                    selection_.selectPattern(pattern);
                    static_cast<void>(bus_.execute(
                        std::make_unique<domain::TransportSetMode>(domain::PlayMode::pattern, pattern)));
                }
                *fixed = exporter_->fixedFolder();
                *errorBefore = exporter_->lastError();
                exporter_->writeInto(std::nullopt);
                openExportDialog();
            },
            [] {
                return dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent()) !=
                       nullptr;
            },
            3000.0);

        add(
            std::string{"« Exporter » cliqué par la main : la fenêtre de Windows s'ouvre devant Proof"},
            [this, format]
            {
                auto* dialog =
                    dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
                auto* formats =
                    dialog != nullptr ? dialog->getComboBoxComponent(SongExporter::formatField) : nullptr;
                auto* go = dialog != nullptr ? dialog->getButton("Exporter") : nullptr;
                if (formats == nullptr || go == nullptr)
                {
                    check(false, "la boîte d'export et son bouton « Exporter »");
                    return;
                }
                formats->setSelectedId(format.formatId, juce::sendNotificationSync);
                click(*go, go->getLocalBounds().getCentre());
            },
            [this, errorBefore]
            {
                auto* peer = window_.getPeer();
                return (peer != nullptr && native::fileDialog(*peer).title.isNotEmpty()) ||
                       (exporter_ != nullptr && exporter_->lastError() != *errorBefore);
            },
            10000.0);

        add(
            std::string{"la fenêtre « "} + format.title +
                " » : à Proof, au premier plan ; Annuler n'écrit rien",
            [this, errorBefore, format]
            {
                auto* peer = window_.getPeer();
                const auto shown = peer != nullptr ? native::fileDialog(*peer) : native::FileDialog{};
                check(shown.title == juce::String::fromUTF8(format.title),
                      "une fenêtre de Windows « " + shown.title.toStdString() + " »" +
                          (exporter_ != nullptr && exporter_->lastError() != *errorBefore
                               ? " (l'export dit : " + exporter_->lastError().toStdString() + ")"
                               : std::string{}));
                check(shown.ownedByPeer, "elle appartient à la fenêtre de Proof, donc au-dessus d'elle");
                check(shown.inFront, "elle est au premier plan (" + native::foreground().toStdString() + ")");
                exportsBefore_ = exporter_ != nullptr ? exporter_->lastExport() : juce::File{};
                native::close(shown);
            },
            [this]
            {
                auto* peer = window_.getPeer();
                return peer != nullptr && native::fileDialog(*peer).title.isEmpty() &&
                       juce::Component::getCurrentlyModalComponent() == nullptr;
            },
            5000.0);

        add("fermée : Proof répond, rien n'est écrit",
            [this, fixed]
            {
                check(juce::Component::getCurrentlyModalComponent() == nullptr, "plus rien n'attend");
                auto* peer = window_.getPeer();
                check(peer != nullptr && native::enabled(*peer), "la fenêtre de Proof reprend les clics");
                check(exporter_ != nullptr && exporter_->lastExport() == exportsBefore_ &&
                          !exporter_->running(),
                      "aucun export");
                if (exporter_ != nullptr)
                    exporter_->writeInto(*fixed);
            });
    }

    // --- The disk refuses, the work goes on, and
    // nothing is lost when it comes back.
    auto refused = std::make_shared<std::string>();
    add("le disque refuse d'écrire : le travail continue, la barre et une fenêtre le disent",
        [this, refused]
        {
            auto* store = projectStore_ ? projectStore_() : nullptr;
            if (store == nullptr || !heartbeat_)
            {
                check(false, "le journal du projet est branché");
                return;
            }
            store->failWritesForTest(true);
            check(bus_.execute(std::make_unique<domain::AddTrack>(
                                   domain::TrackId::generate(), "Disque plein", 0.0))
                      .ok(),
                  "une piste ajoutée pendant le refus");
            heartbeat_();
            check(store->pendingRows() >= 1, std::to_string(store->pendingRows()) + " ligne en attente");
            const auto status = titleBar_.status();
            check(status.contains(juce::String::fromUTF8("non enregistrée")),
                  "la barre : « " + status.toStdString() + " »");
            auto* shown = alertSaying(juce::String::fromUTF8("ne s'enregistre plus"));
            check(shown != nullptr, "une fenêtre dit que le projet ne s'enregistre plus");
            if (shown != nullptr)
                shown->exitModalState(0);
        });
    add("à la fermeture, la question : rien ne quitte derrière la personne",
        [this]
        {
            check(askBeforeQuit_ && askBeforeQuit_(), "la fermeture demande");
            auto* shown = alertSaying(juce::String::fromUTF8("non enregistrée"));
            check(shown != nullptr, "« Réessayer / Enregistrer ailleurs… / Quitter sans enregistrer »");
            if (shown != nullptr)
                shown->exitModalState(0);
        });
    add("le disque rendu : tout est écrit, la barre le dit, et le journal rejoue le projet à l'octet",
        [this]
        {
            auto* store = projectStore_ ? projectStore_() : nullptr;
            if (store == nullptr)
                return;
            store->failWritesForTest(false);
            heartbeat_();
            check(store->pendingRows() == 0, "plus rien en attente");
            const auto status = titleBar_.status();
            check(status.contains(juce::String::fromUTF8("rattrapée")),
                  "la barre : « " + status.toStdString() + " »");

            // Read back from the disk, beside the live project: the same bytes.
            auto reread = persistence::ProjectStore::open(store->folder());
            check(reread.ok(), "le journal se relit");
            if (!reread)
                return;
            domain::ProjectState state;
            const auto registry = domain::CommandRegistry::withBuiltinCommands();
            domain::CommandBus bus{state, registry};
            check(reread.value()->replayInto(bus).ok(), "il se rejoue");
            check(domain::json::write(state.toValue()) == domain::json::write(state_.toValue()),
                  "le projet relu est celui de l'écran, à l'octet");
            static_cast<void>(bus_.undo());
        });

    add("Ouvrir refuse un dossier qui n'est pas un projet",
        [this]
        {
            const auto notAProject = folder_.getChildFile("pas-un-projet");
            static_cast<void>(notAProject.createDirectory());
            check(openProjectAt_ && !openProjectAt_(notAProject), "refusé");
            check(lastRefusal_ && lastRefusal_().contains("n'est pas un projet"),
                  "le message : « " + (lastRefusal_ ? lastRefusal_().toStdString() : std::string{}) + " »");
        });

    add("Nouveau et Enregistrer sous refusent un projet qui existe",
        [this]
        {
            const auto existing = folder_.getChildFile("Existant.dawproj");
            static_cast<void>(existing.createDirectory());
            check(newProjectAt_ && !newProjectAt_(existing), "Nouveau refuse : le nom est pris");
            check(lastRefusal_ && lastRefusal_().contains(juce::String(u8"existe déjà")),
                  "le message : « " + (lastRefusal_ ? lastRefusal_().toStdString() : std::string{}) + " »");
            check(saveAsTo_ && !saveAsTo_(existing), "Enregistrer sous refuse : rien n'est écrasé");
            check(existing.getNumberOfChildFiles(juce::File::findFilesAndDirectories) == 0,
                  "le dossier existant n'a pas été touché");
        });

    // « À propos », from the File menu, as a person reaches it. What the
    // licences require to be said is on the page, and the licences in full.
    add(
        "Fichier > À propos de Proof Studio",
        [this]
        {
            auto* file = button(titleBar_, "Fichier");
            if (file == nullptr)
            {
                check(false, "le bouton Fichier");
                return;
            }
            click(*file, file->getLocalBounds().getCentre());
            chooseMenuItem(juce::String::fromUTF8("À propos de Proof Studio"), true);
        },
        [this]
        {
            // Shown, and seen: its licences are laid out at its first image.
            const auto* about = dynamic_cast<ui::AboutPanel*>(panel("about"));
            return about != nullptr && about->isShowing() && about->shownText().isNotEmpty();
        },
        3000.0);
    add("la page dit la version, le commit, et ce que les licences demandent",
        [this]
        {
            auto* about = dynamic_cast<ui::AboutPanel*>(panel("about"));
            if (about == nullptr)
            {
                check(false, "la page « À propos »");
                return;
            }
            const auto heading = about->heading().toStdString();
            check(heading == std::string{"Proof Studio Bêta 1 · "} + DAW_VERSION_LABEL,
                  "« " + heading + " »");
            const auto mentions = about->mentions();
            check(mentions.contains("Powered by Tracktion Engine"), "la mention de Tracktion");
            check(mentions.contains("NVIDIA") && mentions.contains("CC-BY-4.0"), "l'attribution de NVIDIA");
            check(mentions.contains("HTDemucs") && mentions.contains("Meta Platforms"), "la mention de Meta");
            check(mentions.contains("Basic Pitch") && mentions.contains("Apache-2.0"),
                  "la mention de Basic Pitch");
            const auto licences = about->licences();
            check(licences.contains("JUCE") && licences.contains("Parakeet") && licences.contains("Spleeter"),
                  "les licences, " + std::to_string(licences.length()) + " caractères");
            check(!licences.contains("**") && !licences.contains("`") && !licences.contains("|---"),
                  "les licences se lisent comme un texte, sans la syntaxe du Markdown");
            // Laid out at the page's first image, not at the opening: there once it is seen.
            check(about->shownText() == licences, "les licences posées dans la page, une fois vue");
            const auto* tab = button(view_, juce::String::fromUTF8("À propos"));
            check(tab == nullptr || !tab->isVisible(), "aucun onglet dans la bande : le menu seul y mène");

            // The page is a window of its own, which the window's capture
            // does not show: its own.
            const auto image = about->createComponentSnapshot(about->getLocalBounds(), true, 1.0f);
            juce::PNGImageFormat png;
            juce::FileOutputStream out{folder_.getChildFile("4b-a-propos.png")};
            if (out.openedOk())
                static_cast<void>(png.writeImageToStream(image, out));
            static_cast<void>(view_.showPage("about", false));
        });

    // The window is moved by Windows, not by the bar. What the bar
    // does is answer the system's question — what is under this point — and
    // the question is asked here the way Windows asks it.
    add("la barre de titre répond à Windows comme une barre de titre",
        [this]
        {
            auto* peer = window_.getPeer();
            auto* file = button(titleBar_, "Fichier");
            auto& windowButtons = titleBar_.windowButtons();
            auto* minimise = button(windowButtons, juce::String::fromUTF8("\xe2\x80\x93"));
            auto* maximise = button(windowButtons, juce::String::fromUTF8("\xe2\x96\xa1"));
            auto* close = button(windowButtons, juce::String::fromUTF8("\xc3\x97"));
            if (peer == nullptr || file == nullptr || minimise == nullptr || maximise == nullptr ||
                close == nullptr)
            {
                check(false, "la fenêtre ou un bouton de la barre manque");
                return;
            }

            const auto at = [peer](juce::Component& where, juce::Point<int> local)
            { return native::hitTest(*peer, where.localPointToGlobal(local)); };
            if (at(titleBar_, {}) == "unsupported")
            {
                note("hors Windows : rien à demander au système");
                return;
            }

            // Just right of the last menu button (« Fenêtres » beside « Fichier »
            // When there are pages): the gap before the
            // name, which is caption as the name is.
            auto* windows = button(titleBar_, juce::String::fromUTF8("Fen\xc3\xaatres"));
            const auto* last = windows != nullptr && windows->isVisible() ? windows : file;
            const auto gap = juce::Point<int>{last->getRight() + tokens_.integer("space.sm"),
                                              last->getBounds().getCentreY()};
            const auto said = [](const juce::String& kind) { return " (" + kind.toStdString() + ")"; };

            check(at(titleBar_, gap) == "caption", "à côté du nom : la légende" + said(at(titleBar_, gap)));
            const auto centre = [](juce::Component& c) { return c.getLocalBounds().getCentre(); };
            check(at(*minimise, centre(*minimise)) == "minimise",
                  "le bouton réduire" + said(at(*minimise, centre(*minimise))));
            check(at(*maximise, centre(*maximise)) == "maximise",
                  "le bouton agrandir" + said(at(*maximise, centre(*maximise))));
            check(at(*close, centre(*close)) == "close",
                  "le bouton fermer" + said(at(*close, centre(*close))));
            check(at(*file, centre(*file)) == "client",
                  "le menu Fichier reste un bouton" + said(at(*file, centre(*file))));
            check(at(view_, centre(view_)) == "client",
                  "l'espace de travail reste à l'application" + said(at(view_, centre(view_))));
        });

    add("un double-clic sur la légende agrandit, un second rend la taille",
        [this]
        {
            auto* peer = window_.getPeer();
            auto* file = button(titleBar_, "Fichier");
            if (peer == nullptr || file == nullptr)
            {
                check(false, "la fenêtre ou le bouton Fichier manque");
                return;
            }

            const auto gap = [this, file]
            {
                return titleBar_.localPointToGlobal(juce::Point<int>{
                    file->getRight() + tokens_.integer("space.sm"), file->getBounds().getCentreY()});
            };
            savedBounds_ = window_.getBounds();

            if (!native::doubleClickCaption(*peer, gap()))
            {
                note("hors Windows : rien à demander au système");
                return;
            }
            check(window_.isFullScreen(), "agrandie");

            static_cast<void>(native::doubleClickCaption(*peer, gap()));
            check(!window_.isFullScreen(), "le second double-clic lui rend sa taille");
            check(window_.getBounds() == savedBounds_, "et sa place");
        });

    add("Enregistrer sous, la suite",
        [this]
        {
            static_cast<void>(folder_.getChildFile("Copie.dawproj").deleteRecursively());
            note("à la fin de ce rapport : copie vers `Copie.dawproj`, puis ce processus se ferme et un "
                 "autre s'ouvre sur la copie. Ce qu'elle contient se vérifie par --verify-reopen sur elle.");
        });
}

} // namespace daw::app

namespace daw::app
{

void Verification::addMeterSteps()
{
    // --- the meters ---------------------------------------------------------
    //
    // What a person does, in the order they do it: play before looking, look
    // while it plays, cut a track in the middle, ask the copilot, stop. No
    // figure below is read from a volume field: every one is measured.

    const auto master = engine::MeterTapPlugin::masterStrip.toStdString();

    // The first bar of the song, looped: a kick on every beat. The pattern
    // itself holds its hits in its first bar only and loops over four, so in
    // PAT a meter reads eight seconds of true silence out of eleven — right,
    // and useless to tell a copilot reading from a copilot guessing.
    add(
        "boucler la première mesure, Espace : les vu-mètres bougent",
        [this]
        {
            press("SONG");
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetLoop>(true, 0.0, 4.0)));
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetPosition>(0.0)));
            droppedBefore_ = levels_.meters().droppedBlocks();
            stripsSeen_.clear();
            recordingStrips_ = true;
            levels_.addChangeListener(this);
            key(juce::KeyPress{juce::KeyPress::spaceKey});
        },
        [this, master] { return clock_.isPlaying() && levelOf(master).peakDb > -60.0f; },
        6000.0);

    // The meters as they were in the loud part of a beat, not when this step
    // comes: after the step above, the runner settles and captures the
    // window, which takes longer on a loaded machine, and a reading taken at
    // the end of the beat hears the kick gone (the two failures).
    add("chaque piste mesure ce qu'elle joue, et seulement ça",
        [this, master]
        {
            recordingStrips_ = false;
            auto levels = levels_.levels();
            double at = -1.0;
            for (const auto& [beats, seen] : stripsSeen_)
            {
                const auto inBeat = beats - std::floor(beats);
                if (inBeat >= loudFromBeat && inBeat <= loudToBeat)
                {
                    levels = seen;
                    at = beats;
                }
            }
            note(at < 0.0 ? std::string{"aucune lecture dans le temps fort d'un battement : les vu-mètres de "
                                        "maintenant"}
                          : "lus à " + juce::String(at, 2).toStdString() + " temps ; l'étape arrive à " +
                                juce::String(clock_.positionBeats(), 2).toStdString() + " temps");
            const auto onMaster = levelIn(levels, master);
            note("master : crête " + juce::String(onMaster.peakDb, 1).toStdString() + " dBFS, RMS " +
                 juce::String(onMaster.rmsDb, 1).toStdString() + " dBFS");
            check(onMaster.peakDb > -60.0f, "le master mesure la lecture");

            float loudest = engine::StripLevel::floorDb;
            for (const auto& track : state_.tracks())
            {
                const auto level = levelIn(levels, track.id.toString());
                note(track.name + " : crête " + juce::String(level.peakDb, 1).toStdString() + " dBFS");
                if (level.peakDb > loudest)
                {
                    loudest = level.peakDb;
                    loudest_ = track.id.toString();
                }
            }
            check(loudest > -60.0f, "au moins une piste de la mesure bouclée mesure un signal");

            // The clap is laid after the end of the patterns, far outside the
            // loop: its meter must not move.
            if (!state_.audioClips().empty())
            {
                const auto clap = levelIn(levels, state_.audioClips().front().trackId.toString());
                check(clap.peakDb <= engine::StripLevel::floorDb + 1.0f,
                      "la piste du clap, hors de la boucle, reste à -100 dBFS");
            }

            check(onMaster.peakDb >= loudest - 0.1f, "le master n'est jamais sous sa piste la plus forte");
        });

    add(
        "couper la piste la plus forte pendant la lecture",
        [this]
        {
            const auto trackId = domain::TrackId::parse(loudest_);
            if (trackId)
                static_cast<void>(
                    bus_.execute(std::make_unique<domain::SetTrackMuted>(trackId.value(), true)));
        },
        [this] { return levelOf(loudest_).peakDb <= engine::StripLevel::floorDb + 1.0f; },
        2000.0);

    add(
        "la rendre : son vu-mètre repart au coup suivant",
        [this]
        {
            check(levelOf(loudest_).peakDb <= engine::StripLevel::floorDb + 1.0f,
                  "coupée, elle mesure -100 dBFS en moins de 2 s");
            const auto trackId = domain::TrackId::parse(loudest_);
            if (trackId)
                static_cast<void>(
                    bus_.execute(std::make_unique<domain::SetTrackMuted>(trackId.value(), false)));
        },
        [this] { return levelOf(loudest_).peakDb > -60.0f; },
        3000.0);

    add(
        "le copilote lit les vu-mètres",
        [this]
        {
            masterSeen_.clear();
            recordingMaster_ = true;
            levels_.addChangeListener(this);
            savedDepth_ = depth();
            transcriptBefore_ = copilot_.transcript().size();
            copilot_.ask(
                "Mesure le niveau crête du master maintenant et donne-le en dBFS, sans rien modifier.");
        },
        [this]
        {
            return copilot_.transcript().size() > transcriptBefore_ + 1 &&
                   copilot_.status() != ui::CopilotHost::Status::working;
        },
        120000.0);

    add("ce qu'il a lu est ce que le vu-mètre mesure",
        [this, master]
        {
            recordingMaster_ = false;
            levels_.removeChangeListener(this);

            const auto& lines = copilot_.transcript();
            std::string answer;
            for (const auto& line : lines)
                if (line.from == ui::CopilotHost::Line::From::copilot)
                    answer = line.text;
            note("réponse : « " + answer + " »");
            note(std::to_string(masterSeen_.size()) + " lectures du vu-mètre du master pendant la demande");
            check(depth() == savedDepth_, "aucune entrée d'historique : une lecture ne modifie rien");

            // Every figure the answer gives in dB, against what the master
            // meter read while the copilot was working.
            const auto text = juce::String::fromUTF8(answer.c_str())
                                  .replaceCharacter(',', '.')
                                  .replaceCharacter(static_cast<juce::juce_wchar>(0x2212), '-');
            bool close = false;
            for (int at = text.indexOf("dB"); at > 0; at = text.indexOf(at + 2, "dB"))
            {
                auto start = at;
                while (start > 0 &&
                       (juce::CharacterFunctions::isDigit(text[start - 1]) || text[start - 1] == '.' ||
                        text[start - 1] == '-' || text[start - 1] == ' '))
                    --start;
                const auto figure = text.substring(start, at).trim();
                if (!figure.containsAnyOf("0123456789"))
                    continue;
                // The copilot is handed the meter rounded to a tenth of a dB.
                for (const auto seen : masterSeen_)
                    close = close || std::abs(figure.getFloatValue() - seen) <= 0.06f;
            }

            float quietest = 0.0f;
            float loudest = engine::StripLevel::floorDb;
            for (const auto seen : masterSeen_)
            {
                quietest = std::min(quietest, seen);
                loudest = std::max(loudest, seen);
            }
            check(loudest > -60.0f, "le master sonnait pendant la demande");
            check(close,
                  "la réponse donne, au dixième de dB, une crête que le vu-mètre du master a lue pendant la "
                  "demande (entre " +
                      juce::String(quietest, 1).toStdString() + " et " +
                      juce::String(loudest, 1).toStdString() + " dBFS)");
        });

    add(
        "Espace arrête : tout retombe à -100",
        [this]
        {
            check(levels_.meters().droppedBlocks() == droppedBefore_,
                  "aucun bloc perdu pendant la lecture en direct");
            key(juce::KeyPress{juce::KeyPress::spaceKey});
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetLoop>(false, 0.0, 0.0)));
        },
        [this, master]
        { return !clock_.isPlaying() && levelOf(master).peakDb <= engine::StripLevel::floorDb + 1.0f; },
        2000.0);

    add("au rendu, le master mesure ce que le fichier contient",
        [this, master]
        {
            levels_.meters().resetTotals();
            const auto file = folder_.getChildFile("22-vu-metres.wav");
            if (!engine::renderAsPlayed(edit_, file))
            {
                check(false, "le rendu hors ligne a échoué");
                return;
            }

            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader{formats.createReaderFor(file)};
            if (reader == nullptr || reader->lengthInSamples <= 0)
            {
                check(false, "le rendu est vide");
                return;
            }

            juce::AudioBuffer<float> buffer{static_cast<int>(reader->numChannels),
                                            static_cast<int>(reader->lengthInSamples)};
            reader->read(&buffer, 0, buffer.getNumSamples(), 0, true, true);

            double peak = 0.0;
            double sum = 0.0;
            for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
            {
                const auto* samples = buffer.getReadPointer(channel);
                for (int index = 0; index < buffer.getNumSamples(); ++index)
                {
                    peak = std::max(peak, static_cast<double>(std::abs(samples[index])));
                    sum += static_cast<double>(samples[index]) * samples[index];
                }
            }
            const auto seconds = static_cast<double>(buffer.getNumSamples()) / reader->sampleRate;
            const auto filePeakDb = static_cast<float>(20.0 * std::log10(std::max(peak, 1e-9)));

            // An RMS is an energy over a duration, and the render processes a
            // few silent blocks past the end of the file: energies compare.
            const auto fileEnergyDb = static_cast<float>(
                10.0 * std::log10(std::max(sum / buffer.getNumChannels() / reader->sampleRate, 1e-18)));

            const auto totals = levels_.meters().totals();
            const auto onMaster = levelIn(totals, master);
            const auto meterEnergyDb =
                onMaster.rmsDb + static_cast<float>(10.0 * std::log10(std::max(onMaster.seconds, 1e-9)));

            note("fichier : " + juce::String(seconds, 2).toStdString() + " s, crête " +
                 juce::String(filePeakDb, 2).toStdString() +
                 " dBFS ; vu-mètre du master : " + juce::String(onMaster.seconds, 2).toStdString() +
                 " s, crête " + juce::String(onMaster.peakDb, 2).toStdString() + " dBFS");
            check(std::abs(onMaster.peakDb - filePeakDb) < 0.1f, "même crête, à 0,1 dB près");
            check(std::abs(meterEnergyDb - fileEnergyDb) < 0.1f, "même énergie, à 0,1 dB près");

            if (!state_.audioClips().empty())
            {
                const auto clap = levelIn(totals, state_.audioClips().front().trackId.toString());
                check(clap.peakDb > -60.0f,
                      "en SONG, la piste du clap mesure son clip : sa piste compagnon a sa prise");
            }
        });
}

} // namespace daw::app

namespace daw::app
{

void Verification::addPlaylistViewSteps()
{
    // --- the playlist, longer than the screen -----------------------------------
    //
    // The whole timeline was squeezed into the width, and a
    // song past sixty bars became slivers. What a person does with a long
    // song, in their order: scroll to the end to lay something there, zoom in
    // to look, zoom out too far, play and expect the view to follow, change
    // their mind with Ctrl+Z while the view is at the end.

    constexpr float notch = 0.25f;

    add("un morceau de cent mesures : on défile pour poser au bout",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            farBeats_ = 99.0 * beatsPerBar; // bar 100
            const auto before = state_.arrangement().size();
            const auto at = playlistBeat(0, farBeats_ + 0.5);
            check(playlist->timelineArea().contains(at), "la mesure 100 est amenée à l'écran à la molette");
            click(*playlist, at);

            check(state_.arrangement().size() == before + 1, "une pose de plus");
            const auto laid = std::any_of(state_.arrangement().begin(),
                                          state_.arrangement().end(),
                                          [this](const domain::Placement& placement)
                                          { return placement.startBeats == farBeats_; });
            check(laid, "à la mesure 100");

            const auto floor = tokens_.integer("metric.playlist.beatWidthMin");
            note("largeur d'un temps : " + juce::String(playlist->beatWidth(), 1).toStdString() +
                 " px, premier temps visible : " + juce::String(playlist->firstBeat(), 1).toStdString());
            check(playlist->beatWidth() >= floor,
                  "un temps n'est jamais plus étroit que " + std::to_string(floor) +
                      " px : " + std::to_string(floor * beatsPerBar) + " px par mesure au moins");
        });

    add("Ctrl + molette zoome autour du pointeur",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            const auto area = playlist->timelineArea();
            const auto x = area.getX() + area.getWidth() / 3;
            const auto beatAt = [playlist, area](int px)
            { return playlist->firstBeat() + static_cast<double>(px - area.getX()) / playlist->beatWidth(); };

            const auto width = playlist->beatWidth();
            const auto anchored = beatAt(x);
            for (int turn = 0; turn < 4; ++turn)
                wheel(*playlist, {x, area.getCentreY()}, notch, false, true);

            note("zoom : " + juce::String(width, 1).toStdString() + " -> " +
                 juce::String(playlist->beatWidth(), 1).toStdString() + " px par temps");
            check(std::abs(playlist->beatWidth() - width * 2.0) < 0.01, "quatre crans doublent la largeur");
            check(std::abs(beatAt(x) - anchored) <= 1.0 / playlist->beatWidth(),
                  "le temps sous le pointeur y reste, au pixel près");
        });

    add("dézoomer trop loin s'arrête à la largeur lisible",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            const auto area = playlist->timelineArea();
            for (int turn = 0; turn < 60; ++turn)
                wheel(*playlist, area.getCentre(), -notch, false, true);

            const auto floor = static_cast<double>(tokens_.integer("metric.playlist.beatWidthMin"));
            check(std::abs(playlist->beatWidth() - floor) < 0.01,
                  "soixante crans en arrière : " + juce::String(playlist->beatWidth(), 1).toStdString() +
                      " px par temps, le plancher");
        });

    add(
        "zoomé au début, Espace en SONG : la vue suit la tête de lecture",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            const auto area = playlist->timelineArea();
            for (int turn = 0; turn < 12; ++turn)
                wheel(*playlist, {area.getX(), area.getCentreY()}, notch, false, true);
            for (int turn = 0; turn < 2000 && playlist->firstBeat() > 0.0; ++turn)
                wheel(*playlist, area.getCentre(), notch, true);

            check(playlist->firstBeat() == 0.0, "la vue est au début");

            press("SONG");
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetPosition>(0.0)));
            key(juce::KeyPress{juce::KeyPress::spaceKey});
        },
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            return playlist != nullptr && playlist->firstBeat() > 0.0;
        },
        15000.0);

    add("la tête de lecture reste dans la vue",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            const auto beats = clock_.positionBeats();
            const auto first = playlist->firstBeat();
            const auto shown =
                static_cast<double>(playlist->timelineArea().getWidth()) / playlist->beatWidth();
            note("tête au temps " + juce::String(beats, 2).toStdString() + ", vue de " +
                 juce::String(first, 1).toStdString() + " à " + juce::String(first + shown, 1).toStdString());
            check(beats >= first && beats <= first + shown, "la page a tourné, la tête est à l'écran");
            check(std::fmod(first, static_cast<double>(beatsPerBar)) == 0.0,
                  "la page commence sur une mesure");

            key(juce::KeyPress{juce::KeyPress::spaceKey});
        });

    add("au bout de la chanson, Ctrl+Z retire la pose lointaine ; la molette ramène au début",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            static_cast<void>(playlistBeat(0, farBeats_ + 8.0));
            check(playlist->firstBeat() > farBeats_ - 64.0,
                  "la vue est au bout, sur la pose de la mesure 100");
            const auto viewed = playlist->firstBeat();

            // What the Ctrl+Z is about to undo, named in the report: if it is
            // not the far placement, the line says what slipped in between.
            if (history_.cursor() > 0)
                note("dernière entrée avant Ctrl+Z : « " +
                     std::string{history_.entries()[history_.cursor() - 1].label()} + " »");

            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            const auto gone = std::none_of(state_.arrangement().begin(),
                                           state_.arrangement().end(),
                                           [this](const domain::Placement& placement)
                                           { return placement.startBeats == farBeats_; });
            check(gone, "la pose de la mesure 100 est retirée");

            // The view stays where the hand left it, the way FL and Ableton
            // leave it: an undo does not scroll. The song is one wheel away.
            check(playlist->firstBeat() == viewed, "la vue reste où elle était");
            const auto back = playlistBeat(0, 2.0);
            check(playlist->timelineArea().contains(back), "la molette ramène au début de la chanson");
            check(playlist->firstBeat() <= 2.0, "la vue montre de nouveau le début");
        });
}

} // namespace daw::app

namespace daw::app
{

void Verification::writeSong(const juce::File& file, double seconds)
{
    // Long, stereo, and with a shape an eye can check: four swells of a tone,
    // louder each time, the right channel a little quieter than the left.
    constexpr double rate = 44100.0;
    const auto length = static_cast<int>(seconds * rate);
    juce::AudioBuffer<float> buffer{2, length};
    for (int index = 0; index < length; ++index)
    {
        const auto t = static_cast<double>(index) / rate;
        const auto swell = static_cast<float>(std::abs(std::sin(t / seconds * 4.0 * 3.14159265358979)));
        const auto loudness = 0.4f + 0.2f * static_cast<float>(std::floor(t / seconds * 4.0));
        const auto tone = static_cast<float>(std::sin(t * 2.0 * 3.14159265358979 * 110.0));
        buffer.setSample(0, index, swell * loudness * tone);
        buffer.setSample(1, index, 0.7f * swell * loudness * tone);
    }

    static_cast<void>(file.deleteFile());
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(
        stream,
        juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(2).withBitsPerSample(16));
    if (writer != nullptr)
        static_cast<void>(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
}

void Verification::addPreviewSteps()
{
    // --- what the blocks show -----------------------------------------------------
    //
    // Measured, not only looked at: how many previews were built, and whether
    // the message thread kept ticking while a long sample was measured. The
    // project notifies the panels asynchronously, so every count is read one
    // step after the gesture that should have moved it.

    add("déplacer un bloc",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            // Blocks are moved with the song in sight: at the scale of notes a
            // drag in a block moves or writes a note.
            settle();
            playlist->showWholeSong();
            static_cast<void>(playlistBeat(0, 0.5));
            previewBuilds_ = playlist->previewBuilds();
            note("aperçus construits jusqu'ici : " + std::to_string(previewBuilds_));

            // The last laying of pattern 1, a bar to the right.
            const auto from = playlistBeat(0, 120.0); // its middle, away from its edges
            drag(*playlist, from, from.translated(static_cast<int>(playlist->beatWidth() * beatsPerBar), 0));
        });

    add("aucun aperçu reconstruit ; Ctrl+Z",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            check(playlist->previewBuilds() == previewBuilds_, "un bloc déplacé : aucun aperçu reconstruit");
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
        });

    add("toujours aucun ; une note de plus dans le pattern 1",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            check(playlist->previewBuilds() == previewBuilds_, "le Ctrl+Z du déplacement non plus");

            selection_.selectPattern(state_.patterns().front().id);
            savedDepth_ = depth();
            writeNotes(1, {1.75});
            check(depth() == savedDepth_ + 1, "la note est écrite : une entrée d'historique");
            static_cast<void>(playlistBeat(0, 0.5));
        });

    add("un aperçu reconstruit, pour les huit poses ; Ctrl+Z",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            note("aperçus construits : " + std::to_string(playlist->previewBuilds()));
            check(playlist->previewBuilds() == previewBuilds_ + 1,
                  "une note ajoutée au pattern 1 : exactement un aperçu reconstruit, pour ses huit poses");
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
        });

    add("le Ctrl+Z reconstruit l'aperçu une fois",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            check(playlist->previewBuilds() == previewBuilds_ + 2, "une construction de plus, pas davantage");
        });

    add(
        "mesurer un sample de deux minutes : le thread message continue",
        [this]
        {
            // The measurement alone, before any drop: the engine laying a clip
            // of two minutes is another cost, noted in the next steps.
            const auto song = kit_.getChildFile("Morceau.wav");
            writeSong(song, 120.0);

            const auto started = juce::Time::getMillisecondCounterHiRes();
            const auto imported = samples_.import(song);
            note("copie de 21 Mo dans le projet : " +
                 juce::String(juce::Time::getMillisecondCounterHiRes() - started, 0).toStdString() + " ms");
            if (!imported)
            {
                check(false, "le sample est importé");
                return;
            }

            measuredBefore_ = samples_.waveformsMeasured();
            measuringSince_ = juce::Time::getMillisecondCounterHiRes();
            check(samples_.waveform(imported.value()) == nullptr,
                  "la première demande rend la main tout de suite, sans forme d'onde");
            note("durée de la demande : " +
                 juce::String(juce::Time::getMillisecondCounterHiRes() - measuringSince_, 1).toStdString() +
                 " ms");

            longestTickMs_ = 0.0;
            lastTickMs_ = juce::Time::getMillisecondCounterHiRes();
            watchTicks_ = true;
        },
        [this]
        {
            // Watching stops the moment the waveform is back: what follows is
            // the verification taking its own snapshot, not the application.
            const auto done = samples_.waveformsMeasured() > measuredBefore_;
            if (done)
                watchTicks_ = false;
            return done;
        },
        30000.0);

    add(
        "aucun gel pendant la mesure ; déposer un autre long sample sur la playlist",
        [this]
        {
            watchTicks_ = false;
            note("mesure faite en " +
                 juce::String(juce::Time::getMillisecondCounterHiRes() - measuringSince_, 0).toStdString() +
                 " ms ; plus long écart entre deux tics : " + juce::String(longestTickMs_, 0).toStdString() +
                 " ms (un tic toutes les 120 ms)");
            check(longestTickMs_ < 400.0, "aucun gel : jamais plus de 400 ms sans tic");
            check(samples_.waveformsMeasured() == measuredBefore_ + 1, "une mesure");

            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            // Another two minutes, another digest: this one is dropped the way a
            // person drops it, and measured after the drop.
            const auto other = kit_.getChildFile("Morceau 2.wav");
            writeSong(other, 121.0);
            savedDepth_ = depth();
            measuredBefore_ = samples_.waveformsMeasured();

            const auto at = playlistBeat(0, audioStart_ + 16.5);
            const auto started = juce::Time::getMillisecondCounterHiRes();
            playlist->itemDropped(juce::DragAndDropTarget::SourceDetails{
                "sample:" + other.getFullPathName(), panel("browser"), at});
            note("dépôt, copie et pose du clip par le moteur comprises : " +
                 juce::String(juce::Time::getMillisecondCounterHiRes() - started, 0).toStdString() + " ms");

            check(depth() == savedDepth_ + 1, "un dépôt, une entrée d'historique");
            if (!state_.audioClips().empty())
                check(samples_.waveform(state_.audioClips().back().sample) == nullptr,
                      "juste après le dépôt, la forme d'onde est en cours de mesure : le bloc est vide");
            playlist->repaint();

            longestTickMs_ = 0.0;
            lastTickMs_ = juce::Time::getMillisecondCounterHiRes();
            watchTicks_ = true;
        },
        [this]
        {
            // Watching stops the moment the waveform is back: what follows is
            // the verification taking its own snapshot, not the application.
            const auto done = samples_.waveformsMeasured() > measuredBefore_;
            if (done)
                watchTicks_ = false;
            return done;
        },
        30000.0);

    add("le bloc s'est rempli",
        [this]
        {
            watchTicks_ = false;
            note("après le dépôt, plus long écart entre deux tics : " +
                 juce::String(longestTickMs_, 0).toStdString() +
                 " ms — le moteur reconstruit son graphe pour le nouveau clip sur le thread message, comme à "
                 "chaque dépôt ; la mesure seule est à l'étape d'avant");
            check(samples_.waveformsMeasured() == measuredBefore_ + 1, "une mesure pour ce sample");

            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr || state_.audioClips().empty())
                return;

            const auto& clip = state_.audioClips().back();
            const auto peaks = samples_.waveform(clip.sample);
            check(peaks != nullptr && std::abs(peaks->seconds - 121.0) < 0.01,
                  "la forme d'onde couvre 121 s");

            // For the eye: zoomed out to the readable floor, the start of the
            // clip on the left, so that its first swells are in sight.
            const auto lane = static_cast<int>(state_.patterns().size()) + 1;
            const auto at = playlistBeat(lane, clip.startBeats + 1.0);
            for (int turn = 0; turn < 60; ++turn)
                wheel(*playlist, at, -0.25f, false, true);
            static_cast<void>(playlistBeat(lane, clip.startBeats + 1.0));
            for (int turn = 0; turn < 40 && playlist->firstBeat() + 1.0 < clip.startBeats; ++turn)
                wheel(*playlist, at, -0.25f, true);
        });

    add("neuf dépôts de plus du même sample",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            const auto other = kit_.getChildFile("Morceau 2.wav");
            for (int drop = 0; drop < 9; ++drop)
            {
                const auto at = playlistBeat(0, audioStart_ + 16.5);
                playlist->itemDropped(juce::DragAndDropTarget::SourceDetails{
                    "sample:" + other.getFullPathName(), panel("browser"), at});
            }
            playlist->repaint();
        });

    add("dix clips, une seule mesure ; dix Ctrl+Z",
        [this]
        {
            check(samples_.waveformsMeasured() == measuredBefore_ + 1,
                  "toujours une seule mesure pour dix clips du même sample (" +
                      std::to_string(samples_.waveformsMeasured() - measuredBefore_) + ")");

            for (int undo = 0; undo < 10; ++undo)
                key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(depth() == savedDepth_, "les dix dépôts défaits");
            check(state_.audioClips().size() == 1, "il reste le clap");
        });
}

} // namespace daw::app

namespace daw::app
{

namespace
{

template <typename Type>
Type* childOfType(juce::Component& root, int rank = 0)
{
    for (auto* child : root.getChildren())
    {
        if (auto* found = dynamic_cast<Type*>(child); found != nullptr)
        {
            if (rank == 0)
                return found;
            --rank;
        }
    }
    return nullptr;
}

} // namespace

ui::FluxPanel* Verification::fluxPanel() const
{
    // The flux lives in the Mixer.
    std::function<ui::FluxPanel*(juce::Component&)> find = [&find](juce::Component& root) -> ui::FluxPanel*
    {
        if (auto* found = dynamic_cast<ui::FluxPanel*>(&root); found != nullptr)
            return found;
        for (auto* child : root.getChildren())
            if (auto* found = find(*child); found != nullptr)
                return found;
        return nullptr;
    };
    return find(view_);
}

juce::Component* Verification::mixerStrip(const domain::TrackId& id) const
{
    auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
    if (mixer == nullptr)
        return nullptr;
    // The strips are one of the Mixer's views; the flux is shown first.
    if (mixer->view() != ui::MixerPanel::View::strips)
        mixer->showView(ui::MixerPanel::View::strips);

    // Channels, then buses, in the project's order; the master last.
    std::vector<domain::TrackId> ids;
    for (const auto& track : state_.tracks())
        ids.push_back(track.id);
    for (const auto& bus : state_.buses())
        ids.push_back(bus.id);
    ids.push_back(domain::ProjectState::masterTrackId());

    const auto strips = mixer->strips();
    const auto found = std::find(ids.begin(), ids.end(), id);
    const auto rank = static_cast<std::size_t>(std::distance(ids.begin(), found));
    return found != ids.end() && rank < strips.size() ? strips[rank] : nullptr;
}

double Verification::renderedMasterPeakDb(const std::string& name)
{
    const auto file = folder_.getChildFile(name + ".wav");
    if (!engine::renderAsPlayed(edit_, file))
        return engine::StripLevel::floorDb;

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader{formats.createReaderFor(file)};
    if (reader == nullptr || reader->lengthInSamples <= 0)
        return engine::StripLevel::floorDb;

    juce::AudioBuffer<float> buffer{static_cast<int>(reader->numChannels),
                                    static_cast<int>(reader->lengthInSamples)};
    reader->read(&buffer, 0, buffer.getNumSamples(), 0, true, true);
    const auto peak = buffer.getMagnitude(0, buffer.getNumSamples());
    return peak > 0.0f ? 20.0 * std::log10(static_cast<double>(peak)) : engine::StripLevel::floorDb;
}

void Verification::addMixerSteps()
{
    // --- the mixer ------------------------------------------------------------------
    //
    // A person opens it with F10, makes a bus, sends the kick into it, pulls
    // the bus down, solos the hat while the song plays, asks the AI to mix,
    // then takes everything back with Ctrl+Z. Every sound claim is measured on
    // a render or on the meters.

    add("F10 ouvre le mixer : une tranche par piste, puis le master",
        [this]
        {
            savedState_ = domain::json::write(state_.toValue());
            savedDepth_ = depth();
            key(juce::KeyPress{juce::KeyPress::F10Key});
        });

    add("la page Mixer est ouverte",
        [this]
        {
            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            check(mixer != nullptr && mixer->isShowing(), "la page Mixer est à l'écran");
            if (mixer == nullptr)
                return;
            check(mixer->strips().size() == state_.tracks().size() + state_.buses().size() + 1,
                  std::to_string(mixer->strips().size()) +
                      " tranches : " + std::to_string(state_.tracks().size()) + " pistes, " +
                      std::to_string(state_.buses().size()) + " bus, le master");
        });

    add("« ＋ Nouvel insert » crée un bus, une entrée d'historique",
        [this]
        {
            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            auto* add =
                mixer != nullptr ? button(*mixer, juce::String::fromUTF8("＋ Nouvel insert")) : nullptr;
            if (add == nullptr)
            {
                check(false, "le bouton « ＋ Nouvel insert »");
                return;
            }
            // The channels made by hand before have their inserts already.
            const auto before = state_.buses().size();
            click(*add, add->getLocalBounds().getCentre());
            check(state_.buses().size() == before + 1, "un bus de plus");
            check(depth() == savedDepth_ + 1, "une entrée d'historique");
        });

    add("envoyer le Kick dans le bus, baisser le bus : le rendu baisse de ce qu'il faut",
        [this]
        {
            if (state_.buses().empty())
                return;
            const auto busId = state_.buses().back().id; // the one just made
            const auto kickId = state_.tracks().front().id;

            // Everything else muted, so that the file holds the kick alone.
            std::vector<std::unique_ptr<domain::Command>> silence;
            for (const auto& track : state_.tracks())
            {
                if (track.id != kickId)
                    silence.push_back(std::make_unique<domain::SetTrackMuted>(track.id, true));
            }
            static_cast<void>(
                bus_.executeGroup(std::move(silence), domain::GroupOptions{"verif : kick seul", {}}));
            press("PAT");
            const auto direct = renderedMasterPeakDb("50-kick-direct");

            // The output's menu is driven by the hand in --verify-gestes; here
            // the route is what the render measures.
            check(bus_.execute(std::make_unique<domain::SetTrackOutput>(kickId, busId)).ok() &&
                      state_.findTrack(kickId)->output == busId,
                  "le Kick sort dans le bus");

            // The bus's fader, dragged down by the hand.
            auto* busStrip = mixerStrip(busId);
            auto* fader = busStrip != nullptr ? childOfType<juce::Slider>(*busStrip, 0) : nullptr;
            if (fader == nullptr)
            {
                check(false, "la tranche du bus a un fader");
                return;
            }
            const auto before = depth();
            const auto top = fader->getLocalBounds().getCentre();
            drag(*fader, top, top.translated(0, fader->getHeight() / 5));
            const auto busDb = state_.findStrip(busId)->volumeDb;
            check(depth() == before + 1, "un glissé du fader, une entrée d'historique");

            const auto routed = renderedMasterPeakDb("51-kick-par-le-bus");
            note("Kick direct : " + juce::String(direct, 2).toStdString() + " dBFS ; par le bus à " +
                 juce::String(busDb, 2).toStdString() + " dB : " + juce::String(routed, 2).toStdString() +
                 " dBFS");
            check(busDb < -0.5, "le fader du bus est descendu");
            check(std::abs((routed - direct) - busDb) < 0.1,
                  "le rendu baisse du niveau du fader du bus, à 0,1 dB près");
        });

    add(
        "en lecture, S sur le Hat : seul le Hat s'entend",
        [this]
        {
            // Everything back, then the song plays, then the solo.
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0}); // fader
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0}); // output
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0}); // the kick alone

            press("SONG");
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetLoop>(true, 0.0, 4.0)));
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetPosition>(0.0)));
            key(juce::KeyPress{juce::KeyPress::spaceKey});

            const auto hatId = state_.tracks()[1].id;
            auto* hatStrip = mixerStrip(hatId);
            auto* solo = hatStrip != nullptr ? button(*hatStrip, "S") : nullptr;
            if (solo == nullptr)
            {
                check(false, "la tranche du Hat a un bouton S");
                return;
            }
            click(*solo, solo->getLocalBounds().getCentre());
            check(state_.findTrack(hatId)->soloed, "le Hat est en solo, dans le projet");
            check(!state_.isAudible(state_.tracks().front().id), "le Kick n'est plus entendu");
        },
        [this] {
            return levelOf(state_.tracks().front().id.toString()).peakDb <=
                   engine::StripLevel::floorDb + 1.0f;
        },
        3000.0);

    add(
        "le vu-mètre du Kick est tombé ; S de nouveau, il repart",
        [this]
        {
            check(levelOf(state_.tracks().front().id.toString()).peakDb <= engine::StripLevel::floorDb + 1.0f,
                  "le Kick mesure -100 dBFS pendant le solo du Hat");
            auto* hatStrip = mixerStrip(state_.tracks()[1].id);
            if (auto* solo = hatStrip != nullptr ? button(*hatStrip, "S") : nullptr; solo != nullptr)
                click(*solo, solo->getLocalBounds().getCentre());
        },
        [this] { return levelOf(state_.tracks().front().id.toString()).peakDb > -60.0f; },
        3000.0);

    auto mixDepth = std::make_shared<std::size_t>(0);
    add(
        "« Mixer » : la mesure puis la proposition, à la place des tranches",
        [this, mixDepth]
        {
            key(juce::KeyPress{juce::KeyPress::spaceKey});
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetLoop>(false, 0.0, 0.0)));

            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            auto* ask = mixer != nullptr ? button(*mixer, "Mixer le morceau") : nullptr;
            if (ask == nullptr || mix_ == nullptr)
            {
                check(false, "le bouton « Mixer »");
                return;
            }
            transcriptBefore_ = copilot_.transcript().size();
            *mixDepth = depth();
            click(*ask, ask->getLocalBounds().getCentre());
        },
        [this]
        {
            return mix_ == nullptr || mix_->stage() == ui::MixHost::Stage::ready ||
                   mix_->stage() == ui::MixHost::Stage::failed;
        },
        120000.0);

    add("la proposition : une ligne par tranche touchée, chacune avec sa phrase ; « Refuser » n'écrit rien",
        [this, mixDepth]
        {
            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            if (mixer == nullptr || mix_ == nullptr)
                return;
            note("état : " + mix_->status());
            check(mix_->stage() == ui::MixHost::Stage::ready, "une proposition");
            check(copilot_.transcript().size() == transcriptBefore_,
                  "le copilote n'a rien reçu : les règles");
            check(mixer->proposal().isVisible() && !mixer->strips().empty() &&
                      !mixer->strips().back()->isVisible(),
                  "la proposition a pris la place des tranches");
            auto& shown = mixer->proposal();
            // This project may need nothing: its kick already sits at its
            // target, two tracks never play in the song, the clap hits once.
            // Then no line, and the status says so; the lines and their
            // sentences are checked on known signals by --verify-mix.
            const auto* proposal = mix_->proposal();
            std::size_t touched = 0;
            if (proposal != nullptr)
            {
                for (const auto& track : state_.tracks())
                    touched += proposal->of(track.id).empty() ? 0 : 1;
            }
            touched += mix_->masterSentence().empty() ? 0 : 1;
            check(static_cast<std::size_t>(shown.stripCount()) == touched,
                  std::to_string(shown.stripCount()) + " tranches dans le détail, chaque tranche touchée");
            // The sentences are behind « Le détail ».
            if (auto& detail = shown.detailButton(); detail.isVisible())
                click(detail, detail.getLocalBounds().getCentre());
            const auto sentences = shown.shownSentences();
            note("phrases :\n\n```\n" + sentences.toStdString() + "\n```");
            check(touched == 0 || sentences.contains("LUFS") || sentences.contains("dB"),
                  "les phrases citent des mesures");
            check(depth() == *mixDepth, "rien n'est écrit par la proposition");

            auto* refuse = button(shown, "Refuser");
            if (refuse != nullptr)
                click(*refuse, refuse->getLocalBounds().getCentre());
            check(mix_->stage() == ui::MixHost::Stage::idle, "refusée");
            check(depth() == *mixDepth, "toujours rien d'écrit");
        });

    add("les tranches reviennent",
        [this]
        {
            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            check(mixer != nullptr && !mixer->proposal().isVisible() && !mixer->strips().empty() &&
                      mixer->strips().back()->isVisible(),
                  "les tranches sont revenues");
        });

    add("tout défaire au Ctrl+Z, dans l'ordre inverse",
        [this]
        {
            // The solo toggled twice, then the bus: three entries.
            for (int undo = 0; undo < 3; ++undo)
                key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(depth() == savedDepth_, "l'historique est revenu à son point de départ");
            check(domain::json::write(state_.toValue()) == savedState_,
                  "le projet d'avant le mixer, à l'octet près");
            key(juce::KeyPress{juce::KeyPress::F10Key});
        });
}

} // namespace daw::app

namespace daw::app
{

juce::Point<int> Verification::rackChannel(int row) const
{
    // The gap between the output and the name: a click there only chooses the
    // channel, where the row's centre may light a step in a wide rack.
    auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
    if (rack == nullptr)
        return {};
    const auto output = rack->partBounds(row, ui::ChannelRackPanel::Part::output);
    return {output.getRight() + tokens_.integer("space.sm") / 2, rack->channelBounds(row).getCentreY()};
}

void Verification::addClipboardSteps()
{
    // --- the clipboard, in the canvas in PAT --------------------------------------
    //
    // Ctrl + click to pick, Ctrl+C, change of pattern, Ctrl+V where the hand
    // is; Ctrl+B again and again until the pattern has to grow; and all of it
    // undone. A paste of N notes is one entry and one Ctrl+Z.

    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };

    add("dans la toile en PAT, Ctrl + clic prend deux kicks, puis en rend un, puis le reprend",
        [this, canvas]
        {
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            press("PAT");
            savedState_ = domain::json::write(state_.toValue());
            savedDepth_ = depth();

            selection_.selectPattern(state_.patterns().front().id);
            if (auto* rack = panel("channel_rack"); rack != nullptr)
                click(*rack, rackChannel(0));
            settle();
            if (auto* shown = panel("canvas"); shown == nullptr || !shown->isShowing())
                key(juce::KeyPress{juce::KeyPress::F5Key});

            auto* view = canvas();
            const auto& kick = state_.tracks().front();
            const auto* row = state_.patterns().front().findClipForTrack(kick.id);
            check(view != nullptr && view->showsPattern() && row != nullptr && row->notes.size() >= 3,
                  "la toile montre les kicks du pattern");
            if (view == nullptr || row == nullptr || row->notes.size() < 3)
                return;

            const auto first = noteInSight(
                *view, view->patternBlock(), kick.id, row->notes[0].startBeats + 0.01, row->notes[0].pitch);
            const auto third = noteInSight(
                *view, view->patternBlock(), kick.id, row->notes[2].startBeats + 0.01, row->notes[2].pitch);
            if (!first.has_value() || !third.has_value())
            {
                check(false, "les kicks sont à l'écran");
                return;
            }
            click(*view, *first, false, false, true);
            click(*view, *third, false, false, true);
            check(view->pickedNotes().size() == 2, "deux notes prises");
            click(*view, *first, false, false, true);
            check(view->pickedNotes().size() == 1, "un second Ctrl + clic en rend une");
            click(*view, *first, false, false, true);
            check(view->pickedNotes().size() == 2, "et un troisième la reprend");

            static_cast<void>(view->keyPressed(juce::KeyPress{'c', juce::ModifierKeys::ctrlModifier, 0}));
            check(depth() == savedDepth_, "copier n'écrit rien");
        });

    add("autre pattern, la main au début de sa bande Kick, Ctrl+V : les deux kicks, une entrée",
        [this, canvas]
        {
            auto* view = canvas();
            if (view == nullptr || state_.patterns().size() < 2)
                return;
            view->closeRoll(); // the Kick's notes of the step before folded
            settle();

            const auto second = state_.patterns()[1].id;
            selection_.selectPattern(second);
            selection_.dispatchPendingMessages();
            const auto& kick = state_.tracks().front();
            const auto before = state_.findPattern(second)->findClipForTrack(kick.id);
            const auto had = before != nullptr ? before->notes.size() : 0;

            // Laid by the copilot when it has a key; without one, nowhere: the
            // pencil lays it on the line under the last, as a hand would, since
            // the canvas keeps the song in PAT.
            if (!view->showsPattern())
            {
                click(*view, view->toolArea(0).getCentre());
                // The two kicks of the step before are still picked: a first click in the void lets
                // them go and lays nothing, the next one lays.
                click(*view, playlistBeat(view->lanesShown(), 0.5));
                check(view->pickedNotes().empty() && !view->showsPattern(),
                      "un premier clic dans le vide lâche les notes prises, sans rien poser");
                click(*view, playlistBeat(view->lanesShown(), 0.5));
                settle();
                note("le pattern 2 n'était posé nulle part : posé au crayon");
            }
            const auto base = depth();

            const auto aim = noteInSight(*view, view->patternBlock(), kick.id, 0.01, kick.channelPitch);
            check(view->showsPattern() && aim.has_value(), "la toile montre le pattern 2 et sa bande Kick");
            if (!aim.has_value())
                return;
            hoverAt(*view, *aim);
            static_cast<void>(view->keyPressed(juce::KeyPress{'v', juce::ModifierKeys::ctrlModifier, 0}));
            const auto* after = state_.findPattern(second)->findClipForTrack(kick.id);
            check(after != nullptr && after->notes.size() == had + 2,
                  "deux notes dans le pattern 2, sur la ligne du Kick ouverte au besoin");
            check(depth() == base + 1, "un seul Ctrl+V, une seule entrée d'historique");
            if (after != nullptr && after->notes.size() >= 2)
                note("collées aux temps " +
                     juce::String(after->notes[after->notes.size() - 2].startBeats, 2).toStdString() +
                     " et " + juce::String(after->notes.back().startBeats, 2).toStdString() +
                     " : la main est au temps 0, l'écart d'origine est gardé");
        });

    add("Ctrl+B quatre fois : les copies s'enchaînent, le pattern s'allonge au-delà de sa quatrième mesure",
        [this, canvas]
        {
            auto* view = canvas();
            if (view == nullptr || state_.patterns().size() < 2)
                return;

            const auto second = state_.patterns()[1].id;
            const auto length = state_.findPattern(second)->lengthBeats;
            const auto base = depth();
            for (int press = 0; press < 4; ++press)
                static_cast<void>(view->keyPressed(juce::KeyPress{'b', juce::ModifierKeys::ctrlModifier, 0}));

            const auto* pattern = state_.findPattern(second);
            note("longueur du pattern 2 : " + juce::String(length, 0).toStdString() + " -> " +
                 juce::String(pattern->lengthBeats, 0).toStdString() + " temps");
            check(depth() == base + 4, "quatre Ctrl+B, quatre entrées");
            check(pattern->lengthBeats > length,
                  "le dernier Ctrl+B a allongé le pattern pour tenir sa copie");
            // To the exact end of its last
            // note, never rounded to the bar.
            auto end = 0.0;
            for (const auto& clip : pattern->clips)
                for (const auto& written : clip.notes)
                    end = std::max(end, written.startBeats + written.lengthBeats);
            check(std::abs(pattern->lengthBeats - std::max(end, 4.0)) < 1e-9,
                  "jusqu'à la fin exacte de sa dernière note");
            check(view->pickedNotes().size() == 2, "la sélection suit les copies");

            for (int undo = 0; undo < 4; ++undo)
                key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(state_.findPattern(second)->lengthBeats == length, "quatre Ctrl+Z : la longueur revient");
        });

    add("tout défaire : le projet d'avant le presse-papiers, à l'octet près",
        [this]
        {
            for (int undo = 0; undo < 20 && depth() > savedDepth_; ++undo)
                key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(domain::json::write(state_.toValue()) == savedState_, "à l'octet près");
            // Back on the pattern the clipboard started from, which the steps
            // after this one play in pattern mode.
            selection_.selectPattern(state_.patterns().front().id);
        });
}

} // namespace daw::app

namespace daw::app
{

void Verification::clickBrowserSample(const juce::String& name)
{
    if (auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser")); browser != nullptr)
        static_cast<void>(browser->selectSound(kit_.getChildFile(name)));
}

void Verification::addAuditionSteps()
{
    // --- listening in the browser ---------------------------------------------------
    //
    // A click on a sample plays it, nothing enters the project. What is heard
    // is measured where it leaves for the speakers.

    add(
        "un clic sur « Kick 808.wav » dans le navigateur le fait entendre",
        [this]
        {
            savedState_ = domain::json::write(state_.toValue());
            savedDepth_ = depth();
            clickBrowserSample("Kick 808.wav");
            check(samples_.auditioned().getFileName() == "Kick 808.wav", "le sample est en écoute");
        },
        [this] { return samples_.auditionPeakDb() > -60.0f; },
        3000.0);

    add("le projet n'a pas bougé ; un clic sur « Clap.wav » remplace le premier",
        [this]
        {
            check(samples_.auditionPeakDb() > -60.0f,
                  "la sortie de l'écoute mesure " + juce::String(samples_.auditionPeakDb(), 1).toStdString() +
                      " dBFS");
            check(depth() == savedDepth_, "aucune entrée d'historique");
            check(domain::json::write(state_.toValue()) == savedState_,
                  "le projet est identique, à l'octet près");
            clickBrowserSample("Clap.wav");
            check(samples_.auditioned().getFileName() == "Clap.wav", "le Clap remplace le Kick");
        });

    add(
        "pendant que la chanson joue, l'écoute s'y ajoute",
        [this]
        {
            press("SONG");
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetPosition>(0.0)));
            key(juce::KeyPress{juce::KeyPress::spaceKey});
            clickBrowserSample("Kick 808.wav");
        },
        [this] { return clock_.isPlaying() && samples_.auditionPeakDb() > -60.0f; },
        3000.0);

    add("arrêter : la lecture et l'écoute",
        [this]
        {
            check(clock_.isPlaying() && samples_.auditionPeakDb() > -60.0f,
                  "la chanson et l'écoute sonnent ensemble");
            key(juce::KeyPress{juce::KeyPress::spaceKey});
            samples_.stopAudition();
            check(samples_.auditioned() == juce::File{}, "plus rien en écoute");
            check(depth() == savedDepth_, "toujours aucune entrée d'historique");
        });
}

} // namespace daw::app

namespace daw::app
{

void Verification::chooseMenuItem(const juce::String& name, bool beginning)
{
    // The menu is a window of its own, modal while it is open. A person picks
    // with the mouse; the keyboard reaches the same item and does not depend
    // on where the window landed on the screen.
    auto* menu = juce::Component::getCurrentlyModalComponent();
    if (menu == nullptr)
    {
        check(false, "un menu est ouvert");
        return;
    }
    // JUCE's items are the menu window's children, in order; the arrow keys stop
    // on those that can be chosen, which are the ones its accessibility calls a
    // menu item and leaves enabled (a section header is disabled).
    int position = 0;
    int found = 0;
    int matches = 0;
    for (auto* child : menu->getChildren())
    {
        auto* item = child->getAccessibilityHandler();
        if (item == nullptr || item->getRole() != juce::AccessibilityRole::menuItem || !child->isEnabled())
            continue;
        ++position;
        const auto title = item->getTitle();
        if ((beginning ? title.startsWith(name) : title == name) && matches++ == 0)
            found = position;
    }
    if (matches != 1)
    {
        check(false,
              "le menu a un seul article actif « " + name.toStdString() + (beginning ? "… »" : " »") + " : " +
                  std::to_string(matches));
        return;
    }
    // Only for the next menus: JUCE reads the pointer twenty times a second, and
    // an item already lit stays lit. A menu opened under the pointer is
    // protected by the step that opens it (a right click parks the pointer
    // first, see handClick and drag; the others do it themselves).
    parkPointer();
    for (int index = 0; index < found; ++index)
        static_cast<void>(menu->keyPressed(juce::KeyPress{juce::KeyPress::downKey}));
    static_cast<void>(menu->keyPressed(juce::KeyPress{juce::KeyPress::returnKey}));
}

void Verification::answerDialog(const juce::String& field, const juce::String& typed)
{
    auto* dialog = dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
    if (dialog == nullptr || dialog->getTextEditor(field) == nullptr)
    {
        check(false, "une boîte de saisie est ouverte");
        return;
    }
    dialog->getTextEditor(field)->setText(typed);
    dialog->exitModalState(1);
}

juce::TextEditor* Verification::fieldInPlace()
{
    auto* transport = dynamic_cast<ui::TransportPanel*>(panel("transport"));
    return transport != nullptr ? transport->fieldInPlace() : nullptr;
}

void Verification::answerInPlace(const juce::String& typed, bool keep)
{
    auto* field = fieldInPlace();
    if (field == nullptr)
    {
        check(false, "un champ est ouvert en place");
        return;
    }
    field->setText(typed);
    static_cast<void>(
        field->keyPressed(juce::KeyPress{keep ? juce::KeyPress::returnKey : juce::KeyPress::escapeKey}));
}

void Verification::addTempoSteps()
{
    // --- the tempo and the signature -----------------------------------------------
    //
    // FL's readouts, in the order a person discovers them: the wheel over the
    // tempo, a double-click that types it in place, the signature the
    // same way, then "Automatiser le tempo" from the right-click and the lane
    // it opens in the playlist. What changes the sound is measured on a render;
    // what must not change it too.

    constexpr float notch = 0.25f;

    add("le morceau tel qu'il est, au rendu, avant de toucher au tempo",
        [this]
        {
            savedState_ = domain::json::write(state_.toValue());
            savedDepth_ = depth();
            tempoBefore_ = state_.tempoPoints().front().beatsPerMinute;
            heardBefore_ = listen("tempo-avant", tempoBefore_);
        });

    add(
        "trois crans de molette sur le tempo : +3 BPM, une seule entrée d'historique",
        [this]
        {
            auto* transport = dynamic_cast<ui::TransportPanel*>(panel("transport"));
            if (transport == nullptr)
                return;

            for (int turn = 0; turn < 3; ++turn)
                wheel(*transport, transport->tempoArea().getCentre(), notch);
            check(state_.tempoPoints().front().beatsPerMinute == std::floor(tempoBefore_) + 3.0,
                  "le tempo du projet passe de " + juce::String(tempoBefore_, 1).toStdString() + " à " +
                      juce::String(state_.tempoPoints().front().beatsPerMinute, 1).toStdString());
            wheelAt_ = juce::Time::getMillisecondCounterHiRes();
        },
        // The turn is over when the wheel has rested: then the entry is closed.
        [this] { return juce::Time::getMillisecondCounterHiRes() - wheelAt_ > 800.0; },
        3000.0);

    const auto fieldOpen = [this] { return fieldInPlace() != nullptr; };
    const auto noBox = [this]
    {
        check(dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent()) == nullptr,
              "aucune boîte ne s'ouvre : la valeur se tape où elle se lit");
    };

    add(
        "un double-clic sur le tempo le saisit en place",
        [this]
        {
            check(depth() == savedDepth_ + 1, "le tour de molette est une seule entrée");

            auto* transport = dynamic_cast<ui::TransportPanel*>(panel("transport"));
            if (transport == nullptr)
                return;
            handDoubleClick(*transport, transport->tempoArea().getCentre());
        },
        fieldOpen,
        3000.0);

    add(
        "le champ en place : 97,5 avec une virgule, Entrée",
        [this, noBox]
        {
            noBox();
            answerInPlace("97,5", true);
        },
        [this] { return state_.tempoPoints().front().beatsPerMinute == 97.5; },
        3000.0);

    add("97,5 BPM, lu au rendu",
        [this]
        {
            check(state_.tempoPoints().front().beatsPerMinute == 97.5, "le tempo du projet est 97,5");
            // Two renders: 90 before this group, 97.5 now. The song is shorter
            // by the ratio of the tempos.
            const auto heard = listen("tempo-97-5", 97.5);
            const auto expected = heardBefore_.seconds * tempoBefore_ / 97.5;
            check(std::abs(heard.seconds - expected) < 0.5,
                  "le morceau dure " + juce::String(heard.seconds, 2).toStdString() + " s, " +
                      juce::String(expected, 2).toStdString() + " attendues");
            heardBefore_ = heard;
        });

    // Opened and left: an untouched field writes nothing, a click into
    // the canvas keeps the keyboard there, and the wheel does not turn the value under it.
    // Their own depth: savedDepth_ is where « tout défaire au Ctrl+Z » goes back to.
    const auto fieldDepth = std::make_shared<std::size_t>(0);
    add(
        "le tempo de nouveau en place, la molette dessus, puis la toile prend le clavier",
        [this, fieldDepth]
        {
            *fieldDepth = depth();
            auto* transport = dynamic_cast<ui::TransportPanel*>(panel("transport"));
            if (transport == nullptr)
                return;
            handDoubleClick(*transport, transport->tempoArea().getCentre());
            settle();
            wheel(*transport, transport->tempoArea().getCentre(), notch);
            check(state_.tempoPoints().front().beatsPerMinute == 97.5,
                  "la molette ne tourne pas sous le champ");
            if (auto* canvas = panel("canvas"); canvas != nullptr)
                canvas->grabKeyboardFocus();
        },
        [this] { return fieldInPlace() == nullptr; },
        3000.0);

    add("le champ laissé : rien d'écrit, le clavier reste à la toile",
        [this, fieldDepth]
        {
            check(state_.tempoPoints().front().beatsPerMinute == 97.5 && depth() == *fieldDepth,
                  "le tempo reste 97,5, aucune entrée d'historique");
            auto* canvas = panel("canvas");
            check(canvas != nullptr && juce::Component::getCurrentlyFocusedComponent() == canvas,
                  "le clavier est à la toile");
        });

    add(
        "la molette sur la signature : 5/4, puis un double-clic pour la taper",
        [this]
        {
            auto* transport = dynamic_cast<ui::TransportPanel*>(panel("transport"));
            if (transport == nullptr)
                return;

            wheel(*transport, transport->signatureArea().getCentre(), notch);
            check(state_.timeSignature() == domain::TimeSignature{5, 4}, "un cran : 5/4");

            handDoubleClick(*transport, transport->signatureArea().getCentre());
        },
        fieldOpen,
        3000.0);

    add(
        "7/8 tapé, puis Échap : la signature rendue, rien d'écrit",
        [this, fieldDepth]
        {
            *fieldDepth = depth();
            answerInPlace("7/8", false);
        },
        [this] { return fieldInPlace() == nullptr; },
        3000.0);

    add(
        "de nouveau en place, 6/8 et Entrée",
        [this, fieldDepth]
        {
            check(state_.timeSignature() == domain::TimeSignature{5, 4} && depth() == *fieldDepth,
                  "Échap n'a rien écrit : la signature reste 5/4");
            auto* transport = dynamic_cast<ui::TransportPanel*>(panel("transport"));
            if (transport == nullptr)
                return;
            handDoubleClick(*transport, transport->signatureArea().getCentre());
        },
        fieldOpen,
        3000.0);

    add(
        "le champ en place : 6/8",
        [this] { answerInPlace("6/8", true); },
        [this] { return state_.timeSignature() == domain::TimeSignature{6, 8}; },
        3000.0);

    add("en 6/8 rien ne bouge au rendu ; un clic dans la playlist se cale sur la mesure de trois temps",
        [this]
        {
            check(state_.timeSignature() == domain::TimeSignature{6, 8}, "la signature est 6/8");

            const auto heard = listen("signature-6-8", 97.5);
            check(std::abs(heard.seconds - heardBefore_.seconds) < 0.05,
                  "même durée qu'en 4/4 : " + juce::String(heard.seconds, 2).toStdString() + " s");
            check(heard.onsets == heardBefore_.onsets, "chaque attaque reste à sa place");

            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            // Past the song, on the first lane, a beat and a half into the
            // third bar of 6/8 (beat 6): the pattern lands on beat 6, where
            // 4/4 would have put it on beat 4.
            double songEnd = 0.0;
            for (const auto& placement : state_.arrangement())
            {
                if (const auto* pattern = state_.findPattern(placement.patternId); pattern != nullptr)
                    songEnd = std::max(songEnd, placement.startBeats + pattern->lengthBeats);
            }
            const auto before = state_.arrangement().size();
            const auto far = std::ceil((songEnd + 1.0) / 12.0) * 12.0 + 6.0;
            const auto at = playlistBeat(0, far + 1.5);
            click(*playlist, at);
            const auto laid = std::any_of(state_.arrangement().begin(),
                                          state_.arrangement().end(),
                                          [far](const domain::Placement& placement)
                                          { return placement.startBeats == far; });
            check(state_.arrangement().size() == before + 1 && laid,
                  "posé au temps " + juce::String(far, 0).toStdString() + ", début d'une mesure de 6/8 (" +
                      std::to_string(state_.arrangement().size() - before) + " pose, au temps " +
                      std::to_string(state_.arrangement().back().startBeats) + ")");
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(state_.arrangement().size() == before, "Ctrl+Z retire la pose");
        });

    add(
        "« Automatiser le tempo », depuis le menu du clic droit sur le tempo",
        [this]
        {
            auto* transport = dynamic_cast<ui::TransportPanel*>(panel("transport"));
            if (transport == nullptr)
                return;

            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetPosition>(0.0)));
            click(*transport, transport->tempoArea().getCentre(), true);
            chooseMenuItem("Automatiser le tempo");
        },
        [this] { return state_.tempoPoints().size() == 2; },
        3000.0);

    add("un premier changement de tempo, sur la deuxième mesure",
        [this]
        {
            check(state_.tempoPoints().size() == 2, "un changement de tempo de plus");
            if (state_.tempoPoints().size() == 2)
            {
                const auto& added = state_.tempoPoints().back();
                check(added.startBeats == 3.0, "sur la deuxième mesure de 6/8, au temps 3");
                check(added.beatsPerMinute == 97.5, "au tempo qui joue déjà : rien ne s'entend encore");
            }
        });

    add("la ligne de tempo s'affiche ; on tire le changement vers le haut",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr || state_.tempoPoints().size() != 2)
                return;

            check(!playlist->tempoLane().isEmpty(), "la ligne TEMPO est sous la règle");
            snapshot("ligne-de-tempo");

            // Out of sight to the left? Bring the start of the song back.
            static_cast<void>(playlistBeat(0, 0.0));
            const auto& added = state_.tempoPoints().back();
            const auto from = playlist->tempoPointFor(added.startBeats, added.beatsPerMinute);
            const auto depthBefore = depth();
            drag(*playlist, from, from.translated(0, -40));

            check(state_.tempoPoints().back().beatsPerMinute > 97.5 + 20.0,
                  "le changement monte à " +
                      juce::String(state_.tempoPoints().back().beatsPerMinute, 1).toStdString() + " BPM");
            check(state_.tempoPoints().back().startBeats == 3.0, "sans bouger dans le temps");
            check(depth() == depthBefore + 1, "le geste est une seule entrée");
        });

    add("l'accélération s'entend : le morceau raccourcit",
        [this]
        {
            if (state_.tempoPoints().size() != 2)
                return;
            const auto faster = state_.tempoPoints().back().beatsPerMinute;
            const auto heard = listen("automation-tempo", 97.5);

            // Three beats at 97.5, the rest at the new tempo.
            const auto total = heardBefore_.seconds * 97.5 / 60.0;
            const auto expected = 3.0 * 60.0 / 97.5 + (total - 3.0) * 60.0 / faster;
            check(std::abs(heard.seconds - expected) < 0.5,
                  "le morceau dure " + juce::String(heard.seconds, 2).toStdString() + " s au lieu de " +
                      juce::String(heardBefore_.seconds, 2).toStdString() + ", " +
                      juce::String(expected, 2).toStdString() + " attendues");
        });

    add("clic droit sur le changement : il part, et la ligne avec",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr || state_.tempoPoints().size() != 2)
                return;

            const auto& added = state_.tempoPoints().back();
            click(*playlist, playlist->tempoPointFor(added.startBeats, added.beatsPerMinute), true);
            check(state_.tempoPoints().size() == 1, "il ne reste que le tempo du projet");
        });

    add("la ligne est partie ; tout défaire au Ctrl+Z",
        [this]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            check(playlist != nullptr && playlist->tempoLane().isEmpty(), "plus de ligne de tempo");

            while (depth() > savedDepth_)
                key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(domain::json::write(state_.toValue()) == savedState_,
                  "le projet d'avant, à l'octet près : tempo " +
                      juce::String(state_.tempoPoints().front().beatsPerMinute, 1).toStdString() +
                      ", signature " + std::to_string(state_.timeSignature().numerator) + "/" +
                      std::to_string(state_.timeSignature().denominator));
        });
}

} // namespace daw::app

namespace daw::app
{

juce::TreeViewItem* Verification::browserItem(const juce::File& file) const
{
    auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser"));
    if (browser == nullptr)
        return nullptr;

    juce::TreeView* tree = nullptr;
    for (auto* child : browser->getChildren())
        tree = tree != nullptr ? tree : dynamic_cast<juce::TreeView*>(child);
    if (tree == nullptr || tree->getRootItem() == nullptr)
        return nullptr;

    // Down the tree the way the eye goes: only through what is open.
    std::function<juce::TreeViewItem*(juce::TreeViewItem*)> find =
        [&](juce::TreeViewItem* item) -> juce::TreeViewItem*
    {
        for (int index = 0; index < item->getNumSubItems(); ++index)
        {
            auto* sub = item->getSubItem(index);
            if (sub->getUniqueName().endsWith(":" + file.getFullPathName()))
                return sub;
            if (sub->isOpen())
            {
                if (auto* deeper = find(sub); deeper != nullptr)
                    return deeper;
            }
        }
        return nullptr;
    };
    return find(tree->getRootItem());
}

void Verification::clickBrowserItem(juce::TreeViewItem& item)
{
    auto* browser = panel("browser");
    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto now = juce::Time::getCurrentTime();
    const juce::MouseEvent event{source,
                                 {},
                                 juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier},
                                 juce::MouseInputSource::defaultPressure,
                                 0.0f,
                                 0.0f,
                                 0.0f,
                                 0.0f,
                                 browser,
                                 browser,
                                 now,
                                 {},
                                 now,
                                 1,
                                 false};
    item.setSelected(true, true);
    item.itemClicked(event);
}

juce::TextEditor* Verification::browserSearch() const
{
    auto* browser = panel("browser");
    if (browser == nullptr)
        return nullptr;
    for (auto* child : browser->getChildren())
    {
        if (auto* editor = dynamic_cast<juce::TextEditor*>(child); editor != nullptr)
            return editor;
    }
    return nullptr;
}

void Verification::addSearchSteps()
{
    // --- the browser: one click on a folder, and the search ---------------------------
    //
    // A pack with a folder of its own, the way sample packs come: "Kicks",
    // three kicks in it, and a house snare next to it. The person opens it with one click each, then types
    // "kick house" and expects the house kick first and the club and techno
    // ones right after — the example they gave.

    add(
        "un dossier « Kicks » dans le kit, listé",
        [this]
        {
            savedState_ = domain::json::write(state_.toValue());
            savedDepth_ = depth();

            const auto kicks = kit_.getChildFile("Kicks");
            static_cast<void>(kicks.createDirectory());
            for (const auto* name : {"Kick House.wav", "Kick Club 01.wav", "Kick Techno.wav"})
                writeHit(kicks.getChildFile(name), 0.3);
            writeHit(kit_.getChildFile("Snare House.wav"), 0.3);
            samples_.indexSamples();
        },
        [this]
        {
            const auto folders = samples_.searchFolders();
            return folders != nullptr &&
                   folders->count(kit_.getChildFile("Kicks").getFullPathName().toStdString()) != 0;
        },
        5000.0);

    add(
        "un clic ouvre le kit et montre ses sons, un clic ouvre « Kicks »",
        [this]
        {
            const auto kicks = kit_.getChildFile("Kicks");
            auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser"));
            if (browser == nullptr)
                return;
            browser->refresh();

            auto* kit = browserItem(kit_);
            if (kit == nullptr)
            {
                check(false, "le kit est dans le navigateur");
                return;
            }
            kit->setOpen(false);
            clickBrowserItem(*kit);
            check(kit->isOpen(), "un clic ouvre le kit");

            auto* folder = browserItem(kicks);
            if (folder == nullptr)
            {
                check(false, "« Kicks » est dans le kit");
                return;
            }
            clickBrowserItem(*folder);
        },
        [this]
        {
            // Since the table, the sounds of a folder are in the table, not in the rail.
            const auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser"));
            return browser != nullptr && browser->results().size() == 3;
        },
        5000.0);

    add("les trois kicks de « Kicks » dans la table, et rien d'autre ; un clic referme le kit",
        [this]
        {
            const auto kicks = kit_.getChildFile("Kicks");
            const auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser"));
            if (browser == nullptr)
                return check(false, "le navigateur");
            const auto found = browser->results();
            check(found.size() == 3 && std::all_of(found.begin(),
                                                   found.end(),
                                                   [&kicks](const juce::File& file)
                                                   { return file.getParentDirectory() == kicks; }),
                  "un clic sur « Kicks » : ses trois kicks");
            snapshot("dossier-ouvert-d-un-clic");

            auto* kit = browserItem(kit_);
            if (kit == nullptr)
                return check(false, "le kit est dans le navigateur");
            clickBrowserItem(*kit);
            check(!kit->isOpen(), "un second clic le referme");
        });

    add(
        "on tape « kick house » dans la recherche",
        [this]
        {
            auto* search = browserSearch();
            if (search == nullptr)
            {
                check(false, "une barre de recherche en haut du navigateur");
                return;
            }
            search->setText("kick house", true);
        },
        [this]
        {
            auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser"));
            return browser != nullptr && !browser->results().empty();
        },
        5000.0);

    add(
        "le kick house d'abord, puis le club et le techno, puis ce qui ne répond qu'à moitié",
        [this]
        {
            auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser"));
            if (browser == nullptr)
                return;

            juce::StringArray names;
            for (const auto& file : browser->results())
                names.add(file.getFileName());
            note("résultats : " + names.joinIntoString(", ").toStdString());

            check(names.size() >= 5, "au moins cinq résultats");
            if (names.size() < 5)
                return;
            check(names[0] == "Kick House.wav", "premier : Kick House");
            check(juce::StringArray{names[1], names[2]}.contains("Kick Club 01.wav") &&
                      juce::StringArray{names[1], names[2]}.contains("Kick Techno.wav"),
                  "puis Kick Club 01 et Kick Techno : house, club et techno sont de la même famille");
            check(names.indexOf("Snare House.wav") > 2 && names.indexOf("Kick 808.wav") > 2,
                  "Snare House et Kick 808, qui n'ont qu'un mot sur deux, après");
            check(!names.contains("Clap.wav"), "le Clap n'y est pas");
            snapshot("recherche-kick-house");

            // One click on the second result plays it, as in the tree.
            if (auto* row = browser->resultRow(1); row != nullptr)
                click(*row, row->getLocalBounds().getCentre());
            check(samples_.auditioned() == browser->results()[1],
                  "un clic sur le deuxième résultat le fait entendre : « " +
                      samples_.auditioned().getFileName().toStdString() + " »");
        },
        [this] { return samples_.auditionPeakDb() > -60.0f; },
        3000.0);

    add(
        "deux fautes de frappe : « kcik clbu »",
        [this]
        {
            check(samples_.auditionPeakDb() > -60.0f,
                  "l'écoute sort à " + juce::String(samples_.auditionPeakDb(), 1).toStdString() + " dBFS");
            samples_.stopAudition();
            if (auto* search = browserSearch(); search != nullptr)
                search->setText("kcik clbu", true);
        },
        [this]
        {
            auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser"));
            return browser != nullptr && !browser->results().empty() &&
                   browser->results().front().getFileName() == "Kick Club 01.wav";
        },
        3000.0);

    add("Kick Club 01 en tête ; Échap vide la recherche",
        [this]
        {
            auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser"));
            if (browser == nullptr)
                return;
            check(browser->results().front().getFileName() == "Kick Club 01.wav", "Kick Club 01 en tête");

            if (auto* search = browserSearch(); search != nullptr)
                static_cast<void>(search->keyPressed(juce::KeyPress{juce::KeyPress::escapeKey}));
        });

    add("la table montre de nouveau tout ; le projet n'a pas bougé",
        [this]
        {
            auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser"));
            auto* search = browserSearch();
            if (browser == nullptr || search == nullptr)
                return;

            check(search->isEmpty(), "la recherche est vide");

            check(depth() == savedDepth_, "aucune entrée d'historique");
            check(domain::json::write(state_.toValue()) == savedState_,
                  "le projet est identique, à l'octet près");

            static_cast<void>(kit_.getChildFile("Kicks").deleteRecursively());
            static_cast<void>(kit_.getChildFile("Snare House.wav").deleteFile());
            samples_.indexSamples();
            browser->refresh();
        });
}

} // namespace daw::app

namespace daw::app
{

std::vector<int> Verification::kickVelocities() const
{
    std::vector<int> velocities;
    if (state_.patterns().empty() || state_.tracks().empty())
        return velocities;
    if (const auto* row = state_.patterns().front().findClipForTrack(state_.tracks().front().id);
        row != nullptr)
    {
        for (const auto& note : row->notes)
            velocities.push_back(note.velocity);
    }
    return velocities;
}

void Verification::addVelocitySteps()
{
    // --- the velocity strip, under the kick's band in the canvas, in PAT ---------
    //
    // FL's event editor: a click sets the note under it, a stroke across the
    // stems draws a crescendo, a selection limits the stroke to itself. Each
    // stroke is one Ctrl+Z. The crescendo is measured on a render, kick alone.

    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };
    // The kick's strip in sight, the wheel turned as a hand would.
    const auto strip = [this](ui::CanvasPanel& view)
    {
        if (!view.notesGrabbable() && view.showsPattern())
            view.frameBlock(view.patternBlock());
        auto shown = view.velocityStripIn(view.patternBlock());
        for (int notch = 0; notch < 60 && shown.has_value() &&
                            !view.timelineArea().contains(shown->withHeight(shown->getHeight() - 1));
             ++notch)
        {
            wheel(view, view.timelineArea().getCentre(), -0.1f);
            shown = view.velocityStripIn(view.patternBlock());
        }
        return shown;
    };

    add("en PAT, le Kick choisi : sa bande de vélocité est sous ses notes ; un clic met le premier à 40",
        [this, canvas, strip]
        {
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            press("PAT");
            savedState_ = domain::json::write(state_.toValue());
            savedDepth_ = depth();

            selection_.selectPattern(state_.patterns().front().id);
            if (auto* rack = panel("channel_rack"); rack != nullptr)
                click(*rack, rackChannel(0));
            settle();
            if (auto* shown = panel("canvas"); shown == nullptr || !shown->isShowing())
                key(juce::KeyPress{juce::KeyPress::F5Key});

            auto* view = canvas();
            // The rack's click unfolds the Kick's notes:
            // folded again, the strip of its band is the one tried here.
            if (view != nullptr)
            {
                view->closeRoll();
                settle();
            }
            const auto* row = state_.patterns().front().findClipForTrack(state_.tracks().front().id);
            check(view != nullptr && view->showsPattern() && row != nullptr && row->notes.size() >= 4,
                  "la toile montre les kicks du pattern");
            if (view == nullptr || row == nullptr || row->notes.size() < 4)
                return;

            const auto lane = strip(*view);
            const auto noteAt = view->noteBoundsIn(view->patternBlock(), row->notes[0].id);
            check(lane.has_value() && noteAt.has_value() && lane->getY() > noteAt->getY(),
                  "la bande VÉLOCITÉ est sous les notes du Kick");
            juce::StringArray before;
            for (const auto velocity : kickVelocities())
                before.add(juce::String(velocity));
            note("vélocités avant : " + before.joinIntoString(", ").toStdString());

            if (const auto at = view->velocityPointIn(view->patternBlock(), row->notes[0].id, 40);
                at.has_value())
                click(*view, *at);
            const auto after = kickVelocities();
            check(std::abs(after[0] - 40) <= 2, "le premier kick passe à " + std::to_string(after[0]));
            check(depth() == savedDepth_ + 1, "une entrée d'historique");
            snapshot("velocite-un-clic");
        });

    add("un trait de gauche à droite, de 60 à 127 : un crescendo, une seule entrée",
        [this, canvas]
        {
            auto* view = canvas();
            const auto* row = state_.patterns().front().findClipForTrack(state_.tracks().front().id);
            if (view == nullptr || row == nullptr || row->notes.size() < 4)
                return;

            const auto from = view->velocityPointIn(view->patternBlock(), row->notes.front().id, 60);
            const auto to = view->velocityPointIn(view->patternBlock(), row->notes.back().id, 127);
            if (!from.has_value() || !to.has_value())
            {
                check(false, "la bande de vélocité est à l'écran");
                return;
            }
            const auto depthBefore = depth();
            drag(*view, *from, *to);

            const auto after = kickVelocities();
            juce::StringArray values;
            for (const auto v : after)
                values.add(juce::String(v));
            note("vélocités après le trait : " + values.joinIntoString(", ").toStdString());

            check(std::abs(after.front() - 60) <= 2 && std::abs(after.back() - 127) <= 2,
                  "de 60 au premier à 127 au dernier");
            check(std::is_sorted(after.begin(), after.end()) && after.front() < after.back(),
                  "chaque kick plus fort que le précédent");
            check(depth() == depthBefore + 1,
                  "un seul Ctrl+Z pour les " + std::to_string(after.size()) + " notes du trait");
            snapshot("velocite-crescendo");
        });

    add("le crescendo s'entend : le Kick seul, chaque coup plus fort que le précédent",
        [this]
        {
            const auto kick = state_.tracks().front().id;
            static_cast<void>(bus_.execute(std::make_unique<domain::SetTrackSolo>(kick, true)));
            // The kick alone, so a quiet first hit is still an onset: the
            // floor is 34 dB under the loudest rather than 12.
            const auto heard = listen("crescendo", state_.tempoPoints().front().beatsPerMinute, 0.02f);
            static_cast<void>(bus_.undo());

            juce::StringArray levels;
            for (const auto level : heard.onsetLevels)
                levels.add(juce::String(juce::Decibels::gainToDecibels(level), 1));
            note("niveau de chaque attaque, en dBFS : " + levels.joinIntoString(", ").toStdString());

            const auto count = kickVelocities().size();
            check(heard.onsetLevels.size() == count, std::to_string(count) + " attaques, une par kick");
            check(heard.onsetLevels.size() >= 2 &&
                      std::is_sorted(heard.onsetLevels.begin(), heard.onsetLevels.end()) &&
                      heard.onsetLevels.back() > heard.onsetLevels.front() * 1.5f,
                  "chaque attaque plus forte que la précédente, la dernière nettement");
        });

    add("deux kicks pris au Ctrl + clic : le trait ne touche qu'eux",
        [this, canvas]
        {
            auto* view = canvas();
            const auto& kick = state_.tracks().front();
            const auto* row = state_.patterns().front().findClipForTrack(kick.id);
            if (view == nullptr || row == nullptr || row->notes.size() < 4)
                return;

            for (const std::size_t index : {std::size_t{1}, std::size_t{2}})
            {
                const auto& one = row->notes[index];
                const auto at =
                    noteInSight(*view, view->patternBlock(), kick.id, one.startBeats + 0.01, one.pitch);
                if (at.has_value())
                    click(*view, *at, false, false, true);
            }
            check(view->pickedNotes().size() == 2, "deux kicks pris");

            const auto before = kickVelocities();
            const auto lane = view->velocityStripIn(view->patternBlock());
            const auto level = view->velocityPointIn(view->patternBlock(), row->notes[0].id, 64);
            if (!lane.has_value() || !level.has_value())
                return;
            drag(*view, {lane->getX() + 1, level->getY()}, {lane->getRight() - 2, level->getY()});

            const auto after = kickVelocities();
            check(after[0] == before[0] && after.back() == before.back(),
                  "le premier et le dernier n'ont pas bougé");
            check(std::abs(after[1] - 64) <= 2 && std::abs(after[2] - 64) <= 2, "les deux pris passent à 64");
        });

    add("tout défaire au Ctrl+Z",
        [this]
        {
            while (depth() > savedDepth_)
                key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(domain::json::write(state_.toValue()) == savedState_, "le projet d'avant, à l'octet près");
            press("SONG");
        });
}

} // namespace daw::app

namespace daw::app
{

void Verification::addRackSteps()
{
    // --- the rack, without its grid ---------------------------------------------------
    //
    // The rack brings sounds in and takes them out; notes are
    // written in the canvas. "+ Instrument" makes a channel on the built-in
    // synth, a double click renames it, the right-click menu removes it, and a
    // click where the steps used to be writes nothing.

    add("un clic là où étaient les pas n'écrit plus rien",
        [this]
        {
            savedState_ = domain::json::write(state_.toValue());
            savedDepth_ = depth();

            auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
            if (rack == nullptr)
                return;

            const auto row = rack->channelBounds(0);
            click(*rack, {row.getRight() - row.getWidth() / 4, row.getCentreY()});
            check(depth() == savedDepth_, "aucune entrée d'historique");
            check(domain::json::write(state_.toValue()) == savedState_, "aucune note écrite");
            check(selection_.track() == state_.tracks().front().id, "le clic choisit le canal, rien d'autre");
            note("le canal dit ce qui le joue : « " +
                 rack->instrumentName(state_.tracks().front()).toStdString() + " »");
            snapshot("rack-sans-grille");
        });

    // The piano of Proof, first in the menu: a channel « Piano » and its instrument in
    // one entry, its samples loaded off the message thread, no window, and a Ctrl+Z that takes both.
    add(
        "« + Instrument » : le piano de Proof",
        [this]
        {
            tracksBefore_ = state_.tracks().size();
            press("+ Instrument");
            chooseMenuItem("Piano");
        },
        [this] { return state_.tracks().size() == tracksBefore_ + 1; },
        3000.0);

    add(
        "un canal « Piano » de plus, une entrée, son piano en tête ; il charge, puis il est là",
        [this]
        {
            check(state_.tracks().size() == tracksBefore_ + 1, "un canal de plus");
            check(depth() == savedDepth_ + 1, "une entrée d'historique");
            const auto& track = state_.tracks().back();
            check(track.name == "Piano" && track.plugins.size() == 1 &&
                      domain::isInternalInstrument(track.plugins.front()) && !track.sample.has_value(),
                  "« Piano », son instrument en tête, sans sample");
            if (auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack")); rack != nullptr)
                check(rack->instrumentName(track) == "Piano", "le canal dit ce qui le joue : « Piano »");
            if (rack_ != nullptr && !track.plugins.empty())
            {
                check(!rack_->hasEditor(track.plugins.front().id), "pas de fenêtre : il n'a rien à régler");
                note("pendant le chargement, le canal dit : « " + rack_->stopped(track.plugins.front().id) +
                     " »");
            }
        },
        [this]
        {
            const auto& track = state_.tracks().back();
            return rack_ == nullptr || track.plugins.empty() ||
                   rack_->stopped(track.plugins.front().id) != ui::loadingWord;
        },
        30000.0);

    add("le piano chargé ne dit plus rien ; Ctrl+Z retire le canal et son piano",
        [this]
        {
            const auto& track = state_.tracks().back();
            if (rack_ != nullptr && !track.plugins.empty())
                check(rack_->stopped(track.plugins.front().id).empty(),
                      "chargé : ni « charge… » ni « ne se charge pas »");
            static_cast<void>(bus_.undo());
            check(state_.tracks().size() == tracksBefore_, "le canal est parti");
            check(domain::json::write(state_.toValue()) == savedState_, "le projet d'avant, à l'octet");
        });

    // A menu closes itself when the application is not in front, which a
    // verification running behind other windows often is: it is opened and
    // answered in the same step.
    add(
        "« + Instrument » : le synthé intégré",
        [this]
        {
            tracksBefore_ = state_.tracks().size();
            press("+ Instrument");
            chooseMenuItem(juce::String::fromUTF8(u8"Synthé intégré (4OSC)"));
        },
        [this] { return state_.tracks().size() == tracksBefore_ + 1; },
        3000.0);

    add(
        "un canal « Synth » de plus, une entrée ; double-clic pour le renommer",
        [this]
        {
            check(state_.tracks().size() == tracksBefore_ + 1, "un canal de plus");
            check(depth() == savedDepth_ + 1, "une entrée d'historique");
            check(state_.tracks().back().name == "Synth" && state_.tracks().back().plugins.empty() &&
                      !state_.tracks().back().sample.has_value(),
                  "« Synth », sans plugin ni sample : le synthé intégré le joue");
            check(selection_.track() == state_.tracks().back().id, "il est choisi : la toile écrit pour lui");

            auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
            if (rack != nullptr)
                doubleClick(*rack, rack->channelBounds(static_cast<int>(tracksBefore_)).getCentre());
        },
        [] {
            return dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent()) != nullptr;
        },
        3000.0);

    add(
        "on tape « Basse »",
        [this] { answerDialog("name", "Basse"); },
        [this] { return !state_.tracks().empty() && state_.tracks().back().name == "Basse"; },
        3000.0);

    add("une note dans la toile sur la Basse",
        [this]
        {
            check(state_.tracks().back().name == "Basse", "renommé « Basse »");
            writeNotes(static_cast<int>(tracksBefore_), {0.0});
            const auto* row = state_.patterns().front().findClipForTrack(state_.tracks().back().id);
            check(row != nullptr && row->notes.size() == 1, "la toile écrit sur le nouveau canal");
        });

    add(
        "clic droit sur la Basse : « Retirer le canal »",
        [this]
        {
            auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
            if (rack == nullptr)
                return;
            click(*rack, rack->channelBounds(static_cast<int>(tracksBefore_)).getCentre(), true);
            chooseMenuItem("Retirer le canal");
        },
        [this] { return state_.tracks().size() == tracksBefore_; },
        3000.0);

    add("le canal est parti avec ses notes ; tout défaire au Ctrl+Z",
        [this]
        {
            check(state_.tracks().size() == tracksBefore_, "le canal est retiré");
            const auto kept = std::none_of(state_.patterns().front().clips.begin(),
                                           state_.patterns().front().clips.end(),
                                           [this](const domain::Clip& clip)
                                           {
                                               return std::none_of(state_.tracks().begin(),
                                                                   state_.tracks().end(),
                                                                   [&clip](const domain::Track& track)
                                                                   { return track.id == clip.trackId; });
                                           });
            check(kept, "aucune ligne de pattern ne reste sans canal");

            while (depth() > savedDepth_)
                key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(domain::json::write(state_.toValue()) == savedState_, "le projet d'avant, à l'octet près");
        });
}

} // namespace daw::app

namespace daw::app
{

void Verification::addWorkflowSteps()
{
    // --- One place for each choice ---------------------------------------------
    //
    // The pattern is chosen in the transport, next to PAT; the channel in the
    // rack, and the canvas writes for it.

    add("le pattern se choisit dans le transport, plus dans le rack",
        [this]
        {
            auto* rack = panel("channel_rack");
            auto* transport = panel("transport");
            if (rack == nullptr || transport == nullptr)
                return;

            check(childOfType<juce::ComboBox>(*rack) == nullptr, "le rack n'a plus de sélecteur de pattern");
            check(button(*rack, "+ Pattern") == nullptr, "ni de « + Pattern »");
            check(childOfType<juce::ComboBox>(*transport) != nullptr, "le transport a le sélecteur");
            check(button(*transport, "+ Pattern") != nullptr, "et « + Pattern »");
            check(button(view_, "+ Ligne") == nullptr, "aucun « + Ligne »");
        });
}

} // namespace daw::app

namespace daw::app
{

void Verification::addNavigationSteps()
{
    // --- The middle button drags the view -------------------------------------
    //
    // In PAT, the canvas at the scale of notes: the middle button held down
    // moves the paper, not the notes. It is not an edit.

    add("toile en PAT : le clic molette déplace la vue, pas les notes",
        [this]
        {
            press("PAT");
            selection_.selectPattern(state_.patterns().front().id);
            selection_.selectTrack(state_.tracks().front().id);
            settle();
            if (panel("canvas") == nullptr || !panel("canvas")->isShowing())
                key(juce::KeyPress{juce::KeyPress::F5Key});
            auto* view = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (view == nullptr || !view->isShowing() || !view->showsPattern())
            {
                check(false, "la toile montre le pattern");
                return;
            }

            savedState_ = domain::json::write(state_.toValue());
            savedDepth_ = depth();

            // Zoomed in first, so there is somewhere to go on the right.
            view->zoomAround(view->timelineArea().getPosition(), 2.0);
            const auto grid = view->timelineArea();
            const auto from = grid.getCentre();
            const auto first = view->firstBeat();
            const auto width = view->beatWidth();

            drag(*view, from, from + juce::Point<int>{-60, 0}, false, true);
            check(std::abs(view->firstBeat() - (first + 60.0 / width)) < 0.01,
                  "60 px vers la gauche : la vue avance de " + std::to_string(60.0 / width) + " temps");
            check(depth() == savedDepth_ && domain::json::write(state_.toValue()) == savedState_,
                  "aucune note posée ni bougée, aucune entrée d'historique");
            snapshot("toile-vue-deplacee");
            press("SONG");
        });
}

} // namespace daw::app

namespace daw::app
{

void Verification::openExportDialog()
{
    titleBar_.runMenuItem(ui::TitleBarView::exportItem);
}

void Verification::addExportSteps()
{
    // --- Fichier > Exporter... -------------------------------------------------
    //
    // The four formats through the same dialog a person answers: the format,
    // the quality it offers, "Exporter". Each file is read back and measured
    // against the first, a WAV: same length (a lossy codec pads a few
    // milliseconds), same level (within half a decibel for MP3 and AAC).

    if (exporter_ == nullptr)
        return;

    struct Case
    {
        int formatId;
        const char* name;
        const char* extension;
        double levelTolerance;
    };
    static constexpr Case cases[] = {
        {1, "WAV", ".wav", 0.0},
        {2, "FLAC", ".flac", 0.01},
        {3, "MP3", ".mp3", 0.5},
        {4, "AAC", ".m4a", 0.5},
    };

    for (const auto& format : cases)
    {
        add(
            std::string{"Fichier > Exporter... : "} + format.name,
            [this] { openExportDialog(); },
            [] {
                return dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent()) !=
                       nullptr;
            },
            3000.0);

        add(
            std::string{"format "} + format.name + ", qualité proposée, « Exporter »",
            [this, format]
            {
                auto* dialog =
                    dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
                auto* formats =
                    dialog != nullptr ? dialog->getComboBoxComponent(SongExporter::formatField) : nullptr;
                auto* quality =
                    dialog != nullptr ? dialog->getComboBoxComponent(SongExporter::qualityField) : nullptr;
                if (formats == nullptr || quality == nullptr)
                {
                    check(false, "la boîte d'export a un format et une qualité");
                    return;
                }

                formats->setSelectedId(format.formatId, juce::sendNotificationSync);
                note("qualités proposées : " +
                     [quality]
                     {
                         juce::StringArray items;
                         for (int index = 0; index < quality->getNumItems(); ++index)
                             items.add(quality->getItemText(index));
                         return items.joinIntoString(", ").toStdString();
                     }() +
                     " ; choisie : " + quality->getText().toStdString());

                exportsBefore_ = exporter_->lastExport();
                dialog->exitModalState(SongExporter::exportButton);
            },
            [this, format] {
                return exporter_->lastExport().hasFileExtension(format.extension) ||
                       exporter_->lastError().isNotEmpty();
            },
            120000.0);

        add(std::string{"le fichier "} + format.name + " relu et mesuré",
            [this, format]
            {
                check(exporter_->lastError().isEmpty(),
                      "aucune erreur" + (exporter_->lastError().isEmpty()
                                             ? std::string{}
                                             : " (" + exporter_->lastError().toStdString() + ")"));
                const auto file = exporter_->lastExport();
                check(file.existsAsFile(), file.getFileName().toStdString() + " écrit");
                check(titleBar_.status() == juce::String(u8"exporté : ") + file.getFileName(),
                      "la barre dit « exporté : " + file.getFileName().toStdString() + " »");

                juce::AudioBuffer<float> audio;
                double rate = 0.0;
                if (!engine::readExport(file, audio, rate) || audio.getNumSamples() == 0)
                {
                    check(false, "le fichier se relit");
                    return;
                }

                const auto seconds = audio.getNumSamples() / rate;
                auto sum = 0.0;
                for (int channel = 0; channel < audio.getNumChannels(); ++channel)
                {
                    const auto level = audio.getRMSLevel(channel, 0, audio.getNumSamples());
                    sum += static_cast<double>(level) * level;
                }
                const auto rmsDb = 10.0 * std::log10(sum / audio.getNumChannels());

                note(file.getFileName().toStdString() + " : " + std::to_string(file.getSize() / 1024) +
                     " Kio, " + juce::String(seconds, 2).toStdString() + " s, " +
                     juce::String(rate, 0).toStdString() + " Hz, " + juce::String(rmsDb, 2).toStdString() +
                     " dBFS RMS");

                if (format.formatId == 1)
                {
                    exportSeconds_ = seconds;
                    exportRmsDb_ = rmsDb;
                    check(seconds > 1.0, "le morceau entier, pas un fragment");
                    return;
                }

                check(seconds >= exportSeconds_ - 0.01 && seconds <= exportSeconds_ + 0.15,
                      "même durée que le WAV, à quelques millisecondes de rembourrage près");
                check(std::abs(rmsDb - exportRmsDb_) <= std::max(format.levelTolerance, 0.01),
                      "même niveau que le WAV (écart " + juce::String(rmsDb - exportRmsDb_, 3).toStdString() +
                          " dB)");
            });
    }
    // The song and each track beside it, the stems a rapper
    // or an engineer asks for.
    add(
        "Fichier > Exporter... : WAV, « Le morceau et chaque piste »",
        [this] { openExportDialog(); },
        [] {
            return dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent()) != nullptr;
        },
        3000.0);

    add(
        "les pistes séparées : une par piste entendue, plus le morceau",
        [this]
        {
            auto* dialog = dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
            auto* formats =
                dialog != nullptr ? dialog->getComboBoxComponent(SongExporter::formatField) : nullptr;
            auto* tracks =
                dialog != nullptr ? dialog->getComboBoxComponent(SongExporter::tracksField) : nullptr;
            check(tracks != nullptr, "la boîte d'export propose « Pistes »");
            if (formats == nullptr || tracks == nullptr)
                return;
            formats->setSelectedId(1, juce::sendNotificationSync);
            tracks->setSelectedId(SongExporter::withStemsId, juce::sendNotificationSync);
            dialog->exitModalState(SongExporter::exportButton);
        },
        [this] {
            return exporter_->running() || exporter_->lastFiles().size() > 1 ||
                   exporter_->lastError().isNotEmpty();
        },
        60000.0);

    // Closing during an export asks, the count of the strips said; Échap leaves it running.
    add(
        "fermer pendant l'export : « Un export tourne (… pistes sur …) », attendre ou quitter sans lui",
        [this]
        {
            if (!exporter_->running())
            {
                note("l'export a fini avant la question : la boîte n'est pas jouée");
                return;
            }
            check(askAboutExport_ && askAboutExport_(), "la fermeture demande");
            auto* shown = dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
            check(shown != nullptr, "une boîte au premier plan");
            if (shown == nullptr)
                return;
            const auto said = shown->getName(); // the title, which carries the count
            check(said.contains(" sur " +
                                juce::String(static_cast<int>(SongExporter::stripsOf(state_).size())) + ")"),
                  "elle compte les pistes : " + said.toStdString());
            check(shown->getNumButtons() == 2 &&
                      shown->getButton(0)->getButtonText() == juce::String::fromUTF8("Attendre la fin") &&
                      shown->getButton(1)->getButtonText() == juce::String::fromUTF8("Quitter sans l'export"),
                  "« Attendre la fin » et « Quitter sans l'export »");
            shown->exitModalState(0); // Échap: nothing quits, the export goes on
        },
        [] { return juce::Component::getCurrentlyModalComponent() == nullptr; },
        3000.0);

    add(
        "l'export a continué après la question",
        [] {},
        [this] { return exporter_->lastFiles().size() > 1 || exporter_->lastError().isNotEmpty(); },
        600000.0);

    add("chaque piste relue : la durée du morceau, et du son",
        [this]
        {
            check(exporter_->lastError().isEmpty(), "aucune erreur " + exporter_->lastError().toStdString());
            const auto strips = SongExporter::stripsOf(state_).size();
            const auto& files = exporter_->lastFiles();
            check(files.size() == strips + 1,
                  std::to_string(files.size() - 1) + " pistes écrites pour " + std::to_string(strips) +
                      " inserts et canaux sur le Master");

            std::size_t sounding = 0;
            double songSeconds = 0.0;
            std::vector<std::pair<juce::String, juce::AudioBuffer<float>>> heard;
            for (std::size_t index = 0; index < files.size(); ++index)
            {
                juce::AudioBuffer<float> audio;
                double rate = 0.0;
                if (!engine::readExport(files[index], audio, rate) || rate <= 0.0)
                {
                    check(false, files[index].getFileName().toStdString() + " se relit");
                    continue;
                }
                const auto seconds = audio.getNumSamples() / rate;
                if (index == 0)
                    songSeconds = seconds;
                else
                    check(std::abs(seconds - songSeconds) < 0.01,
                          files[index].getFileName().toStdString() + " dure le morceau");
                const auto loud = audio.getMagnitude(0, audio.getNumSamples()) > 1.0e-4f;
                sounding += index > 0 && loud ? 1 : 0;
                if (index > 0 && loud)
                    heard.emplace_back(files[index].getFileName(), std::move(audio));
            }

            // Every stem was the whole song. Two files with sound are told apart by
            // what is left of one taken from the other: nothing, for the same file twice.
            std::size_t same = 0;
            for (std::size_t one = 0; one < heard.size(); ++one)
                for (std::size_t other = one + 1; other < heard.size(); ++other)
                {
                    const auto& a = heard[one].second;
                    const auto& b = heard[other].second;
                    const auto samples = std::min(a.getNumSamples(), b.getNumSamples());
                    double left = 0.0;
                    double louder = 0.0;
                    for (int channel = 0; channel < std::min(a.getNumChannels(), b.getNumChannels());
                         ++channel)
                        for (int index = 0; index < samples; ++index)
                        {
                            const double x = a.getSample(channel, index);
                            const double y = b.getSample(channel, index);
                            left += (x - y) * (x - y);
                            louder += std::max(x * x, y * y);
                        }
                    if (left < louder * 0.01)
                    {
                        ++same;
                        note((heard[one].first + " et " + heard[other].first + " sont le même son")
                                 .toStdString());
                    }
                }
            check(heard.size() >= 2 && same == 0,
                  std::to_string(heard.size()) + " pistes avec du son, deux à deux différentes");
            std::set<juce::String> names;
            for (const auto& file : files)
                names.insert(file.getFullPathName());
            check(names.size() == files.size(),
                  "un fichier par piste, même quand deux pistes ont le même nom");
            note(std::to_string(sounding) + " pistes sur " + std::to_string(files.size() - 1) +
                 " ont du son");
            check(sounding > 0, "au moins une piste a du son");
        });

    // « La boucle », the pattern being worked on in PAT,
    // seamless; and the whole song asked from PAT is still the whole song.
    struct LoopRun
    {
        domain::PatternId pattern{};
        double seconds{0.0};
        domain::PlayMode modeBefore{domain::PlayMode::song};
        domain::PatternId auditionedBefore{};
        bool loopingBefore{false};
        double loopStart{0.0};
        double loopEnd{0.0};
    };
    auto loopRun = std::make_shared<LoopRun>();

    add(
        "Fichier > Exporter... en PAT : « Étendue », « La boucle »",
        [this, loopRun]
        {
            loopRun->modeBefore = state_.transport().mode;
            loopRun->auditionedBefore = state_.transport().auditionedPattern;
            loopRun->loopingBefore = state_.transport().looping;
            loopRun->loopStart = state_.transport().loopStartBeats;
            loopRun->loopEnd = state_.transport().loopEndBeats;
            for (const auto& pattern : state_.patterns())
            {
                const auto notes = std::any_of(pattern.clips.begin(),
                                               pattern.clips.end(),
                                               [](const auto& row) { return !row.notes.empty(); });
                if (notes)
                {
                    loopRun->pattern = pattern.id;
                    loopRun->seconds =
                        edit_.tempoSequence.toTime(tracktion::BeatPosition::fromBeats(pattern.lengthBeats))
                            .inSeconds();
                    break;
                }
            }
            check(!loopRun->pattern.isNil(), "un pattern qui a des notes");
            static_cast<void>(bus_.execute(
                std::make_unique<domain::TransportSetMode>(domain::PlayMode::pattern, loopRun->pattern)));
            openExportDialog();
        },
        [] {
            return dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent()) != nullptr;
        },
        3000.0);

    add(
        "la boucle : la durée du pattern, à l'échantillon près, et du son",
        [this]
        {
            auto* dialog = dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
            auto* span = dialog != nullptr ? dialog->getComboBoxComponent(SongExporter::spanField) : nullptr;
            auto* tracks =
                dialog != nullptr ? dialog->getComboBoxComponent(SongExporter::tracksField) : nullptr;
            check(span != nullptr && span->isItemEnabled(SongExporter::loopId),
                  "« La boucle » est proposée en PAT");
            check(span != nullptr && span->getSelectedId() == SongExporter::loopId,
                  "« La boucle » choisie d'office");
            if (span == nullptr || tracks == nullptr)
                return;
            span->setSelectedId(SongExporter::loopId, juce::sendNotificationSync);
            tracks->setSelectedId(SongExporter::songOnlyId, juce::sendNotificationSync);
            exportsBefore_ = exporter_->lastExport();
            dialog->exitModalState(SongExporter::exportButton);
        },
        [this] { return exporter_->lastExport() != exportsBefore_ || exporter_->lastError().isNotEmpty(); },
        120000.0);

    add("le fichier de la boucle relu",
        [this, loopRun]
        {
            check(exporter_->lastError().isEmpty(), "aucune erreur " + exporter_->lastError().toStdString());
            const auto file = exporter_->lastExport();
            check(file.getFileNameWithoutExtension().endsWith(" - boucle"),
                  "nommé « … - boucle » : " + file.getFileName().toStdString());
            juce::AudioBuffer<float> audio;
            double rate = 0.0;
            if (!engine::readExport(file, audio, rate) || rate <= 0.0)
            {
                check(false, "le fichier se relit");
                return;
            }
            const auto seconds = audio.getNumSamples() / rate;
            note("boucle : " + juce::String(seconds, 4).toStdString() + " s, le pattern " +
                 juce::String(loopRun->seconds, 4).toStdString() + " s");
            check(std::abs(seconds - loopRun->seconds) * rate <= 2.0, "exactement la durée du pattern");
            check(audio.getMagnitude(0, audio.getNumSamples()) > 1.0e-4f, "du son");
            check(state_.transport().mode == domain::PlayMode::pattern &&
                      state_.transport().auditionedPattern == loopRun->pattern,
                  "toujours en PAT, sur le même pattern");
        });

    add(
        "en PAT, « Le morceau entier » : le morceau, pas le pattern",
        [this] { openExportDialog(); },
        [] {
            return dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent()) != nullptr;
        },
        3000.0);

    add(
        "« Le morceau entier » choisi",
        [this]
        {
            auto* dialog = dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
            auto* span = dialog != nullptr ? dialog->getComboBoxComponent(SongExporter::spanField) : nullptr;
            if (span == nullptr)
            {
                check(false, "la boîte d'export propose « Étendue »");
                return;
            }
            span->setSelectedId(SongExporter::wholeSongId, juce::sendNotificationSync);
            exportsBefore_ = exporter_->lastExport();
            dialog->exitModalState(SongExporter::exportButton);
        },
        [this] { return exporter_->lastExport() != exportsBefore_ || exporter_->lastError().isNotEmpty(); },
        120000.0);

    add("le morceau entier relu, et PAT rendu après",
        [this, loopRun]
        {
            check(exporter_->lastError().isEmpty(), "aucune erreur " + exporter_->lastError().toStdString());
            juce::AudioBuffer<float> audio;
            double rate = 0.0;
            if (!engine::readExport(exporter_->lastExport(), audio, rate) || rate <= 0.0)
            {
                check(false, "le fichier se relit");
                return;
            }
            const auto seconds = audio.getNumSamples() / rate;
            note("morceau : " + juce::String(seconds, 3).toStdString() + " s, le WAV du début " +
                 juce::String(exportSeconds_, 3).toStdString() + " s");
            check(std::abs(seconds - exportSeconds_) < 0.01, "la durée du morceau exporté en SONG");
            check(state_.transport().mode == domain::PlayMode::pattern &&
                      state_.transport().auditionedPattern == loopRun->pattern,
                  "PAT rendu, sur le même pattern");
        });

    add(
        "en SONG sans boucle : « La boucle » grisée, et dite",
        [this]
        {
            static_cast<void>(bus_.execute(
                std::make_unique<domain::TransportSetMode>(domain::PlayMode::song, domain::PatternId{})));
            if (state_.transport().looping)
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetLoop>(
                    false, state_.transport().loopStartBeats, state_.transport().loopEndBeats)));
            openExportDialog();
        },
        [] {
            return dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent()) != nullptr;
        },
        3000.0);

    add("« Annuler », et le mode d'avant rendu",
        [this, loopRun]
        {
            auto* dialog = dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
            auto* span = dialog != nullptr ? dialog->getComboBoxComponent(SongExporter::spanField) : nullptr;
            check(span != nullptr && !span->isItemEnabled(SongExporter::loopId), "« La boucle » grisée");
            check(span != nullptr && span->getSelectedId() == SongExporter::wholeSongId,
                  "« Le morceau entier » choisi d'office");
            if (span != nullptr)
                note("dit : « " + span->getItemText(1).toStdString() + " »");
            if (dialog != nullptr)
                dialog->exitModalState(0);
            static_cast<void>(bus_.execute(
                std::make_unique<domain::TransportSetMode>(loopRun->modeBefore, loopRun->auditionedBefore)));
            if (loopRun->loopingBefore)
                static_cast<void>(bus_.execute(
                    std::make_unique<domain::TransportSetLoop>(true, loopRun->loopStart, loopRun->loopEnd)));
        });
}

} // namespace daw::app
