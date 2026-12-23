// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/DirectionCommands.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/direction/Direction.h"
#include "daw/domain/generation/Continuation.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/ui/model/FirstMelody.h"
#include "daw/ui/model/NewProject.h"

#include <algorithm>
#include <memory>
#include <string>

#include <doctest/doctest.h>

using namespace daw::domain;
namespace firstMelody = daw::ui::firstMelody;
namespace guide = daw::ui::guide;
namespace newProject = daw::ui::newProject;

namespace
{

struct Project
{
    ProjectState state;
    CommandRegistry registry{CommandRegistry::withBuiltinCommands()};
    CommandBus bus{state, registry};

    std::string lay()
    {
        auto table = firstMelody::lay(state);
        GroupOptions group{};
        group.label = "ajouter ma melodie";
        REQUIRE(bus.executeGroup(std::move(table.commands), group).ok());
        return table.line;
    }

    const Pattern* named(const std::string& name) const
    {
        const auto& all = state.patterns();
        const auto found =
            std::find_if(all.begin(), all.end(), [&name](const Pattern& one) { return one.name == name; });
        return found != all.end() ? &*found : nullptr;
    }
};

} // namespace

TEST_CASE("first melody: an empty line for the piano at bars 1 and 3, in A minor, one Ctrl+Z")
{
    Project one;
    GroupOptions group{};
    group.label = newProject::starterLabel();
    REQUIRE(one.bus.executeGroup(newProject::starter(), group).ok());
    const auto before = one.state.toValue();

    const auto* pattern = one.named(one.lay());
    REQUIRE(pattern != nullptr);
    REQUIRE(pattern->clips.size() == 1);
    // The piano already there, never a second one; and not a note: the person writes them.
    CHECK(one.state.tracks().size() == 1);
    CHECK(pattern->clips.front().trackId == one.state.tracks().front().id);
    CHECK(pattern->clips.front().notes.empty());
    const auto blocks = one.state.placementsOf(pattern->id);
    REQUIRE(blocks.size() == 2);
    CHECK(blocks.front()->startBeats == doctest::Approx(0.0));
    CHECK(blocks.back()->startBeats == doctest::Approx(2.0 * one.state.beatsPerBar()));
    CHECK(blocks.front()->laneId == blocks.back()->laneId);
    const auto key = direction::combine(one.state.direction()).key;
    REQUIRE(key.has_value());
    CHECK(key->tonic == 9);
    CHECK(key->mode == generation::Mode::minor);

    REQUIRE(one.bus.undo().ok());
    CHECK(one.state.toValue() == before);
}

TEST_CASE(
    "first melody: a piano when there is none, the key already chosen kept, a name of its own each time")
{
    Project one;
    direction::Direction chosen;
    chosen.corrections.key = generation::Key{0, generation::Mode::major};
    REQUIRE(one.bus.execute(std::make_unique<SetDirection>(chosen)).ok());

    const auto first = one.lay();
    REQUIRE(one.state.tracks().size() == 1);
    REQUIRE_FALSE(one.state.tracks().front().plugins.empty());
    CHECK(isInternalInstrument(one.state.tracks().front().plugins.front()));
    CHECK(direction::combine(one.state.direction()).key->tonic == 0);

    const auto second = one.lay();
    CHECK(first != second);
    CHECK(one.named(second) != nullptr);
    CHECK(one.state.tracks().size() == 1);

    // A line of the canvas renamed as the next one would be: the guide would go to it.
    auto lane = one.state.lanes().front();
    auto said = firstMelody::lay(one.state).line;
    said.front() = 'm';
    REQUIRE(one.bus.execute(std::make_unique<RenameLane>(lane.id, said)).ok());
    CHECK(firstMelody::lay(one.state).line.substr(1) != said.substr(1));
}

TEST_CASE("first melody: the notes written say the key, it is not written over, and no row is said lit")
{
    Project one;
    const auto track = TrackId::generate();
    const auto pattern = PatternId::generate();
    const auto clip = ClipId::generate();
    REQUIRE(one.bus.execute(std::make_unique<AddTrack>(track, "Lead", 0.0)).ok());
    REQUIRE(one.bus.execute(std::make_unique<CreatePattern>(pattern, "Lead", 16.0)).ok());
    REQUIRE(one.bus.execute(std::make_unique<AddPatternTrack>(pattern, clip, track)).ok());
    // D minor, plainly: its scale, then its tonic held.
    auto at = 0.0;
    for (const auto pitch : {62, 64, 65, 67, 69, 70, 72, 74, 69, 65, 62})
    {
        Note note{};
        note.id = NoteId::generate();
        note.pitch = pitch;
        note.velocity = 100;
        note.startBeats = at;
        note.lengthBeats = 1.0;
        at += 1.0;
        REQUIRE(one.bus.execute(std::make_unique<AddNote>(clip, note)).ok());
    }
    const auto read = generation::keyOfSong(one.state);
    REQUIRE(read.has_value());
    REQUIRE(read->tonic == 2);

    const auto table = firstMelody::lay(one.state);
    CHECK_FALSE(table.lit);
    CHECK(std::none_of(table.commands.begin(),
                       table.commands.end(),
                       [](const auto& command) { return command->type() == "direction.set"; }));
    const auto plan = firstMelody::steps(table);
    CHECK(plan.steps.at(1).phrase.find("claire") == std::string::npos);
    CHECK(plan.steps.at(2).phrase.find("claire") == std::string::npos);
}

TEST_CASE("first melody: eight steps at most, on the line laid, and none says Echap, which leaves the guide")
{
    firstMelody::Table table;
    table.line = "La ligne";
    const auto plan = firstMelody::steps(table);
    REQUIRE_FALSE(plan.steps.empty());
    CHECK(plan.steps.size() <= guide::maxSteps);
    for (const auto& step : plan.steps)
    {
        CAPTURE(step.target);
        const auto* target = guide::find(step.target);
        REQUIRE(target != nullptr);
        CHECK((target->subject == guide::Subject::none) == step.subject.empty());
        if (target->subject == guide::Subject::line)
            CHECK(step.subject == "La ligne");
        CHECK(step.phrase.find("chap") == std::string::npos);
        CHECK(target->gesture.find("chap") == std::string_view::npos);
    }
    // The beat leads to the melody, the melody to what comes after; each says it with buttons.
    CHECK(guide::route("ton premier beat")->offer == guide::Offer::melody);
    CHECK(plan.offer == guide::Offer::after);
    CHECK(firstMelody::card(guide::Offer::melody).choices.size() == 2);
    CHECK(firstMelody::card(guide::Offer::after).choices.size() == 3);
}

TEST_CASE("first melody: the search without a model never finds a step of the chapter")
{
    for (const auto* asked : {"montre-moi une melodie", "ecrire la premiere note", "deplacer une note"})
        for (const auto& id : guide::search(asked, 8))
            CHECK_FALSE(guide::find(id)->routeOnly);
}
