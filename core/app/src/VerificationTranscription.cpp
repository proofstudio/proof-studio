// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "StemSession.h"
#include "Verification.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/panels/CanvasPanel.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <array>
#include <cmath>
#include <memory>
#include <numbers>

// --verify-transcription: « En faire des notes » played by the
// window's hand on a melody known in advance, written here:
//   - the clip's menu (Alt + right click: Windows gives Alt from the real keyboard, which the hand cannot
//   press,
//     so the menu is opened as the gesture opens it), then « En faire des notes », « Une mélodie » by its
//     keys;
//   - the clip separated (the CI's band filters, as every verification but --verify-stems) and its voice
//     and rest transcribed by the real Basic Pitch, off the message thread;
//   - the notes on a new channel, in a new pattern at the clip's beat, where they were played, one entry;
//   - the clip left as it is; Ctrl+Z by the hand gives the project back, to the byte;
//   - transcribed again, from the cache, then refused: nothing stays.
// Local only: the transcriber's model is downloaded on first use, never by the CI.

namespace daw::app
{
namespace
{

constexpr double rate = 44100.0;
constexpr double clipBeats = 8.0;
constexpr double transcriptionTimeoutMs = 30.0 * 60.0 * 1000.0; // the first run installs the models

// C major, C5 to C6: a note every 0.6 s, 0.5 s long, its fundamental in the voice's band of the filters.
constexpr std::array<int, 8> melody{72, 74, 76, 77, 79, 81, 83, 84};
constexpr double step = 0.6;
constexpr double held = 0.5;

struct TranscriptionRun
{
    domain::TrackId track;
    domain::LaneId lane;
    domain::AudioClipId clip;
    std::string before;
    std::size_t depth{0};
};

juce::File melodyFile(const juce::File& folder)
{
    const auto file = folder.getChildFile("notes").getChildFile("melodie.wav");
    static_cast<void>(file.getParentDirectory().createDirectory());
    const auto frames = static_cast<int>((step * melody.size() + 1.0) * rate);
    juce::AudioBuffer<float> buffer{1, frames};
    buffer.clear();
    for (std::size_t index = 0; index < melody.size(); ++index)
    {
        const auto hertz = 440.0 * std::pow(2.0, (melody[index] - 69) / 12.0);
        const auto start = static_cast<int>(static_cast<double>(index) * step * rate);
        for (int i = 0; i < static_cast<int>(held * rate) && start + i < frames; ++i)
        {
            const auto t = i / rate;
            const auto shape = std::min(t / 0.005, 1.0) * std::exp(-t / 0.6);
            double tone = 0.0;
            for (int k = 1; k <= 3; ++k)
                tone += std::sin(2.0 * std::numbers::pi * hertz * k * t) / (k * k);
            buffer.addSample(0, start + i, static_cast<float>(0.4 * shape * tone));
        }
    }
    static_cast<void>(file.deleteFile());
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
    auto writer = wav.createWriterFor(
        stream,
        juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(1).withBitsPerSample(16));
    if (writer == nullptr || !writer->writeFromAudioSampleBuffer(buffer, 0, frames))
        return {};
    writer.reset(); // the file closed before it is imported
    return file;
}

bool settled(const StemSession& stems)
{
    return stems.stage() == ui::StemHost::Stage::idle || stems.stage() == ui::StemHost::Stage::failed;
}

} // namespace

void Verification::buildTranscription()
{
    auto run = std::make_shared<TranscriptionRun>();
    const auto written = [this] { return domain::json::write(state_.toValue()); };
    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };
    const auto ctrlZ = juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0};

    if (stems_ == nullptr)
    {
        add("le séparateur est là", [this] { check(false, "une session de séparation dans ce processus"); });
        return;
    }

    add("Notes : une mélodie connue, huit notes de do à do, posée en clip au temps 8, sur sa ligne",
        [this, run, written]
        {
            const auto file = melodyFile(folder_);
            check(file.existsAsFile(), "la mélodie est écrite");
            const auto sample = samples_.import(file);
            check(sample.ok(), "elle entre dans le magasin du projet");
            if (!sample)
                return;
            run->track = domain::TrackId::generate();
            run->lane = domain::LaneId::generate();
            run->clip = domain::AudioClipId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddTrack>(run->track, "Mélodie", 0.0));
            commands.push_back(
                std::make_unique<domain::CreateLane>(run->lane, "Mélodie", state_.lanes().size()));
            commands.push_back(std::make_unique<domain::PlaceAudio>(
                run->clip, run->track, sample.value(), clipBeats, run->lane));
            domain::GroupOptions group;
            group.label = "notes : la mélodie";
            check(bus_.executeGroup(std::move(commands), group).ok(), "posée");
            run->before = written();
            run->depth = depth();
        });

    add(
        "Notes : le menu du clip (Alt + clic droit) s'ouvre",
        [this, run, canvas]
        {
            view_.showPage("canvas", true);
            settle();
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            // Windows gives Alt from the real keyboard, which the hand cannot press: the
            // menu is opened as the gesture opens it, then played by its keys.
            view->showAudioClipMenu(run->clip);
        },
        [] { return juce::Component::getCurrentlyModalComponent() != nullptr; },
        3000.0);

    add(
        "Notes : « En faire des notes » ouvre ses trois rôles (↓ ↓ →, comme au clavier)",
        [this]
        {
            // Retour on an item that holds a menu triggers nothing in JUCE: → opens it, its first item lit.
            auto* menu = juce::Component::getCurrentlyModalComponent();
            if (menu == nullptr)
                return check(false, "un menu est ouvert");
            parkPointer(); // an item under the pointer stays lit (chooseMenuItem)
            for (const auto key :
                 {juce::KeyPress::downKey, juce::KeyPress::downKey, juce::KeyPress::rightKey})
                static_cast<void>(menu->keyPressed(juce::KeyPress{key}));
        },
        [] { return juce::Component::getNumCurrentlyModalComponents() >= 2; },
        3000.0);

    add(
        "Notes : « Une mélodie » (Retour) : séparée puis transcrite hors du fil des messages, posée en un "
        "groupe",
        [this]
        {
            auto* roles = juce::Component::getCurrentlyModalComponent();
            if (roles == nullptr)
                return check(false, "les trois rôles sont ouverts");
            static_cast<void>(roles->keyPressed(juce::KeyPress{juce::KeyPress::returnKey}));
        },
        [this] { return stems_->laid() || stems_->stage() == ui::StemHost::Stage::failed; },
        transcriptionTimeoutMs);

    add("Notes : un canal neuf « melodie · notes », un pattern au temps du clip, les notes où elles ont été "
        "jouées",
        [this, run]
        {
            check(stems_->stage() != ui::StemHost::Stage::failed, "rien n'a échoué : " + stems_->status());
            check(stems_->laidNotes(), "la carte attend des notes, pas des stems");
            note("la carte : " + stems_->status());
            check(depth() == run->depth + 1, "une seule entrée d'historique");
            const auto& entries = history_.entries();
            const auto* last = history_.cursor() > 0 ? &entries[history_.cursor() - 1] : nullptr;
            check(last != nullptr && last->actor == domain::Actor::generator,
                  "marquée générateur : l'apprentissage du style ne la lit pas comme ta main");
            check(state_.findAudioClip(run->clip) != nullptr, "le clip reste");
            const auto& tracks = state_.tracks();
            check(std::any_of(tracks.begin(),
                              tracks.end(),
                              [](const domain::Track& track) { return track.name == "melodie · notes"; }),
                  "le canal « melodie · notes »");
            const auto& patterns = state_.patterns();
            const auto found = std::find_if(patterns.begin(),
                                            patterns.end(),
                                            [](const domain::Pattern& pattern)
                                            { return pattern.name == "melodie · notes"; });
            if (found == patterns.end() || found->clips.empty())
                return check(false, "le pattern « melodie · notes »");
            const auto block = std::find_if(state_.arrangement().begin(),
                                            state_.arrangement().end(),
                                            [&found](const domain::Placement& placement)
                                            { return placement.patternId == found->id; });
            check(block != state_.arrangement().end() && std::abs(block->startBeats - clipBeats) < 1e-9,
                  "son bloc au temps du clip");
            const auto beatsPerSecond = state_.tempoAt(clipBeats) / 60.0;
            const auto& heard = found->clips.front().notes;
            int matched = 0;
            for (std::size_t index = 0; index < melody.size(); ++index)
            {
                const auto at = static_cast<double>(index) * step * beatsPerSecond;
                matched += std::any_of(heard.begin(),
                                       heard.end(),
                                       [&](const domain::Note& note) {
                                           return note.pitch == melody[index] &&
                                                  std::abs(note.startBeats - at) < 0.05 * beatsPerSecond;
                                       })
                               ? 1
                               : 0;
            }
            note(std::to_string(heard.size()) + " notes écrites, " + std::to_string(matched) +
                 " des 8 jouées retrouvées à leur hauteur et à 50 ms près");
            check(matched >= 7, "7 des 8 notes au moins, à leur hauteur et à leur place");
            check(heard.size() <= melody.size() + 2, "pas plus de deux notes de trop");
        });

    add(
        "Notes : Ctrl+Z à la main : le projet d'avant, à l'octet",
        [this, canvas, ctrlZ]
        {
            // The menus gone, no component holds the keyboard: the canvas takes it, as a click would give it.
            if (auto* view = canvas(); view != nullptr)
                view->grabKeyboardFocus();
            check(handKey(ctrlZ), "Ctrl+Z est pris");
        },
        [this, run, written] { return depth() == run->depth && written() == run->before; },
        3000.0);

    add(
        "Notes : transcrite de nouveau, les stems du cache, puis « Refuser » : rien ne reste",
        [this, run] { stems_->transcribe(run->clip, domain::transcription::Role::melody); },
        [this] { return stems_->laidNotes() || stems_->stage() == ui::StemHost::Stage::failed; },
        transcriptionTimeoutMs);

    add("Notes : refusées, le projet d'avant à l'octet",
        [this, run, written]
        {
            check(stems_->laidNotes(), "les notes attendaient sur la carte");
            check(stems_->refuse().empty(), "refusées sans phrase : elles étaient le dernier geste");
            check(written() == run->before && depth() == run->depth, "le projet et l'historique d'avant");
            check(settled(*stems_), "plus rien ne tourne");
        });
}

} // namespace daw::app
