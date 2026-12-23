// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "PluginRack.h"
#include "StallWatch.h"
#include "Verification.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/engine/Isolation.h"
#include "daw/engine/MeterTap.h"
#include "daw/engine/Rendering.h"

#include <array>
#include <cmath>
#include <memory>
#include <string>

// --verify-lecture: the silent playback, seen again at
// steps 58 and 60 of --verify — a looped bar that plays and is not heard,
// every meter at -100 dBFS, the engine playing — once in three runs. A whole
// --verify takes too long to reproduce something that rare, so this run
// builds the same project with the same steps, then plays its first bar
// sixty times.
//
// Each play follows one of five actions, in turn. The first four were the
// suspects; the fifth is the cause found by them:
//   - nothing: the play alone;
//   - an offline render of the live Edit: the steps before 58 render it, and
//     the render frees the playback context and turns every plugin off;
//   - a command: the projection rebuilds the graph while nothing plays;
//   - a sample auditioned: a second callback on the engine's audio device;
//   - the sound card lost, the way a Bluetooth headset that goes away leaves
//     it: the device closed, and none open. The first run that reproduced
//     the silence found it there — 113 readings of 114 with no device, the
//     transport playing. AudioOutputKeeper must reopen one within a second.
// The report ends on how many plays were silent after each action.
//
// An effect of the person sits on the Master first, isolated in
// its host (a Valhalla if there is one): every play goes through a plugin's
// host, and a host that answered too late would make the Master silent.

