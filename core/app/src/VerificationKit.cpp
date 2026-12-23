// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "KitSession.h"
#include "Verification.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/DirectionCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/kit/Choice.h"
#include "daw/domain/kit/Replace.h"
#include "daw/domain/project/PatternNames.h"
#include "daw/domain/serialization/Json.h"
#include "daw/engine/MeterTap.h"
#include "daw/ui/model/PatternEditing.h"
#include "daw/ui/panels/BrowserPanel.h"
#include "daw/ui/panels/ChannelRackPanel.h"
#include "daw/ui/panels/CopilotPanel.h"
#include "daw/ui/panels/KitPanel.h"
#include "daw/ui/panels/ReplaceView.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <future>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

// --verify-kit: the kit, on a library built here, never the person's:
// sounds whose measures are known, laid out the way a sample pack is. The
// index is built, read back, the kit chosen by its constraints, listened to,
// laid down in one group and taken back by one Ctrl+Z; then what the index
// costs on ten thousand files.

namespace daw::app
{
namespace
{

constexpr double rate = 48000.0;
constexpr std::size_t bigLibrary = 44000; // a large library, as found on a real machine

void writeWav(const juce::File& file, const std::vector<float>& samples, int bits = 24)
{
    static_cast<void>(file.getParentDirectory().createDirectory());
    static_cast<void>(file.deleteFile());
    juce::AudioBuffer<float> buffer{1, static_cast<int>(samples.size())};
    buffer.copyFrom(0, 0, samples.data(), static_cast<int>(samples.size()));
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(
        stream,
        juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(1).withBitsPerSample(bits));
    if (writer != nullptr)
        static_cast<void>(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
}

// A tone gliding from `from` to `to` Hz in `glide` s, fading by `decay` dB/s.
std::vector<float>
tone(double from, double to, double glide, double seconds, double decay, double level = 0.8)
{
    std::vector<float> samples(static_cast<std::size_t>(seconds * rate));
    double phase = 0.0;
    for (std::size_t index = 0; index < samples.size(); ++index)
    {
        const auto t = static_cast<double>(index) / rate;
        const auto hz = t < glide ? from * std::pow(to / from, t / glide) : to;
        phase += 2.0 * std::numbers::pi * hz / rate;
        samples[index] = static_cast<float>(level * std::pow(10.0, -decay * t / 20.0) * std::sin(phase));
    }
    return samples;
}

// Noise, a first difference of it (bright) or not, fading.
std::vector<float> noise(double seconds, double decay, unsigned seed, int differences)
{
    std::vector<float> samples(static_cast<std::size_t>(seconds * rate));
    std::mt19937 random{seed};
    std::uniform_real_distribution<float> uniform{-0.5f, 0.5f};
    float previous = 0.0f;
    for (std::size_t index = 0; index < samples.size(); ++index)
    {
        const auto value = uniform(random);
        auto shaped = value;
        if (differences > 0)
            shaped = value - previous;
        previous = value;
        samples[index] =
            static_cast<float>(shaped * std::pow(10.0, -decay * static_cast<double>(index) / rate / 20.0));
    }
    return samples;
}

std::string fixedOf(double value, int decimals = 2)
{
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%.*f", decimals, value);
    return text.data();
}

std::string fileOf(const std::string& path)
{
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

} // namespace

struct Verification::KitRun
{
    juce::File library;
    juce::File big;
    std::future<bool> bigErased;
    std::map<std::string, std::string> expectedRoles; // file name, role token
    std::vector<std::string> firstKit;
    std::string projectBefore;
    std::size_t depthBefore{0};
    std::size_t tracksBefore{0};
    juce::Time personalIndexBefore;
    bool personalIndexExisted{false};
};

void Verification::buildKit()
{
    auto run = std::make_shared<KitRun>();
    const auto window = [this]() -> ui::KitPanel* { return dynamic_cast<ui::KitPanel*>(panel("kit")); };
    const auto settled = [this]
    { return kitSession_ != nullptr && kitSession_->stage() != ui::KitHost::Stage::indexing; };

    // « Fais-moi une batterie » was a mute line. Before any library: Proof's own
    // sounds, as a beginner has them. The generator writes the rows; the master hears them.
    struct Drums
    {
        std::string before;
        std::size_t depth{0};
        std::size_t tracks{0};
    };
    auto drums = std::make_shared<Drums>();
    const auto master = engine::MeterTapPlugin::masterStrip.toStdString();
    add("« Fais-moi une batterie », sans clé ni sons à soi : kick, caisse claire, charley, chacun sur un son "
        "de Proof, trois rangées différentes, un seul groupe",
        [this, drums]
        {
            if (kitSession_ != nullptr && !kitSession_->library().empty())
                note("la bibliothèque n'est pas vide : " + std::to_string(kitSession_->library().size()) +
                     " sons");
            drums->before = domain::json::write(state_.toValue());
            drums->depth = depth();
            drums->tracks = state_.tracks().size();
            const auto patternsBefore = state_.patterns().size();
            copilot_.ask("Fais-moi une batterie");
            const auto& lines = copilot_.transcript();
            if (!lines.empty())
                note("réponse : « " + lines.back().text + " »");
            check(!lines.empty() && lines.back().text.rfind("Ta batterie", 0) == 0,
                  "Proof dit ce qu'il a écrit");
            check(depth() == drums->depth + 1, "un seul pas d'historique");
            check(state_.tracks().size() == drums->tracks + 3, "trois canaux de plus");
            check(state_.patterns().size() == patternsBefore + 1, "un pattern de plus");
            if (state_.patterns().size() != patternsBefore + 1)
                return;
            const auto& pattern = state_.patterns().back();
            std::vector<std::set<double>> rows;
            for (const auto& clip : pattern.clips)
            {
                const auto* track = state_.findTrack(clip.trackId);
                check(track != nullptr && track->sample.has_value(),
                      "« " + (track != nullptr ? track->name : std::string{"?"}) + " » joue un son");
                std::set<double> onsets;
                for (const auto& each : clip.notes)
                    onsets.insert(each.startBeats);
                check(!onsets.empty(), std::to_string(onsets.size()) + " coups");
                rows.push_back(std::move(onsets));
            }
            check(rows.size() == 3 && rows[0] != rows[1] && rows[1] != rows[2] && rows[0] != rows[2],
                  "trois rangées différentes");
        });

    add(
        "elle s'entend : le master sonne pendant la lecture",
        [this] { static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>())); },
        [this, master] { return clock_.isPlaying() && levelOf(master).peakDb > -60.0f; },
        8000.0);

    add("à l'arrêt, un Ctrl+Z : la batterie partie, le projet à l'octet",
        [this, drums]
        {
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            check(bus_.undo().ok(), "défait");
            check(domain::json::write(state_.toValue()) == drums->before, "le même projet, octet pour octet");
        });

