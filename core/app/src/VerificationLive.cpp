// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "AudioTake.h"
#include "LivePlay.h"
#include "NativeWindowFacts.h"
#include "PluginRack.h"
#include "RawKeyboard.h"
#include "Verification.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/live/TypingKeyboard.h"
#include "daw/domain/serialization/Json.h"
#include "daw/engine/ClapPluginFormat.h"
#include "daw/engine/Isolation.h"
#include "daw/engine/LiveInput.h"
#include "daw/ui/model/Magnet.h"
#include "daw/ui/panels/AudioPanel.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/ChannelRackPanel.h"
#include "daw/ui/panels/InsertSlots.h"
#include "daw/ui/panels/MixerPanel.h"
#include "daw/ui/panels/TransportPanel.h"

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// After windows.h: GetProcessMemoryInfo, from kernel32 since PSAPI 2.
#include <psapi.h>
#endif

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

// --verify-jeu: playing live and recording, without a keyboard plugged
// in. The keys are pressed the way the keyboard thread presses them — a scan
// code into the TypingKeyboard, a message into the router as a MIDI input
// would —, at instants of the input clock; what they play is measured where
// it is heard, on the meters of the tracks; a take is read in the project.
//
// Except at its end: a real Shift + right arrow on picked notes, Shift read with
// its key; then an isolated instrument, its host's window in
// front, played by a real key that Windows hands to Raw Input. The machine
// must be free for them, as for the steps « à la main ».
//
// What it does not prove, before that end: Raw Input itself (Windows hands the scan codes),
// a MIDI keyboard really unplugged (the router's release is what an unplug
// runs), the sound reaching the ear on the beat (the card's latency is the
// one it declares; a loopback cable proves it, in the phase of trials).

namespace daw::app
{
namespace
{

constexpr double heardDb = -60.0;
constexpr double silentDb = -90.0;
constexpr int sim = domain::live::Router::simulation;
constexpr int scanW = 0x2C; // the C of the bottom row
// Shift on the left, and the right arrow (« extended »), set 1.
constexpr int scanLeftShift = 0x2A;
constexpr int scanRightArrow = 0x4D;
// The canvas's step aside with Shift and an arrow: a sixteenth.
constexpr double gridStep = 0.25;
// How long the message thread is held after real keys, for Windows to take
// them all before the thread reads the first.
constexpr int heldMs = 250;

std::string fixed(double value, int decimals = 2)
{
    return juce::String(value, decimals).toStdString();
}

// A real key, by its place, through Windows: what Raw Input reads.
void pressByScanCode(int scanCode, bool down)
{
#if JUCE_WINDOWS
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wScan = static_cast<WORD>(scanCode);
    input.ki.dwFlags = KEYEVENTF_SCANCODE | (down ? 0u : static_cast<DWORD>(KEYEVENTF_KEYUP));
    SendInput(1, &input, sizeof(INPUT));
#else
    juce::ignoreUnused(scanCode, down);
#endif
}

// A host ended from outside, as a crash of the plugin would end it.
void endProcess(std::uint32_t process)
{
#if JUCE_WINDOWS
    if (const auto handle = OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(process));
        handle != nullptr)
    {
        TerminateProcess(handle, 3);
        CloseHandle(handle);
    }
#else
    juce::ignoreUnused(process);
#endif
}

// What a plugin's host holds in memory: its own, and in the working set.
std::string memoryOf(std::uint32_t process)
{
#if JUCE_WINDOWS
    std::string said = "processus introuvable";
    if (const auto handle =
            OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(process));
        handle != nullptr)
    {
        PROCESS_MEMORY_COUNTERS_EX counters{};
        counters.cb = sizeof(counters);
        if (GetProcessMemoryInfo(
                handle, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)))
            said = std::to_string(counters.PrivateUsage / (1024 * 1024)) + " Mo à lui, " +
                   std::to_string(counters.WorkingSetSize / (1024 * 1024)) + " Mo en mémoire vive";
        CloseHandle(handle);
    }
    return said;
#else
    juce::ignoreUnused(process);
    return {};
#endif
}

// The process of the window in front, 0 when there is none.
std::uint32_t frontProcess()
{
#if JUCE_WINDOWS
    DWORD process = 0;
    if (const auto front = GetForegroundWindow(); front != nullptr)
        GetWindowThreadProcessId(front, &process);
    return static_cast<std::uint32_t>(process);
#else
    return 0;
#endif
}

tracktion::ExternalPlugin* externalOf(tracktion::Edit& edit, const domain::PluginId& id)
{
    const auto isIt = [&id](tracktion::Plugin* plugin)
    {
        return plugin != nullptr &&
               plugin->state.getProperty("dawDomainPluginId").toString() == juce::String(id.toString());
    };
    for (auto* track : tracktion::getAudioTracks(edit))
        for (auto* plugin : track->pluginList.getPlugins())
            if (isIt(plugin))
                return dynamic_cast<tracktion::ExternalPlugin*>(plugin);
    for (auto* plugin : edit.getMasterPluginList().getPlugins())
        if (isIt(plugin))
            return dynamic_cast<tracktion::ExternalPlugin*>(plugin);
    return nullptr;
}

// The isolated instrument played with its host's window in front.
} // namespace

struct Verification::HostedRun
{
    bool present{false};
    std::string name;
    domain::TrackId track;
    domain::PluginId plugin;
    double keyAt{0.0};
    std::int64_t lostBefore{0};
};

struct Verification::PlayRun
{
    domain::TrackId lead;
    domain::TrackId bass;
    domain::PatternId pattern;
    std::string before;
    std::size_t depth{0};
    std::string beforeTake;
    std::size_t depthBeforeTake{0};
    double latency{0.0};
    std::vector<double> wanted; // the beats the take's notes were played on, as heard
    double lastAt{0.0};
    juce::TextEditor* field{nullptr};
    std::size_t keyIndex{0};
    bool keyDown{false};
    double keyAt{0.0};
    std::string wrongKeys;
};

engine::LiveInputPlugin* Verification::liveInputOf(const domain::TrackId& track) const
{
    for (auto* audio : tracktion::getAudioTracks(edit_))
    {
        for (auto* input : audio->pluginList.getPluginsOfType<engine::LiveInputPlugin>())
        {
            if (input != nullptr && input->track() == juce::String(track.toString()))
                return input;
        }
    }
    return nullptr;
}

