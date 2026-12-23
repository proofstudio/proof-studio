// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "Verification.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/SetTrackVolume.h"
#include "daw/domain/commands/TempoCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/project/InternalEffects.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

// --fabriquer-demonstration <folder>: the project shipped with the
// application, built by its own commands, on the project given by --project.
//
// Every sound is the software's or ours to ship: the drums are the one-shots
// services/tools/demo_batterie.py synthesises (in <folder>/batterie), the
// chords, the bass line's 4OSC and the lead are Tracktion's 4OSC. The
// song to separate and to take as a reference is a finished song (107
// BPM, A minor), in <folder>/morceau.wav — never
// in the repository, which is public.
//
// The song: 107 BPM, A minor, Am – F – C – G, four patterns of four bars
// laid over sixteen bars — the chords alone, then the beat and the 808, then
// the lead — and, when it is given, « morceau » on its own track after it, to separate.

namespace daw::app
{
namespace
{

constexpr double demoBpm = 107.0;
constexpr double patternBeats = 16.0;

domain::Note noteAt(int pitch, double start, double length, int velocity = 100)
{
    domain::Note note{};
    note.id = domain::NoteId::generate();
    note.pitch = pitch;
    note.startBeats = start;
    note.lengthBeats = length;
    note.velocity = velocity;
    return note;
}

} // namespace

void Verification::buildDemo()
{
    struct Built
    {
        std::vector<domain::SampleRef> drums; // kick, clap, hat, 808
        domain::SampleRef song{};             // seconds stays 0 when it is missing
    };
    auto built = std::make_shared<Built>();

    add("les sons de la démonstration, dans le magasin du projet",
        [this, built]
        {
            const auto drums = folder_.getChildFile("batterie");
            // Shipped with --langue en: one demonstration for both languages, in English names.
            // Without it, the French names, which the frozen benches read.
            for (const auto& [name, shown] :
                 {std::pair{"Kick sec", tr("Kick sec")},
                  std::pair{"Clap large", tr("Clap large")},
                  std::pair{"Charley fermé brillant", tr("Charley fermé brillant")},
                  std::pair{"808 La propre", tr("808 La propre")}})
            {
                const auto made = drums.getChildFile(juce::String::fromUTF8(name) + ".wav");
                const auto file = drums.getChildFile(juce::String{shown} + ".wav");
                check(file == made || made.copyFileTo(file), std::string{"« "} + name + " » sous son nom");
                const auto imported = samples_.import(file);
                check(imported.ok(), std::string{"« "} + name + " »");
                if (!imported)
                    return;
                built->drums.push_back(imported.value());
            }
            const auto file = folder_.getChildFile("morceau.wav");
            if (!file.existsAsFile()) // an installer built without it: the song of sixteen bars alone
                return note("sans morceau à séparer");
            const auto song = samples_.import(file);
            check(song.ok(), "« morceau »");
            if (song)
                built->song = song.value();
        });

    add("le morceau : 107 BPM, la mineur, seize mesures, et le morceau à séparer après",
        [this, built]
        {
            if (built->drums.size() != 4)
                return;

            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::SetTempoPointBpm>(
                domain::ProjectState::originTempoPointId(), demoBpm));

            // The tracks, in the order of the rack, each on its own insert.
            const std::array<std::string, 7> names{
                "Kick", "Clap", tr("Charleys"), "808", tr("Accords"), "Lead", "morceau"};
            std::array<domain::TrackId, 7> tracks{};
            std::array<domain::TrackId, 7> inserts{};
            const auto count = built->song.seconds > 0.0 ? names.size() : names.size() - 1;
            for (std::size_t index = 0; index < count; ++index)
            {
                tracks[index] = domain::TrackId::generate();
                inserts[index] = domain::TrackId::generate();
                commands.push_back(
                    std::make_unique<domain::AddTrack>(tracks[index], names[index], 0.0, inserts[index]));
            }
            for (std::size_t index = 0; index < built->drums.size(); ++index)
                commands.push_back(
                    std::make_unique<domain::SetTrackSample>(tracks[index], built->drums[index]));
            commands.push_back(std::make_unique<domain::SetTrackVolume>(tracks[2], -6.0));
            // The same compressor, at the same settings, on the three drums'
            // inserts: what the « Bus » page offers to share as one bus.
            for (std::size_t index = 0; index < 3; ++index)
            {
                domain::PluginInstance compressor{};
                compressor.id = domain::PluginId::generate();
                compressor.ref = domain::PluginRef{std::string{domain::PluginRef::internalFormat},
                                                   std::string{domain::internal::compressor},
                                                   tr("Compresseur")};
                commands.push_back(std::make_unique<domain::InsertPlugin>(inserts[index], compressor, 0));
            }
            commands.push_back(std::make_unique<domain::SetTrackVolume>(tracks[5], -4.0));

            // Four patterns of four bars.
            const auto pattern =
                [&commands](const std::string& name, const std::vector<domain::TrackId>& rows)
            {
                const auto id = domain::PatternId::generate();
                commands.push_back(std::make_unique<domain::CreatePattern>(id, name, patternBeats));
                std::vector<domain::ClipId> clips;
                for (const auto track : rows)
                {
                    clips.push_back(domain::ClipId::generate());
                    commands.push_back(std::make_unique<domain::AddPatternTrack>(id, clips.back(), track));
                }
                return std::make_pair(id, clips);
            };
            const auto [beat, beatRows] = pattern("Beat", {tracks[0], tracks[1], tracks[2]});
            const auto [bass, bassRows] = pattern("808", {tracks[3]});
            const auto [chords, chordRows] = pattern(tr("Accords"), {tracks[4]});
            const auto [lead, leadRows] = pattern("Lead", {tracks[5]});

            // Am, F, C, G: the 808's roots (its sample is an A at note 60),
            // and the chords voiced close.
            const std::array<int, 4> roots{60, 56, 63, 58};
            const std::array<std::array<int, 3>, 4> voicings{
                {{57, 60, 64}, {57, 60, 65}, {55, 60, 64}, {55, 59, 62}}};
            for (std::size_t bar = 0; bar < roots.size(); ++bar)
            {
                const auto at = static_cast<double>(bar) * 4.0;
                for (const auto kick : {0.0, 1.75, 2.5})
                    commands.push_back(
                        std::make_unique<domain::AddNote>(beatRows[0], noteAt(60, at + kick, 0.25)));
                for (const auto clap : {1.0, 3.0})
                    commands.push_back(
                        std::make_unique<domain::AddNote>(beatRows[1], noteAt(60, at + clap, 0.25)));
                for (int eighth = 0; eighth < 8; ++eighth)
                    commands.push_back(std::make_unique<domain::AddNote>(
                        beatRows[2], noteAt(60, at + eighth * 0.5, 0.25, eighth % 2 == 0 ? 100 : 70)));
                commands.push_back(
                    std::make_unique<domain::AddNote>(bassRows[0], noteAt(roots[bar], at, 1.5)));
                commands.push_back(
                    std::make_unique<domain::AddNote>(bassRows[0], noteAt(roots[bar], at + 2.5, 1.0)));
                for (const auto pitch : voicings[bar])
                    commands.push_back(
                        std::make_unique<domain::AddNote>(chordRows[0], noteAt(pitch, at, 4.0, 80)));
            }
            // The lead: an A minor pentatonic phrase, answered.
            const std::array<std::pair<int, double>, 12> phrase{{{76, 0.0},
                                                                 {74, 0.75},
                                                                 {72, 1.5},
                                                                 {69, 2.5},
                                                                 {72, 4.0},
                                                                 {74, 4.75},
                                                                 {76, 5.5},
                                                                 {79, 8.0},
                                                                 {76, 8.75},
                                                                 {74, 9.5},
                                                                 {72, 12.0},
                                                                 {69, 13.5}}};
            for (const auto& [pitch, start] : phrase)
                commands.push_back(
                    std::make_unique<domain::AddNote>(leadRows[0], noteAt(pitch, start, 0.75)));

            // Sixteen bars: the chords alone, then the beat and the 808, then
            // the lead over the last eight.
            const auto place = [&commands](domain::PatternId id, double start) {
                commands.push_back(
                    std::make_unique<domain::PlacePattern>(domain::PlacementId::generate(), id, start));
            };
            for (const auto start : {0.0, 16.0, 32.0, 48.0})
                place(chords, start);
            for (const auto start : {16.0, 32.0, 48.0})
            {
                place(beat, start);
                place(bass, start);
            }
            for (const auto start : {32.0, 48.0})
                place(lead, start);

            // « morceau » after the song, two bars later: the clip to
            // separate, the song to take as a reference.
            if (built->song.seconds > 0.0)
                commands.push_back(std::make_unique<domain::PlaceAudio>(
                    domain::AudioClipId::generate(), tracks[6], built->song, 72.0));

            domain::GroupOptions group{};
            group.label = tr("la démonstration");
            check(bus_.executeGroup(std::move(commands), group).ok(), "le morceau est écrit");
            note(std::to_string(state_.tracks().size()) + " pistes, " +
                 std::to_string(state_.patterns().size()) + " patterns, " +
                 std::to_string(state_.arrangement().size()) + " poses, " +
                 std::to_string(state_.audioClips().size()) + " clip audio");
        });

    add("il sonne : seize mesures rendues",
        [this]
        {
            press("SONG");
            const auto heard = listen("demonstration", demoBpm);
            // Sixteen bars last 35.9 s; the clip to separate, when there is one, comes after them.
            const auto alone = state_.audioClips().empty();
            check(heard.seconds > (alone ? 35.0 : 60.0), "il dure " + std::to_string(heard.seconds) + " s");
            check(heard.onsets.size() > (alone ? 16u : 50u),
                  std::to_string(heard.onsets.size()) + " attaques");
        });
}

} // namespace daw::app