    add("une bibliothèque construite : des 808, des kicks, des caisses claires, des charleys, des "
        "percussions",
        [this, run]
        {
            if (kitSession_ == nullptr)
            {
                check(false, "la session du kit est branchée");
                return;
            }
            const auto personal = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                                      .getChildFile("DAW IA/samples-index.json");
            run->personalIndexExisted = personal.existsAsFile();
            run->personalIndexBefore = personal.getLastModificationTime();

            run->library = folder_.getChildFile("bibliotheque");
            static_cast<void>(run->library.deleteRecursively());
            const auto put = [&](const std::string& path, const std::vector<float>& sound, const char* role)
            {
                writeWav(run->library.getChildFile(juce::String::fromUTF8(path.c_str())), sound);
                run->expectedRoles[fileOf(path)] = role;
            };
            // 808s: A1 in tune, A1 30 cents flat, G1, E2 (the fifth of A).
            put("808/808 A.wav", tone(55.0 * std::pow(2.0, 2.0 / 12.0), 55.0, 0.06, 1.2, 10.0), "808");
            put("808/808 A grave.wav",
                tone(55.0 * std::pow(2.0, -0.3 / 12.0), 55.0 * std::pow(2.0, -0.3 / 12.0), 0.0, 1.2, 10.0),
                "808");
            put("808/808 G.wav", tone(49.0, 49.0, 0.0, 1.2, 10.0), "808");
            put("808/808 E.wav", tone(82.4, 82.4, 0.0, 1.2, 10.0), "808");
            // Kicks: one whose low end sits on the 808's (55 Hz), the others
            // higher, of many shapes: a role is measured against its own.
            put("Kicks/Kick Colle.wav", tone(120.0, 55.0, 0.03, 0.4, 40.0), "kick");
            for (int index = 0; index < 7; ++index)
            {
                const auto low = 85.0 + 6.0 * index;
                put("Kicks/Kick " + std::to_string(index + 1) + ".wav",
                    tone(low * (1.8 + 0.1 * index),
                         low,
                         0.02 + 0.005 * index,
                         0.25 + 0.03 * index,
                         70.0 - 4.0 * index),
                    "kick");
            }
            // Snares and claps: noise, with a body for some.
            for (int index = 0; index < 6; ++index)
            {
                auto snare =
                    noise(0.2 + 0.03 * index, 55.0 - 4.0 * index, 11U + static_cast<unsigned>(index), 1);
                const auto body = tone(
                    220.0 - 10.0 * index, 190.0 - 10.0 * index, 0.02, 0.2 + 0.03 * index, 40.0, 0.05 * index);
                for (std::size_t at = 0; at < snare.size() && at < body.size(); ++at)
                    snare[at] += body[at];
                put("Snares/Snare " + std::to_string(index + 1) + ".wav", snare, "snare");
            }
            put("Claps/Clap 01.wav", noise(0.2, 60.0, 30, 1), "clap");
            // Hats: closed short, open long.
            for (int index = 0; index < 6; ++index)
                put("Hats/HH " + std::to_string(index + 1) + ".wav",
                    noise(0.07 + 0.01 * index, 320.0 - 15.0 * index, 21U + static_cast<unsigned>(index), 1),
                    "closedHat");
            for (int index = 0; index < 4; ++index)
                put("Hats/Open Hat " + std::to_string(index + 1) + ".wav",
                    noise(0.5 + 0.1 * index, 30.0 - 3.0 * index, 41U + static_cast<unsigned>(index), 1),
                    "openHat");
            for (int index = 0; index < 4; ++index)
                put("Perc/Shaker " + std::to_string(index + 1) + ".wav",
                    noise(0.12 + 0.02 * index, 130.0 - 10.0 * index, 51U + static_cast<unsigned>(index), 1),
                    "percussion");
            // Not audio: left out, said.
            static_cast<void>(run->library.getChildFile("Snares/Casse.wav").replaceWithText("pas un son"));
            // A name that says nothing: measured, no role.
            writeWav(run->library.getChildFile("Divers/Ambiance.wav"), noise(1.0, 3.0, 61, 0));

            samples_.addFolder(run->library);
            check(true,
                  std::to_string(run->expectedRoles.size()) +
                      " samples à un rôle, un illisible, un sans nom");
        });

    add("la tonalité du projet : la mineur (direction.set)",
        [this]
        {
            domain::direction::Direction direction = state_.direction();
            direction.corrections.key = domain::generation::Key{9, domain::generation::Mode::minor};
            check(bus_.execute(std::make_unique<domain::SetDirection>(direction)).ok(),
                  "la tonalité est posée");
        });

    add(
        "la page « Kit » s'ouvre",
        [this] { view_.showPage("kit", true); },
        [window] { return window() != nullptr && window()->isShowing(); },
        3000.0);

    add(
        "« Mesurer mes samples » : l'index se construit hors du fil des messages",
        [window]
        {
            if (auto* kit = window(); kit != nullptr)
                kit->measure();
        },
        settled,
        120000.0);

    add("l'index : chaque sample mesuré une fois, son rôle reconnu, rangé avec les réglages de la machine",
        [this, run]
        {
            const auto* built = kitSession_ != nullptr ? kitSession_->lastBuild() : nullptr;
            if (built == nullptr)
            {
                check(false,
                      "un index : " + (kitSession_ != nullptr ? kitSession_->status() : std::string{}));
                return;
            }
            note(kitSession_->status());
            note(std::to_string(built->measured) + " mesurés, " + std::to_string(built->reused) +
                 " repris, " + std::to_string(built->unreadable) + " illisible(s), " +
                 fixedOf(built->seconds) + " s");
            check(built->measured == run->expectedRoles.size() + 1, "tous les sons lisibles sont mesurés");
            check(built->unreadable == 1, "le fichier qui n'est pas un son est écarté");
            std::size_t right = 0;
            for (const auto& entry : built->entries)
            {
                const auto name = fileOf(entry.path);
                const auto expected = run->expectedRoles.find(name);
                const std::string got = entry.role ? std::string{domain::kit::tokenOf(*entry.role)} : "aucun";
                if (expected == run->expectedRoles.end())
                {
                    check(!entry.role.has_value(), name + " : aucun rôle (" + got + ")");
                    continue;
                }
                if (got == expected->second)
                    ++right;
                else
                    note(name + " : " + got + " au lieu de " + expected->second);
                if (entry.role == domain::kit::Role::bass808)
                    note(name + " : " + domain::kit::noteName(entry.features.pitchClass) + " " +
                         fixedOf(entry.features.cents, 0) + " cents, glissade " +
                         fixedOf(entry.features.glideSemitones, 1) + " demi-tons");
            }
            check(right == run->expectedRoles.size(),
                  std::to_string(right) + " rôles sur " + std::to_string(run->expectedRoles.size()) +
                      " reconnus");
            check(settings_.getChildFile("samples-index.json").existsAsFile(),
                  "l'index est rangé avec les réglages de la vérification");
        });

