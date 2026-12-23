// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/model/TrackColours.h"

#include <fstream>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;
using daw::ui::TrackColours;

namespace
{

struct Tracks
{
    ProjectState state;
    CommandRegistry registry{CommandRegistry::withBuiltinCommands()};
    CommandBus bus{state, registry};
    std::vector<TrackId> ids;

    explicit Tracks(int count)
    {
        for (int index = 0; index < count; ++index)
        {
            ids.push_back(TrackId::generate());
            REQUIRE(bus.execute(std::make_unique<AddTrack>(ids.back(), "piste", 0.0)).ok());
        }
    }
};

} // namespace

TEST_CASE("eight tracks show eight colours, and a ninth comes back to its own slot")
{
    Tracks tracks{9};
    TrackColours colours;
    colours.refresh(tracks.state);

    std::set<int> seen;
    for (std::size_t index = 0; index < 8; ++index)
    {
        const auto slot = colours.ofTrack(tracks.ids[index]);
        CHECK(slot >= 1);
        CHECK(slot <= TrackColours::slots);
        seen.insert(slot);
    }
    CHECK(seen.size() == 8);
    CHECK(colours.ofTrack(tracks.ids[8]) == TrackColours::preferred(tracks.ids[8].value()));
}

TEST_CASE("a track keeps its colour when nothing before it changes, on every machine")
{
    Tracks tracks{5};
    TrackColours first;
    first.refresh(tracks.state);

    // Drawn from the identifiers only: the project read again, or another
    // table, gives the same colours.
    TrackColours again;
    again.refresh(tracks.state);
    for (const auto& id : tracks.ids)
        CHECK(first.ofTrack(id) == again.ofTrack(id));

    // A track added at the end moves none of the others.
    const auto added = TrackId::generate();
    REQUIRE(tracks.bus.execute(std::make_unique<AddTrack>(added, "nouvelle", 0.0)).ok());
    again.refresh(tracks.state);
    for (const auto& id : tracks.ids)
        CHECK(first.ofTrack(id) == again.ofTrack(id));
}

TEST_CASE("pink and coral, and a slot and itself, are alike, slate is alike to nothing else")
{
    CHECK(TrackColours::alike(5, 7));
    CHECK(TrackColours::alike(1, 6)); // yellow and teal close the wheel
    CHECK(TrackColours::alike(3, 3));
    CHECK_FALSE(TrackColours::alike(1, 3));
    CHECK_FALSE(TrackColours::alike(8, 5));
    CHECK(TrackColours::alike(8, 8));
}

TEST_CASE("two lines one above the other never wear alike colours, past eight tracks too")
{
    // The identifiers are drawn at random: many projects, so that a draw where only alike colours
    // are left unused is met every run, not one run in ten.
    auto told = 0;
    for (int draw = 0; draw < 200; ++draw)
    {
        // Ten tracks, each first on a line of its own: line n+1 under line n.
        Tracks tracks{10};
        for (std::size_t index = 0; index < tracks.ids.size(); ++index)
        {
            const auto lane = LaneId::generate();
            const auto pattern = PatternId::generate();
            REQUIRE(tracks.bus.execute(std::make_unique<CreateLane>(lane, "", index)).ok());
            REQUIRE(tracks.bus.execute(std::make_unique<CreatePattern>(pattern, "p", 4.0, false)).ok());
            REQUIRE(tracks.bus
                        .execute(
                            std::make_unique<AddPatternTrack>(pattern, ClipId::generate(), tracks.ids[index]))
                        .ok());
            REQUIRE(tracks.bus
                        .execute(std::make_unique<PlacePattern>(PlacementId::generate(), pattern, 0.0, lane))
                        .ok());
        }
        TrackColours colours;
        colours.refresh(tracks.state);
        for (std::size_t index = 1; index < tracks.ids.size(); ++index)
            told += TrackColours::alike(colours.ofTrack(tracks.ids[index - 1]),
                                        colours.ofTrack(tracks.ids[index]))
                        ? 0
                        : 1;
    }
    CHECK(told == 200 * 9);
}