namespace daw::app
{
namespace
{

constexpr int cyclesPerAction = 15;
constexpr double heardDb = -60.0;
constexpr double secondReadingMs = 500.0;

// The reading is the last one taken in the loud part of a beat
// (loudFromBeat, loudToBeat, Verification.h), whenever the step comes.

constexpr std::array<const char*, 5> actions{
    "rien", "rendu hors ligne", "commande", "écoute d'un sample", "carte son perdue"};

} // namespace

void Verification::addPlaybackCycles()
{
    const auto master = engine::MeterTapPlugin::masterStrip.toStdString();
    // --guet <ms>: a lower threshold, to see what the message thread does
    // between Space and the reading; 200 ms otherwise.
    const auto tokens =
        juce::StringArray::fromTokens(juce::JUCEApplication::getCommandLineParameters(), true);
    const auto guet = tokens.indexOf("--guet");
    const auto thresholdMs = guet >= 0 && guet + 1 < tokens.size() ? tokens[guet + 1].getDoubleValue() : 0.0;
    stallWatch_ = std::make_unique<StallWatch>(thresholdMs > 0.0 ? thresholdMs : 200.0, true);

    auto hosted = std::make_shared<domain::PluginId>();
    add(
        "un effet VST3 de la personne sur le Master, isolé dans son hôte",
        [this, hosted]
        {
            std::optional<domain::PluginRef> found;
            if (rack_ != nullptr)
                for (const auto& ref : rack_->available())
                    if (ref.format == "VST3" && !rack_->isInstrument(ref) &&
                        (!found.has_value() || ref.name == "ValhallaSupermassive"))
                        found = ref;
            if (!found.has_value())
            {
                note("aucun effet VST3 sur cette machine : les lectures ne passent par aucun hôte");
                return;
            }
            *hosted = domain::PluginId::generate();
            domain::PluginInstance instance{};
            instance.id = *hosted;
            instance.ref = *found;
            check(bus_.execute(std::make_unique<domain::InsertPlugin>(domain::ProjectState::masterTrackId(),
                                                                      instance,
                                                                      state_.master().plugins.size()))
                      .ok(),
                  found->name + " sur le Master");
        },
        [this, hosted]
        {
            if (hosted->isNil())
                return true;
            for (auto* plugin : edit_.getMasterPluginList().getPlugins())
                if (plugin != nullptr && plugin->state.getProperty("dawDomainPluginId").toString() ==
                                             juce::String(hosted->toString()))
                    return engine::isolation::hostProcessOf(*plugin) != 0;
            return false;
        },
        30000.0);

    for (int cycle = 0; cycle < cyclesPerAction * static_cast<int>(actions.size()); ++cycle)
    {
        const std::string action = actions[static_cast<std::size_t>(cycle) % actions.size()];
        const auto name = "cycle " + std::to_string(cycle + 1) + " (" + action + ")";

        add(
            name + " : arrêt",
            [this]
            {
                if (clock_.isPlaying())
                    key(juce::KeyPress{juce::KeyPress::spaceKey});
            },
            [this] { return !clock_.isPlaying(); },
            3000.0);

        add(
            name + " : " + action,
            [this, action]
            {
                if (action == "rendu hors ligne")
                {
                    check(engine::renderAsPlayed(edit_, folder_.getChildFile("cycle-rendu.wav")),
                          "le rendu hors ligne de l'Edit vivant aboutit");
                }
                else if (action == "commande")
                {
                    // Net nothing: the first track muted, then unmuted. Two
                    // commands, two projections, the graph rebuilt twice.
                    if (!state_.tracks().empty())
                    {
                        const auto track = state_.tracks().front().id;
                        static_cast<void>(bus_.execute(std::make_unique<domain::SetTrackMuted>(track, true)));
                        static_cast<void>(
                            bus_.execute(std::make_unique<domain::SetTrackMuted>(track, false)));
                    }
                }
                else if (action == "écoute d'un sample")
                {
                    clickBrowserSample("Kick 808.wav");
                }
                else if (action == "carte son perdue")
                {
                    if (output_ == nullptr)
                    {
                        check(false, "le gardien de la carte son est branché");
                        return;
                    }
                    reopenedBefore_ = output_->reopenCount();
                    output_->loseOutputForTest();
                    check(output_->outputName().isEmpty(), "la carte son est fermée, comme un casque parti");
                }
            },
            [this, action]
            {
                if (action == "écoute d'un sample")
                    return samples_.auditionPeakDb() > heardDb;
                if (action == "carte son perdue")
                    return output_ != nullptr && output_->outputName().isNotEmpty();
                return true;
            },
            3000.0);

        if (action == "carte son perdue")
            add(name + " : une carte rouverte, et l'écran le dit",
                [this]
                {
                    if (output_ == nullptr)
                        return;
                    note("sortie rouverte : « " + output_->outputName().toStdString() + " »");
                    check(output_->reopenCount() == reopenedBefore_ + 1, "rouverte une fois");
                    check(clock_.outputNotice().starts_with("sortie : "),
                          "sous la position : « " + clock_.outputNotice() + " »");
                    check(!clock_.outputLost(), "la sortie n'est plus dite perdue");
                });

        add(
            name + " : Espace, la boucle s'entend",
            [this]
            {
                press("SONG");
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetLoop>(true, 0.0, 4.0)));
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetPosition>(0.0)));
                playbackSeen_.clear();
                recordingPlayback_ = true;
                static_cast<void>(stallWatch_->take());
                stallWatch_->arm(true);
                levels_.addChangeListener(this);
                key(juce::KeyPress{juce::KeyPress::spaceKey});
            },
            [this, master] { return clock_.isPlaying() && levelOf(master).peakDb > heardDb; },
            6000.0);

        // The reading waits for the meter to have been read in a loud part
        // of a beat, or for the third one to be past: with
        // the display off, the message thread once stopped for 450 ms at the
        // start of the play, and the reading came before the second beat. A
        // meter not read there says nothing of the sound: counted apart.
        add(
            name + " : un temps fort relu",
            {},
            [this]
            {
                const auto loud = std::any_of(playbackSeen_.begin(),
                                              playbackSeen_.end(),
                                              [](const auto& seen)
                                              {
                                                  const auto inBeat = seen.first - std::floor(seen.first);
                                                  return inBeat >= loudFromBeat && inBeat <= loudToBeat;
                                              });
                return loud || clock_.positionBeats() >= 2.0 + loudToBeat + 0.05;
            },
            4000.0);

        add(
            name + " : relevé",
            [this, action]
            {
                recordingPlayback_ = false;
                stallWatch_->arm(false);
                for (const auto& stop : stallWatch_->take())
                {
                    note(stop);
                    ++stalls_;
                }
                auto level = engine::StripLevel::floorDb;
                double at = -1.0;
                for (const auto& [beats, peakDb] : playbackSeen_)
                {
                    const auto inBeat = beats - std::floor(beats);
                    if (inBeat >= loudFromBeat && inBeat <= loudToBeat)
                    {
                        level = peakDb;
                        at = beats;
                    }
                }
                ++cyclesByAction_[action];
                if (at < 0.0)
                {
                    cycleSilent_ = false;
                    ++unreadByAction_[action];
                    note("le vu-mètre n'a été lu dans aucun temps fort : " +
                         std::to_string(playbackSeen_.size()) + " relevés" +
                         (playbackSeen_.empty()
                              ? std::string{}
                              : ", de " + juce::String(playbackSeen_.front().first, 2).toStdString() + " à " +
                                    juce::String(playbackSeen_.back().first, 2).toStdString() + " temps"));
                    return;
                }
                cycleSilent_ = level <= heardDb;
                if (!cycleSilent_)
                {
                    note("master : crête " + juce::String(level, 1).toStdString() + " dBFS à " +
                         juce::String(at, 2).toStdString() + " temps");
                    return;
                }
                note("master : crête " + juce::String(level, 1).toStdString() + " dBFS à " +
                     juce::String(at, 2).toStdString() + " temps");

                ++silentByAction_[action];
                const auto path = probe_ != nullptr ? probe_->describeAudio() : std::string{"pas de sonde"};
                note("SILENCE. chemin audio : " + path);
                juce::Logger::writeToLog(
                    juce::String::fromUTF8(("lecture muette, " + action + " : " + path).c_str()));
            },
            [this] { return juce::Time::getMillisecondCounterHiRes() - startedAtMs_ >= secondReadingMs; },
            secondReadingMs + 1000.0);

        add(name + " : second relevé, puis arrêt",
            [this, action]
            {
                if (cycleSilent_)
                {
                    const auto path =
                        probe_ != nullptr ? probe_->describeAudio() : std::string{"pas de sonde"};
                    note("0,5 s après : " + path);
                    juce::Logger::writeToLog(
                        juce::String::fromUTF8(("lecture muette, 0,5 s après : " + path).c_str()));
                }
                if (clock_.isPlaying())
                    key(juce::KeyPress{juce::KeyPress::spaceKey});
            });
    }

    add("le compte, par action",
        [this]
        {
            int silent = 0;
            int unread = 0;
            for (const auto* action : actions)
            {
                const auto count = silentByAction_[action];
                silent += count;
                unread += unreadByAction_[action];
                note(std::string{action} + " : " + std::to_string(count) + " lectures muettes sur " +
                     std::to_string(cyclesByAction_[action]) + ", " +
                     std::to_string(unreadByAction_[action]) + " sans relevé dans un temps fort");
            }
            const auto total = std::to_string(cyclesPerAction * static_cast<int>(actions.size()));
            check(silent == 0, "aucune lecture muette sur " + total);
            check(unread == 0, "le vu-mètre relu dans un temps fort à chaque lecture, sur " + total);
            check(stalls_ == 0,
                  "le fil des messages jamais arrêté plus de 200 ms pendant une lecture (" +
                      std::to_string(stalls_) + ")");
        });
}

} // namespace daw::app