    add("« Composer un kit », axes au centre : la 808 en la, un kick qui lui laisse le grave",
        [this, run, window]
        {
            auto* kit = window();
            if (kit == nullptr || kitSession_ == nullptr || kitSession_->lastBuild() == nullptr)
                return;
            kit->setAxes({});
            kit->compose();
            const auto* chosen = kitSession_->kit();
            if (chosen == nullptr)
            {
                check(false, "un kit");
                return;
            }
            for (const auto& line : kit->shown())
                note(line);
            const auto byRole = [&](domain::kit::Role role) -> const domain::kit::Pick*
            {
                for (const auto& pick : chosen->picks)
                    if (pick.role == role)
                        return &pick;
                return nullptr;
            };
            const auto featuresOf = [&](const std::string& path) -> const domain::kit::Features*
            {
                for (const auto& entry : kitSession_->lastBuild()->entries)
                    if (entry.path == path)
                        return &entry.features;
                return nullptr;
            };

            const auto* bass = byRole(domain::kit::Role::bass808);
            const auto* kick = byRole(domain::kit::Role::kick);
            check(bass != nullptr && fileOf(bass->path) == "808 A.wav", "la 808 en la, à ±15 cents");
            check(kick != nullptr && fileOf(kick->path) != "Kick Colle.wav",
                  "pas le kick posé sur le grave de la 808");
            if (bass != nullptr && kick != nullptr)
            {
                const auto* b = featuresOf(bass->path);
                const auto* k = featuresOf(kick->path);
                if (b != nullptr && k != nullptr)
                {
                    const auto correlation = domain::kit::lowCorrelation(*k, *b);
                    const auto ratio = k->lowPeakHz / b->pitchHz;
                    note("corrélation des graves " + fixedOf(correlation) + ", rapport " + fixedOf(ratio));
                    check(correlation < domain::kit::overlapCorrelation, "les graves ne se recouvrent pas");
                    check(ratio >= domain::kit::lowApart || ratio <= 1.0 / domain::kit::lowApart,
                          "un quart d'écart au moins");
                    check(std::abs(b->cents) <= domain::kit::tunedCents, "accordée à 15 cents");
                }
            }
            bool together = true;
            for (const auto& a : chosen->picks)
                for (const auto& b : chosen->picks)
                    together = together &&
                               std::abs(a.axes.bright - b.axes.bright) <= domain::kit::colourApart &&
                               std::abs(a.axes.ample - b.axes.ample) <= domain::kit::colourApart &&
                               std::abs(a.axes.dirty - b.axes.dirty) <= domain::kit::colourApart;
            check(together, "chaque élément à 0,75 des autres sur chaque axe");
            check(chosen->picks.size() >= 5, std::to_string(chosen->picks.size()) + " éléments");
            // In a narrow window the buttons went on two rows
            // and the list was drawn over the status line. Read at the width
            // of three buttons, then given back its place.
            const auto place = kit->getBounds();
            kit->setSize(tokens_.integer("metric.kit.buttonWidth") * 3, kit->getHeight());
            check(kit->listArea().getY() >= kit->statusBounds().getBottom(),
                  "fenêtre étroite, les boutons sur plusieurs rangées : la liste sous la ligne d'état");
            kit->setSize(place.getWidth(), place.getHeight());
            run->firstKit.clear();
            for (const auto& pick : chosen->picks)
                run->firstKit.push_back(pick.path);
        });

    add("le même choix à entrée égale",
        [this, run, window]
        {
            auto* kit = window();
            if (kit == nullptr || kitSession_ == nullptr)
                return;
            kit->compose();
            std::vector<std::string> again;
            if (const auto* chosen = kitSession_->kit(); chosen != nullptr)
                for (const auto& pick : chosen->picks)
                    again.push_back(pick.path);
            check(again == run->firstKit, "le même kit");
        });

    add(
        "« Écouter » : deux mesures du kit, mixées en mémoire, jouées par la prévisualisation",
        [window]
        {
            if (auto* kit = window(); kit != nullptr)
                kit->listen();
        },
        [this]
        {
            return kitSession_ != nullptr && samples_.auditioned() == kitSession_->previewFile() &&
                   samples_.auditionPeakDb() > -40.0f;
        },
        5000.0);

    add("« Poser le kit » : une piste par élément sur son sample, un seul groupe",
        [this, run, window]
        {
            auto* kit = window();
            if (kit == nullptr || kitSession_ == nullptr || kitSession_->kit() == nullptr)
                return;
            kitSession_->stop();
            run->projectBefore = domain::json::write(state_.toValue());
            run->depthBefore = depth();
            run->tracksBefore = state_.tracks().size();
            check(kit->pose(), "posé");
            note(kitSession_->status());
            const auto picks = kitSession_->kit()->picks.size();
            check(depth() == run->depthBefore + 1, "un seul pas d'historique");
            check(state_.tracks().size() == run->tracksBefore + picks,
                  std::to_string(picks) + " pistes de plus");
            std::size_t sampled = 0;
            for (std::size_t index = run->tracksBefore; index < state_.tracks().size(); ++index)
                sampled += state_.tracks()[index].sample.has_value() ? 1 : 0;
            check(sampled == picks, "chacune sur son sample");
        });

    add("un Ctrl+Z : le projet comme avant, à l'octet",
        [this, run]
        {
            check(bus_.undo().ok(), "défait");
            check(domain::json::write(state_.toValue()) == run->projectBefore,
                  "le même projet, octet pour octet");
        });

    // « Partir d'un kit » writes the
    // starting drums of the project's tempo on the kit too.
    add("« Partir d'un kit » : « Poser kit et batterie », le kit et une batterie de départ, un seul groupe",
        [this, run, window]
        {
            auto* kit = window();
            if (kit == nullptr || kitSession_ == nullptr)
                return;
            kitSession_->startFromKit(true);
            kit->compose();
            kitSession_->dispatchPendingMessages(); // the page hears the session on its next message
            check(kit->poseText() == juce::String::fromUTF8("Poser kit et batterie"),
                  "le bouton : « " + kit->poseText().toStdString() + " »");
            const auto picks = kitSession_->kit() != nullptr ? kitSession_->kit()->picks.size() : 0;
            const auto placed = state_.arrangement().size();
            const auto free = domain::freePatternName(domain::shownNames(state_));
            check(kit->pose(), "posé");
            note(kitSession_->status());
            check(depth() == run->depthBefore + 1, "un seul pas d'historique");
            check(state_.tracks().size() == run->tracksBefore + picks,
                  std::to_string(picks) + " canaux de plus, un par son");
            const auto& patterns = state_.patterns();
            const auto drums = std::find_if(patterns.begin(),
                                            patterns.end(),
                                            [&free](const auto& pattern) { return pattern.name == free; });
            check(drums != patterns.end(), "un pattern « " + free + " »");
            std::size_t notes = 0;
            if (drums != patterns.end())
                for (const auto& clip : drums->clips)
                    notes += clip.notes.size();
            check(notes > 0, std::to_string(notes) + " coups écrits");
            check(state_.arrangement().size() == placed + 2, "deux blocs dans la toile");
            kitSession_->dispatchPendingMessages();
            check(kitSession_->status().rfind("Kit posé avec sa batterie", 0) == 0,
                  "la page le dit : « " + kitSession_->status() + " »");
            check(!kitSession_->startsFromKit() && kit->poseText() == juce::String::fromUTF8("Poser le kit"),
                  "posé, le bouton redevient « Poser le kit »");
        });

    add("un Ctrl+Z : le kit et sa batterie partis, le projet à l'octet",
        [this, run]
        {
            check(bus_.undo().ok(), "défait");
            check(domain::json::write(state_.toValue()) == run->projectBefore,
                  "le même projet, octet pour octet");
        });

    add(
        "mesurer de nouveau : rien n'est mesuré deux fois",
        [window]
        {
            if (auto* kit = window(); kit != nullptr)
                kit->measure();
        },
        settled,
        60000.0);

    add("l'index relu",
        [this, run]
        {
            const auto* built = kitSession_ != nullptr ? kitSession_->lastBuild() : nullptr;
            if (built == nullptr)
                return;
            note(std::to_string(built->measured) + " mesurés, " + std::to_string(built->reused) +
                 " repris, " + fixedOf(built->seconds, 3) + " s");
            check(built->measured == 0, "aucun sample mesuré deux fois");
            check(built->reused == run->expectedRoles.size() + 1, "tous repris");
        });