void Verification::buildPlay()
{
    auto run = std::make_shared<PlayRun>();
    if (live_ == nullptr || router_ == nullptr)
    {
        add("le jeu en direct est là", [this] { check(false, "le jeu en direct est branché"); });
        return;
    }

    // --- with --voix-micro-reel only: a take with « Retour » through the engine's card,
    // on this machine's microphone. The input opens in the engine's device for the take, and is closed after
    // it.
    if (realMicrophone_ && audio_ != nullptr)
    {
        auto engineTake = std::make_shared<engine::AudioSettings::Choice>();
        const auto engineTakeFile = folder_.getChildFile("prise-par-le-moteur.wav");
        add(
            "une prise avec retour, par la carte du moteur",
            [this, engineTake, engineTakeFile]
            {
                *engineTake = audio_->current();
                const auto input = Microphone::defaultFrom(live_->audioTake().inputs());
                juce::String error;
                juce::String notice;
                check(live_->audioTake().open(input, engineTake->output, engineTakeFile, error, notice),
                      "ouverte sur « " + input.toStdString() + " » " + error.toStdString());
                check(live_->audioTake().isThroughEngine(),
                      "par la carte du moteur" +
                          (notice.isEmpty() ? std::string{} : " (" + notice.toStdString() + ")"));
            },
            [this] { return !live_->audioTake().isOpen() || live_->audioTake().seconds() >= 2.0; },
            8000.0);
        add("la prise par le moteur : écrite, puis l'entrée refermée et la sortie d'avant",
            [this, engineTake]
            {
                const auto recorded = live_->audioTake().close();
                check(recorded.samples > 0 && recorded.firstClock.has_value(),
                      std::to_string(recorded.samples) + " échantillons, à " + std::to_string(recorded.rate) +
                          " Hz");
                static_cast<void>(recorded.file.deleteFile());
                auto* device = edit_.engine.getDeviceManager().deviceManager.getCurrentAudioDevice();
                check(device != nullptr && device->getActiveInputChannels().isZero(),
                      "l'entrée de la carte du moteur refermée");
                // Two input channels still counted by JUCE (private), the next change of driver would open
                // Windows' default microphone in the engine: the effect is what is checked, not the count.
                auto& devices = edit_.engine.getDeviceManager().deviceManager;
                const auto type = devices.getCurrentAudioDeviceType();
                const juce::String other =
                    type == "Windows Audio" ? "Windows Audio (Low Latency Mode)" : "Windows Audio";
                devices.setCurrentAudioDeviceType(other, false);
                const auto opened = devices.getAudioDeviceSetup().inputDeviceName;
                devices.setCurrentAudioDeviceType(type, false);
                check(opened.isEmpty(),
                      "un autre pilote n'ouvre aucun micro : « " + opened.toStdString() + " »");
                check(audio_->current().output == engineTake->output,
                      "la sortie d'avant : " + audio_->current().output.toStdString());
            });
    }

    // --- an audio take whose disk stops for 4 s -----
    // The FIFO to the disk holds 2.7 s: past it, the blocks were dropped and
    // everything after the hole moved forward, unsaid. A take of its own, on a
    // signal of 8 s: a burst of 20 ms every half second.
    auto take = std::make_shared<AudioTake>();
    const auto takeFile = folder_.getChildFile("prise-disque-lent.wav");
    add(
        "une prise dont le disque s'arrête 4 s",
        [this, take, takeFile]
        {
            std::vector<float> signal(48000 * 8, 0.0f);
            for (std::size_t at = 0; at < signal.size(); at += 24000)
                for (std::size_t index = 0; index < 960; ++index)
                    signal[at + index] = 0.5f * std::sin(static_cast<float>(index + 1) * 0.13f);
            take->injectForTest(std::move(signal), 48000.0);
            take->stallWriterForTest(4000);
            juce::String error;
            juce::String notice;
            check(take->open({}, {}, takeFile, error, notice), "ouverte " + error.toStdString());
        },
        [take] { return take->seconds() >= 8.0; },
        20000.0);
    add("la prise : aussi longue que le signal, chaque salve à sa place, la perte dite",
        [this, take]
        {
            const auto recorded = take->close();
            note("perdus : " + std::to_string(recorded.lostSamples) +
                 " échantillons, manquants : " + std::to_string(recorded.missingSamples));
            check(recorded.lostSamples > 48000, "plus d'une seconde perdue, et comptée");
            check(recorded.missingSamples == 0, "rien ne manque au fichier");
            juce::WavAudioFormat wav;
            const std::unique_ptr<juce::AudioFormatReader> reader{
                wav.createReaderFor(recorded.file.createInputStream().release(), true)};
            check(reader != nullptr, "le fichier se relit");
            if (reader == nullptr)
                return;
            check(reader->lengthInSamples == 48000 * 8,
                  "8 s, à l'échantillon : " + std::to_string(reader->lengthInSamples));
            juce::AudioBuffer<float> read{1, static_cast<int>(reader->lengthInSamples)};
            static_cast<void>(reader->read(&read, 0, read.getNumSamples(), 0, true, false));
            int found = 0;
            int misplaced = 0;
            for (int index = 0; index < read.getNumSamples(); ++index)
            {
                if (std::abs(read.getSample(0, index)) < 0.01f)
                    continue;
                if (index % 24000 >= 960)
                    ++misplaced;
                else if (index % 24000 == 10)
                    ++found;
            }
            note(std::to_string(found) + " salves sur 16 à leur place");
            check(misplaced == 0, "aucun échantillon déplacé : " + std::to_string(misplaced));
            check(found >= 4 && found < 16, "des salves avant et après le trou, à leur place");
            static_cast<void>(recorded.file.deleteFile());
        });

    add(
        "deux pistes, un pattern de quatre mesures en PAT, la première choisie dans le rack",
        [this, run]
        {
            run->lead = domain::TrackId::generate();
            run->bass = domain::TrackId::generate();
            run->pattern = domain::PatternId::generate();
            check(bus_.execute(std::make_unique<domain::AddTrack>(run->lead, "Lead")).ok(), "la piste Lead");
            check(bus_.execute(std::make_unique<domain::AddTrack>(run->bass, "Basse")).ok(),
                  "la piste Basse");
            check(
                bus_.execute(std::make_unique<domain::CreatePattern>(run->pattern, std::string{}, 16.0)).ok(),
                "le pattern");
            check(bus_.execute(
                          std::make_unique<domain::TransportSetMode>(domain::PlayMode::pattern, run->pattern))
                      .ok(),
                  "PAT sur le pattern");
            selection_.selectTrack(run->lead);
            selection_.selectPattern(run->pattern);
            live_->follow();
        },
        [this, run] { return liveInputOf(run->lead) != nullptr && live_->target() == run->lead.toString(); },
        4000.0);

    add("la piste jouée est celle du canal choisi, et chaque piste a son entrée du jeu",
        [this, run]
        {
            check(live_->target() == run->lead.toString(), "les touches jouent « Lead »");
            check(liveInputOf(run->lead) != nullptr && liveInputOf(run->lead)->bound(),
                  "Lead a son entrée, liée");
            check(liveInputOf(run->bass) != nullptr && liveInputOf(run->bass)->bound(),
                  "Basse a son entrée, liée");
        });

    // --- playing, nothing written
    add(
        "jouer un la sans enregistrer : il s'entend sur Lead, et seulement là",
        [this, run]
        {
            run->before = domain::json::write(state_.toValue());
            run->depth = depth();
            check(router_->noteOn(sim, 1, 69, 100, domain::live::now()), "la note part");
        },
        [this, run] { return levelOf(run->lead.toString()).peakDb > heardDb; },
        3000.0);

    add("la latence, de la touche au premier échantillon rendu",
        [this, run]
        {
            check(levelOf(run->bass.toString()).peakDb < silentDb, "Basse reste muette");
            const auto* input = liveInputOf(run->lead);
            if (input == nullptr)
                return;
            const auto placed = input->lastPlaced();
            const auto toInstrument = placed.rendered - placed.played;
            const auto card = edit_.engine.getDeviceManager().getOutputLatencySeconds();
            const auto& devices = edit_.engine.getDeviceManager();
            note("carte : « " + (output_ != nullptr ? output_->outputName().toStdString() : std::string{}) +
                 " », " + fixed(devices.getSampleRate(), 0) + " Hz, tampon de " +
                 std::to_string(devices.getBlockSize()) + " échantillons (" +
                 fixed(devices.getBlockSizeMs(), 2) + " ms)");
            note("de la touche au premier échantillon rendu : " + fixed(toInstrument * 1000.0) +
                 " ms (l'attente régulière : " + fixed(input->wait() * 1000.0) + " ms)");
            // How often the timeline lost the card's rhythm, beyond two blocks.
            note("la ligne de temps du jeu repartie de l'horloge " + std::to_string(input->restarts()) +
                 " fois depuis son premier bloc");
            note("latence de sortie déclarée par la carte : " + fixed(card * 1000.0) +
                 " ms ; de la touche à l'oreille : " + fixed((toInstrument + card) * 1000.0) + " ms");
            check(placed.played > 0.0 && toInstrument >= 0.0, "la note a été posée après avoir été jouée");
            check(std::abs(toInstrument - input->wait()) < 0.001,
                  "elle attend l'attente régulière, à la milliseconde : " + fixed(toInstrument * 1000.0) +
                      " ms");
        });

    add(
        "relâchée, la note se tait",
        [this] { check(router_->noteOff(sim, 1, 69, domain::live::now()), "le relâché part"); },
        [this, run] { return levelOf(run->lead.toString()).peakDb < silentDb; },
        3000.0);

    add("jouer n'écrit rien : le projet et son historique sont ceux d'avant, à l'octet",
        [this, run]
        {
            check(domain::json::write(state_.toValue()) == run->before, "le projet, à l'octet");
            check(depth() == run->depth, "l'historique : " + std::to_string(depth()) + " entrées");
        });

    // --- the computer's keyboard
    add(
        "le clavier de l'ordinateur : W joue le do de la rangée du bas",
        [this]
        {
            if (!live_->keyboardAvailable())
                note("Raw Input absent sur cette machine : le mode est allumé par la vérification, "
                     "les touches sont pressées par leur scan code");
            key(juce::KeyPress{'t', juce::ModifierKeys::ctrlModifier, 0});
            if (!live_->keyboardPlaying())
                live_->keys().setPlaying(true);
            live_->keys().setForeground(true);
            check(live_->keys().key(scanW, false, true, domain::live::now()), "W est une note");
        },
        [this, run] { return levelOf(run->lead.toString()).peakDb > heardDb; },
        3000.0);

    // A key at a time: what reaches the instrument is the note of its place.
    // (Not all 37 at once: no keyboard of a computer holds that many, and 4OSC
    // itself leaves a voice behind past its 32.)
    add(
        "chaque touche des deux rangées joue sa hauteur, une à une",
        [this, run]
        {
            static_cast<void>(live_->keys().key(scanW, false, false, domain::live::now()));
            run->keyIndex = 0;
            run->wrongKeys.clear();
        },
        [this, run]
        {
            const auto& table = domain::live::TypingKeyboard::table();
            const auto* input = liveInputOf(run->lead);
            if (input == nullptr || run->keyIndex >= table.size())
                return true;
            const auto& entry = table[run->keyIndex];
            const auto wanted = 60 + entry.semitone;
            if (!run->keyDown)
            {
                static_cast<void>(live_->keys().key(entry.scanCode, false, true, domain::live::now()));
                run->keyDown = true;
                run->keyAt = domain::live::now();
                return false;
            }
            if (input->lastPlaced().note != wanted && domain::live::now() - run->keyAt < 0.5)
                return false; // not placed yet
            if (input->lastPlaced().note != wanted)
                run->wrongKeys += std::string(entry.azerty) + " ";
            static_cast<void>(live_->keys().key(entry.scanCode, false, false, domain::live::now()));
            run->keyDown = false;
            ++run->keyIndex;
            return false;
        },
        30000.0);

    add("les 37 touches : chacune sa note, par sa place",
        [this, run]
        {
            check(run->keyIndex == domain::live::TypingKeyboard::table().size(),
                  std::to_string(run->keyIndex) + " touches jouées sur " +
                      std::to_string(domain::live::TypingKeyboard::table().size()));
            check(run->wrongKeys.empty(),
                  "aucune touche fausse" + (run->wrongKeys.empty() ? std::string{} : " : " + run->wrongKeys));
        });

    add(
        "un accord de quatre touches (W, C, B, ;) tenu puis relâché : quatre notes, puis le silence",
        [this]
        {
            for (const auto scan : {0x2C, 0x2E, 0x30, 0x33})
                static_cast<void>(live_->keys().key(scan, false, true, domain::live::now()));
            check(router_->held() == 4, std::to_string(router_->held()) + " notes tenues");
            for (const auto scan : {0x2C, 0x2E, 0x30, 0x33})
                static_cast<void>(live_->keys().key(scan, false, false, domain::live::now()));
            check(router_->held() == 0, "plus rien de tenu");
        },
        [this, run] { return levelOf(run->lead.toString()).peakDb < silentDb; },
        3000.0);

    add("F et Ctrl+C ne jouent pas : F cadre, Ctrl+C copie",
        [this]
        {
            check(!live_->keys().key(0x21, false, true, domain::live::now()), "F n'est pas une note");
            static_cast<void>(live_->keys().key(0x21, false, false, domain::live::now()));
            static_cast<void>(live_->keys().key(0x1D, false, true, domain::live::now()));
            check(!live_->keys().key(0x2E, false, true, domain::live::now()), "Ctrl+C n'est pas une note");
            static_cast<void>(live_->keys().key(0x2E, false, false, domain::live::now()));
            static_cast<void>(live_->keys().key(0x1D, false, false, domain::live::now()));
            check(router_->held() == 0, "rien de tenu");
        });

    add(
        "dans un champ de texte, on tape du texte : le focus dans le champ du copilote",
        [this, run]
        {
            run->field = nullptr;
            if (auto* copilot = panel("copilot"); copilot != nullptr)
            {
                for (auto* child : copilot->getChildren())
                    if (auto* editor = dynamic_cast<juce::TextEditor*>(child);
                        editor != nullptr && run->field == nullptr)
                        run->field = editor;
            }
            check(run->field != nullptr, "le champ du copilote");
            if (run->field != nullptr)
            {
                run->field->setText({}, false);
                run->field->grabKeyboardFocus();
            }
        },
        // The focus listener is told after the message loop has turned.
        [this, run]
        { return run->field == nullptr || !run->field->hasKeyboardFocus(false) || live_->keys().typing(); },
        2000.0);

    add("le clavier sait qu'on tape : W ne joue pas, le champ reçoit « w »",
        [this, run]
        {
            if (run->field == nullptr)
                return;
            if (run->field->hasKeyboardFocus(false))
            {
                check(live_->keys().typing(), "le clavier sait qu'un champ de texte a le focus");
            }
            else
            {
                // Under a virtual screen the window may not take the focus at
                // all: what the focus listener would do is done by hand, and
                // said.
                note("le champ n'a pas reçu le focus (fenêtre sans focus) : l'état « on tape » est posé à la "
                     "main");
                live_->keys().setTyping(true);
            }
            check(!live_->keys().key(scanW, false, true, domain::live::now()), "W ne joue pas");
            static_cast<void>(live_->keys().key(scanW, false, false, domain::live::now()));
            run->field->insertTextAtCaret("w");
            check(run->field->getText() == "w", "le champ a reçu « w »");
            run->field->setText({}, false);
            run->field->giveAwayKeyboardFocus();
            live_->keys().setTyping(false);
        });

    // --- the stuck notes, each case ending in silence
    const auto stuck = [this, run](const std::string& title, std::function<void()> holdThenBreak)
    {
        add(
            "note tenue, " + title,
            [holdThenBreak] { holdThenBreak(); },
            [this, run]
            {
                return levelOf(run->lead.toString()).peakDb < silentDb &&
                       levelOf(run->bass.toString()).peakDb < silentDb && router_->held() == 0;
            },
            4000.0);
    };

    stuck("la piste changée avant le relâché : Lead se tait, Basse n'a rien joué",
          [this, run]
          {
              selection_.selectTrack(run->lead);
              live_->follow();
              static_cast<void>(router_->noteOn(sim, 1, 64, 100, domain::live::now()));
              selection_.selectTrack(run->bass);
              live_->follow();
              static_cast<void>(router_->noteOff(sim, 1, 64, domain::live::now()));
              selection_.selectTrack(run->lead);
              live_->follow();
          });
    stuck("la fenêtre passe derrière : le clavier de l'ordinateur relâche",
          [this]
          {
              static_cast<void>(live_->keys().key(scanW, false, true, domain::live::now()));
              live_->keys().setForeground(false);
              live_->keys().setForeground(true);
          });
    stuck("un clavier MIDI débranché, pédale enfoncée : ce qu'il tenait est relâché",
          [this]
          {
              const auto source = domain::live::Router::firstMidiInput;
              static_cast<void>(router_->controller(source, 1, 64, 127, domain::live::now()));
              static_cast<void>(router_->noteOn(source, 1, 60, 100, domain::live::now()));
              static_cast<void>(router_->noteOff(source, 1, 60, domain::live::now()));
              // What MidiKeyboards does when Tracktion no longer lists it.
              static_cast<void>(router_->release(source, domain::live::now()));
          });
    stuck("la carte son perdue puis rouverte",
          [this]
          {
              static_cast<void>(router_->noteOn(sim, 1, 67, 100, domain::live::now()));
              if (output_ != nullptr)
                  output_->loseOutputForTest();
              else
                  router_->silence(domain::live::now());
          });
    add(
        "une carte est rouverte",
        {},
        [this] { return output_ == nullptr || output_->outputName().isNotEmpty(); },
        4000.0);
    add(
        "note tenue pendant que le morceau part et s'arrête : elle sonne toujours, puis se tait au relâché",
        [this] { static_cast<void>(router_->noteOn(sim, 1, 72, 100, domain::live::now())); },
        [this, run] { return levelOf(run->lead.toString()).peakDb > heardDb; },
        3000.0);
    add(
        "Espace, puis Espace",
        [this] { key(juce::KeyPress{juce::KeyPress::spaceKey}); },
        [this] { return clock_.isPlaying(); },
        3000.0);
    add(
        "arrêté, la note tenue sonne encore",
        [this] { key(juce::KeyPress{juce::KeyPress::spaceKey}); },
        [this, run] { return !clock_.isPlaying() && levelOf(run->lead.toString()).peakDb > heardDb; },
        3000.0);
    add(
        "relâchée, le silence",
        [this] { static_cast<void>(router_->noteOff(sim, 1, 72, domain::live::now())); },
        [this, run] { return levelOf(run->lead.toString()).peakDb < silentDb; },
        3000.0);

    // A note held while the song plays, the playhead moved (cut,
    // as if the loop went round): it still sounds after the jump.
    add(
        "note tenue pendant la lecture",
        [this]
        {
            static_cast<void>(router_->noteOn(sim, 1, 74, 100, domain::live::now()));
            key(juce::KeyPress{juce::KeyPress::spaceKey});
        },
        [this, run] { return clock_.isPlaying() && levelOf(run->lead.toString()).peakDb > heardDb; },
        3000.0);
    add(
        "la tête déplacée, la note tenue sonne encore",
        [this, run]
        {
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetPosition>(6.0)));
            run->keyAt = domain::live::now();
        },
        [run] { return domain::live::now() > run->keyAt + 0.8; },
        3000.0);
    add("0,8 s après le saut, la piste sonne",
        [this, run]
        {
            const auto level = levelOf(run->lead.toString()).peakDb;
            check(clock_.isPlaying(), "la lecture continue");
            check(level > heardDb, "la note tenue sonne : " + juce::String(level, 1).toStdString() + " dBFS");
        });
    add(
        "relâchée et arrêté, le silence",
        [this]
        {
            static_cast<void>(router_->noteOff(sim, 1, 74, domain::live::now()));
            key(juce::KeyPress{juce::KeyPress::spaceKey});
        },
        [this, run] { return !clock_.isPlaying() && levelOf(run->lead.toString()).peakDb < silentDb; },
        3000.0);

    // --- the take
    add(
        "Ctrl+R en PAT : une mesure de décompte, au clic",
        [this, run]
        {
            run->beforeTake = domain::json::write(state_.toValue());
            run->depthBeforeTake = depth();
            live_->setCountIn(true);
            key(juce::KeyPress{'r', juce::ModifierKeys::ctrlModifier, 0});
            check(live_->recording() == ui::LiveHost::Recording::counting, "le décompte");
            check(edit_.clickTrackEnabled.get(), "le clic est là");
        },
        [this] { return live_->recording() == ui::LiveHost::Recording::recording; },
        8000.0);

    add(
        "quatre notes jouées sur les temps 1 à 4 de la passe suivante, une de plus sur le 3 et demi",
        [this, run]
        {
            run->latency = edit_.engine.getDeviceManager().getOutputLatencySeconds();
            domain::live::Position position;
            if (!router_->position(position))
            {
                check(false, "la position du morceau est publiée");
                return;
            }
            const auto toSeconds = [this](double beats)
            { return edit_.tempoSequence.toTime(tracktion::BeatPosition::fromBeats(beats)).inSeconds(); };
            const auto loop = toSeconds(16.0);
            // The next pass: from the loop's start after now.
            auto passStart = position.editSeconds;
            passStart = loop - std::fmod(passStart, loop);
            const auto at = [&](double beats)
            { return position.clock + passStart + toSeconds(beats) + run->latency; };
            run->wanted = {0.0, 1.0, 2.0, 3.0, 3.5};
            const int pitches[] = {60, 62, 64, 65, 67};
            for (std::size_t index = 0; index < run->wanted.size(); ++index)
            {
                const auto start = at(run->wanted[index]);
                static_cast<void>(router_->noteOn(sim, 1, pitches[index], 90, start));
                static_cast<void>(router_->noteOff(sim, 1, pitches[index], start + toSeconds(0.25)));
                run->lastAt = start + toSeconds(0.25);
            }
            note("notes datées sur la passe qui commence dans " + fixed(passStart, 3) + " s, latence " +
                 fixed(run->latency * 1000.0) + " ms");
        },
        [this, run] { return live_->takeNotes().size() >= run->wanted.size(); },
        20000.0);

    add("les notes de la prise se voient arriver, sans être dans le projet",
        [this, run]
        {
            if (auto* transport = dynamic_cast<ui::TransportPanel*>(panel("transport")); transport != nullptr)
            {
                check(transport->recordButtonLit(), "● est allumé");
                // What the keys play, said by the line, not only noted.
                check(transport->liveLine().contains(juce::String::fromUTF8("joue « Lead »")),
                      "le transport dit ce que jouent les touches : « " +
                          transport->liveLine().toStdString() + " »");
            }
            check(live_->takeNotes().size() == run->wanted.size(),
                  std::to_string(live_->takeNotes().size()) + " notes dans la prise en cours");
            check(domain::json::write(state_.toValue()) == run->beforeTake, "le projet n'a pas encore bougé");
            snapshot("jeu-prise-en-cours");
        });

    add("les notes se jouent", {}, [run] { return domain::live::now() > run->lastAt + 0.3; }, 20000.0);

    add(
        "Ctrl+R : la prise est écrite, en un groupe",
        [this] { key(juce::KeyPress{'r', juce::ModifierKeys::ctrlModifier, 0}); },
        [this] { return live_->recording() == ui::LiveHost::Recording::idle; },
        4000.0);

    add("les notes écrites sont celles jouées, sur le temps, à 2 ms près",
        [this, run]
        {
            note(live_->recordingSaid());
            const auto* pattern = state_.findPattern(run->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(run->lead) : nullptr;
            check(row != nullptr, "la rangée de Lead est ouverte dans le pattern");
            if (row == nullptr)
                return;
            check(row->notes.size() == run->wanted.size(),
                  std::to_string(row->notes.size()) + " notes écrites");
            const auto beatsPerSecond = edit_.tempoSequence.getBpmAt(tracktion::TimePosition{}) / 60.0;
            const auto tolerance = 0.002 * beatsPerSecond;
            double worst = 0.0;
            for (std::size_t index = 0; index < std::min(row->notes.size(), run->wanted.size()); ++index)
            {
                const auto& written = row->notes[index];
                worst = std::max(worst, std::abs(written.startBeats - run->wanted[index]));
                check(std::abs(written.lengthBeats - 0.25) < tolerance + 0.01,
                      "longueur " + fixed(written.lengthBeats, 3) + " temps");
                check(written.velocity == 90, "vélocité " + std::to_string(written.velocity));
            }
            note("écart le plus grand au temps : " + fixed(worst / beatsPerSecond * 1000.0, 3) + " ms");
            check(worst <= tolerance, "chaque note sur son temps, à 2 ms près");
            check(depth() == run->depthBeforeTake + 1, "une seule entrée d'historique");
        });

    // « Caler sur la grille » under the take, never played in earlier versions: one entry of its
    // own, the notes on the roll's magnet; a Ctrl+Z gives the take back as it was played.
    auto played = std::make_shared<std::string>();
    add("« Caler sur la grille » sous la prise : les notes sur l'aimant du roll, une entrée ; Ctrl+Z la rend",
        [this, run, played]
        {
            auto* view = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (view == nullptr)
                return check(false, "la toile");
            const auto spot = view->takeGridButton();
            check(!spot.isEmpty() && !view->takeLeaveButton().isEmpty(),
                  "« Caler sur la grille » et « Laisser » sont offerts sous la prise");
            if (spot.isEmpty())
                return;
            *played = domain::json::write(state_.toValue());
            handClick(*view, spot.getCentre());
            settle();
            check(depth() == run->depthBeforeTake + 2, "une entrée de plus");
            const auto* pattern = state_.findPattern(run->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(run->lead) : nullptr;
            // As CanvasPanel does: the roll's magnet, its default when it has none.
            const auto& chosen = ui::magnet::choiceOf(view->magnetKey(true), ui::magnet::rollDefault);
            const auto step =
                chosen.beats > 0.0
                    ? chosen.beats
                    : ui::magnet::choiceOf(ui::magnet::rollDefault, ui::magnet::rollDefault).beats;
            auto onGrid = row != nullptr && !row->notes.empty() && step > 0.0;
            for (const auto& written : row != nullptr ? row->notes : std::vector<domain::Note>{})
                onGrid = onGrid &&
                         std::abs(written.startBeats / step - std::round(written.startBeats / step)) < 1e-9;
            check(onGrid, "chaque note sur l'aimant du roll, au " + fixed(step, 4) + " de temps près");
            check(view->takeGridButton().isEmpty(), "l'offre est partie");
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            settle();
            check(domain::json::write(state_.toValue()) == *played,
                  "Ctrl+Z : la prise telle que jouée, à l'octet");
        });

    add("un Ctrl+Z retire la prise, à l'octet",
        [this, run]
        {
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(domain::json::write(state_.toValue()) == run->beforeTake,
                  "le projet d'avant la prise, à l'octet");
        });

    // --- Shift read with its key -------------------------
    // A real Shift + right arrow through Windows, the message thread held until
    // Windows has taken the four keys: when the thread reads the arrow, Shift is
    // already let go for GetAsyncKeyState, where JUCE read the modifiers (measured
    // in 6d615b0). Patched (docs/correctifs/juce-modificateurs.patch), JUCE reads
    // them in the state of the message queue, as they were with the arrow: the
    // picked notes go a step later. The machine must be free, as for the end.
    struct Arrows
    {
        domain::TrackId track{domain::TrackId::generate()};
        domain::PatternId pattern{domain::PatternId::generate()};
        domain::ClipId clip{domain::ClipId::generate()};
        domain::PlacementId block{domain::PlacementId::generate()};
        std::string before;
        std::size_t depth{0};
        std::vector<domain::Note> picked;
        std::size_t depthPicked{0};
        bool sent{false};
        double sentAt{0.0};
    };
    auto arrows = std::make_shared<Arrows>();
    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };
    const auto notesNow = [this, arrows]
    {
        const auto* pattern = state_.findPattern(arrows->pattern);
        const auto* row = pattern != nullptr ? pattern->findClipForTrack(arrows->track) : nullptr;
        return row != nullptr ? row->notes : std::vector<domain::Note>{};
    };

    add("Maj lue avec sa touche : un canal, un pattern de deux notes posé, la toile devant",
        [this, arrows]
        {
            if (clock_.isPlaying())
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            live_->setKeyboardPlaying(false);
            press("SONG");
            arrows->before = domain::json::write(state_.toValue());
            arrows->depth = depth();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddTrack>(arrows->track, "Maj"));
            commands.push_back(std::make_unique<domain::CreatePattern>(arrows->pattern, "Maj", 4.0));
            commands.push_back(
                std::make_unique<domain::AddPatternTrack>(arrows->pattern, arrows->clip, arrows->track));
            for (const auto& [pitch, beats] : {std::pair{60, 0.0}, std::pair{64, 1.0}})
                commands.push_back(
                    std::make_unique<domain::AddNote>(arrows->clip,
                                                      domain::Note{.id = domain::NoteId::generate(),
                                                                   .pitch = pitch,
                                                                   .startBeats = beats,
                                                                   .lengthBeats = 0.5}));
            commands.push_back(std::make_unique<domain::PlacePattern>(arrows->block, arrows->pattern, 0.0));
            domain::GroupOptions group{};
            group.label = "jeu : Maj lue avec sa touche";
            check(bus_.executeGroup(std::move(commands), group).ok(),
                  "un canal, un pattern de deux notes, posé");
            selection_.selectPattern(arrows->pattern);
            selection_.selectTrack(arrows->track);
            static_cast<void>(view_.showPage("canvas", true));
            settle();
        });

    // A turn of the messages apart: the canvas builds its blocks from the
    // project's news, after the act that laid them.
    add("Maj lue avec sa touche : le roll du canal déplié, ses deux notes choisies par Ctrl+A",
        [this, arrows, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile est à l'écran");
            // As the gestures unfold it: the block framed, a double-click of the hand
            // in its band, at the pitch the folded band shows.
            const auto* track = state_.findTrack(arrows->track);
            if (track == nullptr)
                return check(false, "le canal est là");
            view->frameBlock(arrows->block);
            settle();
            const auto band = noteInSight(*view, arrows->block, arrows->track, 0.5, track->channelPitch);
            check(band.has_value(), "la bande du canal est à l'écran");
            if (!band.has_value())
                return;
            handDoubleClick(*view, *band);
            settle();
            check(view->rollOpen() && view->rollTrack() == arrows->track, "le roll du canal est déplié");
            view->grabKeyboardFocus();
            check(handKey(juce::KeyPress{'a', juce::ModifierKeys::ctrlModifier, 0}), "Ctrl+A est pris");
            check(view->pickedNotes().size() == 2,
                  "les deux notes choisies : " + std::to_string(view->pickedNotes().size()));
        });

    add(
        "Maj lue avec sa touche : une vraie Maj + flèche droite par Windows, le fil des messages retenu",
        [this, arrows, canvas, notesNow]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile est à l'écran");
            arrows->picked = notesNow();
            arrows->depthPicked = depth();
            if (!windowInFront(*view))
                static_cast<void>(bringToFront(window_));
            view->grabKeyboardFocus();
            check(windowInFront(*view), "la fenêtre de la toile est au premier plan");
            arrows->sent = pressReal({{scanLeftShift, false, true},
                                      {scanRightArrow, true, true},
                                      {scanRightArrow, true, false},
                                      {scanLeftShift, false, false}});
            arrows->sentAt = juce::Time::getMillisecondCounterHiRes();
            check(arrows->sent, "Windows a pris les quatre touches");
            juce::Thread::sleep(heldMs);
#if JUCE_WINDOWS
            check((GetAsyncKeyState(VK_SHIFT) & 0x8000) == 0,
                  "Maj déjà relâchée pour Windows quand le fil des messages lit la flèche");
#endif
        },
        // Until the notes have moved, or long enough for the keys to have come.
        [this, arrows]
        {
            return !arrows->sent || depth() != arrows->depthPicked ||
                   juce::Time::getMillisecondCounterHiRes() - arrows->sentAt > 1500.0;
        },
        3000.0);

    add("Maj lue avec sa touche : les deux notes un pas plus tard, en une entrée ; tout rendu",
        [this, arrows, notesNow]
        {
            const auto now = notesNow();
            std::size_t moved = 0;
            for (const auto& was : arrows->picked)
                moved += static_cast<std::size_t>(
                    std::count_if(now.begin(),
                                  now.end(),
                                  [&was](const domain::Note& note)
                                  {
                                      return note.id == was.id && note.pitch == was.pitch &&
                                             std::abs(note.startBeats - (was.startBeats + gridStep)) < 1e-9;
                                  }));
            check(!arrows->picked.empty() && moved == arrows->picked.size(),
                  "chaque note un pas plus tard : " + std::to_string(moved) + " sur " +
                      std::to_string(arrows->picked.size()));
            check(depth() == arrows->depthPicked + 1, "une entrée d'historique");
            while (depth() > arrows->depth && bus_.undo().ok())
                settle();
            check(domain::json::write(state_.toValue()) == arrows->before, "le projet d'avant, à l'octet");
        });

    buildHostedPlay();
    buildHostedCrash(run);
}