TEST_CASE("two lines whose patterns start with the same channel are told apart, the channel keeps its colour")
{
    // Drums split in patterns that all start with the kick.
    Tracks tracks{2};
    std::vector<PatternId> patterns;
    for (std::size_t index = 0; index < 3; ++index)
    {
        const auto lane = LaneId::generate();
        patterns.push_back(PatternId::generate());
        REQUIRE(tracks.bus.execute(std::make_unique<CreateLane>(lane, "", index)).ok());
        REQUIRE(tracks.bus.execute(std::make_unique<CreatePattern>(patterns.back(), "p", 4.0, false)).ok());
        REQUIRE(tracks.bus
                    .execute(
                        std::make_unique<AddPatternTrack>(patterns.back(), ClipId::generate(), tracks.ids[0]))
                    .ok());
        REQUIRE(
            tracks.bus
                .execute(std::make_unique<PlacePattern>(PlacementId::generate(), patterns.back(), 0.0, lane))
                .ok());
    }
    TrackColours colours;
    colours.refresh(tracks.state);
    const auto slotOf = [&](std::size_t index)
    { return colours.ofPattern(*tracks.state.findPattern(patterns[index])); };
    CHECK_FALSE(TrackColours::alike(slotOf(0), slotOf(1)));
    CHECK_FALSE(TrackColours::alike(slotOf(1), slotOf(2)));
    CHECK(slotOf(0) == colours.ofTrack(tracks.ids[0])); // the first line wears its channel's colour
}

TEST_CASE("a pattern wears the colour of the track of its first clip, and empty, its own")
{
    Tracks tracks{3};
    const auto pattern = PatternId::generate();
    REQUIRE(tracks.bus.execute(std::make_unique<CreatePattern>(pattern, "808", 4.0)).ok());

    TrackColours colours;
    colours.refresh(tracks.state);
    const auto* empty = tracks.state.findPattern(pattern);
    REQUIRE(empty != nullptr);
    CHECK(colours.ofPattern(*empty) == TrackColours::preferred(pattern.value()));

    REQUIRE(tracks.bus.execute(std::make_unique<AddPatternTrack>(pattern, ClipId::generate(), tracks.ids[2]))
                .ok());
    REQUIRE(tracks.bus.execute(std::make_unique<AddPatternTrack>(pattern, ClipId::generate(), tracks.ids[0]))
                .ok());
    const auto* filled = tracks.state.findPattern(pattern);
    REQUIRE(filled != nullptr);
    CHECK(colours.ofPattern(*filled) == colours.ofTrack(tracks.ids[2]));
}

TEST_CASE("tokens.json has a fill and a soft colour for every slot, in every theme")
{
    std::ifstream file{DAW_TOKENS_FILE};
    std::stringstream text;
    text << file.rdbuf();
    const auto root = json::read(text.str());
    REQUIRE(root.ok());

    const auto check = [](const Value* colours, const std::string& where)
    {
        REQUIRE_MESSAGE(colours != nullptr, where);
        const auto* track = colours->find("track");
        REQUIRE_MESSAGE(track != nullptr, where);
        for (const auto* kind : {"fill", "soft"})
        {
            const auto* slots = track->find(kind);
            REQUIRE_MESSAGE(slots != nullptr, std::string{where + "." + kind});
            REQUIRE(slots->asObject() != nullptr);
            CHECK_MESSAGE(slots->asObject()->size() == static_cast<std::size_t>(TrackColours::slots), where);
            for (int slot = 1; slot <= TrackColours::slots; ++slot)
                CHECK_MESSAGE(slots->find(std::to_string(slot)) != nullptr, std::string{where + "." + kind});
        }
    };

    check(root.value().find("color"), "color");
    const auto* sombre = root.value().find("themes");
    REQUIRE(sombre != nullptr);
    sombre = sombre->find("sombre");
    REQUIRE(sombre != nullptr);
    check(sombre->find("color"), "themes.sombre.color");
}