    addReplaceRenderSteps(run);

    // --- what the index costs: ten thousand files

    add("quarante-quatre mille samples construits",
        [this, run]
        {
            run->big = folder_.getChildFile("dix-mille");
            static_cast<void>(run->big.deleteRecursively());
            for (std::size_t index = 0; index < bigLibrary; ++index)
            {
                const auto hz = 60.0 + static_cast<double>(index % 400);
                // One sound no word names: « Proches » goes through the whole library for it.
                const auto name = index == 0 ? std::string{"Textures/Verre.wav"}
                                             : "Kicks/Kick " + std::to_string(index) + ".wav";
                writeWav(run->big.getChildFile(name), tone(hz * 2.0, hz, 0.03, 0.25, 50.0), 16);
            }
            samples_.removeFolder(run->library);
            samples_.addFolder(run->big);
            check(true, std::to_string(bigLibrary) + " fichiers de 0,25 s");
        });

    add(
        "l'index des quarante-quatre mille, la première fois",
        [window]
        {
            if (auto* kit = window(); kit != nullptr)
                kit->measure();
        },
        settled,
        900000.0);

    add(
        "puis la seconde, rien n'ayant changé",
        [this]
        {
            if (const auto* built = kitSession_ != nullptr ? kitSession_->lastBuild() : nullptr;
                built != nullptr)
            {
                note("première fois : " + std::to_string(built->measured) + " mesurés en " +
                     fixedOf(built->seconds, 1) + " s, " +
                     fixedOf(built->seconds * 1000.0 /
                                 static_cast<double>(std::max<std::size_t>(1, built->measured)),
                             2) +
                     " ms par fichier, sur " +
                     std::to_string(std::max(1, static_cast<int>(std::thread::hardware_concurrency()) - 1)) +
                     " fils ; machine non garantie au repos");
                check(built->measured == bigLibrary, "tous mesurés");
            }
            if (auto* kit = dynamic_cast<ui::KitPanel*>(panel("kit")); kit != nullptr)
                kit->measure();
        },
        settled,
        300000.0);

    // The browser on those ten thousand: what stops the screen is what a
    // gesture costs the message thread; what the person waits for is said too.
    add(
        "le navigateur : les quarante-quatre mille listés, avec leurs mesures",
        [this] { samples_.indexSamples(); },
        [this]
        {
            const auto entries = samples_.searchIndex();
            return entries != nullptr && entries->size() >= bigLibrary && entries->front().facts.has_value();
        },
        60000.0);