void Verification::buildHostedPlay()
{
    // --- an isolated instrument, its host's window in front --------------
    // The keyboard must count the hosts' windows as Proof's, or it falls
    // silent as soon as the hand is on the plugin. (The keyboard
    // silent after a preset changed, until the window
    // was clicked; not reproduced since): the preset changed by the plugin's
    // state, the key still plays, with no click.
    auto hosted = std::make_shared<HostedRun>();
    // What the instrument received and how loud it is, said when it fails.
    const auto said = [this, hosted]
    {
        const auto* input = liveInputOf(hosted->track);
        if (input == nullptr)
            return std::string{"aucune entrée du jeu sur le canal"};
        return "dernière note posée " + std::to_string(input->lastPlaced().note) + ", " +
               fixed((input->lastPlaced().played - hosted->keyAt) * 1000.0) +
               " ms après la touche ; niveau " + fixed(levelOf(hosted->track.toString()).peakDb, 1) + " dB";
    };
    const auto heardAfter = [this, hosted](int pitch)
    {
        const auto* input = liveInputOf(hosted->track);
        return input != nullptr && input->lastPlaced().note == pitch &&
               input->lastPlaced().played >= hosted->keyAt &&
               levelOf(hosted->track.toString()).peakDb > heardDb;
    };

    add(
        "un instrument VST3 isolé sur un canal choisi",
        [this, hosted]
        {
            std::optional<domain::PluginRef> found;
            if (rack_ != nullptr)
                for (const auto& ref : rack_->available())
                    if (ref.format == "VST3" && rack_->isInstrument(ref) &&
                        (!found.has_value() || ref.name == "Vital"))
                        found = ref;
            if (!found.has_value() || !live_->keyboardAvailable())
            {
                note("aucun instrument VST3 sur cette machine, ou Raw Input absent : la suite n'est pas "
                     "probante");
                return;
            }
            hosted->present = true;
            hosted->name = found->name;
            hosted->track = domain::TrackId::generate();
            hosted->plugin = domain::PluginId::generate();
            check(bus_.execute(std::make_unique<domain::AddTrack>(hosted->track, found->name)).ok(),
                  "le canal");
            domain::PluginInstance instance{};
            instance.id = hosted->plugin;
            instance.ref = *found;
            check(bus_.execute(std::make_unique<domain::InsertPlugin>(hosted->track, instance, 0)).ok(),
                  "l'instrument " + found->name);
            selection_.selectTrack(hosted->track);
            live_->follow();
        },
        [this, hosted]
        {
            return !hosted->present ||
                   (externalOf(edit_, hosted->plugin) != nullptr &&
                    live_->target() == hosted->track.toString() && liveInputOf(hosted->track) != nullptr);
        },
        60000.0);

    add(
        "un clic sur le nom de l'instrument au rack : sa fenêtre s'ouvre, tenue par son hôte, devant",
        [this, hosted]
        {
            if (!hosted->present)
                return;
            auto* external = externalOf(edit_, hosted->plugin);
            check(external != nullptr && engine::isolation::isIsolated(*external),
                  hosted->name + " tourne dans son hôte");
            // As the hand opens it: a click on the instrument's name in the rack.
            auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
            int row = -1;
            for (std::size_t index = 0; index < state_.tracks().size(); ++index)
                if (state_.tracks()[index].id == hosted->track)
                    row = static_cast<int>(index);
            check(rack != nullptr && row >= 0, "sa ligne au rack");
            if (rack != nullptr && row >= 0)
                click(*rack, rack->partBounds(row, ui::ChannelRackPanel::Part::steps).getCentre());
        },
        [hosted] { return !hosted->present || engine::isolation::isHostProcess(frontProcess()); },
        20000.0);

    add(
        "une vraie touche, W, par Raw Input, la fenêtre du plugin devant : la note atteint l'instrument",
        [this, hosted]
        {
            if (!hosted->present)
                return;
            check(engine::isolation::isHostProcess(frontProcess()),
                  "la fenêtre devant est celle de l'hôte (processus " + std::to_string(frontProcess()) + ")");
            note("l'hôte de " + hosted->name + ", sa fenêtre ouverte : " + memoryOf(frontProcess()));
            check(RawKeyboard::proofInFront(false), "le clavier la compte comme une fenêtre de Proof Studio");
            if (!live_->keyboardPlaying())
                live_->keys().setPlaying(true);
            // « La fenêtre passe derrière », above, leaves W down for the
            // keyboard: a press now would be its auto-repeat. Released first.
            pressByScanCode(scanW, false);
            hosted->keyAt = domain::live::now();
            pressByScanCode(scanW, true);
        },
        [hosted, heardAfter] { return !hosted->present || heardAfter(60); },
        5000.0);

    add("W a joué l'instrument, puis relâchée",
        [this, hosted, heardAfter, said]
        {
            if (!hosted->present)
                return;
            check(heardAfter(60), "le do de W est arrivé à l'instrument, qui sonne : " + said());
            pressByScanCode(scanW, false);
        });

    // Proof's shortcuts typed in the plugin's window come back to Proof:
    // Space, by a real key, the plugin's window in front.
    auto playing = std::make_shared<bool>(false);
    add(
        "Espace, la fenêtre du plugin devant : la lecture de Proof bascule",
        [this, hosted, playing]
        {
            if (!hosted->present)
                return;
            check(engine::isolation::isHostProcess(frontProcess()), "la fenêtre du plugin est devant");
            *playing = clock_.isPlaying();
            pressByScanCode(0x39, true);
            pressByScanCode(0x39, false);
        },
        [this, hosted, playing] { return !hosted->present || clock_.isPlaying() != *playing; },
        4000.0);

    add(
        "Espace encore : la lecture revient comme avant, la fenêtre du plugin toujours devant",
        [this, hosted, playing]
        {
            if (!hosted->present)
                return;
            check(clock_.isPlaying() != *playing, "la lecture a basculé");
            pressByScanCode(0x39, true);
            pressByScanCode(0x39, false);
        },
        [this, hosted, playing]
        {
            return !hosted->present ||
                   (clock_.isPlaying() == *playing && engine::isolation::isHostProcess(frontProcess()));
        },
        4000.0);

    add(
        "un preset changé par l'état du plugin, sans clic : W joue encore",
        [this, hosted]
        {
            if (!hosted->present)
                return;
            auto* external = externalOf(edit_, hosted->plugin);
            auto* instance = external != nullptr ? external->getAudioPluginInstance() : nullptr;
            if (instance == nullptr)
            {
                check(false, "l'instance du plugin");
                return;
            }
            if (instance->getNumPrograms() > 1)
            {
                const auto next = (instance->getCurrentProgram() + 1) % instance->getNumPrograms();
                instance->setCurrentProgram(next);
                note("programme " + std::to_string(next) + " : " +
                     instance->getProgramName(next).toStdString());
            }
            else
            {
                juce::MemoryBlock state;
                instance->getStateInformation(state);
                instance->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
                note("l'état du plugin remis en place (" + std::to_string(state.getSize()) + " octets)");
            }
            check(engine::isolation::isHostProcess(frontProcess()),
                  "sa fenêtre est toujours devant, sans clic");
            hosted->keyAt = domain::live::now();
            pressByScanCode(scanW, true);
        },
        [hosted, heardAfter] { return !hosted->present || heardAfter(60); },
        5000.0);

    add("après le preset, W a joué l'instrument",
        [this, hosted, heardAfter, said]
        {
            if (!hosted->present)
                return;
            check(heardAfter(60), "le do de W est arrivé à l'instrument après le preset : " + said());
            pressByScanCode(scanW, false);
        });

    // The host's window in Proof's frame, read
    // from Windows; then Proof minimised hides it, restored shows it.
    const auto mainHandle = [this]() -> void*
    {
        auto* peer = window_.getPeer();
        return peer != nullptr ? peer->getNativeHandle() : nullptr;
    };
    auto plugged = std::make_shared<void*>(nullptr);
    add("sa fenêtre dans le cadre de Proof : sans cadre de Windows, hors de la barre des tâches, "
        "possédée par la fenêtre de Proof",
        [this, hosted, mainHandle, plugged]
        {
            if (!hosted->present)
                return;
            *plugged = windows::ownedByAnotherProcess(mainHandle());
            const auto facts = windows::nativeFacts(*plugged, mainHandle());
            check(facts.exists && facts.visible, "une fenêtre d'un autre processus, possédée par Proof");
            check(facts.process == "daw-plugin-host.exe",
                  "celle de l'hôte : « " + facts.process.toStdString() + " »");
            check(!facts.systemFrame,
                  "Windows ne dessine rien autour : sa zone cliente est toute la fenêtre");
            check(!facts.inTaskbar, "absente de la barre des tâches");
            check(facts.ownedByMain, "possédée par la fenêtre de Proof");
        });
    add(
        "Proof réduit, la fenêtre du plugin se cache avec lui",
        [hosted, mainHandle]
        {
            if (hosted->present)
                windows::minimise(mainHandle());
        },
        [hosted, plugged] { return !hosted->present || !windows::isVisible(*plugged); },
        5000.0);
    add(
        "Proof rendu, la fenêtre du plugin revient avec lui",
        // The step before proved it hidden in its wait: a pass shown on screen
        // takes the foreground back before each step, which restores Proof.
        [this, hosted, mainHandle]
        {
            if (!hosted->present)
                return;
            windows::restore(mainHandle());
            window_.toFront(true);
        },
        [hosted, plugged] { return !hosted->present || windows::isVisible(*plugged); },
        5000.0);
    add("la fenêtre du plugin visible de nouveau ; elle se ferme",
        [this, hosted, plugged]
        {
            if (!hosted->present)
                return;
            check(windows::isVisible(*plugged), "Proof rendu : la fenêtre du plugin est revenue");
            rack_->closeEditor(hosted->plugin);
            window_.toFront(true);
        });

    // A CLAP plugin draws in a child window its frame gives it. A
    // native window rebuilt after that (setResizable) took the child with it,
    // and the plugin's window stayed blank.
    auto clap = std::make_shared<HostedRun>();
    add(
        "un instrument CLAP isolé sur un canal choisi, aucune autre fenêtre de plugin ouverte",
        [this, clap]
        {
            std::optional<domain::PluginRef> found;
            if (rack_ != nullptr)
                for (const auto& ref : rack_->available())
                    if (ref.format == engine::ClapPluginFormat::formatName && rack_->isInstrument(ref) &&
                        (!found.has_value() || ref.name == "Vital"))
                        found = ref;
            if (!found.has_value())
            {
                note("aucun instrument CLAP sur cette machine : la suite n'est pas probante");
                return;
            }
            clap->present = true;
            clap->name = found->name;
            clap->track = domain::TrackId::generate();
            clap->plugin = domain::PluginId::generate();
            check(bus_.execute(std::make_unique<domain::AddTrack>(clap->track, found->name)).ok(),
                  "le canal");
            domain::PluginInstance instance{};
            instance.id = clap->plugin;
            instance.ref = *found;
            check(bus_.execute(std::make_unique<domain::InsertPlugin>(clap->track, instance, 0)).ok(),
                  "l'instrument " + found->name);
        },
        [this, clap, mainHandle]
        {
            return !clap->present || (externalOf(edit_, clap->plugin) != nullptr &&
                                      windows::ownedByAnotherProcess(mainHandle()) == nullptr);
        },
        60000.0);
    add(
        "sa fenêtre s'ouvre, et le plugin y dessine",
        [this, clap]
        {
            if (clap->present)
                rack_->openEditor(clap->plugin);
        },
        [clap, mainHandle]
        {
            return !clap->present ||
                   windows::nativeFacts(windows::ownedByAnotherProcess(mainHandle()), mainHandle())
                       .holdsPlugin;
        },
        20000.0);
    add("le CLAP dans le cadre de Proof : sa fenêtre à lui, vivante, sous notre barre",
        [this, clap, mainHandle]
        {
            if (!clap->present)
                return;
            const auto facts =
                windows::nativeFacts(windows::ownedByAnotherProcess(mainHandle()), mainHandle());
            check(facts.exists && facts.visible && facts.process == "daw-plugin-host.exe",
                  "la fenêtre de son hôte, à l'écran");
            check(!facts.inTaskbar && facts.ownedByMain, "hors de la barre des tâches, possédée par Proof");
            check(facts.holdsPlugin, "la fenêtre de " + clap->name + " est dedans, sous la barre");
            rack_->closeEditor(clap->plugin);
            window_.toFront(true);
        });
}

