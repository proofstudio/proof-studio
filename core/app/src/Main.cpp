// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "About.h"
#include "ApiKey.h"
#include "AppShellView.h"
#include "AskOnce.h"
#include "BaseSession.h"
#include "BeatFile.h"
#include "BusSession.h"
#include "CopilotBridge.h"
#include "CrashGuard.h"
#include "DirectionSession.h"
#include "DisplayMode.h"
#include "EditClock.h"
#include "FluxSource.h"
#include "GuideView.h"
#include "Installed.h"
#include "KitSession.h"
#include "LevelMonitor.h"
#include "Listening.h"
#include "LivePlay.h"
#include "MainWindow.h"
#include "McpDoor.h"
#include "MixFile.h"
#include "MixOnce.h"
#include "MixSession.h"
#include "NativeWindow.h"
#include "NativeWindowFacts.h"
#include "NextCardView.h"
#include "NotesService.h"
#include "OpeningWindow.h"
#include "PlaybackProbe.h"
#include "PluginRack.h"
#include "PluginWindow.h"
#include "ProcessTree.h"
#include "QuitWatchdog.h"
#include "RollWindow.h"
#include "RunPodKey.h"
#include "SampleLibrary.h"
#include "SampleWindow.h"
#include "SongExporter.h"
#include "SongHint.h"
#include "SongMeasure.h"
#include "SoundCard.h"
#include "SoundService.h"
#include "StallWatch.h"
#include "StemSession.h"
#include "TerminalSession.h"
#include "TesterReport.h"
#include "TransportSync.h"
#include "Verification.h"
#include "VoiceInput.h"
#include "WaitCardView.h"
#include "WorkspaceSwitch.h"
#include "daw/domain/BuildInfo.h"
#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/command/CommandEnvelope.h"
#include "daw/domain/command/CommandRegistry.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/CreateMidiClip.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/domain/serialization/Json.h"
#include "daw/engine/ContentStore.h"
#include "daw/engine/EngineHost.h"
#include "daw/engine/Isolation.h"
#include "daw/engine/MidiFiles.h"
#include "daw/engine/ParameterBridge.h"
#include "daw/engine/PluginProbe.h"
#include "daw/engine/ProjectProjector.h"
#include "daw/engine/RenderCopy.h"
#include "daw/engine/SampledInstrument.h"
#include "daw/engine/WaveTables.h"
#include "daw/persistence/ProjectStore.h"
#include "daw/ui/DawLookAndFeel.h"
#include "daw/ui/DialogLayout.h"
#include "daw/ui/FrameTicker.h"
#include "daw/ui/GalleryView.h"
#include "daw/ui/Glass.h"
#include "daw/ui/PanelRegistry.h"
#include "daw/ui/TitleBarView.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/WorkspaceView.h"
#include "daw/ui/Workspaces.h"
#include "daw/ui/model/DoorSamples.h"
#include "daw/ui/model/FirstMelody.h"
#include "daw/ui/model/FnKeys.h"
#include "daw/ui/model/History.h"
#include "daw/ui/model/Inserts.h"
#include "daw/ui/model/KeyAnswer.h"
#include "daw/ui/model/LearningFolder.h"
#include "daw/ui/model/NewProject.h"
#include "daw/ui/model/ProjectObserver.h"
#include "daw/ui/model/Selection.h"
#include "daw/ui/model/SingerLine.h"
#include "daw/ui/model/StyleLearning.h"
#include "daw/ui/model/TerminalFolder.h"
#include "daw/ui/model/TrackColours.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/InternalEffectPanel.h"

#include <juce_gui_extra/juce_gui_extra.h>
#include <tracktion_engine/tracktion_engine.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>

#include <DawWordsData.h>

namespace daw::app
{

namespace
{

// A file of JUCE as a path of the standard library, and back, through UTF-8
// both ways. A std::string handed to std::filesystem::path is read in the ANSI
// code page on Windows, and path::string() writes in it: a project under
// « Démonstration » was opened as an empty « DÃ©monstration ».
std::filesystem::path pathOf(const juce::File& file)
{
    return std::filesystem::path{
        std::u8string{reinterpret_cast<const char8_t*>(file.getFullPathName().toRawUTF8())}};
}

// The name of this machine's folders, %APPDATA%, %LOCALAPPDATA% and
// Documents: still DAW IA, though the product is Proof Studio.
// Settings, downloaded models and projects stay where they are until
// the full renaming.
constexpr const char* storageName = "DAW IA";

// « Ouvrir sans le son », offered once Windows' audio service has been
// silent this long at the start.
constexpr double offerWithoutSoundMs = 10000.0;
constexpr int backgroundMeasureAfterMs = 8000; // the window settled, the first gestures free
// Proof's remarks unasked, on by default; Fichier > Génération turns them off on
// this machine.
constexpr const char* remarksKey = "proof.remarques";
constexpr const char* songHintKey = "song.hint";
// The research models: HTDemucs and ADTOF on the person's yes, absent while never asked.
constexpr const char* researchKey = "modeles.recherche";

juce::File fileOf(const std::filesystem::path& path)
{
    const auto text = path.u8string();
    return juce::File{juce::String::fromUTF8(reinterpret_cast<const char*>(text.c_str()))};
}

} // namespace

// The timer is the autosave: the commands are already on disk, one
// transaction each, but they sit in the write-ahead log until a checkpoint
// moves them into the database file. Without it, a project folder copied while
// the session runs would carry a -wal the copy cannot be trusted without.
//
// The same tick reads back what the store could not write. An observer cannot
// return a Result, so a failed write is kept by the store; showing it only
// when the application quits would mean telling the user about a loss they can
// no longer avoid.
class Application final : public juce::JUCEApplication, private juce::Timer
{
public:
    const juce::String getApplicationName() override { return JUCE_APPLICATION_NAME_STRING; }
    const juce::String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }
    // One instance, except for the moment the File menu hands over to the next
    // one: the process that opens the other project starts while this one is
    // still closing, and says so.
    bool moreThanOneInstanceAllowed() override { return getCommandLineParameters().contains("--relaunched"); }