    add(
        "le navigateur : un son sans rôle parmi quarante-quatre mille, « Proches » ouvre son menu",
        [this, run]
        {
            auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser"));
            if (browser == nullptr)
                return check(false, "le navigateur");
            check(browser->selectSound(run->big.getChildFile("Textures/Verre.wav")), "le son est choisi");
            samples_.stopAudition();
            auto* near = button(*browser, "Proches");
            if (near == nullptr || !near->isEnabled())
                return check(false, "« Proches » répond sur un son sans rôle");
            near->triggerClick();
        },
        [] { return juce::Component::getCurrentlyModalComponent() != nullptr; },
        3000.0);
    add(
        "le navigateur : ses voisins parmi tous, sans figer",
        [this]
        {
            if (auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser")); browser != nullptr)
                static_cast<void>(browser->takeLongestHoldMilliseconds());
            chooseMenuItem("comme celui-ci");
        },
        [this]
        {
            auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser"));
            return browser != nullptr && browser->statusText().contains(juce::String::fromUTF8(u8"Échap"));
        },
        5000.0);
    add("le navigateur : « Proches », le coût dit, puis tous les sons",
        [this]
        {
            auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser"));
            if (browser == nullptr)
                return check(false, "le navigateur");
            const auto held = browser->takeLongestHoldMilliseconds();
            note("« Proches » sur un son sans rôle : " + fixedOf(held, 1) + " ms sur le fil des messages");
            // On the search's thread: only its answer, shown, on this one.
            check(held < 16.0, "« Proches » tient le fil moins de 16 ms");
            check(browser->results().size() == domain::kit::mostProposals, "cinq voisins");
            samples_.stopAudition();
            browser->showPlace(1);
        });

    add(
        "le navigateur : la recherche ne prend pas le fil des messages",
        [this]
        {
            auto* search = browserSearch();
            if (search == nullptr)
                return check(false, "le champ de la recherche");
            search->setText("kick", true);
        },
        [this]
        {
            auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser"));
            return browser != nullptr && browser->lastSearchMilliseconds() > 0.0 &&
                   browser->table().getNumRows() >= static_cast<int>(bigLibrary) - 1;
        },
        5000.0);

    add(
        "le navigateur : la réponse en moins de 100 ms ; une flèche ne fige rien, et le son part",
        [this]
        {
            auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser"));
            if (browser == nullptr)
                return;
            const auto cost = browser->lastSearchMilliseconds();
            const auto answer = browser->lastAnswerMilliseconds();
            const auto held = browser->takeLongestHoldMilliseconds();
            note("frappe : " + fixedOf(held, 2) + " ms au plus sur le fil des messages");
            check(held < 16.0, "une frappe tient le fil moins de 16 ms");
            note("recherche sur quarante-quatre mille : " + fixedOf(cost, 1) + " ms de calcul, " +
                 fixedOf(answer, 1) + " ms de la frappe à la table remplie");
            check(answer < 100.0, "la table est remplie moins de 100 ms après la frappe");

            // What the search and the opening of a file used to cost the message
            // thread, at this same place: the state before this session, measured.
            if (const auto entries = samples_.searchIndex(); entries != nullptr)
            {
                const auto from = juce::Time::getMillisecondCounterHiRes();
                static_cast<void>(ui::searchSamples(*entries, "kick", 200));
                note("l'ancienne recherche, sur le fil des messages : " +
                     fixedOf(juce::Time::getMillisecondCounterHiRes() - from, 1) + " ms par frappe");
            }

            samples_.stopAudition();
            browser->table().grabKeyboardFocus();
            auto longest = 0.0;
            for (int row = 0; row < 40; ++row)
            {
                const auto from = juce::Time::getMillisecondCounterHiRes();
                browser->table().selectRow(row);
                longest = std::max(longest, juce::Time::getMillisecondCounterHiRes() - from);
            }
            note("quarante flèches : " + fixedOf(longest, 2) + " ms au plus sur le fil des messages");
            check(longest < 16.0, "une flèche tient le fil moins de 16 ms");

            samples_.stopAudition();
            browser->table().selectRow(50);
        },
        [this] { return samples_.auditionPeakDb() > -60.0f; },
        3000.0);

    add("le coût, dit ; la grande bibliothèque retirée",
        [this, run]
        {
            const auto heard = samples_.auditionStartMilliseconds();
            note("le premier son, après une flèche : " + fixedOf(heard, 1) + " ms, hors latence de la carte");
            check(heard >= 0.0 && heard < 50.0, "le son part moins de 50 ms après la flèche");
            samples_.stopAudition();
            if (auto* search = browserSearch(); search != nullptr)
                search->clear();

            if (const auto* built = kitSession_ != nullptr ? kitSession_->lastBuild() : nullptr;
                built != nullptr)
            {
                note("seconde fois : " + std::to_string(built->reused) + " repris en " +
                     fixedOf(built->seconds, 2) + " s");
                check(built->reused == bigLibrary && built->measured == 0, "rien de mesuré deux fois");
            }
            samples_.removeFolder(run->big);

            const auto personal = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                                      .getChildFile("DAW IA/samples-index.json");
            check(personal.existsAsFile() == run->personalIndexExisted &&
                      (!personal.existsAsFile() ||
                       personal.getLastModificationTime() == run->personalIndexBefore),
                  "l'index de la machine n'est pas touché");
        });

    // Off the message thread: a stall of 14 to 22 s just before the quit is still being written out
    // at its deadline, and the watchdog ended one pass in three that way.
    add(
        "la grande bibliothèque effacée, hors du fil des messages",
        [run] {
            run->bigErased =
                std::async(std::launch::async, [big = run->big] { return big.deleteRecursively(); });
        },
        [run] { return run->bigErased.wait_for(std::chrono::seconds{0}) == std::future_status::ready; },
        300000.0);
}

// --- « Remplacer ce son » ----------------------------------

// Played by the hand at the end of --verify-proof, on a library built here and measured by the Kit
// page: the rack's right click and the panel's door; the card that says nothing is measured yet, Proof's
// own sounds; a word, the proposals that take its step and only its role; a proposal heard alone,
// written in one group, the channel's pattern in a loop with it, « Avant » / « Après », « Refuser »,
// « Remplacer » and Ctrl+Z to the byte; a phrase read by the safe words without a key; an 808 tuned to
// do replaced by another tuned to do too, in the same group. The project is given back to the byte.
void Verification::addReplaceSteps()
{
    using domain::kit::Word;
    struct Run
    {
        juce::File library;
        std::string start;         // the project before the run, written
        std::size_t startDepth{0}; // its history
        domain::TrackId clap;
        domain::TrackId bass;
        domain::PatternId pattern; // where the clap plays
        domain::SampleRef clapSample;
        domain::PlayMode mode{domain::PlayMode::song};
        domain::PatternId shown; // the pattern on screen before the card
        std::string before;      // with the two channels
        std::size_t depth{0};
        std::string kept; // the proposal « Remplacer » keeps
    };
    auto run = std::make_shared<Run>();
    const auto written = [this] { return domain::json::write(state_.toValue()); };
    const auto proofPanel = [this] { return dynamic_cast<ui::CopilotPanel*>(panel("copilot")); };
    const auto card = [proofPanel]() -> ui::ReplaceView*
    {
        auto* shown = proofPanel();
        return shown != nullptr ? &shown->replaceView() : nullptr;
    };
    const auto sampleOf = [this](domain::TrackId id) -> const domain::SampleRef*
    {
        const auto* track = state_.findTrack(id);
        return track != nullptr && track->sample.has_value() ? &*track->sample : nullptr;
    };
    const auto featuresOf = [this](const std::string& path) -> const domain::kit::Features*
    {
        if (kitSession_ != nullptr)
            for (const auto& sample : kitSession_->library())
                if (sample.path == path)
                    return &sample.features;
        return nullptr;
    };
    const auto pressButton = [this, card](juce::Button* button, const std::string& what)
    {
        // In a short panel the card scrolls: brought into view first, as the wheel would.
        if (auto* open = card(); open != nullptr && button != nullptr && open->isParentOf(button))
        {
            open->reveal(*button);
            settle();
        }
        check(button != nullptr && button->isShowing(), "« " + what + " » est à l'écran");
        if (button != nullptr)
            handClick(*button, button->getLocalBounds().getCentre());
        settle();
    };
    // The panel's door on a channel chosen, the pattern being edited with it.
    const auto openDoor = [this, proofPanel, pressButton](domain::TrackId track)
    {
        static_cast<void>(view_.showPage("copilot", true));
        ui::proof::Focus chosen;
        chosen.kind = ui::proof::Focus::Kind::channel;
        chosen.track = track;
        if (const auto* shown = ui::patternEditing::current(state_, selection_); shown != nullptr)
            chosen.pattern = shown->id;
        proof_->setFocus(chosen);
        settle();
        auto* shown = proofPanel();
        pressButton(shown != nullptr ? shown->actionButton(ui::proof::Action::replace) : nullptr,
                    "Remplacer ce son");
    };

    add("« Remplacer ce son » : un canal « Clap » et une 808 accordée en do ; des claps, une caisse claire "
        "et "
        "deux 808 construits, pas encore mesurés",
        [this, run, written]
        {
            run->start = written();
            run->startDepth = depth();
            // Stopped, as the card is most often opened; « Remplacer » is tried with the song playing.
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            run->mode = state_.transport().mode;
            run->shown = selection_.pattern();
            run->library = folder_.getChildFile("remplacer");
            static_cast<void>(run->library.deleteRecursively());
            const auto put = [&run](const char* path, const std::vector<float>& sound)
            { writeWav(run->library.getChildFile(path), sound); };
            put("Claps/Clap Clair.wav", noise(0.3, 60.0, 71, 1)); // a first difference: brighter
            put("Claps/Clap Court.wav", noise(0.18, 60.0, 72, 0));
            put("Claps/Clap Long.wav", noise(0.5, 60.0, 73, 0));
            put("Claps/Clap Voisin.wav", noise(0.3, 60.0, 74, 0));
            put("Snares/Snare Voisine.wav", noise(0.3, 60.0, 75, 0)); // the clap's sound, another role
            put("808/808 G.wav", tone(49.0, 49.0, 0.0, 1.2, 10.0));
            put("808/808 E.wav", tone(82.4, 82.4, 0.0, 1.2, 10.0));

            const auto clapFile = folder_.getChildFile("Clap Proof.wav");
            writeWav(clapFile, noise(0.3, 60.0, 70, 0));
            const auto bassFile = folder_.getChildFile("808 Proof.wav");
            writeWav(bassFile, tone(55.0, 55.0, 0.0, 1.2, 10.0));
            const auto clap = samples_.import(clapFile);
            auto bass = samples_.import(bassFile);
            check(clap.ok() && bass.ok(), "les deux sons entrent dans le projet");
            if (!clap.ok() || !bass.ok())
                return;
            run->clapSample = clap.value();
            auto tuned = std::move(bass).value();
            domain::sample::SampleEdit edit{};
            edit.pitchCents = 300.0; // la, three semitones up: do, as « Accorder en do » leaves it
            tuned.edit = edit;

            run->clap = domain::TrackId::generate();
            run->bass = domain::TrackId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(
                std::make_unique<domain::AddTrack>(run->clap, "Clap", 0.0, domain::TrackId::generate()));
            commands.push_back(std::make_unique<domain::SetTrackSample>(run->clap, run->clapSample));
            commands.push_back(
                std::make_unique<domain::AddTrack>(run->bass, "808", 0.0, domain::TrackId::generate()));
            commands.push_back(std::make_unique<domain::SetTrackSample>(run->bass, tuned));
            // The clap plays in a pattern of its own, not the one on screen: the trial loops the channel's,
            // and a loop of « no pattern » would fall back to the one on screen.
            run->pattern = domain::PatternId::generate();
            commands.push_back(std::make_unique<domain::CreatePattern>(run->pattern, "Clap", 4.0));
            const auto row = domain::ClipId::generate();
            domain::Note hit{};
            hit.id = domain::NoteId::generate();
            hit.pitch = 60;
            hit.startBeats = 0.0;
            hit.lengthBeats = 1.0;
            commands.push_back(std::make_unique<domain::AddPatternTrack>(run->pattern, row, run->clap));
            commands.push_back(std::make_unique<domain::AddNote>(row, hit));
            domain::GroupOptions group;
            group.label = "un clap et une 808";
            check(bus_.executeGroup(std::move(commands), group).ok(),
                  "deux canaux sampler, le clap dans le pattern");
            settle();
            run->before = written();
            run->depth = depth();
        });

    add(
        "clic droit sur « Clap » au rack : « Remplacer ce son »",
        [this, run]
        {
            static_cast<void>(view_.showPage("channel_rack", true));
            auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
            const auto& tracks = state_.tracks();
            const auto found =
                std::find_if(tracks.begin(),
                             tracks.end(),
                             [run](const domain::Track& track) { return track.id == run->clap; });
            if (rack == nullptr || found == tracks.end() || !rack->frameChannel(run->clap))
                return check(false, "le rack et le canal");
            settle();
            handClick(
                *rack,
                rack->partBounds(static_cast<int>(found - tracks.begin()), ui::ChannelRackPanel::Part::name)
                    .getCentre(),
                juce::ModifierKeys{juce::ModifierKeys::rightButtonModifier});
            chooseMenuItem("Remplacer ce son");
        },
        [card]
        {
            const auto* open = card();
            return open != nullptr && open->isOpen();
        },
        5000.0);

    add("la carte : le son tel qu'il joue ; rien de mesuré, « Ouvrir la page Kit » ; rien n'est écrit",
        [this, run, card, proofPanel, written]
        {
            auto* open = card();
            auto* shown = proofPanel();
            if (open == nullptr || shown == nullptr || !open->isOpen())
                return check(false, "la carte est ouverte");
            check(shown->cardTitle().startsWith(juce::String::fromUTF8("Remplacer « Clap »")),
                  "« " + shown->cardTitle().toStdString() + " »");
            const auto sentence = shown->cardSentence().toStdString();
            check(sentence.rfind("Clap Proof.wav : ", 0) == 0, "« " + sentence + " »");
            note("« " + open->said().toStdString() + " »");
            check(open->kitPageButton().isShowing() && open->proofSoundsButton().isShowing(),
                  "« Ouvrir la page Kit » et « Chercher dans les sons de Proof »");
            check(written() == run->before && depth() == run->depth, "rien n'est écrit");
        });

    add("« Chercher dans les sons de Proof » : la carte cherche dans les sons livrés",
        [this, card, pressButton]
        {
            auto* open = card();
            if (open == nullptr || !open->isOpen())
                return check(false, "la carte est ouverte");
            pressButton(&open->proofSoundsButton(), "Chercher dans les sons de Proof");
            check(open->fromProofSounds(), "dans les sons de Proof");
            check(!open->kitPageButton().isVisible(), "les deux boutons partis");
            pressButton(&open->wordButton(Word::alike), std::string{domain::kit::nameOf(Word::alike)});
            for (const auto& proposal : open->found().proposals)
                note(fileOf(proposal.path) + " : " + proposal.said);
            check(!open->found().proposals.empty() || !open->said().isEmpty(),
                  "des sons de Proof, ou pourquoi aucun : « " + open->said().toStdString() + " »");
        });

    add(
        "« Refuser », la porte du panneau, puis « Ouvrir la page Kit » : la bibliothèque construite, mesurée",
        [this, run, card, proofPanel, openDoor, pressButton]
        {
            if (auto* shown = proofPanel(); shown != nullptr)
                pressButton(&shown->refuseButton(), "Refuser");
            check(card() != nullptr && !card()->isOpen(), "la carte est partie");
            openDoor(run->clap);
            auto* open = card();
            if (open == nullptr || !open->isOpen())
                return check(false, "la porte rouvre la carte");
            check(!open->fromProofSounds(), "rouverte, elle cherche dans tes samples");
            pressButton(&open->kitPageButton(), "Ouvrir la page Kit");
            auto* kit = dynamic_cast<ui::KitPanel*>(panel("kit"));
            // In front, not only showing: a page shown in its own window stays so behind another.
            check(kit != nullptr && view_.frontPage() == "kit", "la page Kit devant : " + view_.frontPage());
            samples_.addFolder(run->library);
            if (kit != nullptr)
                kit->measure();
        },
        [this] { return kitSession_ == nullptr || kitSession_->stage() != ui::KitHost::Stage::indexing; },
        120000.0);

    add("de retour au panneau : « plus clair », des claps plus clairs, jamais la caisse claire",
        [this, run, card, pressButton, featuresOf]
        {
            check(kitSession_ != nullptr && !kitSession_->library().empty(),
                  "des samples mesurés : " +
                      (kitSession_ != nullptr ? kitSession_->status() : std::string{}));
            static_cast<void>(view_.showPage("copilot", true));
            settle();
            auto* open = card();
            if (open == nullptr || !open->isOpen())
                return check(false, "la carte est restée ouverte");
            check(!open->kitPageButton().isVisible(), "mesurés, les deux boutons partent");
            pressButton(&open->wordButton(Word::brighter), std::string{domain::kit::nameOf(Word::brighter)});
            const auto played = samples_.measurePlayed(run->clapSample, state_.tempoAt(0.0));
            const auto& proposals = open->found().proposals;
            check(!proposals.empty(), "des propositions : « " + open->said().toStdString() + " »");
            bool brighter = played.has_value() && played->centroidHz > 0.0;
            bool claps = true;
            for (const auto& proposal : proposals)
            {
                const auto* features = featuresOf(proposal.path);
                const auto ratio =
                    features != nullptr && brighter ? features->centroidHz / played->centroidHz : 0.0;
                note(fileOf(proposal.path) + " : " + proposal.said + " (" + fixedOf(ratio) + " fois)");
                // 1.15 to 2 times the centroid.
                brighter = brighter && ratio >= 1.15 && ratio <= 2.0;
                claps = claps && proposal.path.find("Snare") == std::string::npos;
            }
            check(brighter, "chacune 1,15 à 2 fois plus claire");
            check(claps, "des claps seulement");
            check(!proposals.empty() && fileOf(proposals.front().path) == "Clap Clair.wav",
                  "« Clap Clair » en tête");
        });

    add("un clic sur « Clap Clair » : entendu seul, écrit en une entrée ; « Avant », « Après »",
        [this, run, card, proofPanel, pressButton, sampleOf]
        {
            auto* open = card();
            auto* shown = proofPanel();
            if (open == nullptr || shown == nullptr || !open->isOpen())
                return check(false, "la carte est ouverte");
            pressButton(open->proposalButton(0), "Clap Clair");
            check(samples_.auditioned().getFileName() == "Clap Clair.wav",
                  "entendu seul : « " + samples_.auditioned().getFileName().toStdString() + " »");
            check(depth() == run->depth + 1, "une entrée");
            const auto* now = sampleOf(run->clap);
            check(now != nullptr && now->name == "Clap Clair.wav", "le canal joue « Clap Clair »");
            check(open->triedIndex() == std::optional<std::size_t>{0}, "la proposition est choisie");
            pressButton(&shown->beforeButton(), "Avant");
            now = sampleOf(run->clap);
            check(now != nullptr && *now == run->clapSample && depth() == run->depth,
                  "« Avant » : le son d'avant");
            pressButton(&shown->afterButton(), "Après");
            now = sampleOf(run->clap);
            check(now != nullptr && now->name == "Clap Clair.wav" && depth() == run->depth + 1,
                  "« Après » : le nouveau");
        });

    add(
        "puis le pattern du canal, en boucle avec lui",
        [] {},
        [this, run]
        {
            const auto& transport = state_.transport();
            return transport.playing && transport.mode == domain::PlayMode::pattern &&
                   transport.auditionedPattern == run->pattern;
        },
        5000.0);

    add("« Refuser » : la carte part, la lecture rendue comme avant, rien n'est écrit",
        [this, run, card, proofPanel, pressButton, written]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof");
            pressButton(&shown->refuseButton(), "Refuser");
            check(card() != nullptr && !card()->isOpen(), "la carte est partie");
            check(!state_.transport().playing && state_.transport().mode == run->mode, "la lecture rendue");
            check(selection_.pattern() == run->shown, "le pattern montré avant la boucle, rendu");
            check(written() == run->before && depth() == run->depth, "rien n'est écrit");
        });

