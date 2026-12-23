// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/project/ProjectState.h"
#include "daw/ui/model/MixSummary.h"

#include <string>

#include <doctest/doctest.h>

namespace mixsummary = daw::ui::mixsummary;
using daw::domain::MixRole;
using daw::domain::TrackId;
using daw::domain::mix::Brief;
using daw::domain::mix::Change;
using daw::domain::mix::Proposal;

namespace
{

Brief::Strip strip(TrackId track, const char* name, MixRole role, double volumeDb)
{
    Brief::Strip made;
    made.track = track;
    made.name = name;
    made.role.role = role;
    made.role.known = true;
    made.volumeDb = volumeDb;
    return made;
}

Change change(TrackId track, Change::Kind kind, double value, const char* sentence)
{
    Change made;
    made.track = track;
    made.kind = kind;
    made.value = value;
    made.sentence = sentence;
    return made;
}

} // namespace

TEST_CASE("mix summary: the words of the brief never reach the screen")
{
    CHECK(mixsummary::plain("Le groupe other est à -1,6 dB alors que la référence vise -11,7 dB, "
                            "avec un amount de 0,5.") ==
          "Le reste est à -1,6 dB alors que la référence vise -11,7 dB, à mi-chemin.");
    CHECK(mixsummary::plain("le groupe drums domine, bass et vocals suivent") ==
          "La batterie domine, la basse et la voix suivent");
    CHECK(mixsummary::plain("amount 1") == "Jusqu'à elle");
    CHECK(mixsummary::plain("Son fader monté de 1,4 dB.") == "Son fader monté de 1,4 dB.");
    // A word that only holds one of them is left alone.
    CHECK(mixsummary::plain("Une basse en contrebasse, another") == "Une basse en contrebasse, another");
    CHECK(mixsummary::plain("Les basses fréquences de other") == "Les basses fréquences de le reste");
    // A name between quotes is the person's: never translated, its quotes kept.
    CHECK(mixsummary::plain("« sub bass » joue sous « drums », bass devant") ==
          "« sub bass » joue sous « drums », la basse devant");
    CHECK(mixsummary::plain("Le stem « vocals » domine") == "La voix domine");
}

TEST_CASE("mix summary: three lines from the settings, six drums in one sentence")
{
    Brief brief;
    Proposal proposal;
    std::vector<TrackId> drums;
    for (int index = 0; index < 6; ++index)
    {
        drums.push_back(TrackId::generate());
        brief.strips.push_back(strip(drums.back(), "Hat", MixRole::hats, -6.0));
        // Down by 2 to 4 dB, the model's same sentence on each.
        proposal.changes.push_back(change(drums.back(),
                                          Change::Kind::volume,
                                          -6.0 - 2.0 - 0.4 * index,
                                          "Le groupe drums dépasse la référence, avec un amount de 0,5."));
    }
    const auto bass = TrackId::generate();
    const auto kick = TrackId::generate();
    const auto lead = TrackId::generate();
    brief.strips.push_back(strip(bass, "808", MixRole::bass, -10.0));
    brief.strips.push_back(strip(kick, "Kick", MixRole::kick, -3.0));
    brief.strips.push_back(strip(lead, "Lead", MixRole::melody, 0.0));
    proposal.changes.push_back(change(bass, Change::Kind::volume, -8.6, "Sous l'équilibre de ce mix."));
    auto duck = change(bass, Change::Kind::sidechain, 0.0, "Le kick est 18 dB sous elle à 125 Hz.");
    duck.source = kick;
    proposal.changes.push_back(duck);
    auto send = change(lead, Change::Kind::send, 0.0, "Sèche et au centre.");
    send.parameters["reverb"] = -20.0;
    proposal.changes.push_back(send);

    const auto summary = mixsummary::of(proposal, &brief, "Monté de 4,8 dB, à -11 LUFS.");

    CHECK(summary.levels == "La batterie baissée de 2,0 à 4,0 dB, la basse montée de 1,4 dB.");
    CHECK(summary.colour == "« 808 » s'efface sous « Kick » ; une réverbération sur 1 piste.");
    CHECK(summary.master == "Monté de 4,8 dB, à -11 LUFS.");
    CHECK(summary.settings == 10);

    REQUIRE(summary.groups.size() == 4);
    CHECK(summary.groups[0].title == "La batterie · 6 pistes");
    CHECK(summary.groups[0].tracks == drums);
    CHECK(summary.groups[0].said ==
          std::vector<std::string>{"La batterie dépasse la référence, à mi-chemin."});
    CHECK(summary.groups[1].title == "808");
    CHECK(summary.groups[1].said.size() == 2);
    CHECK(summary.groups[2].title == "Lead");
    CHECK(summary.groups[3].title == "Master");
    CHECK(summary.groups[3].tracks == std::vector<TrackId>{daw::domain::ProjectState::masterTrackId()});
    CHECK(summary.sentences() == 5);
}

TEST_CASE("mix summary: a line without a setting is not said")
{
    Brief brief;
    Proposal proposal;
    const auto pad = TrackId::generate();
    brief.strips.push_back(strip(pad, "Pad", MixRole::chords, -4.0));
    proposal.changes.push_back(change(pad, Change::Kind::equaliser, 0.0, "Un grave inutile sous 80 Hz."));

    const auto summary = mixsummary::of(proposal, &brief, "");
    CHECK(summary.levels.empty());
    CHECK(summary.colour == "Un égaliseur sur 1 piste.");
    CHECK(summary.master.empty());
    CHECK(summary.groups.size() == 1);

    // Without the brief, nothing is invented: the change is counted, its level unsaid.
    proposal.changes.push_back(change(pad, Change::Kind::volume, -9.0, ""));
    const auto blind = mixsummary::of(proposal, nullptr, "");
    CHECK(blind.levels.empty());
    CHECK(blind.settings == 2);
    CHECK(blind.groups.front().title == "Piste");
}