    void initialise(const juce::String& commandLine) override
    {
        const auto launchedMs = juce::Time::getMillisecondCounterHiRes();
        // Where the opening goes: each step
        // at its time since initialise(), written once the window is ready.
        juce::StringArray openingSteps;
        const auto step = [&openingSteps, launchedMs](const char* what)
        {
            openingSteps.add(juce::String::fromUTF8(what) + " " +
                             juce::String(juce::Time::getMillisecondCounterHiRes() - launchedMs, 0));
        };
        // First, and before anything is built: this process may have been
        // launched to scan one plugin, not to be the application. A scanner that
        // constructed an Engine, an Edit and a window would be a second DAW
        // fighting for the audio device.
        if (engine::EngineHost::runAsPluginScannerIfAsked(commandLine))
            return;

        // A log file, so that what the application did can be read after the
        // fact: --demo and --scan report through it, and a plugin that refuses
        // to load says why.
        // A verification or a script driving the application logs beside its
        // settings, in its own folder: the person's daw.log
        // was overwritten by checks.
        if (const auto settings = throwawaySettingsFolder(commandLine); settings != juce::File{})
            logger_ = std::make_unique<juce::FileLogger>(settings.getChildFile("daw.log"), About::banner());
        else
            logger_.reset(juce::FileLogger::createDefaultAppLogger(storageName, "daw.log", About::banner()));
        juce::Logger::setCurrentLogger(logger_.get());

        // The message thread watched for the whole session:
        // a stop of more than 2 s is written here with where it stood,
        // and one that never ends (a teardown that hangs) while it lasts.
        // The sentinel: every stop past 50 ms, in one line; the opening is a wait the
        // screen announces, counted past 2 s only, as before.
        stallWatch_ = std::make_unique<StallWatch>(50.0, false, true);
        if (commandLine.contains("--profil-ouverture"))
            StallWatch::profileOpening();
        StallWatch::announce(true);
        StallWatch::context("l'ouverture");
        stallWatch_->arm(true);

        // The settings of this machine, read before the first colour is: the
        // theme is one of them.
        openMachineSettings(commandLine);
        speak(commandLine);
        const auto forced = themeFromCommandLine(commandLine);
        themeForced_ = forced.has_value();
        ui::Tokens::useTheme(
            forced.value_or(display::isDark(layoutSettings_.get()) ? "sombre" : juce::String{}));
        juce::Logger::writeToLog(
            "theme: " + (ui::Tokens::theme().isEmpty() ? juce::String{"clair"} : ui::Tokens::theme()));

        // The opening window: on the screen before the card is opened,
        // which takes seconds on a loaded machine, and gone once the working
        // window is there. Local: a start that stops on the way takes it along.
        // A verification or a script never takes the foreground by it
        // (Verification.cpp): --verify-ouverture, which looks at it, does.
        const auto opening =
            std::make_unique<OpeningWindow>(ui::Tokens::builtIn(),
                                            launchedMs,
                                            throwawaySettingsFolder(commandLine) == juce::File{} ||
                                                commandLine.contains("--verify-ouverture"));
        juce::Logger::writeToLog(
            opening->shown() ? juce::String::fromUTF8("ouverture : fenêtre d'ouverture montrée à ") +
                                   juce::String(OpeningWindow::record().shownMs, 0) + " ms"
                             : juce::String::fromUTF8("ouverture : fenêtre d'ouverture pas montrée en 1 s"));

        juce::Logger::writeToLog(native::keepFullSpeed()
                                     ? juce::String::fromUTF8("énergie : hors de la limitation de Windows")
                                     : juce::String::fromUTF8("énergie : limitation de Windows non retirée"));

        const auto domainVersion = domain::versionString();
        juce::Logger::writeToLog("core domain " + juce::String(domainVersion.data(), domainVersion.size()));

        // Installed: the services run on the Python shipped beside the
        // executable, and uv never downloads another.
        if (const auto python = installed::useShippedPython(); python != juce::File{})
        {
            installed_ = true;
            juce::Logger::writeToLog(juce::String::fromUTF8("Python livré : ") + python.getFullPathName());
        }

        // The API key: the variable first, else the one Windows keeps.
        // A verification or a script driving the application never reads,
        // writes or removes the person's: they have an entry of their own.
        apiKey_ = std::make_unique<ApiKey>(throwawaySettingsFolder(commandLine) != juce::File{}
                                               ? "DAW IA/anthropic (vérification)"
                                               : juce::String{ApiKey::defaultTarget});
        // A verification never calls the model unless asked:
        // --verify-proof found the key in its shell and paid a call. --avec-cle asks. Nor
        // does making the demonstration, which runs as one.
        const auto checks =
            verificationSettingsFolder(commandLine) != juce::File{} ||
            juce::StringArray::fromTokens(commandLine, true).contains("--fabriquer-demonstration");
        apiKey_->load(!checks || commandLine.contains("--avec-cle"));
        // The RunPod key: taken out of the environment before any child starts; a check holds
        // it only when it asked for the remote singer.
        // Its vault entry is a verification's own too, never the person's.
        runPodKey_.load(!checks || argumentAfter(commandLine, "--chant-modele") == "distant",
                        throwawaySettingsFolder(commandLine) != juce::File{}
                            ? "DAW IA/runpod (vérification)"
                            : juce::String{RunPodKey::defaultTarget});
        // After both keys left the environment: the processes it starts inherit neither.
        if (installed_ && !checks)
            installed::prepareServices();
        juce::Logger::writeToLog(
            juce::String::fromUTF8("clé de RunPod : ") +
            (runPodKey_.held().isEmpty() ? juce::String::fromUTF8("aucune : chaque phrase en brouillon, ici")
             : runPodKey_.winningVariable() != nullptr
                 ? juce::String::fromUTF8("la variable d'environnement, le chant à distance possible")
                 : juce::String::fromUTF8("rangée par Windows, le chant à distance possible")));
        juce::Logger::writeToLog(
            juce::String::fromUTF8("clé d'API : ") +
            (apiKey_->source() == ApiKey::Source::environment ? "la variable d'environnement"
             : apiKey_->source() == ApiKey::Source::vault     ? juce::String::fromUTF8("rangée par Windows")
             : apiKey_->ignoredVariable()
                 ? juce::String::fromUTF8("ignorée par la vérification (--avec-cle pour la prendre)")
                 : juce::String::fromUTF8("aucune : le copilote et le mixage par le modèle sont éteints")));

        // A verification plays with the engine's settings in a folder of its
        // own: it may change the buffer, and must never rewrite this
        // machine's — the « Audio » window's, Tracktion's Settings.xml. So
        // does a script that drives the application (--reglages).
        auto settingsFolder = throwawaySettingsFolder(commandLine);
        if (settingsFolder != juce::File{})
            juce::Logger::writeToLog(juce::String::fromUTF8("verify: réglages de la machine copiés dans ") +
                                     settingsFolder.getFullPathName());
        else
            settingsFolder = engine::EngineHost::personalFolder(storageName);
        // The card in words; a silent service said, and waited for: after
        // 10 s, « Ouvrir sans le son ». With
        // no window to say it, the start waits 2 s, then goes without a card.
        engine::EngineHost::Opening said;
        said.card = [&opening](const juce::String& card)
        { opening->say(card.isEmpty() ? tr("La carte son") : tr("La carte son : {1}", card)); };
        // Never in a run that nobody watches (a verification, a script, a
        // measure), except --verify-ouverture's silent service: it would wait
        // for a click that never comes.
        if (opening->shown() && (throwawaySettingsFolder(commandLine) == juce::File{} ||
                                 commandLine.contains("--service-audio-muet")))
            said.keepWaiting = [&opening](double waitedMs)
            {
                if (opening->withoutSoundAsked())
                {
                    juce::Logger::writeToLog(
                        juce::String::fromUTF8("ouverture : ouverte sans le son, à la demande"));
                    return false;
                }
                opening->say(tr("Le service audio de Windows ne répond pas, j'attends…"));
                if (waitedMs >= offerWithoutSoundMs)
                    opening->offerWithoutSound();
                return true;
            };
        // --cliquer-sans-le-son (--verify-ouverture): the button clicked as it shows.
        if (commandLine.contains("--cliquer-sans-le-son") &&
            throwawaySettingsFolder(commandLine) != juce::File{})
            opening->clickWhenOffered();
        opening->cardBegins();
        // The oscillators' tables, on a thread of their own while the card opens.
        waveTables_ = std::make_unique<engine::WaveTables>();
        engineHost_ = std::make_unique<engine::EngineHost>(
            storageName, settingsFolder, audioServiceQuestion(commandLine), std::move(said));
        opening->cardEnds();
        step("moteur");
        // The piano of Proof loads now, on its thread: a new project plays it, and the
        // chords tried in a project that has none yet (« Des accords dessous ») are heard at the first
        // listen.
        for (const auto& instrument : domain::internalInstruments())
            static_cast<void>(engine::instruments::slot(juce::String{std::string{instrument.folder}}));

        // Every plugin of the person in a process of its own: one
        // that crashes stops alone, and the session goes on. --sans-isolement
        // loads them here as before, for a verification only: the render
        // compared with and without, never the person's session.
        if (throwawaySettingsFolder(commandLine) == juce::File{} || !commandLine.contains("--sans-isolement"))
            engineHost_->isolatePlugins(juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                                            .getSiblingFile("daw-plugin-host.exe"));

        // Proof's shortcuts typed in a plugin's window: played
        // as if typed in Proof's own, the workspace first, then the shell.
        engine::isolation::setShortcutHandler(
            [this](int virtualKey, bool ctrl, bool shift, bool alt)
            {
                int code = virtualKey;
                if (virtualKey == 0x20)
                    code = juce::KeyPress::spaceKey;
                else if (virtualKey == 0x1B)
                    code = juce::KeyPress::escapeKey;
                else if (virtualKey >= 0x70 && virtualKey <= 0x7B)
                    code = juce::KeyPress::F1Key + (virtualKey - 0x70);
                else if (virtualKey >= 'A' && virtualKey <= 'Z')
                    code = virtualKey - 'A' + 'a';
                const juce::KeyPress press{
                    code,
                    juce::ModifierKeys{(ctrl ? juce::ModifierKeys::ctrlModifier : 0) |
                                       (shift ? juce::ModifierKeys::shiftModifier : 0) |
                                       (alt ? juce::ModifierKeys::altModifier : 0)},
                    0};
                juce::Logger::writeToLog(
                    juce::String::fromUTF8("isolement: raccourci de la fenêtre d'un plugin : ") +
                    press.getTextDescription());
                if (view_ != nullptr && view_->keyPressed(press))
                    return;
                if (window_ != nullptr)
                    if (auto* shell = window_->getContentComponent(); shell != nullptr)
                        static_cast<void>(shell->keyPressed(press));
            });

        // Every process the DAW starts, and theirs, dies with it
        // (ProcessTree.h): a crash leaves no service behind.
        processes::dieWithThisProcess();

        // A crash, caught and told: the last session's marker read and
        // taken, the handlers installed, the last command followed. The
        // marker lives with the machine's settings; a check's, with its own.
        crashGuard_ =
            std::make_unique<CrashGuard>(engineHost_->settingsFolder(), crashReportsFolder(commandLine));
        previousSession_ = crashGuard_->takePrevious();
        crashGuard_->install();
        bus_.addObserver(*crashGuard_);
        bypassAtStart_ = argumentAfter(commandLine, "--contourner");

        // The history panel is fed by the bus like everything else, and it is
        // listening before the journal is replayed: a project reopened must
        // show what was done to it, not an empty list over a full undo stack.
        bus_.addObserver(history_);

        // The project folder comes before everything that touches the project:
        // the content store lives inside it, and the journal is what the state
        // is rebuilt from.
        // Before anything lays a synth down at the card's rate (the other rate goes on being made meanwhile).
        waveTables_->wait(engineHost_->engine().getDeviceManager().getSampleRate());
        opening->say(tr("Le projet"));
        if (!openProject(projectFolderFromCommandLine(commandLine)))
            return;
        step("projet");

        // What the generator learns from this person, from the project just
        // rebuilt and the ones saved before it. It stays on this machine.
        learning_ = std::make_unique<ui::StyleLearning>(learningFolderFromCommandLine(commandLine));
        learning_->attach(store_->projectId(), projectName().toStdString(), bus_.journal());
        learningToken_ = bus_.addObserver(*learning_);
        ui::setStyleLearning(learning_.get());

        // « SONG pour l'entendre », said once on this machine (SongHint.h).
        songHint_ = std::make_unique<SongHint>(
            state_,
            [this]
            {
                auto* settings = layoutSettings_.get();
                return settings != nullptr && settings->getBoolValue(songHintKey, false);
            },
            [this]
            {
                if (auto* settings = layoutSettings_.get(); settings != nullptr)
                {
                    settings->setValue(songHintKey, true);
                    static_cast<void>(settings->saveIfNeeded());
                }
            },
            [this](std::string said)
            {
                if (titleBar_ != nullptr)
                    titleBar_->setStatus(juce::String::fromUTF8(said.c_str()), true);
            });
        songHintToken_ = bus_.addObserver(*songHint_);

        projector_ = std::make_unique<engine::ProjectProjector>(
            engineHost_->edit(), state_, &engineHost_->catalogue(), contentStore_.get());
        // A sample edit rendered on the message thread held the screen up to 4.9 s.
        projector_->renderSamplesElsewhere();
        projector_->onPluginMade = [&opening](int made, int of)
        { opening->say(tr("Les plugins : {1} sur {2}", made, of)); };
        // Every track that plays notes can be played live: its chain
        // starts with the live input, bound to the engine's router.
        // --sans-jeu leaves it out: the graph, to compare
        // --verify-lecture with and without it on the same machine.
        if (!commandLine.contains("--sans-jeu"))
            projector_->playLiveFrom(&engineHost_->live());
        else
            juce::Logger::writeToLog(
                juce::String::fromUTF8("jeu: --sans-jeu, aucune entrée du jeu dans les chaînes"));
        bus_.addObserver(*projector_);

        // The interface observes the bus like the projector does, and for the
        // same reason: it is told that something changed, then reads the whole
        // state. No panel is notified of what a command did.
        bus_.addObserver(projectObserver_);
        livePlay_ = std::make_unique<LivePlay>(
            engineHost_->live(),
            bus_,
            state_,
            selection_,
            projectObserver_,
            engineHost_->edit(),
            [this] { return engineHost_->engine().getDeviceManager().getOutputLatencySeconds(); },
            // An audio take enters the project as a dropped sample does;
            // « Retour » is heard on the engine's output.
            [this](const juce::File& file) -> std::optional<domain::SampleRef>
            {
                if (sampleLibrary_ == nullptr)
                    return std::nullopt;
                auto imported = sampleLibrary_->import(file);
                if (!imported)
                    return std::nullopt;
                return imported.value();
            },
            [this] { return engineHost_->output().outputName(); });
        // The song does not come back to its start under a take.
        livePlay_->recorder().onTaking = [this](bool taking) { projector_->holdSongEnd(taking); };
        clock_ = std::make_unique<EditClock>(engineHost_->edit());
        soundCard_ = std::make_unique<SoundCard>(
            engineHost_->audio(), engineHost_->edit(), [this] { return state_.transport().playing; });
        applyBufferFromCommandLine(commandLine);
        flux_ = std::make_unique<FluxSource>(engineHost_->edit());
        engineHost_->output().onChanged = [this](const juce::String& what)
        {
            if (clock_ != nullptr)
                clock_->setOutputNotice(what.toStdString(), engineHost_->output().outputName().isEmpty());
        };
        levels_ = std::make_unique<LevelMonitor>(engineHost_->edit());
        rack_ = std::make_unique<PluginRack>(
            engineHost_->edit(), engineHost_->catalogue(), ui::Tokens::builtIn());
        rack_->setSettingsFolder(engineHost_->settingsFolder());
        // A plugin whose host stops or comes back: the panels show it,
        // as after a change of the project, though the project did not change.
        rack_->onHealthChanged = [this] { projectObserver_.sendChangeMessage(); };
        // The DAW's own effects open a panel of their parameters.
        rack_->isInternal = [this](domain::PluginId plugin)
        {
            const auto* instance = state_.findPlugin(plugin);
            // An instrument of Proof has the format and no parameter: no panel.
            return instance != nullptr && instance->ref.format == domain::PluginRef::internalFormat &&
                   domain::findInternalEffect(instance->ref.identifier) != nullptr;
        };
        // A plugin's frame: the colour of its strip, as the Mixer paints it, and where it lives.
        rack_->markOf = [this](domain::PluginId plugin) -> std::pair<juce::Colour, juce::String>
        {
            std::vector<const domain::Track*> strips;
            for (const auto& track : state_.tracks())
                strips.push_back(&track);
            for (const auto& bus : state_.buses())
                strips.push_back(&bus);
            strips.push_back(&state_.master());
            for (const auto* strip : strips)
            {
                const auto has =
                    std::any_of(strip->plugins.begin(),
                                strip->plugins.end(),
                                [plugin](const domain::PluginInstance& one) { return one.id == plugin; });
                if (!has)
                    continue;
                ui::TrackColours colours;
                colours.refresh(state_);
                const auto& tokens = ui::Tokens::builtIn();
                const auto colour =
                    tokens.colour("color.track.fill." + juce::String{colours.ofTrack(strip->id)});
                const auto label = juce::String::fromUTF8(ui::inserts::label(state_, strip->id).c_str());
                return {colour, state_.isBus(strip->id) ? tr("Insert {1}", label) : label};
            }
            return {};
        };
        // The switch in an isolated plugin window's bar, clicked in its host.
        engine::isolation::setBypassHandler(
            [this](std::uint32_t process)
            {
                if (rack_ != nullptr)
                    rack_->bypassFromHost(process);
            });
        // The switch in a plugin window's bar: the dot of its case, through the bus.
        rack_->followProject(projectObserver_);
        rack_->bypassedOf = [this](domain::PluginId plugin)
        {
            const auto* instance = state_.findPlugin(plugin);
            return instance != nullptr && instance->bypassed;
        };
        rack_->toggleBypass = [this](domain::PluginId plugin)
        {
            if (const auto* instance = state_.findPlugin(plugin); instance != nullptr)
                static_cast<void>(
                    bus_.execute(std::make_unique<domain::SetPluginBypassed>(plugin, !instance->bypassed)));
        };
        rack_->internalPanel = [this](domain::PluginId plugin)
        {
            auto panel = std::make_unique<ui::InternalEffectPanel>(
                ui::Tokens::builtIn(), *lookAndFeel_, bus_, state_, projectObserver_, plugin);
            const auto title = juce::String::fromUTF8(panel->title().c_str());
            return std::pair<std::unique_ptr<juce::Component>, juce::String>{std::move(panel), title};
        };

        // The opening does not wait for the plugins' hosts either:
        // each starts alone, says « démarre… » and joins the Edit when it
        // answers, as one added does; thirty held the screen 7.4 s. Making the demonstration still
        // waits for them.
        if (!juce::StringArray::fromTokens(commandLine, true).contains("--fabriquer-demonstration"))
            projector_->startHostsAlone();

        // The Edit is a projection, so it is built from the state the journal
        // just rebuilt, in one pass rather than one per replayed command.
        projector_->reconcile();
        projector_->onPluginMade = nullptr;
        step("projection");

        // The playback graph and the audio device are built here rather than on
        // the first press of play. Measured on this machine, the first play()
        // held the message thread for 3.2 seconds and every later one for
        // 0.3 ms: the cost is real, it happens once, and the only question is
        // whether the user pays it while the window is opening or in the
        // middle of a beat.
        opening->say(tr("La lecture"));
        {
            const auto before = juce::Time::getMillisecondCounterHiRes();
            engineHost_->edit().getTransport().ensureContextAllocated();
            juce::Logger::writeToLog("engine: playback context ready in " +
                                     juce::String(juce::Time::getMillisecondCounterHiRes() - before, 1) +
                                     " ms");
        }
        step("lecture");

        // Recording starts only now: the replay above must not be written back
        // into the journal it came from.
        store_->startRecording(bus_);

        // A project from before schema 11: a channel has no
        // effects of its own any more. Each one that had effects or sends
        // gets its insert, in one group written once; a Ctrl+Z undoes it.
        if (const auto opened = store_->openedAtSchema(); opened > 0 && opened < 11)
        {
            auto moved = ui::inserts::toInserts(
                state_,
                [this](const domain::PluginRef& ref)
                { return !rack_->isInstalled(ref) || rack_->isInstrument(ref); },
                [] { return domain::TrackId::generate(); });
            if (!moved.empty())
            {
                domain::GroupOptions group{};
                group.label = tr("mis aux inserts");
                const auto count = moved.size();
                const auto done = bus_.executeGroup(std::move(moved), group);
                juce::Logger::writeToLog("inserts: " + juce::String(static_cast<int>(count)) + " commands, " +
                                         (done.ok() ? juce::String("applied")
                                                    : juce::String::fromUTF8(done.error().message.c_str())));
            }
        }

        // A project opened empty starts with a channel, as
        // FL's empty template does: without one a pattern has no band, nothing
        // to zoom into, nothing to unfold. Written once, into the journal, and
        // where the history starts. A check works on the project it was given.
        if (emptyAtOpen_ && !checksOrMakes(commandLine))
        {
            domain::GroupOptions group{};
            group.label = ui::newProject::starterLabel();
            if (bus_.executeGroup(ui::newProject::starter(), group).ok())
                bus_.clearHistory();
        }
        // What follows is a touch: a project just started is
        // marked untouched until then, for the next launch to reopen it.
        store_->watchTouch(emptyAtOpen_);

        // From here on, a plugin added starts its host alone: the screen
        // does not wait for it (nor the opening above, but when making the demonstration).
        projector_->startHostsAlone();

        // The bridge hangs on the projector, so a plugin's own knob becomes a
        // command with a gesture around it. It is built after the projector is
        // observing the bus, because it only has work to do once a projection
        // has created the plugins.
        bridge_ = std::make_unique<engine::ParameterBridge>(bus_, state_, engineHost_->edit(), *projector_);
        rack_->setBridge(bridge_.get());

        // The engine stops on its own at the end of the material; without this
        // the domain would go on saying "playing" over a silent engine.
        transportSync_ = std::make_unique<TransportSync>(bus_, state_, engineHost_->edit());
        transportSync_->watchCard([this] { return engineHost_->audio().cardChangedAtMs(); });

        // Every refused action goes to the log with the transport and the bus
        // as they were: an action with "no effect during playback" is
        // chased with this, not by rerunning until it shows.
        probe_ = std::make_unique<PlaybackProbe>(bus_, state_, engineHost_->edit(), *transportSync_);

        // The beatmaker opens in pattern mode, on the first pattern: what a
        // beatmaker hears first is the loop being written, not the song. The
        // rack moves the audition to whatever pattern it shows, and a project
        // without a pattern yet auditions nothing until it has one. The
        // demonstration opens on its song: its first gesture
        // shows the whole of it, and Space plays it.
        if (demonstration_)
            static_cast<void>(bus_.execute(
                std::make_unique<domain::TransportSetMode>(domain::PlayMode::song, domain::PatternId{})));
        else
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetMode>(
                domain::PlayMode::pattern,
                state_.patterns().empty() ? domain::PatternId{} : state_.patterns().front().id)));

        // The bus is called from the message thread and only from there: the
        // projector mutates the Edit, and Tracktion expects that on this
        // thread. The rule has to be revisited when a Python service starts
        // sending commands over a socket.
        if (commandLine.contains("--scan"))
            scanPlugins();

        // The argument itself: "--demonstration" contains "--demo", and would add the
        // three-note track to the demonstration it opens.
        if (juce::StringArray::fromTokens(commandLine, true).contains("--demo"))
            playDemo(pluginPathFromCommandLine(commandLine));

        // One look for the whole process, plugin windows included: a JUCE
        // component built anywhere asks the default look and feel, so setting
        // it here is what keeps a dialog from arriving in JUCE grey.
        lookAndFeel_ = std::make_unique<ui::DawLookAndFeel>(ui::Tokens::builtIn());
        juce::LookAndFeel::setDefaultLookAndFeel(lookAndFeel_.get());
        if (rack_ != nullptr)
            rack_->useTypography(lookAndFeel_->typography());

        const auto ownTitleBar = !commandLine.contains("--gallery");
        opening->say(tr("La fenêtre"));
        // The pages built, the window shown, its first image: three steps, to say which one the opening
        // waits for.
        auto shell = makeShell(commandLine);
        step("pages");
        window_ = std::make_unique<MainWindow>(
            getApplicationName(), ui::Tokens::builtIn(), std::move(shell), ownTitleBar);
        step("fenêtre");
        // The working window painted once, in front: the opening one goes
        // behind it, never before it is there.
        if (auto* peer = window_->getPeer(); peer != nullptr)
        {
            peer->performAnyPendingRepaintsNow();
            step("peinte");
            opening->close(peer->getNativeHandle());
        }
        {
            const auto seen = OpeningWindow::record();
            juce::Logger::writeToLog(juce::String::fromUTF8("ouverture : fenêtre d'ouverture fermée à ") +
                                     juce::String(seen.closedMs, 0) +
                                     juce::String::fromUTF8(" ms, la fenêtre de travail ") +
                                     (seen.workAbove ? juce::String::fromUTF8("au-dessus")
                                                     : juce::String::fromUTF8("pas au-dessus")) +
                                     (seen.workInFront ? juce::String::fromUTF8(", au premier plan")
                                                       : juce::String::fromUTF8(", pas au premier plan")));
        }
        juce::Logger::writeToLog(juce::String::fromUTF8("ouverture : étapes en ms : ") +
                                 openingSteps.joinIntoString(", "));
        // What opening a project costs, read by --verify-fluidite.
        juce::Logger::writeToLog(juce::String::fromUTF8("ouverture : fenêtre prête en ") +
                                 juce::String(juce::Time::getMillisecondCounterHiRes() - launchedMs, 0));
        StallWatch::announce(false);
        StallWatch::context({});

        // Fluide or léger, as this machine was left: before the first frame.
        // Never chosen, a modest machine opens in léger and says it, once;
        // a verification never chooses.
        if (!commandLine.contains("--verify") &&
            display::chooseForMachine(layoutSettings_.get(),
                                      juce::SystemStats::getMemorySizeInMegabytes(),
                                      juce::SystemStats::getNumCpus()))
        {
            static_cast<void>(layoutSettings_->saveIfNeeded());
            juce::Logger::writeToLog(juce::String::fromUTF8("display: PC modeste, léger choisi"));
            if (titleBar_ != nullptr)
                titleBar_->setStatus(tr("PC modeste : affichage léger, Fichier > Affichage pour changer"),
                                     true);
        }
        display::apply(display::isLight(layoutSettings_.get()));
        ui::FrameTicker::setReduced(display::isReduced(layoutSettings_.get()));
        ui::FrozenGlass::setOn(display::isGlass(layoutSettings_.get(),
                                                juce::SystemStats::getMemorySizeInMegabytes(),
                                                juce::SystemStats::getNumCpus()));
        ui::FrozenGlass::onTooSlow(
            [this](double ms)
            {
                juce::Logger::writeToLog(
                    juce::String::fromUTF8("verre : trop lent ici (trois gels de suite, le dernier ") +
                    juce::String(ms, 0) + " ms), voile plein");
                setGlass(false, true);
            });
        startTimer(heartbeatMs);

        // --no-copilot exists for the runs where a child process would be in
        // the way: the plugin scan, the demo, and a machine with no key.
        // --verify-voix answers from a table it writes: no model, no key.
        if (copilot_ != nullptr)
        {
            const auto tokens = juce::StringArray::fromTokens(commandLine, true);
            auto at = tokens.indexOf("--verify-voix");
            if (at < 0)
                at = tokens.indexOf("--verify-demo");
            if (at < 0)
                at = tokens.indexOf("--verify-montre-moi");
            if (at < 0)
                at = tokens.indexOf("--verify-copilote");
            if (at >= 0 && at + 1 < tokens.size())
                copilot_->answerFromTable(juce::File::getCurrentWorkingDirectory()
                                              .getChildFile(tokens[at + 1].unquoted())
                                              .getChildFile("copilote-table.json"));
        }
        // --essai-fermeture demande|confirmation, for scripts/verify-quit.ps1:
        // the copilot answers from a table, and the window
        // is closed while a request waits for the queue or for the person.
        // --verify-services too: it kills the copilot's process, which without
        // a key is not started.
        const auto trial = argumentAfter(commandLine, "--essai-fermeture");
        const auto trialTable = throwawaySettingsFolder(commandLine).getChildFile("copilote-table.json");
        if (copilot_ != nullptr && (trial.isNotEmpty() || commandLine.contains("--verify-services")) &&
            throwawaySettingsFolder(commandLine) != juce::File{})
        {
            static_cast<void>(trialTable.replaceWithText("{}"));
            copilot_->answerFromTable(trialTable);
        }
        // The bench's pass without a model: no key, no call.
        if (const auto table = argumentAfter(commandLine, "--ask-table");
            table.isNotEmpty() && copilot_ != nullptr)
            copilot_->answerFromTable(juce::File{table});
        if (copilot_ != nullptr && !commandLine.contains("--no-copilot"))
            copilot_->start();
        // Claude's door, with or without a key. A check's or a bench's file stays in its own
        // settings folder: it never takes the place of the Proof the person has open.
        if (mcpDoor_ != nullptr)
        {
            const auto throwaway = throwawaySettingsFolder(commandLine);
            const auto doorFile =
                throwaway != juce::File{} ? throwaway.getChildFile("mcp.json") : McpDoor::defaultFile();
            static_cast<void>(mcpDoor_->open(doorFile));
            // The terminal's folder, next to the door's file: a check's in its own settings.
            if (terminal_ != nullptr)
            {
                terminal_->setFolder(keepTerminalFolder(
                    doorFile.getSiblingFile("Terminal"), doorFile, mcpDoor_->terminalMark()));
                terminal_->setDoor(doorFile.getFullPathName().toStdString(), mcpDoor_->terminalMark());
                mcpDoor_->onClients = [this]
                {
                    if (terminal_ != nullptr)
                        terminal_->clientsChanged();
                };
            }
        }
        if (copilot_ != nullptr && trial.isNotEmpty() && throwawaySettingsFolder(commandLine) != juce::File{})
            startQuitTrial(trial, trialTable);

        // --micro-ouvert, in a verification only: this machine's
        // microphone open for the whole run, read and thrown away, so that a
        // run such as --verify-lecture says whether an open microphone
        // changes what the card plays.
        if (commandLine.contains("--micro-ouvert") && commandLine.contains("--verify") &&
            voiceInput_ != nullptr)
        {
            juce::String error;
            const auto chosen = juce::String{voiceInput_->microphone()};
            if (voiceInput_->microphoneDevice().open(chosen, error))
                juce::Logger::writeToLog(
                    juce::String::fromUTF8("voix: micro ouvert pour toute la vérification, « ") + chosen +
                    juce::String::fromUTF8(" »"));
            else
                juce::Logger::writeToLog("voix: --micro-ouvert : " + error);
        }

        // The project asked for did not open: this process was
        // handed over to, on a new project; it says why.
        if (const auto refused = argumentAfter(commandLine, "--projet-refuse"); refused.isNotEmpty())
            tellRefusal(juce::File{refused});

        startVerificationIfAsked(commandLine);

        // « Lire le morceau »: the song measured in the background, never in a verification
        // (each would render the project it builds).
        if (verification_ == nullptr && mixSession_ != nullptr)
            songMeasure_ = std::make_unique<SongMeasure>(SongMeasure::Wiring{
                bus_,
                *mixSession_,
                [this]
                {
                    return !state_.transport().playing &&
                           (livePlay_ == nullptr ||
                            livePlay_->recorder().stage() == TakeRecorder::Stage::idle) &&
                           (exporter_ == nullptr || !exporter_->running()) &&
                           !display::isLight(layoutSettings_.get());
                },
                // Proof speaks first: one remark, chosen by the model while
                // Proof is open, until the menu turns it off. Settled without a model: never
                // to be. Off is not settled: the remark waits, said as soon as it is turned
                // on, and spends none of the launch's remarks meanwhile.
                [this, bench = checksOrMakes(commandLine)]() -> std::optional<bool>
                {
                    auto* settings = layoutSettings_.get();
                    if (bench || copilot_ == nullptr || settings == nullptr || copilot_->hasRemarked())
                        return false;
                    if (!settings->getBoolValue(remarksKey, true))
                        return std::nullopt;
                    return copilot_->offerRemark();
                }});

        // The plugin named by a crash, bypassed in the project reopened
        // (--contourner, from the window below), and that window itself.
        if (bypassAtStart_.isNotEmpty())
            bypassPluginsFrom(bypassAtStart_);
        if (previousSession_.has_value() && verification_ == nullptr)
            juce::MessageManager::callAsync([this] { offerToReopen(); });

        // --mix-once: one mix by the model on this project, logged, refused,
        // and out. Never with a verification: those mix by the rules.
        if (commandLine.contains("--mix-once") && verification_ == nullptr && mixSession_ != nullptr &&
            copilot_ != nullptr)
            mixOnce_ = std::make_unique<MixOnce>(
                *mixSession_,
                *copilot_,
                [] {
                    juce::MessageManager::callAsync(
                        [] { juce::JUCEApplication::getInstance()->systemRequestedQuit(); });
                });

        // --mix-file <entry> --mix-sortie <lines>: the mix's bench, a list of
        // songs mixed one by one. By the rules it needs no copilot;
        // by the model it waits for one. Never with a verification.
        if (const auto entry = argumentAfter(commandLine, "--mix-file");
            entry.isNotEmpty() && verification_ == nullptr && mixSession_ != nullptr &&
            sampleLibrary_ != nullptr)
        {
            if (window_ != nullptr)
                window_->setMinimised(true);
            mixFile_ = std::make_unique<MixFile>(
                *mixSession_,
                copilot_.get(),
                bus_,
                state_,
                *sampleLibrary_,
                juce::File{entry},
                juce::File{argumentAfter(commandLine, "--mix-sortie")},
                [] {
                    juce::MessageManager::callAsync(
                        [] { juce::JUCEApplication::getInstance()->systemRequestedQuit(); });
                });
        }

        // --beat-file <entry> --beat-sortie <folder>: the songs of « Fais-moi un beat » for a blind
        // listening, rendered one by one.
        if (const auto entry = argumentAfter(commandLine, "--beat-file");
            entry.isNotEmpty() && verification_ == nullptr && baseSession_ != nullptr)
        {
            if (window_ != nullptr)
                window_->setMinimised(true);
            beatFile_ = std::make_unique<BeatFile>(
                *baseSession_,
                [this]
                {
                    return engine::RenderCopy::make(
                        engineHost_->edit(), state_, &engineHost_->catalogue(), contentStore_.get());
                },
                juce::File{entry},
                juce::File{argumentAfter(commandLine, "--beat-sortie")},
                [] {
                    juce::MessageManager::callAsync(
                        [] { juce::JUCEApplication::getInstance()->systemRequestedQuit(); });
                });
        }

        // --ask-once "<demande>": one request to the copilot, logged, undone, and out.
        if (const auto request = argumentAfter(commandLine, "--ask-once");
            request.isNotEmpty() && verification_ == nullptr && copilot_ != nullptr)
            askOnce_ = std::make_unique<AskOnce>(
                *copilot_,
                bus_,
                request.toStdString(),
                [] {
                    juce::MessageManager::callAsync(
                        [] { juce::JUCEApplication::getInstance()->systemRequestedQuit(); });
                });

        // --ask-file <entry> --ask-sortie <lines>: the copilot's bench, a list
        // of requests. Nothing to watch, so the window stays out of
        // the way of whoever works on the machine.
        if (const auto entry = argumentAfter(commandLine, "--ask-file");
            entry.isNotEmpty() && verification_ == nullptr && copilot_ != nullptr)
        {
            if (window_ != nullptr)
                window_->setMinimised(true);
            askOnce_ = std::make_unique<AskOnce>(
                *copilot_,
                bus_,
                state_,
                registry_,
                juce::File{entry},
                juce::File{argumentAfter(commandLine, "--ask-sortie")},
                [] {
                    juce::MessageManager::callAsync(
                        [] { juce::JUCEApplication::getInstance()->systemRequestedQuit(); });
                });
            askOnce_->beforeEach(
                [this]
                {
                    if (guide_ != nullptr)
                        guide_->stop({});
                });
            askOnce_->waitForSound(
                [this]
                {
                    return songMeasure_ != nullptr && songMeasure_->waiting() && mixSession_ != nullptr &&
                           !mixSession_->songSound().has_value();
                },
                [this]
                {
                    const auto sound = mixSession_ != nullptr ? mixSession_->songSound() : std::nullopt;
                    return domain::copilot::readSong(state_,
                                                     stemSession_ != nullptr ? stemSession_->unkeptTracks()
                                                                             : std::vector<domain::TrackId>{},
                                                     sound ? &*sound : nullptr)
                        .toValue();
                });
        }
    }

    // --verify, --verify-reopen, --verify-legacy <folder>: the checks a person
    // would run, run by the binary on its own window. See Verification.h.
    void startVerificationIfAsked(const juce::String& commandLine)
    {
        const auto tokens = juce::StringArray::fromTokens(commandLine, true);

        for (int index = 0; index < tokens.size() - 1; ++index)
        {
            auto run = Verification::Run::list;
            if (tokens[index] == "--verify-reopen")
                run = Verification::Run::reopen;
            else if (tokens[index] == "--verify-legacy")
                run = Verification::Run::legacy;
            else if (tokens[index] == "--verify-file")
                run = Verification::Run::file;
            else if (tokens[index] == "--verify-canvas")
                run = Verification::Run::canvas;
            else if (tokens[index] == "--verify-gestes")
                run = Verification::Run::gestures;
            else if (tokens[index] == "--verify-captures")
                run = Verification::Run::captures;
            else if (tokens[index] == "--verify-anglais")
                run = Verification::Run::english;
            else if (tokens[index] == "--verify-canvas-charge")
                run = Verification::Run::canvasLoad;
            else if (tokens[index] == "--verify-fluidite")
                run = Verification::Run::fluidity;
            else if (tokens[index] == "--verify-mix")
                run = Verification::Run::mix;
            else if (tokens[index] == "--verify-lecture")
                run = Verification::Run::playback;
            else if (tokens[index] == "--verify-jeu")
                run = Verification::Run::play;
            else if (tokens[index] == "--verify-audio")
                run = Verification::Run::audio;
            else if (tokens[index] == "--verify-flux")
                run = Verification::Run::flux;
            else if (tokens[index] == "--verify-kit")
                run = Verification::Run::kit;
            else if (tokens[index] == "--verify-navigateur")
                run = Verification::Run::browser;
            else if (tokens[index] == "--verify-montre-moi")
                run = Verification::Run::guide;
            else if (tokens[index] == "--verify-stems")
                run = Verification::Run::stems;
            else if (tokens[index] == "--verify-transcription")
                run = Verification::Run::transcription;
            else if (tokens[index] == "--verify-sons")
                run = Verification::Run::sons;
            else if (tokens[index] == "--verify-chant")
                run = Verification::Run::chant;
            else if (tokens[index] == "--verify-voix")
                run = Verification::Run::voice;
            else if (tokens[index] == "--verify-cle")
                run = Verification::Run::key;
            else if (tokens[index] == "--verify-droits")
                run = Verification::Run::rights;
            else if (tokens[index] == "--verify-plantage")
                run = Verification::Run::crash;
            else if (tokens[index] == "--verify-reprise")
                run = Verification::Run::recovery;
            else if (tokens[index] == "--verify-services")
                run = Verification::Run::services;
            else if (tokens[index] == "--fabriquer-demonstration")
                run = Verification::Run::demoBuild;
            else if (tokens[index] == "--verify-demo")
                run = Verification::Run::demo;
            else if (tokens[index] == "--verify-refus")
                run = Verification::Run::refusal;
            else if (tokens[index] == "--verify-proof")
                run = Verification::Run::proof;
            else if (tokens[index] == "--verify-ouverture")
                run = Verification::Run::opening;
            else if (tokens[index] == "--verify-qualite")
                run = Verification::Run::quality;
            else if (tokens[index] == "--verify-endurance")
                run = Verification::Run::endurance;
            else if (tokens[index] == "--verify-rapport")
                run = Verification::Run::report;
            else if (tokens[index] == "--verify-mcp")
                run = Verification::Run::mcp;
            else if (tokens[index] == "--verify-terminal")
                run = Verification::Run::terminal;
            else if (tokens[index] == "--verify-ia")
                run = Verification::Run::assistant;
            else if (tokens[index] == "--verify-copilote")
                run = Verification::Run::copilot;
            else if (tokens[index] != "--verify")
                continue;

            if (view_ == nullptr || titleBar_ == nullptr || window_ == nullptr ||
                window_->getContentComponent() == nullptr)
            {
                juce::Logger::writeToLog("verify: no workspace on screen");
                return;
            }

            verification_ = std::make_unique<Verification>(Verification::Wiring{
                bus_,
                state_,
                *view_,
                history_,
                *copilot_,
                selection_,
                *clock_,
                ui::Tokens::builtIn(),
                engineHost_->edit(),
                *sampleLibrary_,
                *levels_,
                *window_,
                *window_->getContentComponent(),
                *titleBar_,
                juce::File{tokens[index + 1].unquoted()},
                engineHost_->settingsFolder(),
                run,
                [this, run, folder = juce::File{tokens[index + 1].unquoted()}](bool passed)
                {
                    juce::Logger::writeToLog(juce::String("verify: ") + (passed ? "passed" : "FAILED"));

                    // The file run ends the way a person ends "Enregistrer
                    // sous": the copy is made and this process quits. It does
                    // not hand over to one opened on the copy, as a person's
                    // would: that one was no verification and never quit.
                    // A --verify-reopen run checks the copy.
                    if (run == Verification::Run::file && passed &&
                        saveAs(folder.getChildFile("Copie.dawproj")))
                    {
                        relaunchProject_.reset();
                        return;
                    }

                    juce::JUCEApplication::getInstance()->systemRequestedQuit();
                },
                [this](const juce::File& target) { return newProjectAt(target); },
                [this](const juce::File& target) { return openProjectAt(target); },
                [this](const juce::File& target) { return saveAs(target); },
                [this] { return lastRefusal_; },
                exporter_.get(),
                probe_.get(),
                &projectObserver_,
                mixSession_.get(),
                switch_.get(),
                &engineHost_->output(),
                stemSession_.get(),
                livePlay_.get(),
                &engineHost_->live(),
                &engineHost_->audio(),
                kitSession_.get(),
                busSession_.get(),
                voiceInput_.get(),
                contentStore_.get(),
                tokens.contains("--voix-micro-reel"),
                apiKey_.get(),
                [this] { return keySaid_; },
                [this]
                {
                    Verification::Wiring::SingerKey facts{
                        singerKeySaid_, runPodKey_.held(), runPodKey_.readVault(), singerPoint()};
                    facts.atStart = runPodKey_.heldAtStart();
                    facts.persons = runPodKey_.persons();
                    if (layoutSettings_ == nullptr)
                        return facts;
                    facts.on = layoutSettings_->getBoolValue("chant.on", false);
                    facts.folder = juce::File::isAbsolutePath(layoutSettings_->getValue("chant.dossier"));
                    facts.settings = layoutSettings_->getFile();
                    return facts;
                },
                [this]
                {
                    juce::String error;
                    static_cast<void>(runPodKey_.remove(error));
                    if (layoutSettings_ != nullptr)
                    {
                        layoutSettings_->removeValue("chant.point");
                        layoutSettings_->setValue("chant.on", false);
                    }
                },
                store_ != nullptr ? fileOf(store_->folder().root()) : juce::File{},
                directionSession_.get(),
                [this] { return previousSession_; },
                [this](bool bypass) { reopenAfterCrash(bypass); },
                [this] { return reopenAsked_; },
                [this]
                {
                    if (copilot_ != nullptr)
                        copilot_->killForTest();
                },
                juce::File{argumentAfter(commandLine, "--materiel")},
                [this] { return store_.get(); },
                [this] { heartbeat(); },
                [this] { return askBeforeQuit(); },
                [this] { return askAboutExport(); },
                juce::File{argumentAfter(commandLine, "--projet-refuse")},
                [this] { return readableCopy_; },
                rack_.get(),
                juce::File{argumentAfter(commandLine, "--plugin-essai")},
                &rollScale_,
                &rollWindows_,
                &sampleWindows_,
                &proofDesk_,
                &suite_,
                [this](const std::string& key)
                {
                    // Read again from the disk: what the machine kept, not what is in memory.
                    const auto* kept = layoutSettings_.get();
                    if (kept == nullptr)
                        return std::string{};
                    const juce::PropertiesFile fresh{kept->getFile(), juce::PropertiesFile::Options{}};
                    return fresh.getValue(juce::String{key}).toStdString();
                },
                &positionReadout_,
                baseSession_.get(),
                guide_.get(),
                sounds_.get(),
                [this] { return mcpDoor_ != nullptr ? mcpDoor_->file() : juce::File{}; },
                terminal_.get()});

            // A verification mixes by the rules: never a key, never an API.
            if (mixSession_ != nullptr)
                mixSession_->setUseModel(false);

            if (exporter_ != nullptr)
                exporter_->writeInto(juce::File{tokens[index + 1].unquoted()}.getChildFile("export"));
            verification_->start();
            return;
        }
    }

    void shutdown() override
    {
        stopTimer();
        mixOnce_.reset();
        mixFile_.reset();
        beatFile_.reset();
        askOnce_.reset();
        verification_.reset();
        exporter_.reset();
        guide_.reset(); // it reads the voice and the mix, let go of below

        // The copilot goes first: it holds a thread that answers through the
        // bus, and the bus is about to be taken apart. Claude's door before it: it asks the copilot's bridge.
        if (mcpDoor_ != nullptr)
            mcpDoor_->close();
        if (copilot_ != nullptr)
            copilot_->stop();

        closeProject();

        // A count still running after the last save is waited for: it is the
        // one the next launch reads.
        if (songHint_ != nullptr)
            bus_.removeObserver(songHintToken_);
        if (learning_ != nullptr)
        {
            bus_.removeObserver(learningToken_);
            learning_->settle();
            ui::setStyleLearning(nullptr);
            learning_.reset();
        }

        // What a person must not lose is on disk, but for the places of the
        // pages, written once the window is gone. From here on the process
        // ends within the deadline, whatever hangs (see QuitWatchdog.h). The sentinel's summary first:
        // a close the watchdog ends never reached it after the teardown.
        {
            const auto stops = StallWatch::counts();
            juce::Logger::writeToLog(
                juce::String::fromUTF8("le fil des messages, la séance : ") + juce::String(stops.over50) +
                juce::String::fromUTF8(" arrêts de plus de 50 ms, dont ") + juce::String(stops.over250) +
                juce::String::fromUTF8(" de plus de 250 ms, le pire ") + juce::String(stops.worstMs, 0) +
                " ms\n" + juce::String::fromUTF8(StallWatch::ranked().c_str()));
        }
        if (logger_ != nullptr)
            QuitWatchdog::arm(logger_->getLogFile(), quitDeadlineMs);

        // The plugin windows go before the Edit that owns the plugins they
        // draw: an editor outliving its plugin by one line is a crash.
        QuitWatchdog::step("plugin windows");
        rollWindows_.close(); // its canvas reads the hosts let go of below
        sampleWindows_.close();
        if (rack_ != nullptr)
            rack_
                ->closeAll(); // owned by the main window in Win32: closed before it, the rack let go of after
        probe_.reset();
        // The window before what its panels listen to: a panel let go of after the voice, the
        // play or the rack took itself off a broadcaster already freed, a heap corruption.
        QuitWatchdog::step("main window");
        window_.reset();
        if (livePlay_ != nullptr && livePlay_->rawKeyboard() != nullptr)
            livePlay_->rawKeyboard()->setListener(nullptr);
        voiceInput_.reset(); // its microphone, its process; the song given back its level
        livePlay_.reset();
        transportSync_.reset();
        rack_.reset();

        // After the window: closing it is the last thing that can move a page.
        QuitWatchdog::step("settings");
        if (layoutSettings_ != nullptr)
            static_cast<void>(layoutSettings_->saveIfNeeded());
        QuitWatchdog::step("sample library");
        baseSession_.reset(); // it reads through the direction and chooses through the kit
        sounds_.reset();      // the model of a card left open ends with Proof
        terminal_.reset();    // after the window, whose page listens to it; its shell ends with it
        kitSession_.reset();  // its index thread is stopped; it plays through the library's preview
        sampleLibrary_.reset();
        layoutSettings_.reset();

        // Last, once the project is closed and the settings are written: the
        // next process opens the other project and reads the same settings.
        if (relaunchProject_.has_value())
            relaunch(*relaunchProject_);

        QuitWatchdog::step("look and feel");
        juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
        lookAndFeel_.reset();
        switch_.reset();
        QuitWatchdog::step("background measure, mix");
        songMeasure_.reset(); // it holds the mix
        mixSession_.reset();  // it asks the copilot, and plays through the device
        QuitWatchdog::step("buses, stems, direction");
        busSession_.reset();  // its renders run on a thread of their own; it plays through the device
        stemSession_.reset(); // a separation in flight: its process is ended, not waited for
        directionSession_.reset();
        QuitWatchdog::step("mcp door");
        mcpDoor_.reset();
        QuitWatchdog::step("copilot");
        copilot_.reset();
        QuitWatchdog::step("sound card, flux, clock");
        pluginProbe_.reset(); // it asked the copilot's questions; it holds the Edit
        soundCard_.reset();   // after the window: the « Audio » window reads it
        flux_.reset();        // after the window too: the flux window reads the taps
        clock_.reset();
        bridge_.reset();
        listening_.reset(); // it holds the projector
        QuitWatchdog::step("projector");
        projector_.reset();
        contentStore_.reset();

        // --quit-stall: a teardown that never comes back, where a real one
        // would hang, so that the deadline can be seen to hold.
        if (getCommandLineParameters().contains("--quit-stall"))
        {
            QuitWatchdog::step("--quit-stall");
            juce::Thread::sleep(60000);
        }

        QuitWatchdog::step("engine");
        engineHost_.reset();

        QuitWatchdog::done();
        stallWatch_.reset();
        juce::Logger::setCurrentLogger(nullptr);
    }

    // Once the copilot is ready: a track, a table that acts on it, and the
    // request asked, typed or said; the script closes the window when the
    // log says the request waits.
    void startQuitTrial(const juce::String& kind, const juce::File& table)
    {
        if (kind == "confirmation")
        {
            startConfirmQuitTrial();
            return;
        }
        if (kind == "stems")
        {
            startStemsQuitTrial(table.getSiblingFile("essai.wav"));
            return;
        }
        if (copilot_ == nullptr || copilot_->status() != ui::CopilotHost::Status::ready)
        {
            juce::Timer::callAfterDelay(200, [this, kind, table] { startQuitTrial(kind, table); });
            return;
        }
        const auto trackId = domain::TrackId::generate();
        static_cast<void>(bus_.execute(std::make_unique<domain::AddTrack>(trackId, "Essai", 0.0)));
        const auto command = R"({"name": "track.set_volume", "arguments": {"trackId": ")" +
                             trackId.toString() + R"(", "volumeDb": -3.0}})";
        static_cast<void>(table.replaceWithText("{\"essai\": [" + juce::String{command} + "]}"));
        juce::Logger::writeToLog("essai-fermeture: " + kind);
        copilot_->holdQueueForTest();
        copilot_->ask("essai");
    }

    // --essai-fermeture confirmation (through the door): an AI asks to
    // remove a track, Proof's box asks the person, and the script closes the window under the question.
    void startConfirmQuitTrial()
    {
        const auto file = mcpDoor_ != nullptr ? mcpDoor_->file() : juce::File{};
        const auto told = domain::json::read(file.loadFileAsString().toStdString());
        const auto port = told ? told.value().intAt("port") : domain::Result<std::int64_t>{0};
        const auto token = told ? told.value().stringAt("token") : domain::Result<std::string>{""};
        quitTrialClient_ = std::make_unique<juce::StreamingSocket>();
        if (!port || !token || !quitTrialClient_->connect("127.0.0.1", static_cast<int>(port.value()), 2000))
        {
            juce::Timer::callAfterDelay(200, [this] { startConfirmQuitTrial(); });
            return;
        }
        const auto trackId = domain::TrackId::generate();
        static_cast<void>(bus_.execute(std::make_unique<domain::AddTrack>(trackId, "Essai", 0.0)));
        juce::Logger::writeToLog("essai-fermeture: confirmation");
        const auto lines =
            R"({"jsonrpc":"2.0","method":"mcp.hello","params":{"token":")" + token.value() + "\"}}\n" +
            R"({"jsonrpc":"2.0","id":1,"method":"commands.execute","params":{"label":"essai",)" +
            R"("confirm":"retire une piste","commands":[{"type":"track.remove","payload":)" +
            R"({"trackId":")" + trackId.toString() + "\"}}]}}\n";
        static_cast<void>(quitTrialClient_->write(lines.data(), static_cast<int>(lines.size())));
    }

    // --essai-fermeture stems: a clip of 3 s separated by the
    // fake model, its import held; the script closes the window when the log
    // says the import started.
    void startStemsQuitTrial(const juce::File& wav)
    {
        if (stemSession_ == nullptr || sampleLibrary_ == nullptr)
        {
            juce::Timer::callAfterDelay(200, [this, wav] { startStemsQuitTrial(wav); });
            return;
        }
        {
            juce::AudioBuffer<float> tone{1, 48000 * 3};
            for (int index = 0; index < tone.getNumSamples(); ++index)
                tone.setSample(0, index, 0.3f * std::sin(static_cast<float>(index) * 0.05f));
            static_cast<void>(wav.deleteFile());
            std::unique_ptr<juce::OutputStream> stream = wav.createOutputStream();
            juce::WavAudioFormat format;
            auto writer = format.createWriterFor(
                stream,
                juce::AudioFormatWriterOptions{}.withSampleRate(48000.0).withNumChannels(1).withBitsPerSample(
                    16));
            if (writer == nullptr)
                return;
            static_cast<void>(writer->writeFromAudioSampleBuffer(tone, 0, tone.getNumSamples()));
        }
        const auto sample = sampleLibrary_->import(wav);
        if (!sample)
            return;
        const auto track = domain::TrackId::generate();
        const auto clip = domain::AudioClipId::generate();
        std::vector<std::unique_ptr<domain::Command>> commands;
        commands.push_back(std::make_unique<domain::AddTrack>(track, "Essai", 0.0));
        commands.push_back(std::make_unique<domain::PlaceAudio>(clip, track, sample.value(), 0.0));
        domain::GroupOptions group{};
        group.label = "essai";
        static_cast<void>(bus_.executeGroup(std::move(commands), group));
        stemSession_->holdImportForTest(10000);
        stemSession_->separate(clip, ui::StemHost::Quality::fast);
        juce::Logger::writeToLog("essai-fermeture: stems");
    }

    void systemRequestedQuit() override
    {
        if (!leaveExport_ && askAboutExport())
            return;

        // Quitting is the one moment where a pending write can still be
        // reported to someone who can act on it.
        if (store_ != nullptr)
        {
            if (const auto saved = store_->save(); !saved)
            {
                juce::Logger::writeToLog("project not saved: " + juce::String(saved.error().message));
                if (!leavePending_ && askBeforeQuit())
                    return;
            }
            else
            {
                learnFromSave();
            }
        }

        quit();
    }

    // A window of the application, never Windows' own box: Windows' runs a
    // loop of its own and holds whatever called it until it is answered.
    // Buttons answer 1, 2, 3...; Escape answers 0.
    static void showAlert(const juce::String& title,
                          const juce::String& message,
                          const juce::StringArray& buttons,
                          std::function<void(int)> answered)
    {
        // The first button is what the box offers: Entrée presses it.
        auto* alert = new juce::AlertWindow(title, message, juce::MessageBoxIconType::NoIcon);
        for (int index = 0; index < buttons.size(); ++index)
            alert->addButton(buttons[index],
                             index + 1,
                             index == 0 ? juce::KeyPress{juce::KeyPress::returnKey} : juce::KeyPress{});
        ui::dialogs::show(alert,
                          nullptr,
                          [answered = std::move(answered)](int chosen)
                          {
                              if (answered)
                                  answered(chosen);
                          });
    }

    // A close during an export: the person chooses to wait for it or to leave it, which
    // writes nothing and keeps the old files (the export writes beside its targets). False when none runs.
    bool askAboutExport()
    {
        if (exporter_ == nullptr || !exporter_->running())
            return false;

        const auto now = exporter_->progress();
        const auto strips = std::max(0, now.done - 1);
        const auto where =
            now.total > 1 ? tr(" ({1}{1<2| piste| pistes} sur {2})", strips, now.total - 1) : juce::String{};
        showAlert(
            tr("Un export tourne{1}", where),
            tr("Quitter sans lui n'écrit rien : les anciens fichiers restent."),
            juce::StringArray{juce::String{tr("Attendre la fin")}, juce::String{tr("Quitter sans l'export")}},
            [this](int chosen)
            {
                // Dismissed: nothing quits, and a later quit must not relaunch what was asked then.
                if (chosen == 0)
                    relaunchProject_.reset();
                if (chosen == 1)
                    quitAfterExport_ = true;
                else if (chosen == 2)
                {
                    leaveExport_ = true;
                    if (exporter_ != nullptr)
                        exporter_->cancel();
                    systemRequestedQuit();
                }
            });
        return true;
    }

    // Actions the disk has not taken yet: the
    // person chooses, nothing quits behind their back. False when nothing
    // waits.
    bool askBeforeQuit()
    {
        if (store_ == nullptr || store_->pendingRows() == 0)
            return false;

        const auto count = static_cast<int>(store_->pendingRows());
        showAlert(
            counted(count, tr("action non enregistrée"), tr("actions non enregistrées")),
            tr("Le disque refuse encore d'écrire ce projet. {1}",
               counted(count,
                       tr("action n'est que dans la mémoire de Proof Studio : quitter maintenant la perd."),
                       tr("actions ne sont que dans la mémoire de Proof Studio : quitter maintenant les "
                          "perd."))),
            juce::StringArray{juce::String{tr("Réessayer")},
                              juce::String{tr("Enregistrer ailleurs…")},
                              juce::String{tr("Quitter sans enregistrer")}},
            [this](int chosen)
            {
                // Dismissed, or saved elsewhere (which opens that copy, or nothing if its chooser is
                // closed): nothing quits now, and a later quit must not relaunch what was asked then.
                if (chosen != 1 && chosen != 3)
                    relaunchProject_.reset();
                if (chosen == 1)
                    systemRequestedQuit();
                else if (chosen == 2)
                    chooseSaveAs();
                else if (chosen == 3)
                {
                    leavePending_ = true;
                    quit();
                }
            });
        return true;
    }