    add("le morceau qui joue, la porte, « plus court », la première",
        [this, run, card, proofPanel, openDoor, pressButton, featuresOf]
        {
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
            openDoor(run->clap);
            auto* open = card();
            auto* shown = proofPanel();
            if (open == nullptr || shown == nullptr || !open->isOpen())
                return check(false, "la carte est ouverte");
            pressButton(&open->wordButton(Word::shorter), std::string{domain::kit::nameOf(Word::shorter)});
            const auto played = samples_.measurePlayed(run->clapSample, state_.tempoAt(0.0));
            const auto& proposals = open->found().proposals;
            bool shorter = played.has_value() && played->lengthSeconds > 0.0 && !proposals.empty();
            for (const auto& proposal : proposals)
            {
                const auto* features = featuresOf(proposal.path);
                const auto ratio =
                    features != nullptr && shorter ? features->lengthSeconds / played->lengthSeconds : 0.0;
                note(fileOf(proposal.path) + " : " + proposal.said + " (" + fixedOf(ratio) + " fois)");
                // 15 % shorter at least, half at most.
                shorter = shorter && ratio <= 0.85 && ratio >= 0.5;
            }
            check(shorter, "chacune 15 % à la moitié plus courte : « " + open->said().toStdString() + " »");
            if (proposals.empty())
                return;
            run->kept = fileOf(proposals.front().path);
            pressButton(open->proposalButton(0), run->kept);
        });