std::shared_ptr<Verification::HostedRun> Verification::addTestPluginPlaying()
{
    auto crash = std::make_shared<HostedRun>();
    add(
        "le plugin d'essai du dépôt, isolé, sur un canal choisi",
        [this, crash]
        {
            auto& manager = edit_.engine.getPluginManager();
            for (auto* format : manager.pluginFormatManager.getFormats())
            {
                if (format == nullptr || format->getName() != engine::ClapPluginFormat::formatName)
                    continue;
                juce::OwnedArray<juce::PluginDescription> found;
                format->findAllTypesForFile(found, testPlugin_.getFullPathName());
                if (!found.isEmpty())
                {
                    manager.knownPluginList.addType(*found.getFirst());
                    crash->name = found.getFirst()->name.toStdString();
                }
            }
            check(!crash->name.empty(),
                  "le plugin d'essai lu : " + testPlugin_.getFullPathName().toStdString());
            std::optional<domain::PluginRef> ref;
            for (const auto& candidate : rack_->available())
                if (candidate.name == crash->name)
                    ref = candidate;
            if (!ref.has_value())
                return;
            crash->present = true;
            crash->track = domain::TrackId::generate();
            crash->plugin = domain::PluginId::generate();
            check(bus_.execute(std::make_unique<domain::AddTrack>(crash->track, "Essai")).ok(), "le canal");
            domain::PluginInstance instance{};
            instance.id = crash->plugin;
            instance.ref = *ref;
            // Its host starts alone: the insert comes back at once, and
            // the channel says « démarre… » until it answered.
            const auto asked = juce::Time::getMillisecondCounterHiRes();
            check(bus_.execute(std::make_unique<domain::InsertPlugin>(crash->track, instance, 0)).ok(),
                  "le plugin d'essai");
            const auto took = juce::Time::getMillisecondCounterHiRes() - asked;
            check(took < 500.0, "posé en " + std::to_string(static_cast<int>(took)) + " ms");
            check(rack_->stopped(crash->plugin) == ui::startingWord,
                  "le canal dit « " + rack_->stopped(crash->plugin) + " »");
            selection_.selectTrack(crash->track);
            live_->follow();
        },
        [this, crash]
        {
            auto* external = externalOf(edit_, crash->plugin);
            return !crash->present || (external != nullptr && engine::isolation::isIsolated(*external) &&
                                       live_->target() == crash->track.toString());
        },
        20000.0);

    add(
        "il joue dans son hôte : un la, la piste sonne",
        [this, crash]
        {
            if (!crash->present)
                return;
            if (auto* external = externalOf(edit_, crash->plugin); external != nullptr)
                note("l'hôte du plugin d'essai (presque rien d'autre que l'hôte) : " +
                     memoryOf(engine::isolation::hostProcessOf(*external)));
            check(router_->noteOn(sim, 1, 69, 100, domain::live::now()), "la note part");
        },
        [this, crash] { return !crash->present || levelOf(crash->track.toString()).peakDb > heardDb; },
        5000.0);
    return crash;
}