private:
    // The heartbeat ticks every second; the project is saved every 30 s, and
    // every 5 s while actions wait for the disk.
    static constexpr int heartbeatMs = 1000;
    static constexpr int autosaveTicks = 30;
    static constexpr int retryTicks = 5;

    // From the moment the project is saved to the end of the process. A
    // teardown takes ~250 ms on this machine; closing must end the process
    // within 3 s of the click, and the save before it is part of those 3 s.
    static constexpr int quitDeadlineMs = 2000;

    // --gallery shows every token and every control instead of the workspace.
    // The three hygiene rules cannot see ugliness; this is the surface that is
    // looked at when a token changes.
    // The workspace under the title bar. The gallery keeps the system's title
    // bar: it has no workspace to switch and no project to save.
    [[nodiscard]] std::unique_ptr<juce::Component> makeShell(const juce::String& commandLine)
    {
        auto content = makeContent(commandLine);
        if (switch_ == nullptr)
            return content;

        // A .mid dropped on the canvas is read here: the screen does not know the engine.
        ui::CanvasPanel::setMidiReader([](const juce::File& file) { return engine::readMidiFile(file); });

        exporter_ = std::make_unique<SongExporter>(SongExporter::Wiring{
            [this](bool hostsStarted)
            {
                return engine::RenderCopy::make(engineHost_->edit(),
                                                state_,
                                                &engineHost_->catalogue(),
                                                contentStore_.get(),
                                                true,
                                                hostsStarted);
            },
            [this](std::function<void()> ready)
            { return std::make_unique<engine::CopyHosts>(engineHost_->edit(), std::move(ready)); },
            [this] { return projectName(); },
            [] { return projectsFolder(); },
            [this](const juce::String& status, bool lasting)
            {
                if (titleBar_ != nullptr)
                    titleBar_->setStatus(status, lasting);
            },
            [this](const juce::String& title, const juce::String& message) { tell(title, message); },
            [this] { return SongExporter::stripsOf(state_); },
            [this]() -> std::optional<engine::BeatSpan>
            {
                // PAT plays the pattern from its start; SONG, its loop if on.
                const auto& transport = state_.transport();
                if (transport.mode == domain::PlayMode::pattern)
                {
                    const auto* pattern = state_.findPattern(transport.auditionedPattern);
                    if (pattern == nullptr || pattern->lengthBeats <= 0.0)
                        return std::nullopt;
                    return engine::BeatSpan{0.0, pattern->lengthBeats};
                }
                if (!transport.looping || transport.loopEndBeats <= transport.loopStartBeats)
                    return std::nullopt;
                return engine::BeatSpan{transport.loopStartBeats, transport.loopEndBeats};
            },
            [this]
            {
                const auto startingIn = [this](const domain::Track& strip) -> juce::String
                {
                    for (const auto& plugin : strip.plugins)
                        if (engine::isolation::startingAlone(juce::String(plugin.id.toString())) ||
                            (rack_ != nullptr && rack_->stopped(plugin.id) == tr(ui::loadingWord).view()))
                            return juce::String::fromUTF8(plugin.ref.name.c_str());
                    return {};
                };
                for (const auto* strips : {&state_.tracks(), &state_.buses()})
                    for (const auto& strip : *strips)
                        if (const auto name = startingIn(strip); name.isNotEmpty())
                            return name;
                return startingIn(state_.master());
            },
            [this](bool loop)
            {
                // « La boucle » in PAT is the pattern; otherwise the whole canvas.
                const auto& transport = state_.transport();
                if (loop && transport.mode == domain::PlayMode::pattern)
                    return domain::midi::ofPattern(state_, transport.auditionedPattern);
                return domain::midi::ofSong(state_);
            }});
        ui::CanvasPanel::setMidiExporter(
            [this](domain::PatternId pattern)
            {
                const auto* found = state_.findPattern(pattern);
                const auto name = found != nullptr && !found->name.empty()
                                      ? juce::String::fromUTF8(found->name.c_str())
                                      : tr("Pattern");
                exporter_->exportMidi(domain::midi::ofPattern(state_, pattern), name);
            });

        ui::TitleBarView::Actions actions;
        actions.newProject = [this] { chooseNewProject(); };
        actions.openProject = [this] { chooseProjectToOpen(); };
        actions.save = [this] { saveNow(); };
        actions.saveAs = [this] { chooseSaveAs(); };
        actions.tidyProject = [this] { tidyProject(); };
        actions.exportSong = [this]
        {
            // An export is the project, never a proposal being listened to.
            if (listening_ != nullptr)
                listening_->stop();
            exporter_->start();
        };
        actions.learning = [this] { return learning_ != nullptr && learning_->enabled(); };
        actions.toggleLearning = [this]
        {
            if (learning_ != nullptr)
                learning_->setEnabled(!learning_->enabled());
        };
        actions.projectLearning = [this] { return learning_ != nullptr && !learning_->projectExcluded(); };
        actions.toggleProjectLearning = [this]
        {
            if (learning_ != nullptr)
                learning_->setProjectExcluded(!learning_->projectExcluded());
        };
        actions.forgetLearning = [this] { confirmForgetLearning(); };
        actions.lightDisplay = [this] { return display::isLight(layoutSettings_.get()); };
        actions.setLightDisplay = [this](bool light) { setLightDisplay(light); };
        actions.reducedMotion = [] { return ui::FrameTicker::reduced(); };
        actions.setReducedMotion = [this](bool reduced)
        {
            display::setReduced(layoutSettings_.get(), reduced);
            if (layoutSettings_ != nullptr)
                static_cast<void>(layoutSettings_->saveIfNeeded());
            ui::FrameTicker::setReduced(reduced);
        };
        actions.glass = [] { return ui::FrozenGlass::active(); };
        actions.setGlass = [this](bool on) { setGlass(on, false); };
        actions.darkTheme = [this]
        { return themeForced_ ? ui::Tokens::theme() == "sombre" : display::isDark(layoutSettings_.get()); };
        actions.setDarkTheme = [this](bool dark) { setDarkTheme(dark); };
        actions.setEnglish = [this](bool english) { setEnglish(english); };
        actions.showWindows = [this](juce::Component& target)
        {
            if (view_ != nullptr)
                view_->showWindowsMenu(target);
        };
        actions.hasWindows = [this] { return view_ != nullptr && view_->hasWindowsMenu(); };
        actions.tabRow = [this] { return view_ != nullptr && view_->tabRowShown(); };
        actions.setTabRow = [this](bool shown)
        {
            if (view_ == nullptr)
                return;
            view_->setTabRowShown(shown);
            // Kept at once, as the theme is: a crash after the choice loses nothing.
            if (layoutSettings_ != nullptr)
                static_cast<void>(layoutSettings_->saveIfNeeded());
        };
        actions.mixerStrips = [this] { return mixerStrips_.offered(); };
        actions.setMixerStrips = [this](bool offered) { mixerStrips_.setOffered(offered); };
        actions.soundGeneration = [this] { return sounds_ != nullptr && sounds_->enabled(); };
        actions.setSoundGeneration = [this](bool on)
        {
            if (sounds_ == nullptr)
                return;
            if (!on || sounds_->remoteOffered() || (!installed_ && !sounds_->needsFolder()))
            {
                sounds_->setEnabled(on);
                return;
            }
            // The installed application has no model: the rented GPU only, whose line
            // the key's box takes, and turns the sounds on.
            if (installed_)
            {
                askForSingerKey();
                return;
            }
            // The first time: where the model's folder is (sons.json); turned on only once it is chosen.
            chooser_ = std::make_unique<juce::FileChooser>(
                tr("Le dossier du modèle des sons (celui de sons.json)"),
                juce::File::getSpecialLocation(juce::File::userHomeDirectory));
            chooser_->launchAsync(juce::FileBrowserComponent::openMode |
                                      juce::FileBrowserComponent::canSelectDirectories,
                                  [this](const juce::FileChooser& chooser)
                                  {
                                      const auto folder = chooser.getResult();
                                      if (sounds_ == nullptr || !folder.isDirectory())
                                          return;
                                      sounds_->setFolder(folder);
                                      sounds_->setEnabled(true);
                                  });
        };
        actions.remoteSoundsOffered = [this] { return sounds_ != nullptr && sounds_->remoteOffered(); };
        actions.remoteSounds = [this] { return sounds_ != nullptr && sounds_->remoteChosen() == true; };
        actions.setRemoteSounds = [this](bool on)
        {
            if (sounds_ != nullptr)
                sounds_->chooseRemote(on);
        };
        actions.remarks = [this]
        { return layoutSettings_ == nullptr || layoutSettings_->getBoolValue(remarksKey, true); };
        actions.setRemarks = [this](bool on)
        {
            if (layoutSettings_ == nullptr)
                return;
            layoutSettings_->setValue(remarksKey, on);
            static_cast<void>(layoutSettings_->saveIfNeeded());
        };
        actions.research = [this]
        { return layoutSettings_ != nullptr && layoutSettings_->getBoolValue(researchKey, false); };
        actions.setResearch = [this](bool on)
        {
            if (on)
                askResearch({});
            else if (layoutSettings_ != nullptr)
            {
                layoutSettings_->setValue(researchKey, false);
                static_cast<void>(layoutSettings_->saveIfNeeded());
            }
        };
        actions.singing = [this]
        { return layoutSettings_ != nullptr && layoutSettings_->getBoolValue("chant.on", false); };
        actions.setSinging = [this](bool on)
        {
            if (layoutSettings_ == nullptr)
                return;
            const auto set = [this](bool value)
            {
                layoutSettings_->setValue("chant.on", value);
                static_cast<void>(layoutSettings_->saveIfNeeded());
            };
            // A folder, or a key and its endpoint: it
            // sings.
            if (!on || juce::File::isAbsolutePath(layoutSettings_->getValue("chant.dossier")) ||
                (runPodKey_.held().isNotEmpty() && singerPoint().isNotEmpty()))
            {
                set(on);
                return;
            }
            // Neither: the key's box, which turns the singing on once a line is kept. The folder's chooser
            // is gone: a model here is named by the setting chant.dossier.
            askForSingerKey();
        };
        actions.singerKey = [this] { askForSingerKey(); };
        actions.apiKey = [this] { askForApiKey(); };
        actions.connectClaude = [this] { showConnectClaude(); };
        actions.report = [this] { askForReport(); };
        actions.gestures = [this]
        {
            if (view_ != nullptr)
                static_cast<void>(view_->toggleGestures(false));
        };
        actions.about = [this]
        {
            // A page in the workspaces made of pages; the others, laid out
            // in fixed splits, say the same in a box.
            if (view_ == nullptr || !view_->showPage("about", true))
                ui::dialogs::tell(tr("À propos de Proof Studio"),
                                  About::banner() + "\n\n" +
                                      juce::String::fromUTF8(about_.mentions().c_str()));
        };
        actions.minimise = [this]
        {
            if (window_ != nullptr)
                window_->setMinimised(true);
        };
        actions.toggleMaximise = [this]
        {
            if (window_ != nullptr)
                window_->setFullScreen(!window_->isFullScreen());
        };
        actions.close = [] { juce::JUCEApplication::getInstance()->systemRequestedQuit(); };

        auto titleBar = std::make_unique<ui::TitleBarView>(
            ui::Tokens::builtIn(), *lookAndFeel_, *switch_, std::move(actions));
        titleBar_ = titleBar.get();
        titleBar_->setProjectName(projectName());
        // What the keys play takes the name's place when the transport has no room for it.
        if (livePlay_ != nullptr)
            // A safe pointer: the transport still speaks while the window comes down, the bar gone first.
            livePlay_->onSaidElsewhere =
                [bar = juce::Component::SafePointer<ui::TitleBarView>{titleBar_}](const std::string& line)
            {
                if (bar != nullptr)
                    bar->setLiveLine(juce::String::fromUTF8(line.c_str()));
            };

        // The switch now has two things to tell: the view rebuilds, the bar
        // lights the workspace shown.
        auto show = switch_->onShow;
        switch_->onShow = [this, show](const ui::WorkspaceManifest& asked)
        {
            if (show)
                show(asked);
            if (titleBar_ != nullptr)
                titleBar_->refresh();
        };

        auto shell =
            std::make_unique<AppShellView>(ui::Tokens::builtIn(), std::move(titleBar), std::move(content));
        waitCard_ = std::make_unique<WaitCardView>(ui::Tokens::builtIn(), lookAndFeel_->typography());
        shell->setWaitCard(*waitCard_);
        exporter_->showOn(*waitCard_);
        if (view_ != nullptr && mixSession_ != nullptr && voiceInput_ != nullptr)
        {
            guide_ = std::make_unique<GuideView>(
                GuideView::Wiring{ui::Tokens::builtIn(),
                                  lookAndFeel_->typography(),
                                  bus_,
                                  state_,
                                  *view_,
                                  *titleBar_,
                                  *mixSession_,
                                  *voiceInput_,
                                  [this](std::string said)
                                  {
                                      if (copilot_ != nullptr)
                                          copilot_->tell(std::move(said));
                                  },
                                  [this](std::string lead, std::vector<std::string> steps)
                                  {
                                      if (copilot_ != nullptr)
                                          copilot_->tellSteps(std::move(lead), std::move(steps));
                                  },
                                  [this](std::size_t step)
                                  {
                                      if (copilot_ != nullptr)
                                          copilot_->reach(step);
                                  },
                                  [this](ui::guide::Offer offer) { offerNext(offer); },
                                  suite_});
            shell->setOverlay(*guide_);
            nextCard_ = std::make_unique<NextCardView>(ui::Tokens::builtIn(), lookAndFeel_->typography());
            shell->setNextCard(*nextCard_);
        }
        return shell;
    }

    // --- after a chapter of « Montre-moi »: a card that stays, its words in FirstMelody.cpp

    void offerNext(ui::guide::Offer offer)
    {
        refusedOffer_ = ui::guide::Offer::none;
        if (nextCard_ == nullptr)
            return;
        if (offer == ui::guide::Offer::none)
            nextCard_->close();
        else
            nextCard_->offer(ui::firstMelody::card(offer),
                             [this, offer](std::size_t choice) { takeNext(offer, choice); });
    }

    void takeNext(ui::guide::Offer offer, std::size_t choice)
    {
        if (offer == ui::guide::Offer::melody && choice == 0)
        {
            layMelody();
        }
        else if (offer == ui::guide::Offer::melody)
        {
            refusedOffer_ = offer;
            if (copilot_ != nullptr)
                copilot_->tell(tr("La mélodie attend : « Reprendre le guide » te la repropose."));
        }
        else if (choice == 0)
        {
            if (view_ != nullptr)
                static_cast<void>(view_->showPage("mixer", true));
            if (mixSession_ != nullptr)
                mixSession_->start();
        }
        else if (choice == 1 && titleBar_ != nullptr)
        {
            titleBar_->runMenuItem(ui::TitleBarView::exportItem);
        }
    }

    // « reprends » after « Plus tard ».
    [[nodiscard]] bool offerAgain()
    {
        if (refusedOffer_ == ui::guide::Offer::none)
            return false;
        offerNext(refusedOffer_);
        return true;
    }

    // A phrase said aloud: laid in the field of the person's AI, who presses Entrée. A sure
    // one that Proof answers by itself is answered: « reprends », and, with no AI on the machine, « fais-moi
    // une batterie », « fais-moi un beat » and « montre-moi ».
    void heard(const std::string& phrase, bool sure)
    {
        using State = ui::TerminalHost::Assistant;
        const auto state = terminal_ != nullptr ? terminal_->assistant() : State::none;
        const auto alone = state == State::missing || state == State::noServices || state == State::none;
        const auto answers =
            (ui::guide::asksToResume(phrase) && copilot_ != nullptr && copilot_->guideWaits()) ||
            (alone && (domain::beat::asksForDrums(phrase) || domain::beat::asksForBeat(phrase) ||
                       ui::guide::asksToBeShown(phrase)));
        if (sure && copilot_ != nullptr && answers)
            copilot_->ask(phrase);
        else
            proofDesk_.lay(phrase);
    }

    void layMelody()
    {
        auto table = ui::firstMelody::lay(
            state_, stemSession_ != nullptr ? stemSession_->unkeptTracks() : std::vector<domain::TrackId>{});
        domain::GroupOptions group{};
        group.label = tr("ajouter ma mélodie");
        group.origin.actor = domain::Actor::generator; // Proof lays the line, the person writes the notes
        if (const auto laid = bus_.executeGroup(std::move(table.commands), group); !laid.ok())
        {
            juce::Logger::writeToLog(juce::String::fromUTF8("mélodie : pas préparée, ") +
                                     juce::String::fromUTF8(laid.error().message.c_str()));
            if (copilot_ != nullptr)
                copilot_->tell(tr("La ligne « Mélodie » n'a pas pu être posée : rien n'a changé."));
            return;
        }
        if (guide_ != nullptr)
            guide_->start(ui::firstMelody::steps(table));
    }

    [[nodiscard]] juce::String projectName() const
    {
        if (store_ == nullptr)
            return {};
        return juce::String::fromUTF8(store_->folder().name().c_str())
            .upToLastOccurrenceOf(".dawproj", false, true);
    }

    [[nodiscard]] static juce::File projectsFolder()
    {
        return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("DAW IA");
    }

    [[nodiscard]] static juce::File withProjectExtension(const juce::File& file)
    {
        return file.hasFileExtension("dawproj") ? file : file.withFileExtension("dawproj");
    }

    // A refusal is said in a message box. Not during a scripted verification:
    // Windows runs that box in a loop of its own, the verification's steps
    // would go on under it, and nobody would be there to close it. The
    // verification reads the message instead.
    void tell(const juce::String& title, const juce::String& message)
    {
        lastRefusal_ = title + domain::colon() + message;
        juce::Logger::writeToLog("refused: " + lastRefusal_);

        if (verification_ == nullptr)
            ui::dialogs::tell(title, message);
    }

    // "Enregistrer": the commands are on disk already, one transaction each;
    // this moves them out of the write-ahead log now rather than at the next
    // autosave, so the folder can be copied the second after.
    void saveNow()
    {
        if (store_ == nullptr)
            return;

        const auto waiting = store_->pendingRows();
        const auto saved = store_->save();
        if (!saved)
        {
            reportProjectUnsaved(juce::String(saved.error().message));
            return;
        }

        reportProjectHealthy(waiting);
        learnFromSave();
        if (titleBar_ != nullptr)
            titleBar_->setStatus(tr("enregistré"), false);
    }

    // Every save, the autosave included, teaches the generator what the
    // project holds now. The count runs off the message thread.
    void learnFromSave()
    {
        if (learning_ != nullptr)
            learning_->saved(state_);
    }

    // --demonstration: the project the installer ships, beside the
    // executable (demo/demo.dawproj), copied once into Documents\DAW IA as
    // « Démonstration », and its sounds beside it, so the installed folder is
    // never written and an uninstall never takes what was done in it. A copy
    // already there is opened as it is. Empty when nothing is shipped.
    [[nodiscard]] juce::File demonstrationProject()
    {
        const auto shipped =
            juce::File::getSpecialLocation(juce::File::currentExecutableFile).getSiblingFile("demo");
        const auto documents =
            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile(storageName);
        // Named in the language of the screen; the copy made in the other one is opened as it is, never
        // doubled.
        const auto projectNamed = [&documents](const char* name)
        {
            return documents.getChildFile("Proof Studio " + juce::String::fromUTF8("— ") +
                                          juce::String::fromUTF8(name) + ".dawproj");
        };
        const auto frenchThere = projectNamed("Démonstration").exists();
        const auto inEnglish =
            language() == Language::english ? !frenchThere : !frenchThere && projectNamed("Demo").exists();
        const auto project = projectNamed(inEnglish ? "Demo" : "Démonstration");
        const auto sounds = documents.getChildFile(
            juce::String::fromUTF8(inEnglish ? "Demo (sounds)" : "Démonstration (sons)"));
        if (!project.exists() && shipped.getChildFile("demo.dawproj").isDirectory())
        {
            static_cast<void>(documents.createDirectory());
            const auto copied = shipped.getChildFile("demo.dawproj").copyDirectoryTo(project);
            juce::Logger::writeToLog(juce::String::fromUTF8("démonstration : ") +
                                     (copied ? juce::String::fromUTF8("copiée dans ")
                                             : juce::String::fromUTF8("pas copiée dans ")) +
                                     project.getFullPathName());
        }
        if (!sounds.exists() && shipped.getChildFile("sons").isDirectory())
            static_cast<void>(shipped.getChildFile("sons").copyDirectoryTo(sounds));
        return project.isDirectory() ? project : juce::File{};
    }

    // The token after `name` on the command line, unquoted; empty without.
    [[nodiscard]] static juce::String argumentAfter(const juce::String& commandLine, const juce::String& name)
    {
        const auto tokens = juce::StringArray::fromTokens(commandLine, true);
        const auto at = tokens.indexOf(name);
        return at >= 0 && at + 1 < tokens.size() ? tokens[at + 1].unquoted() : juce::String{};
    }

    // Where crash reports go: this machine's local data, never
    // roaming; a check's beside its throwaway settings.
    [[nodiscard]] juce::File crashReportsFolder(const juce::String& commandLine)
    {
        if (const auto throwaway = throwawaySettingsFolder(commandLine); throwaway != juce::File{})
            return throwaway.getChildFile("plantages");
        const auto local = juce::SystemStats::getEnvironmentVariable("LOCALAPPDATA", {});
        const auto base = local.isNotEmpty()
                              ? juce::File{local}
                              : juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
        return base.getChildFile(storageName).getChildFile("plantages");
    }

    // The last session did not close: said, and its project offered.
    void offerToReopen()
    {
        if (!previousSession_.has_value())
            return;
        const auto& previous = *previousSession_;
        const auto name = previous.project.getFileNameWithoutExtension();
        juce::String said;
        if (previous.crashed)
        {
            said << tr("Proof Studio s'est fermé brutalement le {1}", previous.at);
            if (previous.module.isNotEmpty())
                said << tr(" (dans {1})", juce::File{previous.module}.getFileName());
            said << ".";
        }
        else
        {
            said << tr("Proof Studio ne s'est pas fermé normalement la dernière fois (projet ouvert le {1}).",
                       previous.since);
        }
        said << juce::String{tr("\n\nTout ce qui avait été fait est dans le journal du projet.")};
        if (previous.report.existsAsFile())
            said << tr("\nLe rapport, resté sur cette machine : {1}", previous.report.getFullPathName());

        auto* window = new juce::AlertWindow(tr("Reprendre"), said, juce::MessageBoxIconType::NoIcon);
        window->addButton(tr("Rouvrir « {1} »", name), 1, juce::KeyPress{juce::KeyPress::returnKey});
        if (previous.plugin)
            window->addButton(tr("Rouvrir, ce plugin contourné"), 2);
        window->addButton(tr("Non"), 0, juce::KeyPress{juce::KeyPress::escapeKey});
        ui::dialogs::show(window,
                          nullptr,
                          [this](int result)
                          {
                              if (result != 0)
                                  reopenAfterCrash(result == 2);
                          });
    }

    // « Rouvrir »: the project relaunched, the plugin named by the crash
    // bypassed in it when asked. A check records the project instead.
    void reopenAfterCrash(bool bypass)
    {
        if (!previousSession_.has_value())
            return;
        const auto& previous = *previousSession_;
        juce::Logger::writeToLog(
            juce::String::fromUTF8("reprise : rouvrir ") + previous.project.getFullPathName() +
            (bypass ? juce::String::fromUTF8(", ") + previous.module + juce::String::fromUTF8(" contourné")
                    : juce::String{}));
        if (verification_ != nullptr)
        {
            reopenAsked_ = previous.project;
            return;
        }
        const auto current = store_ != nullptr ? fileOf(store_->folder().root()) : juce::File{};
        if (current == previous.project)
        {
            if (bypass)
                bypassPluginsFrom(previous.module);
            return;
        }
        if (bypass)
            bypassModule_ = previous.module;
        switchTo(previous.project);
    }

    // Every plugin of the project loaded from `module` (a file inside its
    // bundle, as a crash names it), bypassed: one command each, undone by
    // Ctrl+Z like any bypass.
    void bypassPluginsFrom(const juce::String& module)
    {
        if (rack_ == nullptr)
            return;
        int bypassed = 0;
        for (const auto& track : state_.tracks())
            for (const auto& plugin : track.plugins)
            {
                const auto file = rack_->fileOf(plugin.ref);
                if (plugin.bypassed || file.isEmpty() || !module.startsWithIgnoreCase(file))
                    continue;
                if (bus_.execute(std::make_unique<domain::SetPluginBypassed>(plugin.id, true)))
                    ++bypassed;
            }
        juce::Logger::writeToLog(juce::String::fromUTF8("reprise : ") + juce::String{bypassed} +
                                 juce::String::fromUTF8(" plugin(s) contourné(s), chargés de ") + module);
    }

    // The Python of this installation's services, which runs `daw_services mcp`.
    static std::string servicesPython()
    {
        return CopilotBridge::servicesFolder()
            .getChildFile(".venv")
            .getChildFile("Scripts")
            .getChildFile("python.exe")
            .getFullPathName()
            .toStdString();
    }

    // The terminal's folder: its three files written when
    // they differ, nothing else in it touched. The folder, or none when it could not be made.
    static juce::File
    keepTerminalFolder(const juce::File& folder, const juce::File& doorFile, const std::string& mark)
    {
        if (!folder.createDirectory())
        {
            juce::Logger::writeToLog("terminal: dossier impossible, " + folder.getFullPathName());
            return {};
        }
        const auto files =
            ui::terminal::folderFiles(CopilotBridge::servicesFolder().getFullPathName().toStdString(),
                                      doorFile.getFullPathName().toStdString(),
                                      mark);
        // Without services, the server of an earlier launch would be one that is not there.
        for (const auto* server : {".mcp.json", ".agents/mcp_config.json"})
            if (std::none_of(
                    files.begin(), files.end(), [server](const auto& file) { return file.name == server; }))
                static_cast<void>(folder.getChildFile(server).deleteFile());
        for (const auto& [name, text] : files)
        {
            const auto file = folder.getChildFile(juce::String::fromUTF8(name.c_str()));
            juce::MemoryBlock there;
            if (file.existsAsFile())
                static_cast<void>(file.loadFileAsData(there));
            // To the byte: a launcher keeps its line ends.
            if (!there.matches(text.data(), text.size()) && !(file.getParentDirectory().createDirectory() &&
                                                              file.replaceWithData(text.data(), text.size())))
                juce::Logger::writeToLog("terminal: " + file.getFullPathName() +
                                         juce::String::fromUTF8(" pas écrit"));
        }
        return folder;
    }

    // Fichier > Brancher une IA: the lines that give Proof's MCP door to Claude, Codex or
    // any MCP client, with this installation's path, to copy. Proof writes nothing into their configuration.
    void showConnectClaude()
    {
        const auto python = servicesPython();
        // A dead path copied in another program's configuration would fail there, far from its cause.
        if (!juce::File{juce::String::fromUTF8(python.c_str())}.existsAsFile())
        {
            ui::dialogs::tell(tr("Brancher une IA"),
                              tr("Proof ne trouve pas une partie de son installation : une IA ne "
                                 "pourrait pas voir ton projet. Réinstalle Proof."));
            return;
        }
        const auto english = language() == Language::english;
        const auto server =
            " proof -- \"" + python + "\" -m daw_services mcp" + (english ? " --langue en" : "");
        // For the person, not for one folder: `claude` typed anywhere, the terminal of Proof included, sees
        // Proof.
        const auto code = "claude mcp add --scope user" + server;
        const auto codex = "codex mcp add" + server;
        domain::Value::Array arguments;
        for (const auto* word : {"-m", "daw_services", "mcp"})
            arguments.emplace_back(std::string{word});
        if (english)
            for (const auto* word : {"--langue", "en"})
                arguments.emplace_back(std::string{word});
        const auto desktop = domain::json::write(domain::Value::object(
            {{"mcpServers",
              domain::Value::object(
                  {{"proof",
                    domain::Value::object({{"command", domain::Value{python}},
                                           {"args", domain::Value::array(std::move(arguments))}})}})}}));
        auto* box = new juce::AlertWindow(
            tr("Brancher une IA"),
            tr("Pilote Proof depuis Claude ou une autre IA qui parle MCP, avec ton compte, sans clé "
               "d'API. Proof ouvert, demande-lui ce que tu veux : chaque demande est un seul Ctrl+Z, et "
               "Proof "
               "écrit ce qui a été fait.\n\nClaude Code, Codex (expérimental) : une ligne à taper une "
               "fois.\nClaude Desktop et les autres (expérimental) : un bloc à coller dans leur "
               "configuration des serveurs MCP."),
            juce::MessageBoxIconType::NoIcon);
        box->addButton(tr("Copier pour Claude Code"), 1);
        box->addButton(tr("Copier pour Codex"), 2);
        box->addButton(tr("Copier le bloc"), 3);
        box->addButton(tr("Fermer"), 0, juce::KeyPress{juce::KeyPress::escapeKey});
        ui::dialogs::show(box,
                          nullptr,
                          [code, codex, desktop](int chosen)
                          {
                              const auto* copied = chosen == 1   ? &code
                                                   : chosen == 2 ? &codex
                                                   : chosen == 3 ? &desktop
                                                                 : nullptr;
                              if (copied != nullptr)
                                  juce::SystemClipboard::copyTextToClipboard(
                                      juce::String::fromUTF8(copied->c_str()));
                          });
    }

    // The research models: the person decides knowing their licences; the answer kept on
    // the machine, then the separation or the transcription asked goes on, by Spleeter on a no.
    void askResearch(std::function<void()> then)
    {
        auto* box = new juce::AlertWindow(
            tr("Modèles de recherche"),
#if DAW_DRUM_NOTES
            tr("La meilleure séparation passe par HTDemucs : ses poids, de Meta, sont donnés pour la "
               "recherche seulement. La batterie en notes passe par ADTOF, pour un usage non commercial.\n\n"
               "Les autoriser sur cette machine ? Sans eux, Proof sépare par Spleeter et ne met pas une "
               "batterie en notes."),
#else
            tr("La meilleure séparation passe par HTDemucs : ses poids, de Meta, sont donnés pour la "
               "recherche seulement.\n\n"
               "Les autoriser sur cette machine ? Sans eux, Proof sépare par Spleeter."),
#endif
            juce::MessageBoxIconType::NoIcon);
        box->addButton(tr("Les autoriser"), 1);
        box->addButton(tr("Sans eux"), 0, juce::KeyPress{juce::KeyPress::escapeKey});
        ui::dialogs::show(box,
                          nullptr,
                          [this, then = std::move(then)](int chosen)
                          {
                              if (layoutSettings_ == nullptr)
                                  return;
                              layoutSettings_->setValue(researchKey, chosen == 1);
                              static_cast<void>(layoutSettings_->saveIfNeeded());
                              juce::Logger::writeToLog(chosen == 1 ? "research models: allowed"
                                                                   : "research models: refused");
                              if (then && stemSession_ != nullptr)
                                  then();
                          });
    }

    // Fichier > Clé d'API: typed once, kept by Windows, tried at once
    // against Anthropic (the list of models: it costs nothing), and the
    // copilot started again so it reads it. Removing it is the same window.
    void askForApiKey()
    {
        if (apiKey_ == nullptr)
            return;

        const auto said =
            apiKey_->source() == ApiKey::Source::environment
                ? tr("Une clé vient de la variable {1} : elle passe avant celle d'ici.", ApiKey::variable)
            : apiKey_->source() == ApiKey::Source::vault
                ? tr("Une clé est rangée. En taper une autre la remplace.")
                : tr("Aucune clé : le copilote et le mixage par le modèle sont "
                     "éteints ; tout le reste marche sans.");
        auto* window = new juce::AlertWindow(tr("Clé d'API d'Anthropic"),
                                             tr("{1}\n\nWindows la range chiffrée, pour ta session, sur "
                                                "cette machine. Une clé se crée sur console.anthropic.com.",
                                                said),
                                             juce::MessageBoxIconType::NoIcon);
        window->addTextEditor("cle", {}, tr("Clé"), true);
        window->addButton(tr("Enregistrer"), 1, juce::KeyPress{juce::KeyPress::returnKey});
        window->addButton(tr("Retirer la clé"), 2);
        window->addButton(tr("Annuler"), 0, juce::KeyPress{juce::KeyPress::escapeKey});
        ui::dialogs::show(window,
                          nullptr,
                          [this, window](int result)
                          {
                              if (result == 0 || apiKey_ == nullptr)
                                  return;
                              juce::String error;
                              if (result == 2)
                              {
                                  const auto removed = apiKey_->remove(error);
                                  juce::Logger::writeToLog(
                                      removed ? juce::String::fromUTF8("clé d'API : retirée")
                                              : juce::String::fromUTF8("clé d'API : ") + error);
                                  keySaid_ = removed ? tr("Clé retirée.") : error;
                              }
                              else
                              {
                                  const auto typed = window->getTextEditorContents("cle").trim();
                                  // A pass never asks Anthropic: the key is kept as typed (--verify-cle).
                                  if (verification_ == nullptr && typed.isNotEmpty())
                                      return tryApiKey(typed);
                                  keepApiKey(typed, {});
                                  return;
                              }
                              if (copilot_ != nullptr)
                                  copilot_->restart();
                              if (verification_ == nullptr)
                                  ui::dialogs::tell(tr("Clé d'API"), keySaid_);
                          });
    }

    // The endpoint the pasted line named (chant.point, a setting of the machine): not a secret.
    [[nodiscard]] juce::String singerPoint() const
    {
        return layoutSettings_ != nullptr ? layoutSettings_->getValue("chant.point") : juce::String{};
    }

    // Fichier > Génération > Clé de RunPod: one line, « chant:key » or « chant:sons:key
    // », pasted once. The key kept by Windows as the API key's, the identifiers in the machine's settings,
    // the singing (and the sounds) turned on. Nothing pasted is said back or written to daw.log; no call to
    // RunPod: a key it refuses is said by the first phrase.
    void askForSingerKey()
    {
        if (layoutSettings_ == nullptr)
            return;
        const auto* winning = runPodKey_.winningVariable();
        const auto said =
            winning != nullptr
                ? tr("Une clé vient de la variable {1} : elle passe avant celle d'ici.", winning)
            : runPodKey_.readVault().isNotEmpty()
                ? tr("Une clé est rangée. En coller une autre la remplace.")
                : tr("Aucune clé : le chant et les sons à distance sont éteints ; tout "
                     "le reste marche sans.");
        auto* window = new juce::AlertWindow(
            tr("Clé de RunPod"),
            tr("{1}\n\nColle la ligne entière (les identifiants et la clé, séparés par deux-points). "
               "Windows range la clé chiffrée, pour ta session, sur cette machine.",
               said),
            juce::MessageBoxIconType::NoIcon);
        window->addTextEditor("ligne", {}, tr("Ligne à coller"), true);
        window->addButton(tr("Enregistrer"), 1, juce::KeyPress{juce::KeyPress::returnKey});
        window->addButton(tr("Retirer la clé"), 2);
        window->addButton(tr("Annuler"), 0, juce::KeyPress{juce::KeyPress::escapeKey});
        ui::dialogs::show(
            window,
            nullptr,
            [this, window](int result)
            {
                if (result == 0 || layoutSettings_ == nullptr)
                    return;
                juce::String error;
                if (result == 2)
                {
                    const auto removed = runPodKey_.remove(error);
                    singerKeySaid_ = !removed ? error
                                     : runPodKey_.winningVariable() != nullptr
                                         ? tr("Clé retirée ; mais la variable {1} en tient encore une.",
                                              runPodKey_.winningVariable())
                                         : tr("Clé retirée.");
                    if (removed)
                    {
                        // Without a folder nothing sings any more: the setting goes off with the key.
                        layoutSettings_->removeValue("chant.point");
                        layoutSettings_->removeValue("sons.point");
                        if (!juce::File::isAbsolutePath(layoutSettings_->getValue("chant.dossier")))
                            layoutSettings_->setValue("chant.on", false);
                    }
                }
                else
                {
                    const auto line = ui::singerLine(window->getTextEditorContents("ligne").toStdString());
                    if (!line.refusal.empty())
                        singerKeySaid_ = juce::String::fromUTF8(line.refusal.c_str());
                    else if (!runPodKey_.store(juce::String::fromUTF8(line.key.c_str()), error))
                        singerKeySaid_ = error;
                    else
                    {
                        layoutSettings_->setValue("chant.point", juce::String{line.point});
                        layoutSettings_->setValue("chant.on", true);
                        // A line of the singing alone leaves the sounds where they were.
                        const auto sounds = !line.soundsPoint.empty();
                        if (sounds)
                        {
                            layoutSettings_->setValue("sons.point", juce::String{line.soundsPoint});
                            layoutSettings_->setValue("sons.on", true);
                        }
                        singerKeySaid_ = runPodKey_.winningVariable() != nullptr
                                             ? tr("Clé rangée ; mais la variable {1} passe avant elle tant "
                                                  "qu'elle est posée.",
                                                  runPodKey_.winningVariable())
                                         : sounds ? tr("Clé rangée. Le chant et les sons sont allumés.")
                                                  : tr("Clé rangée. Le chant est allumé.");
                        if (sounds_ != nullptr)
                            sounds_->sendChangeMessage(); // « Générer » appears on a card open
                    }
                }
                static_cast<void>(layoutSettings_->saveIfNeeded());
                // What was done, never what was pasted.
                juce::Logger::writeToLog(juce::String::fromUTF8("clé de RunPod : ") + singerKeySaid_);
                if (verification_ == nullptr)
                    ui::dialogs::tell(tr("Clé de RunPod"), singerKeySaid_);
            });
    }

    // Keeps `typed` (Windows ranges it), says so with what Anthropic answered, and restarts the copilot.
    void keepApiKey(const juce::String& typed, const juce::String& answered)
    {
        juce::String error;
        if (!apiKey_->store(typed, error) || error.isNotEmpty())
        {
            juce::Logger::writeToLog(juce::String::fromUTF8("clé d'API : ") + error);
            keySaid_ = error;
        }
        else
        {
            juce::Logger::writeToLog(juce::String::fromUTF8("clé d'API : rangée par Windows"));
            keySaid_ = answered.isNotEmpty() ? answered : tr("Clé rangée.");
        }
        if (copilot_ != nullptr)
            copilot_->restart();
        if (verification_ == nullptr)
            ui::dialogs::tell(tr("Clé d'API"), keySaid_);
    }

    // Asks Anthropic for its list of models with `key`, before keeping it: a key it refuses (401,
    // 403) is not kept, and the one kept before stays (ui::keyAnswer). Off the message thread; the key goes
    // in a header, and nowhere in daw.log.
    void tryApiKey(juce::String key)
    {
        // Only the last key typed is answered: an earlier one's answer, come later, drops.
        const auto asked = ++keysAsked_;
        juce::Thread::launch(
            [this, key, asked, alive = std::weak_ptr<int>{alive_}]
            {
                int status = 0;
                const auto options =
                    juce::URL::InputStreamOptions{juce::URL::ParameterHandling::inAddress}
                        .withExtraHeaders("x-api-key: " + key + "\r\nanthropic-version: 2023-06-01")
                        .withConnectionTimeoutMs(10000)
                        .withStatusCode(&status);
                const auto stream =
                    juce::URL{"https://api.anthropic.com/v1/models"}.createInputStream(options);
                if (stream == nullptr)
                    status = 0;
                juce::Logger::writeToLog(juce::String::fromUTF8("clé d'API : essayée, réponse ") +
                                         juce::String{status});
                juce::MessageManager::callAsync(
                    [this, key, status, asked, alive]
                    {
                        if (alive.expired() || apiKey_ == nullptr || asked != keysAsked_)
                            return;
                        const auto answer = ui::keyAnswer(status);
                        const auto said = juce::String::fromUTF8(answer.said.c_str());
                        if (answer.kept)
                            return keepApiKey(key, said);
                        juce::Logger::writeToLog(juce::String::fromUTF8("clé d'API : refusée, pas rangée"));
                        keySaid_ = said;
                        ui::dialogs::tell(tr("Clé d'API"), keySaid_);
                    });
            });
    }

    // Fichier > Signaler: a zip on the desktop, which the person sends
    // themselves. Nothing leaves the machine, and the project goes in only when they say so.
    void askForReport()
    {
        const auto project = store_ != nullptr ? fileOf(store_->folder().root()) : juce::File{};
        // « Signaler »: the window taken before the box opens, so the capture shows the trouble,
        // not the box; kept only if the person asks for it.
        const auto shot =
            window_ != nullptr ? window_->createComponentSnapshot(window_->getLocalBounds()) : juce::Image{};
        auto* box = new juce::AlertWindow(
            tr("Signaler"),
            tr("Proof prépare un rapport : le journal, les derniers plantages, tes réglages et la "
               "description de ta machine, avec ta phrase.\n"
               "Il ne contient ni ta clé d'API, ni ta musique, ni ton projet, sauf si tu choisis "
               "« Préparer avec ce projet ».\n"
               "Rien n'est envoyé : le fichier se pose sur ton bureau, et tu l'envoies toi-même."),
            juce::MessageBoxIconType::NoIcon);
        box->addTextEditor(sentenceField, {}, tr("Ce que tu faisais, ce qui s'est passé"));
        box->addButton(tr("Préparer"), 1, juce::KeyPress{juce::KeyPress::returnKey});
        if (shot.isValid())
            box->addButton(tr("Préparer avec une capture de l'écran"), 3);
        if (project.isDirectory())
            box->addButton(tr("Préparer avec ce projet"), 2);
        box->addButton(tr("Annuler"), 0, juce::KeyPress{juce::KeyPress::escapeKey});
        ui::dialogs::show(box,
                          nullptr,
                          [this, project, shot, box](int chosen)
                          {
                              if (chosen == 0)
                                  return;
                              juce::MemoryBlock capture;
                              if (chosen == 3)
                              {
                                  juce::MemoryOutputStream png{capture, false};
                                  juce::PNGImageFormat{}.writeImageToStream(shot, png);
                              }
                              prepareReport(chosen == 2 ? project : juce::File{},
                                            box->getTextEditorContents(sentenceField),
                                            std::move(capture));
                          });
    }

    static constexpr const char* sentenceField = "phrase";

    void prepareReport(const juce::File& project, const juce::String& sentence, juce::MemoryBlock capture)
    {
        report::Inputs inputs;
        if (logger_ != nullptr)
            inputs.log = logger_->getLogFile();
        if (crashGuard_ != nullptr)
            inputs.crashFolder = crashGuard_->reportsFolder();
        if (engineHost_ != nullptr)
        {
            inputs.settings.add(engineHost_->settingsFolder().getChildFile("Settings.xml"));
            inputs.settings.add(engineHost_->settingsFolder().getChildFile("plugins.xml"));
        }
        if (layoutSettings_ != nullptr)
            inputs.settings.add(layoutSettings_->getFile());
        inputs.machine =
            report::machineText(engineHost_ != nullptr ? &engineHost_->audio() : nullptr) +
            juce::String{tr("Affichage : {1}, {2}\n",
                            tr(display::isLight(layoutSettings_.get()) ? "léger" : "fluide"),
                            tr(display::isDark(layoutSettings_.get()) ? "thème sombre" : "thème clair"))};
        inputs.key = ApiKey::held();
        inputs.runPodKey = runPodKey_.held();
        inputs.project = project;
        inputs.sentence = sentence;
        inputs.capture = std::move(capture);
        inputs.target = juce::File::getSpecialLocation(juce::File::userDesktopDirectory);
        if (titleBar_ != nullptr)
            titleBar_->setStatus(tr("rapport en préparation…"), false);

        // Off the message thread: a project's folder takes a while to read, and naming the stops loads
        // the PDB.
        juce::Thread::launch(
            [inputs]() mutable
            {
                const auto stops = StallWatch::counts();
                inputs.stalls =
                    tr("Arrêts du fil des messages depuis le lancement : {1} de plus de 50 ms, dont {2} de "
                       "plus de 250 ms.\nLe plus long : {3} ms, pendant « {4} ».\n\n{5}",
                       stops.over50,
                       stops.over250,
                       juce::String(stops.worstMs, 0),
                       stops.worstContext,
                       StallWatch::ranked());
                const auto written = report::write(inputs);
                juce::MessageManager::callAsync(
                    [written]
                    {
                        const auto title = tr("Rapport");
                        if (written.failure.isNotEmpty())
                            return ui::dialogs::tell(title, written.failure);
                        ui::dialogs::tell(title,
                                          tr(written.withheld.isEmpty()
                                                 ? "Le rapport est sur ton bureau : {1}. Envoie-le toi-même "
                                                   "; rien n'est parti."
                                                 : "Le rapport est sur ton bureau : {1}. Envoie-le toi-même "
                                                   "; rien n'est parti.\n\nDes fichiers sont restés dehors : "
                                                   "« retenus.txt », dans le rapport, dit lesquels.",
                                             written.zip.getFileName()));
                        written.zip.revealToUser();
                    });
            });
    }

    // Where the pages of a windowed workspace were left, the pace and the
    // theme: kept next to the other settings of this machine and never in the
    // project — a window's place, or a colour, is a matter of this screen.
    void openMachineSettings(const juce::String& commandLine)
    {
        juce::PropertiesFile::Options layoutOptions;
        layoutOptions.applicationName = "DAW IA";
        layoutOptions.folderName = "DAW IA";
        layoutOptions.filenameSuffix = ".layout";
        layoutOptions.osxLibrarySubFolder = "Application Support";

        // --layout "<file>": another arrangement of pages than this machine's.
        // A verification moves pages and writes where they went; with its own
        // file it never rewrites the person's.
        auto layoutFile = layoutFromCommandLine(commandLine);
        // A verification without --layout writes in a file of its own folder, not in the person's:
        // a run stopped halfway would leave its samples folder there.
        if (const auto settings = verificationSettingsFolder(commandLine);
            layoutFile.isEmpty() && settings != juce::File{})
            layoutFile = settings.getSiblingFile("disposition.layout").getFullPathName();
        layoutArgument_ = layoutFile;
        layoutSettings_ = layoutFile.isNotEmpty()
                              ? std::make_unique<juce::PropertiesFile>(juce::File{layoutFile}, layoutOptions)
                              : std::make_unique<juce::PropertiesFile>(layoutOptions);
    }

    // --theme clair|sombre: a verification or a capture in a theme, without
    // touching the person's setting.
    [[nodiscard]] static std::optional<juce::String> themeFromCommandLine(const juce::String& commandLine)
    {
        const auto tokens = juce::StringArray::fromTokens(commandLine, true);
        const auto at = tokens.indexOf("--theme");
        if (at < 0 || at + 1 >= tokens.size())
            return std::nullopt;
        const auto name = tokens[at + 1].unquoted();
        return name == "sombre" ? name : juce::String{};
    }

    // The language of the screen: --langue fr|en, else what the person chose, else what
    // Windows speaks. A verification or a script stays in French, whose words it reads, unless it asks.
    void speak(const juce::String& commandLine)
    {
        const auto asked = argumentAfter(commandLine, "--langue");
        const auto script = throwawaySettingsFolder(commandLine) != juce::File{} ||
                            verificationSettingsFolder(commandLine) != juce::File{};
        const auto english = asked.isNotEmpty() ? asked == "en"
                             : script           ? false
                                                : display::isEnglish(layoutSettings_.get());
        setLanguage(english ? Language::english : Language::french,
                    {DawWordsData::anglais_txt, static_cast<std::size_t>(DawWordsData::anglais_txtSize)});
        // The services say their sentences in it (services/src/daw_services/langue.py); empty removes it.
        static_cast<void>(_putenv_s("DAW_IA_LANGUE", english ? "en" : ""));
        juce::Logger::writeToLog(english ? "langue : anglais" : juce::String::fromUTF8("langue : français"));
    }

    // Fichier > Affichage > Langue: kept, and shown at the next launch, as the theme is. Said in the language
    // chosen: who opened Proof in the wrong one reads the way out of it.
    void setEnglish(bool english)
    {
        const auto current = language() == Language::english;
        display::setEnglish(layoutSettings_.get(), english);
        if (layoutSettings_ != nullptr)
            static_cast<void>(layoutSettings_->saveIfNeeded());
        if (titleBar_ == nullptr)
            return;
        if (english == current)
            titleBar_->setStatus(english ? "English" : juce::String::fromUTF8("Français"), false);
        else
            titleBar_->setStatus(english ? "English at the next launch"
                                         : juce::String::fromUTF8("Français au prochain lancement"),
                                 true,
                                 {english ? "Restart" : "Relancer", [this] { relaunchHere(); }});
    }

    // Fichier > Affichage, the theme: kept, and offered at the next launch.
    void setDarkTheme(bool dark)
    {
        const auto current = ui::Tokens::theme() == "sombre";
        display::setDark(layoutSettings_.get(), dark);
        if (layoutSettings_ != nullptr)
            static_cast<void>(layoutSettings_->saveIfNeeded());
        if (titleBar_ != nullptr)
            titleBar_->setStatus(
                juce::String(dark == current ? (dark ? tr("thème sombre") : tr("thème clair"))
                                             : (dark ? tr("thème sombre au prochain lancement")
                                                     : tr("thème clair au prochain lancement"))),
                dark != current,
                dark != current ? ui::TitleBarView::StatusAction{tr("Relancer"), [this] { relaunchHere(); }}
                                : ui::TitleBarView::StatusAction{});
    }

    // « Relancer »: saves, closes and opens the same project again, as opening another
    // one does; the questions of a quit (an export that runs, a disk that refuses) come first.
    void relaunchHere()
    {
        if (store_ != nullptr)
            switchTo(fileOf(store_->folder().root()));
    }

    // Fichier > Affichage: kept with this machine's settings, applied at once.
    void setLightDisplay(bool light)
    {
        display::setLight(layoutSettings_.get(), light);
        if (layoutSettings_ != nullptr)
            static_cast<void>(layoutSettings_->saveIfNeeded());
        display::apply(light);
        if (titleBar_ != nullptr)
            titleBar_->setStatus(tr(light ? "affichage léger" : "affichage fluide"), false);
    }

    // Fichier > Affichage > Verre, or the measure that finds it too slow (`slow`): kept with this machine's
    // settings, every window laid again.
    void setGlass(bool on, bool slow)
    {
        display::setGlass(layoutSettings_.get(), on);
        if (layoutSettings_ != nullptr)
            static_cast<void>(layoutSettings_->saveIfNeeded());
        ui::FrozenGlass::setOn(on);
        for (int index = 0; index < juce::Desktop::getInstance().getNumComponents(); ++index)
            if (auto* window = juce::Desktop::getInstance().getComponent(index); window != nullptr)
                window->repaint();
        if (titleBar_ == nullptr)
            return;
        if (slow)
            titleBar_->setStatus(tr("le verre ralentissait cette machine : voile plein"),
                                 true,
                                 {tr("Rallumer"), [this] { setGlass(true, false); }});
        else
            titleBar_->setStatus(on ? tr("verre") : tr("voile plein"), false);
    }

    // "Oublier ce qui a été appris...": asked first, since it cannot be undone.
    void confirmForgetLearning()
    {
        if (learning_ == nullptr)
            return;

        const auto forget = [this]
        {
            learning_->forget();
            if (titleBar_ != nullptr)
                titleBar_->setStatus(tr("appris : oublié"), false);
        };

        if (verification_ != nullptr)
        {
            forget();
            return;
        }

        auto* box = new juce::AlertWindow(
            tr("Oublier ce qui a été appris"),
            tr("Le générateur oubliera le style appris de tous tes projets. Tes projets ne "
               "changent pas. Le projet ouvert continuera de lui apprendre tant que "
               "« Apprendre de ce projet » est coché."),
            juce::MessageBoxIconType::NoIcon);
        box->addButton(tr("Oublier"), 1, juce::KeyPress{juce::KeyPress::returnKey});
        box->addButton(tr("Annuler"), 0, juce::KeyPress{juce::KeyPress::escapeKey});
        ui::dialogs::show(box,
                          nullptr,
                          [forget](int chosen)
                          {
                              if (chosen != 0)
                                  forget();
                          });
    }

    // A new project opens at once, "Sans titre", "Sans titre (2)" and on, in
    // the projects folder: an idea comes before its name.
    // It is named later by "Enregistrer sous...", which the title bar's name
    // tells is still to do. Every gesture is already kept in its journal.
    void chooseNewProject()
    {
        static_cast<void>(projectsFolder().createDirectory());
        static_cast<void>(
            newProjectAt(projectsFolder().getNonexistentChildFile(tr("Sans titre"), ".dawproj")));
    }

    // What follows each dialog, apart from it: the dialog is Windows', and the
    // scripted verification calls these directly with the folder a person
    // would have picked. Each one refuses with a message, or hands over.
    bool newProjectAt(const juce::File& target)
    {
        if (target.exists())
        {
            tell(tr("Nouveau projet"),
                 tr("{1} existe déjà : « Ouvrir » pour le reprendre.", target.getFileName()));
            return false;
        }

        switchTo(target);
        return true;
    }

    bool openProjectAt(const juce::File& folder)
    {
        const persistence::ProjectFolder project{pathOf(folder)};
        if (!fileOf(project.databaseFile()).existsAsFile())
        {
            tell(tr("Ouvrir un projet"),
                 tr("{1} n'est pas un projet Proof Studio : choisis un dossier .dawproj.",
                    folder.getFileName()));
            return false;
        }

        switchTo(folder);
        return true;
    }

    void chooseProjectToOpen()
    {
        chooser_ = std::make_unique<juce::FileChooser>(tr("Ouvrir un projet"), projectsFolder());

        chooser_->launchAsync(juce::FileBrowserComponent::openMode |
                                  juce::FileBrowserComponent::canSelectDirectories,
                              [this](const juce::FileChooser& chooser)
                              {
                                  if (chooser.getResult() != juce::File{})
                                      static_cast<void>(openProjectAt(chooser.getResult()));
                              });
    }

    // "Enregistrer sous": a copy of the whole folder — journal, history and
    // samples — then the work goes on in the copy, as in any editor.
    void chooseSaveAs()
    {
        chooser_ = std::make_unique<juce::FileChooser>(
            tr("Enregistrer sous"),
            projectsFolder().getNonexistentChildFile(tr("{1} copie", projectName()), ".dawproj"),
            "*.dawproj");

        chooser_->launchAsync(juce::FileBrowserComponent::saveMode |
                                  juce::FileBrowserComponent::canSelectFiles,
                              [this](const juce::FileChooser& chooser)
                              {
                                  if (chooser.getResult() != juce::File{})
                                      static_cast<void>(saveAs(withProjectExtension(chooser.getResult())));
                              });
    }

    // « Ranger le projet »: what the project's
    // folder holds and nothing names any more — a separation refused, a take
    // abandoned — written before this session, to the project's bin; the next
    // opening empties it. Said before, and never automatic.
    void tidyProject()
    {
        if (store_ == nullptr)
            return;
        const auto found = store_->untidy(sessionStart_);
        if (!found)
        {
            tell(tr("Ranger le projet"), juce::String::fromUTF8(found.error().message.c_str()));
            return;
        }
        if (found.value().files.empty())
        {
            showAlert(tr("Ranger le projet"),
                      tr("Rien à ranger : chaque fichier du projet sert encore."),
                      juce::StringArray{juce::String{tr("Fermer")}},
                      [](int) {});
            return;
        }
        const auto megabytes = static_cast<double>(found.value().bytes) / (1024.0 * 1024.0);
        showAlert(tr("Ranger le projet"),
                  tr("{1} fichiers que plus rien n'utilise ({2} Mo) : une séparation refusée, une prise "
                     "abandonnée. Ils vont dans la corbeille du projet et partent à sa prochaine ouverture.",
                     static_cast<int>(found.value().files.size()),
                     domain::written(megabytes, 1)),
                  juce::StringArray{juce::String{tr("Ranger")}, juce::String{tr("Annuler")}},
                  [this](int answer)
                  {
                      if (answer != 1 || store_ == nullptr)
                          return;
                      const auto moved = store_->tidy(sessionStart_);
                      juce::Logger::writeToLog(
                          moved
                              ? "tidy: " + juce::String(static_cast<int>(moved.value())) + " files to the bin"
                              : juce::String::fromUTF8(("tidy: " + moved.error().message).c_str()));
                  });
    }

    bool saveAs(const juce::File& target)
    {
        if (store_ == nullptr)
            return false;

        if (target.exists())
        {
            tell(tr("Enregistrer sous"), tr("{1} existe déjà.", target.getFileName()));
            return false;
        }

        // Actions the disk refused are written into the copy: the
        // only way out of a folder that no longer takes them.
        const auto saved = store_->save();
        if (!saved && store_->pendingRows() == 0)
        {
            tell(tr("Enregistrer sous"), juce::String(saved.error().message));
            return false;
        }
        if (saved)
            learnFromSave();

        // SQLite writes the copy of its database: the
        // folder copied file by file took the live -wal and -shm, and failed
        // from a network share.
        if (const auto copied = store_->copyTo(pathOf(target)); !copied)
        {
            juce::Logger::writeToLog(juce::String::fromUTF8(("save as: " + copied.error().message).c_str()));
            static_cast<void>(target.deleteRecursively());
            tell(tr("Enregistrer sous"), tr("la copie vers {1} a échoué.", target.getFullPathName()));
            return false;
        }

        if (!saved)
        {
            auto copy = persistence::ProjectStore::open(persistence::ProjectFolder{pathOf(target)});
            const auto written = copy && copy.value()->append(store_->pending()) && copy.value()->close();
            if (!written)
            {
                static_cast<void>(target.deleteRecursively());
                tell(tr("Enregistrer sous"), tr("la copie n'a pas reçu les actions non enregistrées."));
                return false;
            }
            leavePending_ = true;
        }

        switchTo(target);
        return true;
    }

    // The application is built around one project, from the journal up, so
    // another project is another process: this one saves and closes, and the
    // last thing it does is start the next one on the chosen folder.
    void switchTo(const juce::File& folder)
    {
        relaunchProject_ = folder;
        if (switch_ != nullptr)
            lastWorkspace_ = juce::String{switch_->current()};
        systemRequestedQuit();
    }

    void relaunch(const juce::File& folder) const
    {
        juce::String arguments = "--relaunched --project \"" + folder.getFullPathName() + "\"";
        if (bypassModule_.isNotEmpty())
            arguments << " --contourner \"" << bypassModule_ << "\"";
        if (lastWorkspace_.isNotEmpty())
            arguments << " --workspace " << lastWorkspace_;
        if (workshop_)
            arguments << " --atelier";
        if (layoutArgument_.isNotEmpty())
            arguments << " --layout \"" << layoutArgument_ << "\"";
        // A verification's or a script's settings folder goes on with it:
        // the process --verify-file hands over to wrote into
        // the person's daw.log, with the person's settings.
        if (const auto settings = throwawaySettingsFolder(getCommandLineParameters());
            settings != juce::File{})
            arguments << " --reglages \"" << settings.getFullPathName() << "\"";
        if (refusedProject_ != juce::File{})
        {
            arguments << " --projet-refuse \"" << refusedProject_.getFullPathName() << "\"";
            if (const auto checks = argumentAfter(getCommandLineParameters(), "--verify-refus");
                checks.isNotEmpty())
                arguments << " --verify-refus \""
                          << juce::File::getCurrentWorkingDirectory().getChildFile(checks).getFullPathName()
                          << "\"";
        }

        const auto executable = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
        processes::letGoOfChildren();
        // The variable the key came from was taken out of this process's
        // environment: the next one gets it back, as it would
        // started from the desktop.
        if (apiKey_ != nullptr)
            apiKey_->lendVariable(true);
        runPodKey_.lendVariable(true);
        if (!executable.startAsProcess(arguments))
            juce::Logger::writeToLog("relaunch failed: " + executable.getFullPathName() + " " + arguments);
        if (apiKey_ != nullptr)
            apiKey_->lendVariable(false);
        runPodKey_.lendVariable(false);
    }

    [[nodiscard]] std::unique_ptr<juce::Component> makeContent(const juce::String& commandLine)
    {
        const auto& tokens = ui::Tokens::builtIn();

        if (commandLine.contains("--gallery"))
            return std::make_unique<ui::GalleryView>(tokens, *lookAndFeel_);

        const auto& workspaces = ui::Workspaces::builtIn();

        // A manifest the binary carries and this build cannot read is said out
        // loud at startup, not discovered by a user who asks for that screen.
        for (const auto& rejected : workspaces.rejected())
            juce::Logger::writeToLog("workspace not loaded: " + rejected);

        // --atelier: the launch of a presentation workshop, the only one that
        // shows the workspaces reserved for it.
        workshop_ = juce::StringArray::fromTokens(commandLine, true).contains("--atelier");

        const auto wanted = workspaceFromCommandLine(commandLine);
        const auto* manifest = workspaces.find(wanted.toStdString());

        if (manifest == nullptr)
        {
            juce::Logger::writeToLog("no such workspace: " + wanted);
            manifest = workspaces.find(ui::Workspaces::defaultId());
        }
        else if (!WorkspaceSwitch::offers(*manifest, workshop_))
        {
            juce::Logger::writeToLog("workspace reserved for workshops: " + wanted);
            manifest = workspaces.find(ui::Workspaces::defaultId());
        }

        switch_ = std::make_unique<WorkspaceSwitch>(
            workspaces,
            manifest != nullptr ? manifest->id : std::string{ui::Workspaces::defaultId()},
            workshop_);

        // The copilot is built before the panels, because one of them reads
        // it, and started after: a process that answers before there is a
        // panel to show the answer has nowhere to put it.
        copilot_ = std::make_unique<CopilotBridge>(CopilotBridge::Wiring{
            bus_,
            state_,
            registry_,
            [this] { return rack_->available(); },
            [this] { return levels_->toValue(state_); },
            [this](const domain::Value& arguments) -> domain::Value
            {
                if (mixSession_ == nullptr)
                    return domain::Value::object({{"started", domain::Value{false}}});
                return mixSession_->startFromCopilot(arguments);
            },
            [this](const domain::Value& arguments) -> domain::Value
            {
                if (stemSession_ == nullptr)
                    return domain::Value::object({{"started", domain::Value{false}}});
                return stemSession_->startFromCopilot(arguments);
            },
            [this] { return apiKey_ != nullptr && apiKey_->present(); },
            [] { return ApiKey::held().toStdString(); },
            [this](const domain::PluginRef& ref)
                -> std::optional<std::vector<domain::copilot::DeclaredParameter>>
            {
                if (pluginProbe_ == nullptr)
                    pluginProbe_ =
                        std::make_unique<engine::PluginProbe>(engineHost_->edit(), engineHost_->catalogue());
                auto read = pluginProbe_->parametersOf(ref);
                if (!read.has_value())
                    return std::nullopt;
                std::vector<domain::copilot::DeclaredParameter> declared;
                for (auto& parameter : *read)
                    declared.push_back({std::move(parameter.id), std::move(parameter.name)});
                return declared;
            },
            [this](domain::PluginId pluginId, const std::string& paramId)
            {
                domain::copilot::PlayedReading reading{};
                if (bridge_ == nullptr || !bridge_->follows(pluginId))
                    return reading;
                reading.followed = true;
                reading.value = bridge_->playedValue(pluginId, paramId);
                return reading;
            },
            [this]() -> domain::Value
            {
                using domain::Value;
                if (directionSession_ == nullptr)
                    return Value::object({{"arranged", Value{false}}});
                const auto refused = directionSession_->arrange();
                if (!refused.empty())
                    return Value::object({{"arranged", Value{false}}, {"says", Value{refused}}});
                Value::Array said;
                for (const auto& sentence : directionSession_->arrangementSaid())
                    said.push_back(Value{sentence});
                return Value::object(
                    {{"arranged", Value{true}},
                     {"said", Value::array(std::move(said))},
                     {"says", Value{tr("Posé et joué ; « Garder » ou « Refuser » dans la toile.").view()}}});
            },
            [this](const domain::Value& arguments) -> domain::Result<domain::Value>
            {
                if (guide_ == nullptr)
                    return domain::fail(domain::ErrorCode::notFound,
                                        tr("Montre-moi n'est pas dans cette fenêtre"));
                return guide_->show(arguments);
            },
            [] { return GuideView::catalogue(); },
            [this](const std::string& request)
            { return guide_ != nullptr && guide_->showFromWords(request); },
            [this] { return (guide_ != nullptr && guide_->resume()) || offerAgain(); },
            [this]
            { return (guide_ != nullptr && guide_->resumable()) || refusedOffer_ != ui::guide::Offer::none; },
            [this](double dollars)
            {
                // The month spent on the model, on this machine, as « 2026-11 1.8234 ».
                if (auto* settings = layoutSettings_.get(); settings != nullptr)
                {
                    const auto month = juce::Time::getCurrentTime().formatted("%Y-%m");
                    const auto kept = settings->getValue("copilote.mois");
                    const auto before = kept.upToFirstOccurrenceOf(" ", false, false) == month
                                            ? kept.fromFirstOccurrenceOf(" ", false, false).getDoubleValue()
                                            : 0.0;
                    settings->setValue("copilote.mois", month + " " + juce::String{before + dollars, 6});
                    static_cast<void>(settings->saveIfNeeded());
                }
            },
            [this]() -> std::optional<double>
            {
                auto* settings = layoutSettings_.get();
                if (settings == nullptr)
                    return std::nullopt;
                const auto kept = settings->getValue("copilote.mois");
                if (kept.upToFirstOccurrenceOf(" ", false, false) !=
                    juce::Time::getCurrentTime().formatted("%Y-%m"))
                    return 0.0;
                return kept.fromFirstOccurrenceOf(" ", false, false).getDoubleValue();
            },
            // The channels whose card waits for « Garder »: the copilot's generation does not hear them.
            [this] {
                return stemSession_ != nullptr ? stemSession_->unkeptTracks()
                                               : std::vector<domain::TrackId>{};
            },
            // The song's sound as the background measure or the last mix left it.
            [this]() -> std::optional<domain::copilot::SongSound>
            { return mixSession_ != nullptr ? mixSession_->songSound() : std::nullopt; },
            // « Fais-moi un beat »: the copilot's plan, written by the door's rules. A
            // sentence alone (no key, or a model that did not answer) is read by the rules.
            [this](const domain::Value& arguments) -> domain::Value
            {
                auto plan = arguments.find("family") != nullptr || !arguments.stringAt("sentence").ok()
                                ? domain::beat::Plan::fromValue(arguments)
                                : domain::Result<domain::beat::Plan>{
                                      domain::beat::readSentence(arguments.stringAt("sentence").value())};
                std::string refusal = !plan                     ? plan.error().message
                                      : baseSession_ == nullptr ? tr("Fais-moi un beat n'est pas là.")
                                                                : baseSession_->beat(plan.value());
                const bool made = refusal.empty();
                return domain::Value::object(
                    {{"made", domain::Value{made}},
                     {"said", domain::Value{made ? baseSession_->said() : refusal}}});
            },
            // « Fais-moi une batterie »: the generator writes it, each row on a sound. A new
            // draw each time: « une autre » is the same sentence again.
            [this]() -> domain::Value
            {
                if (baseSession_ == nullptr)
                    return domain::Value::object(
                        {{"made", domain::Value{false}},
                         {"said", domain::Value{tr("Pas fait : Proof n'a pas de batterie ici.").view()}}});
                return baseSession_->drums(
                    static_cast<std::uint64_t>(juce::Random::getSystemRandom().nextInt64()));
            },
            // The AI wants to apply what removes much: asked here, in Proof's window, whatever
            // it says in its own conversation. Its name is the label's head, « Codex : … ».
            [this](std::string said, std::string label, std::function<void(bool)> answer)
            {
                juce::Logger::writeToLog("mcp: confirmation asked");
                const auto full = juce::String::fromUTF8(label.c_str());
                const auto who = full.contains(juce::String{domain::colon()})
                                     ? full.upToFirstOccurrenceOf(juce::String{domain::colon()}, false, false)
                                     : juce::String{tr("L'IA")};
                auto* box = new juce::AlertWindow(tr("{1} veut retirer", who),
                                                  juce::String::fromUTF8(label.c_str()) + "\n\n" +
                                                      juce::String::fromUTF8(said.c_str()),
                                                  juce::MessageBoxIconType::NoIcon);
                box->addButton(tr("Retirer"), 1);
                box->addButton(tr("Ne rien retirer"), 0, juce::KeyPress{juce::KeyPress::escapeKey});
                ui::dialogs::show(
                    box, nullptr, [answer = std::move(answer)](int chosen) { answer(chosen == 1); });
            },
            // The MCP door's sounds: the browser's library, made further down.
            [this]() -> ui::SampleHost* { return sampleLibrary_.get(); },
            [this]() -> domain::Value
            {
                std::string measuring = tr("pas de mesure sur cette machine");
                if (kitSession_ != nullptr)
                {
                    measuring = kitSession_->status();
                    if (kitSession_->stage() == ui::KitHost::Stage::indexing)
                    {
                        const auto [done, total] = kitSession_->indexCount();
                        measuring += tr(" ({1} sur {2})", done, total);
                    }
                }
                return ui::door::foldersAnswer(*sampleLibrary_, measuring);
            },
            // The AI wants a folder in the browser: asked here, in Proof's window.
            [this](std::string folder, std::string who, std::function<bool(bool)> answer)
            {
                juce::Logger::writeToLog("mcp: folder asked");
                const auto path = juce::String::fromUTF8(folder.c_str());
                auto* box = new juce::AlertWindow(
                    tr("{1} veut ajouter un dossier", who),
                    tr("Ajouter ce dossier au navigateur, et mesurer ses sons ?\n\n{1}", path),
                    juce::MessageBoxIconType::NoIcon);
                box->addButton(tr("Ajouter"), 1);
                box->addButton(tr("Ne rien ajouter"), 0, juce::KeyPress{juce::KeyPress::escapeKey});
                ui::dialogs::show(box,
                                  nullptr,
                                  [this, path, answer = std::move(answer)](int chosen)
                                  {
                                      // Added only while the request still waits for the answer.
                                      const bool wanted = chosen == 1 && sampleLibrary_ != nullptr;
                                      if (answer(wanted) && wanted)
                                          sampleLibrary_->addFolder(juce::File{path});
                                  });
            },
            // The mix decided by the AI of the terminal, and the guide it must not act under.
            [this](const std::string& method, const domain::Value& arguments) -> domain::Result<domain::Value>
            {
                if (mixSession_ == nullptr)
                    return domain::fail(domain::ErrorCode::notFound, tr("pas de mixer dans ce processus"));
                return mixSession_->fromDoor(method, arguments);
            },
            [this] { return guide_ != nullptr && guide_->running(); }});
        mcpDoor_ = std::make_unique<McpDoor>(*copilot_, bus_, registry_);

        // The push-to-talk: the right Ctrl or the button, the
        // microphone, the transcriber's process, the phrase in the terminal's field.
        // A verification replays what the model heard unless it is asked for
        // the model (--voix-transcripteur parakeet).
        voiceInput_ = std::make_unique<VoiceInput>(
            VoiceInput::Wiring{state_,
                               projector_.get(),
                               engineHost_->settingsFolder(),
                               CopilotBridge::servicesFolder(),
                               voiceReplayFromCommandLine(commandLine),
                               [this](const std::string& phrase, bool sure) { heard(phrase, sure); }});
        if (livePlay_ != nullptr && livePlay_->rawKeyboard() != nullptr)
            livePlay_->rawKeyboard()->setListener(voiceInput_.get());
        mixSession_ = std::make_unique<MixSession>(
            MixSession::Wiring{bus_,
                               state_,
                               engineHost_->edit(),
                               &engineHost_->catalogue(),
                               contentStore_.get(),
                               copilot_.get(),
                               clock_.get(),
                               &engineHost_->engine().getDeviceManager().deviceManager,
                               [this]() -> ui::DirectionHost* { return directionSession_.get(); }});
        listening_ = std::make_unique<Listening>(*projector_, state_);

        // Where the pages of a windowed workspace were left, kept next to the
        // other settings of this machine and never in the project: a window's
        // place is a matter of this screen.
        // The samples: bytes into the project's store, folders into the same
        // settings as the pages, because both are this machine's.
        sampleLibrary_ =
            std::make_unique<SampleLibrary>([this] { return contentStore_.get(); }, layoutSettings_.get());
        sampleLibrary_->attachPreview(engineHost_->engine().getDeviceManager().deviceManager);
        // « Les sons de Proof »: a beginner's first kit, while the browser has no place of its
        // own.
        // Offered once: a person who takes it away does not find it back at the next launch.
        if (const auto sounds = installed::shippedSounds();
            sounds != juce::File{} && sampleLibrary_->folders().empty() && layoutSettings_ != nullptr &&
            !layoutSettings_->getBoolValue("navigateur.sonsProof", false))
        {
            sampleLibrary_->addFolder(sounds);
            layoutSettings_->setValue("navigateur.sonsProof", true);
            static_cast<void>(layoutSettings_->saveIfNeeded());
        }

        // The smart buses: tried on copies of the session, like a mix.
        busSession_ = std::make_unique<BusSession>(
            BusSession::Wiring{bus_,
                               state_,
                               engineHost_->edit(),
                               &engineHost_->catalogue(),
                               [this] { return contentStore_.get(); },
                               clock_.get(),
                               &engineHost_->engine().getDeviceManager().deviceManager,
                               engineHost_->settingsFolder()});

        // The kit: its index of the samples lives with this machine's
        // settings — a verification's are thrown away.
        kitSession_ = std::make_unique<KitSession>(
            bus_, state_, *sampleLibrary_, engineHost_->settingsFolder().getChildFile("samples-index.json"));

        // The browser reads what is measured from the moment Proof opens, and what is
        // new is measured behind the work, never during a check that does not ask.
        sampleLibrary_->projectsFolder = projectsFolder();
        sampleLibrary_->onOpenProject = [this](const juce::File& project)
        { static_cast<void>(openProjectAt(project)); };
        sampleLibrary_->setProofSounds(juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                                           .getSiblingFile("demo")
                                           .getChildFile("sons")
                                           .getChildFile("batterie"));
        sampleLibrary_->setIndexStore(engineHost_->settingsFolder().getChildFile("samples-index.json"));
        if (!checksOrMakes(commandLine))
        {
            sampleLibrary_->onFoldersChanged = [this] { kitSession_->indexInBackground(); };
            kitSession_->indexInBackground(backgroundMeasureAfterMs);
        }

        // The stem separator: another process per separation, its
        // stems kept under %LOCALAPPDATA%. --stems-model fake runs the band
        // filters of the CI instead of a model.
        stemSession_ = std::make_unique<StemSession>(StemSession::Wiring{
            bus_,
            state_,
            [this] { return contentStore_.get(); },
            *sampleLibrary_,
            CopilotBridge::servicesFolder(),
            stemsCacheFromCommandLine(commandLine),
            stemsModelFromCommandLine(commandLine),
            [this] { return display::isLight(layoutSettings_.get()); },
            // The singer: a check sings with the fake one (--chant-modele
            // fake); else the machine's settings chant.on and chant.dossier.
            checksOrMakes(commandLine) ? argumentAfter(commandLine, "--chant-modele").toStdString()
                                       : std::string{},
            [this, given = juce::File{argumentAfter(commandLine, "--chant-dossier")}]
            {
                if (given != juce::File{} || layoutSettings_ == nullptr)
                    return given;
                const auto named = layoutSettings_->getValue("chant.dossier");
                return juce::File::isAbsolutePath(named) ? juce::File{named} : juce::File{};
            },
            [this] { return layoutSettings_ != nullptr && layoutSettings_->getBoolValue("chant.on", false); },
            [this] { return runPodKey_.held(); },
            [this] { return singerPoint(); },
            // A check separates by HTDemucs as before and never asks.
            [this, checks = checksOrMakes(commandLine)]() -> std::optional<bool>
            {
                if (checks)
                    return true;
                if (layoutSettings_ == nullptr || !layoutSettings_->containsKey(researchKey))
                    return std::nullopt;
                return layoutSettings_->getBoolValue(researchKey, false);
            },
            [this](std::function<void()> then) { askResearch(std::move(then)); }});

        // The direction by references: a reference separated by the fast
        // model, read into numbers, written by direction.set. The mix decides
        // again when it changes under a proposal.
        directionSession_ = std::make_unique<DirectionSession>(
            DirectionSession::Wiring{bus_,
                                     state_,
                                     CopilotBridge::servicesFolder(),
                                     stemsCacheFromCommandLine(commandLine),
                                     stemsModelFromCommandLine(commandLine),
                                     [this] {
                                         return stemSession_ != nullptr ? stemSession_->unkeptTracks()
                                                                        : std::vector<domain::TrackId>{};
                                     }});
        directionSession_->onDirectionChanged = [this]
        {
            if (mixSession_ != nullptr)
                mixSession_->directionChanged();
        };

        // The front door: a song read without being written, the
        // base made from it; Proof's sounds beside the executable when none of
        // the person's samples is measured.
        baseSession_ = std::make_unique<BaseSession>(BaseSession::Wiring{
            bus_,
            state_,
            *directionSession_,
            *kitSession_,
            *sampleLibrary_,
            suite_,
            [this] { return contentStore_.get(); },
            juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                .getSiblingFile("demo")
                .getChildFile("sons")
                .getChildFile("batterie"),
            *stemSession_,
            [this] { return static_cast<ui::SoundHost*>(sounds_.get()); },
            // « Fais-moi un beat » turns the singing on, only where it can
            // sing: never the key's box.
            [this]
            {
                if (stemSession_->sings())
                    return true;
                if (layoutSettings_ == nullptr ||
                    !(juce::File::isAbsolutePath(layoutSettings_->getValue("chant.dossier")) ||
                      (runPodKey_.held().isNotEmpty() && singerPoint().isNotEmpty())))
                    return false;
                layoutSettings_->setValue("chant.on", true);
                static_cast<void>(layoutSettings_->saveIfNeeded());
                return stemSession_->sings();
            }});
        // The three departures on a project opened empty, never in a check.
        baseSession_->offerDepartures(emptyAtOpen_ && !checksOrMakes(commandLine));

        // What was kept, as « darker=3;humanize=2 »: the order of the reworks.
        if (auto* settings = layoutSettings_.get(); settings != nullptr)
        {
            ui::proof::Kept kept;
            for (const auto& pair : juce::StringArray::fromTokens(settings->getValue("proof.kept"), ";", ""))
            {
                const auto name = pair.upToFirstOccurrenceOf("=", false, false);
                if (name.isNotEmpty())
                    kept[name.toStdString()] = pair.fromFirstOccurrenceOf("=", false, false).getIntValue();
            }
            proofDesk_.load(std::move(kept));
        }
        proofDesk_.onCounted = [this](const std::string&, int)
        {
            auto* settings = layoutSettings_.get();
            if (settings == nullptr)
                return;
            juce::StringArray pairs;
            for (const auto& [name, times] : proofDesk_.kept())
                pairs.add(juce::String{name} + "=" + juce::String{times});
            settings->setValue("proof.kept", pairs.joinIntoString(";"));
            static_cast<void>(settings->saveIfNeeded());
        };
        // The Mixer's « Tranches »: the view it opens in unless the person took it away.
        // A verification that was not told keeps the
        // flux, the view its steps were written for.
        const auto verifying = juce::JUCEApplication::getCommandLineParameters().contains("--verify");
        // A laptop's F keys are said « Fn+F5 »; a verification reads the same words on every machine.
        ui::fnkeys::setBattery(!verifying && windows::machineHasBattery());
        if (auto* settings = layoutSettings_.get(); settings != nullptr)
            mixerStrips_.load(settings->getBoolValue("mixer.strips", !verifying));
        else
            mixerStrips_.load(!verifying);
        mixerStrips_.onSwitched = [this](bool offered)
        {
            if (auto* settings = layoutSettings_.get(); settings != nullptr)
            {
                settings->setValue("mixer.strips", offered);
                static_cast<void>(settings->saveIfNeeded());
            }
        };

        // The suite: on unless switched off, and what was shown, kept and refused.
        if (auto* settings = layoutSettings_.get(); settings != nullptr)
            suite_.load(settings->getBoolValue("suite.on", true),
                        ui::suite::read(settings->getValue("suite.counts").toStdString()));
        suite_.onSwitched = [this](bool on)
        {
            if (auto* settings = layoutSettings_.get(); settings != nullptr)
            {
                settings->setValue("suite.on", on);
                static_cast<void>(settings->saveIfNeeded());
            }
        };
        suite_.onCounted = [this]
        {
            if (auto* settings = layoutSettings_.get(); settings != nullptr)
            {
                settings->setValue("suite.counts", juce::String{ui::suite::write(suite_.counts())});
                static_cast<void>(settings->saveIfNeeded());
            }
        };

        // The sounds Proof generates: a process per « Remplacer ce son » card, the
        // machine's setting sons.on, off by default. A check runs the fake model (--sons-modele fake, its
        // render as long as --sons-delai), its cache beside its folder.
        // A check takes the fake model unless told otherwise (--sons-modele sa3 --sons-dossier <folder>).
        const auto soundsModel = argumentAfter(commandLine, "--sons-modele");
        const auto checks = checksOrMakes(commandLine);
        sounds_ = std::make_unique<SoundService>(SoundService::Wiring{
            CopilotBridge::servicesFolder(),
            soundsCacheFromCommandLine(commandLine),
            soundsModel == "fake" || (checks && soundsModel.isEmpty()) ? std::string{"fake"} : std::string{},
            argumentAfter(commandLine, "--sons-delai").isNotEmpty()
                ? argumentAfter(commandLine, "--sons-delai").getDoubleValue()
                : (checks ? 0.4 : 0.0),
            juce::File{argumentAfter(commandLine, "--sons-dossier")},
            [this] { return layoutSettings_.get(); },
            [this] { return display::isLight(layoutSettings_.get()); },
            [this] { return contentStore_.get(); },
            // The rented GPU: the RunPod key Proof holds (a check holds none) and the endpoint of
            // the machine's setting sons.point.
            [this] { return runPodKey_.held(); },
            [this] {
                return layoutSettings_ != nullptr ? layoutSettings_->getValue("sons.point") : juce::String{};
            }});
        // The installed application has no model: sounds only on the rented GPU,
        // never on this machine; sons.on left as it is (the settings may be another Proof's).
        if (installed_)
            sounds_->withhold();

        // The model of notes: only when one is chosen, by --notes-model or this
        // machine's notes.model (a verification reads the flag only); never by default. The
        // suite then asks it, and the Markov chain answers when it cannot (ServiceSource).
        auto notesModel = argumentAfter(commandLine, "--notes-model");
        if (notesModel.isEmpty() && throwawaySettingsFolder(commandLine) == juce::File{})
            if (auto* settings = layoutSettings_.get(); settings != nullptr)
                notesModel = settings->getValue("notes.model");
        if (notesModel.isNotEmpty())
        {
            notes_ =
                std::make_unique<NotesService>(CopilotBridge::servicesFolder(), notesModel.toStdString());
            notes_->start();
            suite_.makeSource = [this](std::shared_ptr<const domain::generation::StyleModel> model)
            { return std::make_unique<ServiceSource>(*notes_, std::move(model)); };
        }

        // The shell of the « Terminal » page and the AI in it: none during a check but
        // those that play it, which look for an AI in one folder only, where they write a fake one: never
        // the person's.
        terminal_ = std::make_unique<TerminalSession>(TerminalSession::Wiring{
            !checks || commandLine.contains("--verify-terminal") || commandLine.contains("--verify-ia") ||
                commandLine.contains("--verify-copilote") || commandLine.contains("--verify-voix"),
            [this] { return layoutSettings_.get(); },
            juce::File{juce::String::fromUTF8(servicesPython().c_str())},
            [this] { return mcpDoor_ != nullptr ? mcpDoor_->terminalClient() : std::string{}; },
            [this, checks](const std::string& name) -> std::string
            {
                if (checks)
                    return name == "PATH" && mcpDoor_ != nullptr
                               ? mcpDoor_->file().getSiblingFile("ia factice").getFullPathName().toStdString()
                               : std::string{};
                return juce::SystemStats::getEnvironmentVariable(juce::String{name}, {}).toStdString();
            }});

        const ui::PanelServices services{
            tokens,       *lookAndFeel_, bus_,         state_,       projectObserver_, selection_,
            *clock_,      history_,      *rack_,       *switch_,     *copilot_,        *sampleLibrary_,
            *levels_,     clipboard_,    *listening_,  *mixSession_, *stemSession_,    *directionSession_,
            *livePlay_,   *soundCard_,   *flux_,       *kitSession_, *busSession_,     *voiceInput_,
            about_,       rollScale_,    rollWindows_, proofDesk_,   suite_,           positionReadout_,
            mixerStrips_, *baseSession_, *sounds_,     *terminal_};

        // The big window of the piano roll makes its canvas with the same
        // services, and opens beside the main window.
        rollWindows_.wire(services, panelRegistry_);
        rollWindows_.mainWindow = [this]() -> juce::Component* { return window_.get(); };
        // Proof's shortcuts typed in it, as from a plugin's window: the workspace
        // first, then the shell.
        rollWindows_.forwardKey = [this](const juce::KeyPress& press)
        {
            if (view_ != nullptr && view_->keyPressed(press))
                return true;
            if (window_ != nullptr)
                if (auto* shell = window_->getContentComponent(); shell != nullptr)
                    return shell->keyPressed(press);
            return false;
        };

        // The pages of the samples, with the same services and keys.
        sampleWindows_.wire(services);
        sampleWindows_.mainWindow = rollWindows_.mainWindow;
        sampleWindows_.forwardKey = rollWindows_.forwardKey;
        sampleLibrary_->onOpenPage = [this](const ui::SampleHost::Page& page) { sampleWindows_.open(page); };

        auto view = std::make_unique<ui::WorkspaceView>(services, panelRegistry_);
        view_ = view.get();

        view->setPageMemory(layoutSettings_.get());
        auto* viewPointer = view.get();

        // The switch rebuilds the screen through the view, and the view is what
        // the window owns: the panel that asked never learns either fact.
        switch_->onShow = [viewPointer](const ui::WorkspaceManifest& asked) { viewPointer->show(asked); };

        if (manifest != nullptr)
        {
            view->show(*manifest);
            juce::Logger::writeToLog("workspace " + juce::String(manifest->id) + ": " +
                                     juce::String(static_cast<int>(manifest->placedPanels().size())) +
                                     " panels");
        }

        return view;
    }

    // --workspace <id>. Without it, the default one.
    [[nodiscard]] static juce::String workspaceFromCommandLine(const juce::String& commandLine)
    {
        const auto tokens = juce::StringArray::fromTokens(commandLine, true);
        for (int index = 0; index < tokens.size() - 1; ++index)
        {
            if (tokens[index] == "--workspace")
                return tokens[index + 1].unquoted();
        }

        return juce::String(ui::Workspaces::defaultId().data(), ui::Workspaces::defaultId().size());
    }

    void timerCallback() override
    {
        // « Attendre la fin »: the export done, the close goes on; one that failed says why and stays.
        if (quitAfterExport_ && exporter_ != nullptr && !exporter_->running())
        {
            quitAfterExport_ = false;
            if (exporter_->lastError().isEmpty() ||
                exporter_->lastError() == engine::ExportJob::cancelledError())
                systemRequestedQuit();
            else // Proof stays: a later quit must not relaunch what was asked then (left).
                relaunchProject_.reset();
        }

        if (store_ == nullptr)
            return;

        // Actions waiting and not said yet: said within the second.
        ++ticks_;
        const auto waiting = store_->pendingRows() > 0;
        const auto firstNotice = waiting && !unsavedReported_;
        const auto every = waiting || unsavedReported_ ? retryTicks : autosaveTicks;
        if (!firstNotice && ticks_ % every != 0)
            return;

        heartbeat();
    }

    void heartbeat()
    {
        if (store_ == nullptr)
            return;

        const auto waiting = store_->pendingRows();
        const auto saved = store_->save();
        if (saved)
        {
            reportProjectHealthy(waiting);
            learnFromSave();
            return;
        }

        reportProjectUnsaved(juce::String(saved.error().message));
    }

    // No panel exists yet to hold a message, so the title bar carries it: it is
    // the only surface the application has, and a loss the user never sees is
    // worse than a title that is ugly.
    void reportProjectUnsaved(const juce::String& reason)
    {
        const auto waiting = store_ != nullptr ? static_cast<int>(store_->pendingRows()) : 0;
        const auto said =
            waiting > 0 ? counted(waiting, tr("action non enregistrée"), tr("actions non enregistrées")) +
                              juce::String::fromUTF8(domain::colon().c_str()) + reason
                        : juce::String{tr("non enregistré : {1}", reason)};
        if (titleBar_ != nullptr)
            titleBar_->setStatus(said, true);
        if (window_ != nullptr)
            window_->setName(getApplicationName() + " - " + said);

        if (unsavedReported_)
            return;

        unsavedReported_ = true;
        juce::Logger::writeToLog("project not saved: " + reason);

        // Once per episode, more than a title:
        // the person keeps working, and must know the disk no longer follows.
        showAlert(tr("Le projet ne s'enregistre plus"),
                  tr("Proof Studio n'arrive plus à écrire le projet sur le disque ({1}). Ton travail est "
                     "gardé en mémoire et réessayé toutes les 5 secondes ; la barre du haut dit combien "
                     "d'actions attendent. Ne quitte pas sans l'avoir enregistré : à la fermeture, Proof "
                     "Studio te demandera quoi en faire.",
                     reason),
                  {tr("Compris")},
                  {});
    }

    void reportProjectHealthy(std::size_t caughtUp)
    {
        if (!unsavedReported_)
            return;

        unsavedReported_ = false;
        juce::Logger::writeToLog("project saved again: " + juce::String{static_cast<int>(caughtUp)} +
                                 " rows caught up");
        if (window_ != nullptr)
            window_->setName(getApplicationName());
        if (titleBar_ != nullptr)
            titleBar_->setStatus(
                tr("Enregistré de nouveau : {1}",
                   counted(static_cast<int>(caughtUp), tr("action rattrapée"), tr("actions rattrapées"))),
                false);
    }

    // "1 action rattrapée", "3 actions rattrapées".
    [[nodiscard]] static juce::String counted(int count, const juce::String& one, const juce::String& many)
    {
        return juce::String{count} + " " + (count > 1 ? many : one);
    }

    // --project "<path to a .dawproj folder>". Without it, the application
    // opens the same default project every time, which is what a first launch
    // needs and what --demo relies on.
    // Where what was learned is kept: beside the settings, and inside the
    // run's own folder for a verification or a bench (LearningFolder.h), so
    // a scripted run never teaches the person's generator nor reads what it
    // learned.
    [[nodiscard]] static juce::File learningFolderFromCommandLine(const juce::String& commandLine)
    {
        std::vector<std::string> words;
        for (const auto& token : juce::StringArray::fromTokens(commandLine, true))
            words.push_back(token.unquoted().toStdString());
        if (const auto own = ui::throwawayLearning(words); own.has_value())
            return juce::File::getCurrentWorkingDirectory()
                .getChildFile(juce::String::fromUTF8(own->c_str()))
                .getChildFile("appris");
        return ui::StyleLearning::defaultFolder();
    }

    // Where separations are kept: the person's cache, or, for a verification,
    // a folder of its own inside the run's, so a run never hits a cache an
    // earlier run filled, nor fills the person's.
    [[nodiscard]] static juce::File soundsCacheFromCommandLine(const juce::String& commandLine)
    {
        const auto tokens = juce::StringArray::fromTokens(commandLine, true);
        for (int index = 0; index < tokens.size() - 1; ++index)
            if (tokens[index].startsWith("--verify"))
                return juce::File{tokens[index + 1].unquoted()}.getChildFile("cache-sons");
        return SoundService::defaultCache();
    }

    [[nodiscard]] static juce::File stemsCacheFromCommandLine(const juce::String& commandLine)
    {
        const auto tokens = juce::StringArray::fromTokens(commandLine, true);
        for (int index = 0; index < tokens.size() - 1; ++index)
        {
            if (tokens[index].startsWith("--verify"))
                return juce::File{tokens[index + 1].unquoted()}.getChildFile("cache-stems");
        }
        return StemSession::defaultCache();
    }

    // The push-to-talk's transcriber: the model, or in a verification the
    // table of what it heard on the test set (no weights), unless
    // --voix-transcripteur parakeet asks for the model.
    [[nodiscard]] static juce::File voiceReplayFromCommandLine(const juce::String& commandLine)
    {
        const auto tokens = juce::StringArray::fromTokens(commandLine, true);
        const auto asked = tokens.indexOf("--voix-transcripteur");
        if (asked >= 0 && asked + 1 < tokens.size() && tokens[asked + 1].unquoted() == "parakeet")
            return {};
        // --materiel <folder>: the test set given from outside, for an
        // installed application that does not ship it (--verify-demo).
        if (const auto material = argumentAfter(commandLine, "--materiel"); material.isNotEmpty())
            return juce::File{material}.getChildFile("parakeet-entendu.json");
        for (const auto& token : tokens)
            if (token.startsWith("--verify"))
                return CopilotBridge::servicesFolder()
                    .getChildFile("tests")
                    .getChildFile("voix")
                    .getChildFile("parakeet-entendu.json");
        return {};
    }

    // --stems-model fake: the separator of the CI, band filters, no model. A
    // verification runs it unless it names another: only --verify-stems
    // separates with a model, which it downloads the first time.
    [[nodiscard]] static std::string stemsModelFromCommandLine(const juce::String& commandLine)
    {
        const auto tokens = juce::StringArray::fromTokens(commandLine, true);
        for (int index = 0; index < tokens.size() - 1; ++index)
        {
            if (tokens[index] == "--stems-model")
                return tokens[index + 1].unquoted().toStdString();
        }
        for (const auto& token : tokens)
        {
            if (token.startsWith("--verify") && token != "--verify-stems")
                return "fake";
        }
        return {};
    }

    // A verification, or a launch that writes a project of its own (the
    // demonstration) or works on the one given (--mix-once, --ask-once).
    [[nodiscard]] static bool checksOrMakes(const juce::String& commandLine)
    {
        for (const auto& token : juce::StringArray::fromTokens(commandLine, true))
        {
            if (token.startsWith("--verify") || token == "--fabriquer-demonstration" ||
                token == "--mix-once" || token == "--mix-file" || token == "--ask-once" ||
                token == "--ask-file" || token == "--beat-file")
                return true;
        }
        return false;
    }

    [[nodiscard]] juce::File projectFolderFromCommandLine(const juce::String& commandLine)
    {
        const auto tokens = juce::StringArray::fromTokens(commandLine, true);
        for (int index = 0; index < tokens.size() - 1; ++index)
        {
            if (tokens[index] == "--project")
                return juce::File{tokens[index + 1].unquoted()};
        }
        if (tokens.contains("--demonstration"))
            if (const auto shown = demonstrationProject(); shown != juce::File{})
                return shown;

        return untitledToOpen(untitledFolder(commandLine));
    }

    // Where a "Sans titre" is made: a verification's in its own folder, never in the person's Documents
    // (a run without --project, or one whose project was refused, left one there).
    [[nodiscard]] juce::File untitledFolder(const juce::String& commandLine) const
    {
        if (const auto settings = verificationSettingsFolder(commandLine); settings != juce::File{})
            return settings.getParentDirectory();
        return projectsFolder();
    }

    // A launch with no project names opens a new one, as FL does:
    // until then it reopened "Sans titre", which kept everything done in
    // it. The last "Sans titre" in which nothing was done but
    // its start is reopened rather than another made beside it.
    [[nodiscard]] static juce::File untitledToOpen(const juce::File& folder)
    {
        // In either language: who changes it finds the last one again.
        auto untitled = folder.findChildFiles(
            juce::File::findDirectories, false, "Sans titre*.dawproj;Untitled*.dawproj");
        std::sort(untitled.begin(),
                  untitled.end(),
                  [](const juce::File& a, const juce::File& b)
                  { return a.getCreationTime() > b.getCreationTime(); });
        if (!untitled.isEmpty() && untouchedProject(untitled.getFirst()))
            return untitled.getFirst();
        return folder.getNonexistentChildFile(tr("Sans titre"), ".dawproj");
    }

    // The mark its store keeps: the whole journal of the last
    // "Sans titre" is no longer replayed only to learn that it is empty.
    [[nodiscard]] static bool untouchedProject(const juce::File& folder)
    {
        const persistence::ProjectFolder project{pathOf(folder)};
        if (!fileOf(project.databaseFile()).existsAsFile())
            return false;
        auto store = persistence::ProjectStore::open(project);
        if (!store)
            return false;
        const bool untouched = !store.value()->touched();
        static_cast<void>(store.value()->close());
        return untouched;
    }

    // Whether the history begins with the song of the demonstration, written by
    // --fabriquer-demonstration as one group (DemoProject.cpp).
    [[nodiscard]] bool startsWithDemonstration() const
    {
        const auto journal = bus_.journal();
        if (journal.empty())
            return false;
        const auto first = domain::CommandEnvelope::fromValue(journal.front());
        if (!first.ok() || !first.value().group.has_value())
            return false;
        // Written in the language that made it (--langue), whatever this screen speaks.
        const auto& label = first.value().group->label;
        return label == "la démonstration" || label == "the demo";
    }

    // Opens the folder, rebuilds the state from the journal, and reports what
    // it replayed. A project that fails to open stops the launch: opening a
    // project half-way and letting the user work on it would write a journal
    // on top of a state that is not the one on disk.
    [[nodiscard]] bool openProject(const juce::File& folder)
    {
        auto store = persistence::ProjectStore::open(persistence::ProjectFolder{pathOf(folder)});
        if (!store)
            return refuse(folder, juce::String(store.error().message));

        store_ = std::move(store).value();
        contentStore_ = std::make_unique<engine::ContentStore>(fileOf(store_->folder().blobsFolder()));

        auto report = store_->replayInto(bus_);
        if (!report)
        {
            static_cast<void>(store_->close());
            store_.reset();
            contentStore_.reset();
            return refuse(folder, juce::String(report.error().message));
        }

        // The project's bin, filled by « Ranger le projet » in an earlier
        // session, is emptied now: a file a row names again is
        // put back first.
        sessionStart_ = std::filesystem::file_time_type::clock::now();
        if (const auto emptied = store_->emptyBin(); !emptied)
            juce::Logger::writeToLog(juce::String::fromUTF8(("tidy: " + emptied.error().message).c_str()));
        else if (emptied.value() > 0)
            juce::Logger::writeToLog("tidy: " + juce::String(static_cast<int>(emptied.value())) +
                                     " files deleted from the bin");

        // The demonstration: its song is one entry of history,
        // and a Ctrl+Z too many in front of an audience took the whole song
        // away. Opened, the song is where the history starts; what is done
        // after it stays undoable until the project is closed.
        emptyAtOpen_ = report.value().rows == 0;
        demonstration_ = startsWithDemonstration();
        if (demonstration_)
        {
            bus_.clearHistory();
            juce::Logger::writeToLog(
                juce::String::fromUTF8("démonstration : son historique commence au morceau"));
        }

        if (crashGuard_ != nullptr)
            crashGuard_->sessionOpened(folder);

        juce::Logger::writeToLog("project " + juce::String::fromUTF8(store_->folder().name().c_str()) + ": " +
                                 juce::String(static_cast<int>(report.value().commands)) +
                                 " commands replayed, " +
                                 juce::String(static_cast<int>(report.value().undone)) + " undone");
        return true;
    }

    // A project that does not open: this process
    // was built around it and cannot go on, so it hands over to one opened on
    // a new project, which says why (--projet-refuse). A process already
    // handed over to quits as before: handing over again could loop.
    bool refuse(const juce::File& folder, const juce::String& why)
    {
        juce::Logger::writeToLog("project not opened: " + why);
        const auto commandLine = getCommandLineParameters();
        if (!commandLine.contains("--projet-refuse"))
        {
            refusedProject_ = folder;
            const auto checks = argumentAfter(commandLine, "--verify-refus");
            relaunchProject_ =
                checks.isNotEmpty()
                    ? juce::File::getCurrentWorkingDirectory().getChildFile(checks).getNonexistentChildFile(
                          tr("Sans titre"), ".dawproj")
                    : untitledToOpen(untitledFolder(commandLine));
        }
        setApplicationReturnValue(1);
        quit();
        return false;
    }

    struct Refusal
    {
        juce::String why;
        bool canCopy{false};
    };

    // Why a project does not open, in one sentence for the person; tried
    // again on a bus of its own, never on this process's.
    [[nodiscard]] static Refusal refusalOf(const juce::File& folder)
    {
        const auto name = juce::String{domain::quoted(folder.getFileNameWithoutExtension().toStdString())};
        auto store = persistence::ProjectStore::open(persistence::ProjectFolder{pathOf(folder)});
        if (!store)
        {
            const juce::String message{store.error().message};
            if (message.contains("newer version"))
                return {tr("{1} a été écrit par une version plus récente de Proof Studio (schéma {2}, "
                           "celle-ci lit jusqu'au schéma {3}) : ouvre-le avec cette version-là.",
                           name,
                           message.fromFirstOccurrenceOf("(schema ", false, false).getIntValue(),
                           static_cast<int>(persistence::ProjectStore::schemaVersion))};
            return {tr("{1} ne se lit pas : son fichier project.db est abîmé, ou n'est pas celui d'un projet "
                       "Proof Studio.",
                       name)};
        }

        domain::ProjectState state;
        domain::CommandRegistry registry{domain::CommandRegistry::withBuiltinCommands()};
        domain::CommandBus bus{state, registry};
        const bool replayed = store.value()->replayInto(bus).ok();
        const auto row = store.value()->unreadableRow();
        const auto rows = store.value()->rowCount();
        static_cast<void>(store.value()->close());
        if (replayed)
            return {tr("{1} s'est ouvert cette fois-ci : ouvre-le de nouveau.", name)};
        if (row <= 0)
            return {tr("{1} ne se lit pas : son historique ne se relit pas.", name)};
        return {tr("{1} ne se relit plus à partir de l'action {2} sur {3} de son historique.",
                   name,
                   static_cast<int>(row),
                   static_cast<int>(rows)),
                row > 1};
    }

    // The window of the process handed over to: why, and a copy read up to
    // the last readable action when there is one.
    void tellRefusal(const juce::File& folder)
    {
        const auto refusal = refusalOf(folder);
        const auto name = juce::String{domain::quoted(folder.getFileNameWithoutExtension().toStdString())};
        juce::String message =
            tr("{1}\n\nUn projet neuf est ouvert à sa place ; {2} n'est pas modifié.", refusal.why, name);
        juce::StringArray buttons;
        if (refusal.canCopy)
        {
            message << juce::String{tr(" La copie est un autre dossier, l'original reste tel quel.")};
            buttons.add(tr("Ouvrir une copie jusqu'à la dernière action lisible"));
        }
        buttons.add(tr("Fermer"));
        lastRefusal_ = message;
        juce::Logger::writeToLog("refused: " + refusal.why);
        showAlert(tr("Le projet ne s'ouvre pas"),
                  message,
                  buttons,
                  [this, folder, canCopy = refusal.canCopy](int chosen)
                  {
                      if (canCopy && chosen == 1)
                          openReadableCopy(folder);
                  });
    }

    // A copy of the folder beside it, its journal kept up to the last entry
    // that replays; the original is never written.
    void openReadableCopy(const juce::File& folder)
    {
        const auto copy = folder.getParentDirectory().getNonexistentChildFile(
            tr("{1} (copie lisible)", folder.getFileNameWithoutExtension()), ".dawproj");
        if (!folder.copyDirectoryTo(copy))
        {
            tell(tr("Ouvrir une copie"), tr("La copie n'a pas pu être écrite à côté de l'original."));
            return;
        }

        auto store = persistence::ProjectStore::open(persistence::ProjectFolder{pathOf(copy)});
        auto kept = store ? store.value()->keepReadable() : domain::Result<std::size_t>{store.error()};
        if (store)
            static_cast<void>(store.value()->close());
        if (!kept)
        {
            tell(tr("Ouvrir une copie"), tr("La copie ne se relit pas non plus : {1}", kept.error().message));
            return;
        }

        juce::Logger::writeToLog(juce::String::fromUTF8("copie lisible : ") + copy.getFullPathName() + ", " +
                                 juce::String(static_cast<int>(kept.value())) +
                                 juce::String::fromUTF8(" lignes illisibles laissées de côté"));
        readableCopy_ = copy;
        // A check reads the copy where it is; a person goes on in it.
        if (verification_ == nullptr)
            switchTo(copy);
    }

    void closeProject()
    {
        if (store_ == nullptr)
            return;

        store_->stopRecording();
        if (const auto closed = store_->close(); !closed)
            juce::Logger::writeToLog("project not saved: " + juce::String(closed.error().message));
        else if (crashGuard_ != nullptr)
            crashGuard_->sessionClosed();

        store_.reset();
    }

    // --verify… "<folder>": the engine's settings in <folder>/reglages-machine,
    // a copy of this machine's taken once, so the verification plays on the
    // same card with the same plugins and writes nothing back. Nothing when
    // the process is not a verification.
    [[nodiscard]] juce::File verificationSettingsFolder(const juce::String& commandLine) const
    {
        const auto tokens = juce::StringArray::fromTokens(commandLine, true);
        for (int index = 0; index < tokens.size() - 1; ++index)
        {
            if (!tokens[index].startsWith("--verify"))
                continue;
            return copiedSettings(juce::File::getCurrentWorkingDirectory()
                                      .getChildFile(tokens[index + 1].unquoted())
                                      .getChildFile("reglages-machine"));
        }
        return {};
    }

    // The verification's folder, or --reglages "<folder>": a script
    // that drives the application without being a verification, such as
    // scripts/verify-quit.ps1, keeps this machine's settings untouched too.
    // --reglages alone does not make a verification: the buffer and the
    // driver stay refused.
    [[nodiscard]] juce::File throwawaySettingsFolder(const juce::String& commandLine) const
    {
        const auto tokens = juce::StringArray::fromTokens(commandLine, true);
        if (const auto at = tokens.indexOf("--reglages"); at >= 0 && at + 1 < tokens.size())
            return copiedSettings(
                juce::File::getCurrentWorkingDirectory().getChildFile(tokens[at + 1].unquoted()));
        return verificationSettingsFolder(commandLine);
    }

    // Windows' audio service, asked before the card opens. --service-
    // audio-muet <seconds> (--verify-ouverture) makes it silent that long
    // from the start, simulated, with settings of the check's own only.
    [[nodiscard]] engine::AudioService::Question audioServiceQuestion(const juce::String& commandLine) const
    {
        const auto silent = argumentAfter(commandLine, "--service-audio-muet").getIntValue();
        if (silent <= 0 || throwawaySettingsFolder(commandLine) == juce::File{})
            return engine::AudioService::ask;
        juce::Logger::writeToLog(juce::String::fromUTF8("verify: le service audio de Windows muet ") +
                                 juce::String(silent) + juce::String::fromUTF8(" s (simulé)"));
        const auto until = juce::Time::getMillisecondCounterHiRes() + silent * 1000.0;
        return [until]
        {
            while (juce::Time::getMillisecondCounterHiRes() < until)
                juce::Thread::sleep(50);
            engine::AudioService::ask();
        };
    }

    // A copy of this machine's settings, taken once in `folder`.
    [[nodiscard]] juce::File copiedSettings(const juce::File& folder) const
    {
        folder.createDirectory();
        const auto personal = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                                  .getChildFile(storageName);
        for (const auto* name : {"Settings.xml", "plugins.xml"})
        {
            const auto copy = folder.getChildFile(name);
            if (!copy.existsAsFile() && personal.getChildFile(name).existsAsFile())
                personal.getChildFile(name).copyFileTo(copy);
        }
        return folder;
    }

    // --tampon <samples> and --pilote partage|basse-latence|exclusif, for a
    // verification only: the card opened with that buffer, in that driver
    // or, without --pilote, the first that offers it — the current one,
    // Low Latency Mode, the exclusive mode. Said in daw.log.
    void applyBufferFromCommandLine(const juce::String& commandLine)
    {
        const auto tokens = juce::StringArray::fromTokens(commandLine, true);
        const auto bufferAt = tokens.indexOf("--tampon");
        const auto driverAt = tokens.indexOf("--pilote");
        if ((bufferAt < 0 || bufferAt + 1 >= tokens.size()) &&
            (driverAt < 0 || driverAt + 1 >= tokens.size()))
            return;
        if (verificationSettingsFolder(commandLine) == juce::File{})
        {
            juce::Logger::writeToLog(
                juce::String::fromUTF8("audio: --tampon et --pilote refusés hors d'une vérification"));
            return;
        }
        auto& audio = engineHost_->audio();
        const auto now = audio.current();

        juce::StringArray types{now.type,
                                juce::String{domain::live::lowLatencyDriver.data()},
                                juce::String{domain::live::exclusiveDriver.data()}};
        if (driverAt >= 0 && driverAt + 1 < tokens.size())
        {
            const auto name = tokens[driverAt + 1];
            const auto* type = name == "partage"         ? domain::live::sharedDriver.data()
                               : name == "basse-latence" ? domain::live::lowLatencyDriver.data()
                               : name == "exclusif"      ? domain::live::exclusiveDriver.data()
                                                         : nullptr;
            if (type == nullptr)
            {
                juce::Logger::writeToLog("audio: --pilote " + name + " : inconnu");
                return;
            }
            types = juce::StringArray{juce::String{type}};
        }
        const auto wanted =
            bufferAt >= 0 && bufferAt + 1 < tokens.size() ? tokens[bufferAt + 1].getIntValue() : 0;
        for (const auto& type : types)
        {
            const auto sizes = audio.buffers(type, now.output);
            const auto size = wanted > 0 ? wanted : domain::live::closestBuffer(sizes, now.buffer);
            if (std::find(sizes.begin(), sizes.end(), size) == sizes.end())
                continue;
            audio.apply({type, now.output, size});
            return;
        }
        juce::Logger::writeToLog(juce::String::fromUTF8("audio: aucun pilote n'offre ce réglage"));
    }

    // --layout "<path to a .layout file>"
    [[nodiscard]] static juce::String layoutFromCommandLine(const juce::String& commandLine)
    {
        const auto tokens = juce::StringArray::fromTokens(commandLine, true);
        for (int index = 0; index < tokens.size() - 1; ++index)
        {
            if (tokens[index] == "--layout")
                return juce::File::getCurrentWorkingDirectory()
                    .getChildFile(tokens[index + 1].unquoted())
                    .getFullPathName();
        }
        return {};
    }

    // --demo --plugin "<path to a .vst3 or a .clap>"
    [[nodiscard]] static juce::String pluginPathFromCommandLine(const juce::String& commandLine)
    {
        const auto tokens = juce::StringArray::fromTokens(commandLine, true);
        for (int index = 0; index < tokens.size() - 1; ++index)
        {
            if (tokens[index] == "--plugin")
                return tokens[index + 1].unquoted();
        }
        return {};
    }

    void scanPlugins()
    {
        auto& catalogue = engineHost_->catalogue();
        const auto report = catalogue.scan();

        juce::Logger::writeToLog("plugin scan: " + juce::String(report.scanned) + " files, " +
                                 juce::String(report.added) + " added, " + juce::String(report.blacklisted) +
                                 " blacklisted, " + juce::String(catalogue.descriptions().size()) +
                                 " known in total");

        if (const auto saved = catalogue.save(); !saved)
            juce::Logger::writeToLog("plugin list not saved: " + juce::String(saved.error().message));
    }

    // Inserts the plugin at the given path on the track, through the bus. The
    // identifier comes from the catalogue, never from apply().
    [[nodiscard]] bool insertPlugin(domain::TrackId trackId, const juce::String& path)
    {
        auto& catalogue = engineHost_->catalogue();

        // One file, scanned on demand: a --demo run should not have to wait for
        // every plugin on the machine.
        for (auto* format : engineHost_->engine().getPluginManager().pluginFormatManager.getFormats())
        {
            if (format == nullptr || !engine::PluginCatalogue::isHostedFormat(format->getName()))
                continue;

            juce::OwnedArray<juce::PluginDescription> found;
            format->findAllTypesForFile(found, path);

            for (auto* description : found)
            {
                if (description == nullptr)
                    continue;

                engineHost_->engine().getPluginManager().knownPluginList.addType(*description);

                domain::PluginInstance instance{};
                instance.id = domain::PluginId::generate();
                instance.ref = engine::PluginCatalogue::refFor(*description);

                if (!bus_.execute(std::make_unique<domain::InsertPlugin>(trackId, instance, 0)))
                    return false;

                juce::Logger::writeToLog("demo: hosting " + description->name + " (" +
                                         description->pluginFormatName + ")");

                rack_->openWhenReady(instance.id);
                return true;
            }
        }

        juce::Logger::writeToLog("demo: no VST3 or CLAP plugin found at " + path);
        static_cast<void>(catalogue);
        return false;
    }

    // One track, one MIDI clip, three notes, playback. Everything goes through
    // the bus, so this is exactly what the UI will do later. With --plugin, the
    // notes are played by the user's own plugin instead of the built-in synth.
    void playDemo(const juce::String& pluginPath)
    {
        const auto trackId = domain::TrackId::generate();
        if (!bus_.execute(std::make_unique<domain::AddTrack>(trackId, "Demo")))
            return;

        if (pluginPath.isNotEmpty())
            static_cast<void>(insertPlugin(trackId, pluginPath));

        const auto clipId = domain::ClipId::generate();
        if (!bus_.execute(std::make_unique<domain::CreateMidiClip>(trackId, clipId, 0.0, 4.0)))
            return;

        // A C major arpeggio, one note per beat.
        int beat = 0;
        for (const int pitch : {60, 64, 67})
        {
            domain::Note note{};
            note.id = domain::NoteId::generate();
            note.pitch = pitch;
            note.velocity = 100;
            note.startBeats = static_cast<double>(beat);
            note.lengthBeats = 1.0;
            ++beat;

            if (!bus_.execute(std::make_unique<domain::AddNote>(clipId, note)))
                return;
        }

        for (const auto& missing : projector_->missingPlugins())
            juce::Logger::writeToLog("demo: plugin missing on this machine: " + juce::String(missing));

        if (bus_.execute(std::make_unique<domain::TransportPlay>()))
            juce::Logger::writeToLog("demo: transport running, 3 notes on track " +
                                     juce::String(trackId.toString()));
    }

    domain::ProjectState state_;
    domain::CommandRegistry registry_{domain::CommandRegistry::withBuiltinCommands()};
    domain::CommandBus bus_{state_, registry_};
    std::unique_ptr<persistence::ProjectStore> store_;
    std::unique_ptr<ui::StyleLearning> learning_;
    domain::ObserverToken learningToken_{};
    std::unique_ptr<SongHint> songHint_;
    domain::ObserverToken songHintToken_{};
    bool unsavedReported_{false};
    int ticks_{0};
    // The person chose to leave the actions that wait behind, or they were
    // written into a copy: quitting no longer asks.
    bool leavePending_{false};
    // The close asked during an export: it waits for the end, or leaves the export.
    bool quitAfterExport_{false};
    bool leaveExport_{false};
    std::unique_ptr<engine::ContentStore> contentStore_;
    std::unique_ptr<engine::EngineHost> engineHost_;
    std::unique_ptr<engine::ProjectProjector> projector_;
    std::unique_ptr<engine::ParameterBridge> bridge_;
    std::unique_ptr<engine::PluginProbe> pluginProbe_;
    std::unique_ptr<juce::FileLogger> logger_;
    std::unique_ptr<StallWatch> stallWatch_;
    // Declared after the engine's host: gone before it at the end.
    std::unique_ptr<engine::WaveTables> waveTables_;
    // When this session opened its project: « Ranger » leaves what it wrote since.
    std::filesystem::file_time_type sessionStart_{std::filesystem::file_time_type::clock::now()};
    About about_;
    // The scale the piano roll lights, and the height of its rows: kept with this machine's settings,
    // in the layout file (a verification has its own copy of it).
    class RollScaleSetting final : public ui::RollScaleHost
    {
    public:
        explicit RollScaleSetting(std::function<juce::PropertiesFile*()> settings)
            : settings_(std::move(settings))
        {
        }
        [[nodiscard]] std::string choice() const override
        {
            const auto* kept = settings_();
            return kept != nullptr ? kept->getValue("roll.scale").toStdString() : std::string{};
        }
        void setChoice(const std::string& text) override
        {
            if (auto* kept = settings_(); kept != nullptr)
            {
                kept->setValue("roll.scale", juce::String(text));
                static_cast<void>(kept->saveIfNeeded());
            }
        }
        [[nodiscard]] int rowHeight() const override
        {
            const auto* kept = settings_();
            return kept != nullptr ? kept->getIntValue("roll.row") : 0;
        }
        void setRowHeight(int height) override
        {
            if (auto* kept = settings_(); kept != nullptr)
            {
                kept->setValue("roll.row", height);
                static_cast<void>(kept->saveIfNeeded());
            }
        }
        [[nodiscard]] int velocityHeight() const override
        {
            const auto* kept = settings_();
            return kept != nullptr ? kept->getIntValue("roll.velocity") : 0;
        }
        void setVelocityHeight(int height) override
        {
            if (auto* kept = settings_(); kept != nullptr)
            {
                kept->setValue("roll.velocity", height);
                static_cast<void>(kept->saveIfNeeded());
            }
        }
        [[nodiscard]] std::string magnet(bool roll) const override
        {
            const auto* kept = settings_();
            return kept != nullptr ? kept->getValue(roll ? "roll.snap" : "canvas.snap").toStdString()
                                   : std::string{};
        }
        void setMagnet(bool roll, const std::string& key) override
        {
            if (auto* kept = settings_(); kept != nullptr)
            {
                kept->setValue(roll ? "roll.snap" : "canvas.snap", juce::String::fromUTF8(key.c_str()));
                static_cast<void>(kept->saveIfNeeded());
            }
        }

    private:
        std::function<juce::PropertiesFile*()> settings_;
    };
    RollScaleSetting rollScale_{[this] { return layoutSettings_.get(); }};
    // The transport's position in bars or in time, kept the same way.
    class PositionReadoutSetting final : public ui::PositionReadoutHost
    {
    public:
        explicit PositionReadoutSetting(std::function<juce::PropertiesFile*()> settings)
            : settings_(std::move(settings))
        {
        }
        [[nodiscard]] bool inSeconds() const override
        {
            const auto* kept = settings_();
            return kept != nullptr && kept->getValue("transport.position") == "temps";
        }
        void setInSeconds(bool seconds) override
        {
            if (auto* kept = settings_(); kept != nullptr)
            {
                kept->setValue("transport.position", seconds ? "temps" : "mesures");
                static_cast<void>(kept->saveIfNeeded());
            }
        }

    private:
        std::function<juce::PropertiesFile*()> settings_;
    };
    PositionReadoutSetting positionReadout_{[this] { return layoutSettings_.get(); }};
    // The Mixer's « Tranches » view, off unless this machine asked for it.
    ui::MixerStripsHost mixerStrips_;
    // The Proof panel: what is chosen, the trial in the canvas, and what
    // was kept, counted with this machine's settings (a verification has its own).
    ui::ProofDesk proofDesk_;
    // The model of notes the suite asks, when one is chosen: outlives the
    // canvases that hold its sources.
    std::unique_ptr<NotesService> notes_;
    // The suite in grey: its switch and its count, with this machine's settings.
    ui::SuiteHost suite_;
    std::unique_ptr<ApiKey> apiKey_;
    RunPodKey runPodKey_;        // the remote singer's
    juce::String keySaid_;       // what the last Clé d'API window did, for a check
    juce::String singerKeySaid_; // what the last Clé du chant window did, for a check
    std::shared_ptr<int> alive_ = std::make_shared<int>(0); // a key's answer that comes after the end drops
    int keysAsked_{0}; // the keys typed and asked to Anthropic, on this thread
    std::unique_ptr<ui::DawLookAndFeel> lookAndFeel_;
    ui::PanelRegistry panelRegistry_{ui::PanelRegistry::withBuiltinPanels()};
    ui::ProjectObserver projectObserver_;
    ui::Selection selection_;
    ui::History history_;
    std::unique_ptr<LivePlay> livePlay_;
    std::unique_ptr<SoundCard> soundCard_;
    std::unique_ptr<FluxSource> flux_;
    std::unique_ptr<EditClock> clock_;
    std::unique_ptr<LevelMonitor> levels_;
    ui::Clipboard clipboard_;
    std::unique_ptr<Listening> listening_;
    std::unique_ptr<WorkspaceSwitch> switch_;
    std::unique_ptr<CopilotBridge> copilot_;
    std::unique_ptr<McpDoor> mcpDoor_; // Claude's door; it asks copilot_
    // « Montre-moi »: over the whole window, above the pages and the bar.
    std::unique_ptr<GuideView> guide_;
    std::unique_ptr<NextCardView> nextCard_;
    ui::guide::Offer refusedOffer_{ui::guide::Offer::none}; // « Plus tard »
    std::unique_ptr<VoiceInput> voiceInput_;
    std::unique_ptr<MixSession> mixSession_;
    std::unique_ptr<SongMeasure> songMeasure_;
    std::unique_ptr<StemSession> stemSession_;
    std::unique_ptr<DirectionSession> directionSession_;
    std::unique_ptr<BaseSession> baseSession_;
    std::unique_ptr<SoundService> sounds_; // after the window: its card closes the model
    std::unique_ptr<TerminalSession> terminal_;
    juce::String layoutArgument_;
    std::unique_ptr<PluginRack> rack_;
    // The project opened is the demonstration (its history then starts at
    // the song, and it opens on it in SONG): known before the history is
    // cleared, which empties what startsWithDemonstration() reads.
    bool demonstration_{false};
    bool emptyAtOpen_{false};
    juce::File refusedProject_;
    juce::File readableCopy_;
    std::unique_ptr<TransportSync> transportSync_;
    std::unique_ptr<PlaybackProbe> probe_;
    std::unique_ptr<juce::PropertiesFile> layoutSettings_;
    // --theme given (a verification, a capture): the menu ticks the theme shown, not the one kept.
    bool themeForced_{false};
    std::unique_ptr<SampleLibrary> sampleLibrary_;
    std::unique_ptr<KitSession> kitSession_;
    std::unique_ptr<BusSession> busSession_;
    ui::WorkspaceView* view_{nullptr};
    std::unique_ptr<Verification> verification_;
    std::unique_ptr<MixOnce> mixOnce_;
    std::unique_ptr<MixFile> mixFile_;
    std::unique_ptr<BeatFile> beatFile_;
    std::unique_ptr<AskOnce> askOnce_;
    std::unique_ptr<juce::StreamingSocket> quitTrialClient_; // --essai-fermeture confirmation
    std::unique_ptr<WaitCardView> waitCard_;                 // before the exporter, which shows on it
    std::unique_ptr<SongExporter> exporter_;
    ui::TitleBarView* titleBar_{nullptr};
    std::unique_ptr<juce::FileChooser> chooser_;
    std::optional<juce::File> relaunchProject_;
    bool installed_{false}; // the Python shipped beside the executable: the installed application
    std::unique_ptr<CrashGuard> crashGuard_;
    std::optional<CrashGuard::Previous> previousSession_;
    juce::File reopenAsked_;     // a check's « Rouvrir », instead of a relaunch
    juce::String bypassModule_;  // the plugin to bypass in the project relaunched
    juce::String bypassAtStart_; // --contourner, read at start
    juce::String lastWorkspace_;
    bool workshop_{false};
    juce::String lastRefusal_;
    // Before the main window: the canvases in it undock from it as they go.
    RollWindows rollWindows_;
    SampleWindows sampleWindows_;
    std::unique_ptr<MainWindow> window_;
};

} // namespace daw::app

START_JUCE_APPLICATION(daw::app::Application)