    add(
        "…sa boucle, à la place du morceau",
        [] {},
        [this, run]
        {
            const auto& transport = state_.transport();
            return transport.playing && transport.mode == domain::PlayMode::pattern &&
                   transport.auditionedPattern == run->pattern;
        },
        5000.0);

    add("« Remplacer » : une entrée, le morceau joue encore ; Ctrl+Z à l'octet",
        [this, run, card, proofPanel, pressButton, sampleOf, written]
        {
            auto* open = card();
            auto* shown = proofPanel();
            if (open == nullptr || shown == nullptr || !open->isOpen())
                return check(false, "la carte est ouverte");
            check(shown->keepButton().getButtonText() == "Remplacer" && shown->keepButton().isEnabled(),
                  "« " + shown->keepButton().getButtonText().toStdString() + " »");
            pressButton(&shown->keepButton(), "Remplacer");
            check(!open->isOpen(), "la carte est partie");
            check(depth() == run->depth + 1, "une entrée");
            const auto* now = sampleOf(run->clap);
            check(now != nullptr && now->name == run->kept, "le canal joue « " + run->kept + " »");
            check(state_.transport().playing && state_.transport().mode == run->mode,
                  "la lecture rendue : le morceau joue encore");
            check(selection_.pattern() == run->shown, "le pattern montré avant la boucle, rendu");
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            static_cast<void>(bus_.undo());
            settle();
            check(written() == run->before, "Ctrl+Z : le projet à l'octet");
        });

    add("une phrase sans clé : « un clap plus sec, cristallin et un peu sale », lue par les mots sûrs ; "
        "« Refuser »",
        [this, run, card, proofPanel, openDoor, pressButton, written]
        {
            openDoor(run->clap);
            auto* open = card();
            if (open == nullptr || !open->isOpen())
                return check(false, "la carte est ouverte");
            open->phraseField().setText(
                juce::String::fromUTF8("un clap plus sec, cristallin et un peu sale"));
            pressButton(&open->askButton(), "Demander à Proof");
            const auto said = open->said().toStdString();
            check(
                said.rfind("Sans clé, la phrase est lue par les mots sûrs. Je ne sais pas mesurer « sale ». "
                           "« cristallin » : ignoré.",
                           0) == 0,
                "« " + said + " »");
            check(open->wordButton(Word::drier).getToggleState() &&
                      !open->wordButton(Word::shorter).getToggleState(),
                  "« plus sec » seul");
            check(written() == run->before, "rien n'est écrit");
            // The card stays until it is closed: the 808's door shows once it is gone.
            if (auto* shown = proofPanel(); shown != nullptr)
                pressButton(&shown->refuseButton(), "Refuser");
            check(!open->isOpen(), "« Refuser » : la carte part");
        });

    add("une 808 accordée en do : « pareil », la nouvelle accordée en do elle aussi, dans le même groupe ; "
        "« Refuser »",
        [this, run, card, proofPanel, openDoor, pressButton, sampleOf, written]
        {
            openDoor(run->bass);
            auto* open = card();
            auto* shown = proofPanel();
            if (open == nullptr || shown == nullptr || !open->isOpen())
                return check(false, "la carte est ouverte");
            const auto sentence = shown->cardSentence().toStdString();
            check(sentence.find("accordé en do") != std::string::npos, "« " + sentence + " »");
            pressButton(&open->wordButton(Word::alike), std::string{domain::kit::nameOf(Word::alike)});
            const auto& proposals = open->found().proposals;
            for (const auto& proposal : proposals)
                note(fileOf(proposal.path) + " : " + proposal.said);
            check(!proposals.empty() && std::all_of(proposals.begin(),
                                                    proposals.end(),
                                                    [](const domain::kit::Proposal& proposal) {
                                                        return proposal.path.find("808") != std::string::npos;
                                                    }),
                  "des 808 seulement");
            if (proposals.empty())
                return;
            pressButton(open->proposalButton(0), fileOf(proposals.front().path));
            samples_.stopAudition();
            const auto* now = sampleOf(run->bass);
            const auto heard =
                now != nullptr ? samples_.measurePlayed(*now, state_.tempoAt(0.0)) : std::nullopt;
            check(depth() == run->depth + 1, "une entrée");
            check(now != nullptr && now->name != "808 Proof.wav" && now->edit.has_value() &&
                      now->edit->pitchCents != 0.0,
                  "la nouvelle 808 a sa hauteur réglée");
            check(heard.has_value() && heard->pitched && heard->pitchClass == 0 &&
                      std::abs(heard->cents) <= 5.0,
                  "entendue en do" + (heard.has_value() && heard->pitched
                                          ? " : " + domain::kit::noteName(heard->pitchClass) + " " +
                                                fixedOf(heard->cents, 1) + " cents"
                                          : std::string{}));
            check(open->said().startsWith(juce::String::fromUTF8("accordé en do")),
                  "« " + open->said().toStdString() + " »");
            pressButton(&shown->refuseButton(), "Refuser");
            check(written() == run->before && depth() == run->depth, "« Refuser » : rien n'est écrit");
        });