void Verification::buildHostedCrash(std::shared_ptr<PlayRun> run)
{
    // --- a plugin that crashes in its host -----------------------------
    // The repository's CLAP plugin, given by --plugin-essai: controller 2 makes
    // it write through a null pointer. The session goes on, its channel says
    // « arrêté — Relancer », another channel plays; a click on its name gives
    // it a new host, and it plays again.
    if (testPlugin_ == juce::File{} || !testPlugin_.existsAsFile() || rack_ == nullptr)
        return;

    auto crash = addTestPluginPlaying();
    const auto rowOf = [this](const domain::TrackId& track)
    {
        const auto& tracks = state_.tracks();
        for (std::size_t index = 0; index < tracks.size(); ++index)
            if (tracks[index].id == track)
                return static_cast<int>(index);
        return -1;
    };

    add(
        "le contrôleur 2 le fait planter dans son hôte : la séance continue, son canal le dit",
        [this, crash]
        {
            if (!crash->present)
                return;
            static_cast<void>(router_->noteOff(sim, 1, 69, domain::live::now()));
            check(router_->controller(sim, 1, 2, 127, domain::live::now()), "le contrôleur part");
        },
        [this, crash] { return !crash->present || rack_->stopped(crash->plugin) == "arrêté"; },
        10000.0);

    add("arrêté : son canal dit « arrêté — Relancer »",
        [this, crash, rowOf]
        {
            if (!crash->present)
                return;
            auto* external = externalOf(edit_, crash->plugin);
            check(external != nullptr &&
                      engine::isolation::statusOf(*external).health == engine::isolation::Health::stopped,
                  "le plugin est arrêté : " + (external != nullptr
                                                   ? engine::isolation::statusOf(*external).why.toStdString()
                                                   : std::string{}));
            auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
            const auto* track = state_.findTrack(crash->track);
            check(rack != nullptr && track != nullptr && rack->stoppedInstrument(*track) == "arrêté",
                  "le rack dit « arrêté » sur le canal Essai (rangée " + std::to_string(rowOf(crash->track)) +
                      ")");
        });

    add(
        "la séance continue : Lead joue",
        [this, crash, run]
        {
            if (!crash->present)
                return;
            selection_.selectTrack(run->lead);
            live_->follow();
            check(router_->noteOn(sim, 1, 72, 100, domain::live::now()), "la note part sur Lead");
        },
        [this, crash, run] { return !crash->present || levelOf(run->lead.toString()).peakDb > heardDb; },
        5000.0);

    add(
        "un clic sur le nom du canal Essai : « Relancer »",
        [this, crash, run, rowOf]
        {
            if (!crash->present)
                return;
            static_cast<void>(router_->noteOff(sim, 1, 72, domain::live::now()));
            selection_.selectTrack(crash->track);
            live_->follow();
            auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
            check(rack != nullptr, "le rack");
            if (rack == nullptr)
                return;
            // The screen does not wait for the new host: the click comes
            // back at once, and the channel says « démarre… » meanwhile.
            const auto clicked = juce::Time::getMillisecondCounterHiRes();
            click(*rack, rack->partBounds(rowOf(crash->track), ui::ChannelRackPanel::Part::name).getCentre());
            const auto took = juce::Time::getMillisecondCounterHiRes() - clicked;
            check(took < 500.0, "le clic revient en " + std::to_string(static_cast<int>(took)) + " ms");
            const auto* track = state_.findTrack(crash->track);
            check(track != nullptr && rack->stoppedInstrument(*track) == ui::startingWord,
                  "le canal dit « " + (track != nullptr ? rack->stoppedInstrument(*track) : std::string{}) +
                      " »");
        },
        [this, crash] { return !crash->present || rack_->stopped(crash->plugin).empty(); },
        20000.0);

    add(
        "relancé, il rejoue : un la, la piste sonne",
        [this, crash]
        {
            if (!crash->present)
                return;
            auto* external = externalOf(edit_, crash->plugin);
            check(external != nullptr &&
                      engine::isolation::statusOf(*external).health == engine::isolation::Health::running,
                  "il tourne dans un nouvel hôte");
            check(router_->noteOn(sim, 1, 69, 100, domain::live::now()), "la note part");
        },
        [this, crash] { return !crash->present || levelOf(crash->track.toString()).peakDb > heardDb; },
        5000.0);

    add(
        "le contrôleur 3 le fait dormir 50 ms par bloc : ses blocs sont du silence, comptés",
        [this, crash]
        {
            if (!crash->present)
                return;
            static_cast<void>(router_->noteOff(sim, 1, 69, domain::live::now()));
            crash->lostBefore = engine::isolation::lostBlocks();
            check(router_->controller(sim, 1, 3, 50, domain::live::now()), "le contrôleur part");
        },
        [crash] { return !crash->present || engine::isolation::lostBlocks() > crash->lostBefore + 10; },
        5000.0);

    add(
        "F12 dit les blocs rendus trop tard",
        [this, crash]
        {
            if (crash->present)
                key(juce::KeyPress{juce::KeyPress::F12Key});
        },
        [this, crash]
        {
            const auto* window = dynamic_cast<ui::AudioPanel*>(panel("audio"));
            return !crash->present || (window != nullptr && window->blocksLine().contains("trop tard"));
        },
        5000.0);

    add("F12 : la phrase des plugins ; le plugin réveillé",
        [this, crash]
        {
            if (!crash->present)
                return;
            const auto* window = dynamic_cast<ui::AudioPanel*>(panel("audio"));
            check(window != nullptr && window->blocksLine().contains("Plugins :"),
                  "F12 : « " + (window != nullptr ? window->blocksLine().toStdString() : std::string{}) +
                      " »");
            note(std::to_string(engine::isolation::lostBlocks() - crash->lostBefore) +
                 " blocs rendus trop tard depuis le contrôleur 3");
            check(router_->controller(sim, 1, 3, 0, domain::live::now()), "réveillé");
            key(juce::KeyPress{juce::KeyPress::F12Key});
        });

    // --- an effect on the Master whose host dies: its slot says so ---------------
    auto effect = std::make_shared<HostedRun>();
    const auto masterSlotSays = [this](const std::string& word)
    {
        const auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
        const auto* slots =
            mixer != nullptr ? mixer->insertsOf(domain::ProjectState::masterTrackId()) : nullptr;
        if (slots == nullptr)
            return std::string{};
        for (const auto& line : slots->shown())
            if (line.find(word) != std::string::npos)
                return line;
        return std::string{};
    };

    add(
        "le plugin d'essai sur le Master, dans son hôte, le Mixer ouvert",
        [this, crash, effect]
        {
            if (!crash->present)
                return;
            effect->present = true;
            effect->plugin = domain::PluginId::generate();
            domain::PluginInstance instance{};
            instance.id = effect->plugin;
            instance.ref = state_.findPlugin(crash->plugin)->ref;
            check(bus_.execute(std::make_unique<domain::InsertPlugin>(
                                   domain::ProjectState::masterTrackId(), instance, 0))
                      .ok(),
                  "posé sur le Master");
            if (panel("mixer") == nullptr)
                key(juce::KeyPress{juce::KeyPress::F10Key});
        },
        [this, effect]
        {
            auto* external = externalOf(edit_, effect->plugin);
            return !effect->present ||
                   (external != nullptr && engine::isolation::hostProcessOf(*external) != 0 &&
                    panel("mixer") != nullptr);
        },
        20000.0);

    add(
        "son hôte tué : l'emplacement du Master dit « arrêté — Relancer »",
        [this, effect]
        {
            if (!effect->present)
                return;
            if (auto* external = externalOf(edit_, effect->plugin); external != nullptr)
                endProcess(engine::isolation::hostProcessOf(*external));
        },
        [effect, masterSlotSays] { return !effect->present || !masterSlotSays("arrêté — Relancer").empty(); },
        10000.0);

    add(
        "un clic sur l'emplacement : « Relancer », il retourne dans un hôte",
        [this, effect, masterSlotSays]
        {
            if (!effect->present)
                return;
            note("le Master : « " + masterSlotSays("arrêté") + " »");
            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            auto* slots =
                mixer != nullptr ? mixer->insertsOf(domain::ProjectState::masterTrackId()) : nullptr;
            check(slots != nullptr, "les emplacements du Master");
            if (slots != nullptr)
                click(*slots, {slots->getWidth() / 2, tokens_.integer("metric.mixer.insertHeight") / 2});
        },
        [this, effect, masterSlotSays]
        {
            auto* external = externalOf(edit_, effect->plugin);
            return !effect->present ||
                   (masterSlotSays("arrêté").empty() && external != nullptr &&
                    engine::isolation::statusOf(*external).health == engine::isolation::Health::running);
        },
        20000.0);

    add("relancé, l'effet du Master retiré",
        [this, effect]
        {
            if (!effect->present)
                return;
            check(bus_.execute(std::make_unique<domain::RemovePlugin>(effect->plugin)).ok(), "retiré");
        });

    add("la note relâchée, le plugin d'essai retiré",
        [this, crash]
        {
            if (!crash->present)
                return;
            check(bus_.execute(std::make_unique<domain::RemovePlugin>(crash->plugin)).ok(), "retiré");
        });
}

} // namespace daw::app