    add("« Remplacer ce son » : rien ne reste",
        [this, run, written]
        {
            while (depth() > run->startDepth && bus_.undo().ok())
            {
            }
            samples_.removeFolder(run->library);
            settle();
            check(written() == run->start && depth() == run->startDepth, "le projet et l'historique d'avant");
        });
}

// The file proves what the card wrote (--verify-kit, on its library): a snare channel's pattern
// rendered, « plus court » asked, the first proposal kept; rendered again, the hit is the proposal's and
// shorter; Ctrl+Z gives the snare back, and the project to the byte.
void Verification::addReplaceRenderSteps(const std::shared_ptr<KitRun>& run)
{
    struct Replaced
    {
        domain::TrackId track;
        std::string proposal; // the path kept
        domain::kit::Features before;
        std::string project; // before the channel
        std::size_t depth{0};
    };
    auto replaced = std::make_shared<Replaced>();
    const auto proofPanel = [this] { return dynamic_cast<ui::CopilotPanel*>(panel("copilot")); };
    // The song is one hit: measured whole, as the index measures a file.
    const auto heardHit = [this](const std::string& name)
    {
        const auto song = render(name);
        const auto channels = song.audio.getNumChannels();
        if (song.audio.getNumSamples() <= 0 || channels == 0)
            return domain::kit::Features{};
        return domain::kit::measure(song.audio.getReadPointer(0),
                                    song.audio.getReadPointer(std::min(1, channels - 1)),
                                    static_cast<std::size_t>(song.audio.getNumSamples()),
                                    song.sampleRate);
    };

    add("« Remplacer ce son », au fichier : un canal « Snare » sur « Snare 3 », un coup, rendu",
        [this, run, replaced, heardHit]
        {
            replaced->project = domain::json::write(state_.toValue());
            replaced->depth = depth();
            const auto sample = samples_.import(run->library.getChildFile("Snares/Snare 3.wav"));
            check(sample.ok(), "« Snare 3 » entre dans le projet");
            if (!sample.ok())
                return;
            replaced->track = domain::TrackId::generate();
            const auto pattern = domain::PatternId::generate();
            const auto row = domain::ClipId::generate();
            domain::Note hit{};
            hit.id = domain::NoteId::generate();
            hit.pitch = 60; // the sampler's root: the sound as it is
            hit.startBeats = 0.0;
            hit.lengthBeats = 4.0;
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddTrack>(
                replaced->track, "Snare", 0.0, domain::TrackId::generate()));
            commands.push_back(std::make_unique<domain::SetTrackSample>(replaced->track, sample.value()));
            commands.push_back(std::make_unique<domain::CreatePattern>(
                pattern, domain::freePatternName(domain::shownNames(state_)), 4.0));
            commands.push_back(std::make_unique<domain::AddPatternTrack>(pattern, row, replaced->track));
            commands.push_back(std::make_unique<domain::AddNote>(row, hit));
            commands.push_back(
                std::make_unique<domain::PlacePattern>(domain::PlacementId::generate(), pattern, 0.0));
            domain::GroupOptions group;
            group.label = "un coup de caisse claire";
            check(bus_.executeGroup(std::move(commands), group).ok(), "le canal, son pattern, un bloc");
            // The rendering plays the song, its one block, whatever mode the steps before left.
            static_cast<void>(bus_.execute(
                std::make_unique<domain::TransportSetMode>(domain::PlayMode::song, domain::PatternId{})));
            check(state_.transport().mode == domain::PlayMode::song, "en SONG");
            settle();
            replaced->before = heardHit("remplacer-avant");
            note("avant : " + fixedOf(replaced->before.lengthSeconds, 3) + " s, brillance " +
                 fixedOf(replaced->before.centroidHz / 1000.0, 1) + " kHz");
            check(replaced->before.lengthSeconds > 0.0, "le coup est entendu");
        });

    add(
        "la porte du panneau : la carte s'ouvre sur « Snare 3 »",
        [this, replaced]
        {
            static_cast<void>(view_.showPage("copilot", true));
            ui::proof::Focus chosen;
            chosen.kind = ui::proof::Focus::Kind::channel;
            chosen.track = replaced->track;
            proof_->setFocus(chosen);
            proof_->ask(ui::proof::Action::replace);
        },
        [proofPanel]
        {
            auto* shown = proofPanel();
            return shown != nullptr && shown->replaceView().isOpen();
        },
        5000.0);

    add("« plus court », la première proposition, « Remplacer » : une entrée",
        [this, replaced, proofPanel]
        {
            auto* shown = proofPanel();
            if (shown == nullptr || !shown->replaceView().isOpen())
                return check(false, "la carte est ouverte");
            auto& card = shown->replaceView();
            card.wordButton(domain::kit::Word::shorter).onClick();
            const auto& proposals = card.found().proposals;
            auto* first = card.proposalButton(0);
            if (proposals.empty() || first == nullptr)
                return check(false, "une proposition : « " + card.said().toStdString() + " »");
            replaced->proposal = proposals.front().path;
            note(fileOf(replaced->proposal) + " : " + proposals.front().said);
            const auto before = depth();
            first->onClick();
            samples_.stopAudition();
            check(shown->keepButton().isEnabled(), "« Remplacer » est permis");
            shown->keepButton().onClick();
            check(depth() == before + 1, "une entrée");
            const auto* track = state_.findTrack(replaced->track);
            check(track != nullptr && track->sample.has_value() &&
                      track->sample->name == fileOf(replaced->proposal),
                  "le canal joue la proposition");
            settle();
        });

    add("rendu après : le son proposé entendu, plus court",
        [this, replaced, heardHit]
        {
            const auto after = heardHit("remplacer-apres");
            const domain::kit::Features* expected = nullptr;
            if (kitSession_ != nullptr)
                for (const auto& sample : kitSession_->library())
                    if (sample.path == replaced->proposal)
                        expected = &sample.features;
            note("après : " + fixedOf(after.lengthSeconds, 3) + " s, brillance " +
                 fixedOf(after.centroidHz / 1000.0, 1) + " kHz ; le fichier proposé : " +
                 (expected != nullptr ? fixedOf(expected->lengthSeconds, 3) + " s" : std::string{"?"}));
            check(after.lengthSeconds > 0.0 && after.lengthSeconds <= 0.9 * replaced->before.lengthSeconds,
                  "plus court au rendu");
            check(expected != nullptr && std::abs(after.lengthSeconds - expected->lengthSeconds) <=
                                             std::max(0.02, 0.15 * expected->lengthSeconds),
                  "la longueur du fichier proposé");
        });

    add("Ctrl+Z : « Snare 3 » revient ; le canal retiré, le projet à l'octet",
        [this, replaced]
        {
            check(bus_.undo().ok(), "défait");
            const auto* track = state_.findTrack(replaced->track);
            check(track != nullptr && track->sample.has_value() && track->sample->name == "Snare 3.wav",
                  "« Snare 3 » revient");
            while (depth() > replaced->depth && bus_.undo().ok())
            {
            }
            check(domain::json::write(state_.toValue()) == replaced->project,
                  "le même projet, octet pour octet");
        });
}

} // namespace daw::app
