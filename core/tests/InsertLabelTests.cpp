// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/MixCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/ui/model/Inserts.h"

#include <memory>

#include <doctest/doctest.h>

using namespace daw::domain;

// Where a strip goes, as the rack and the Mixer write it.
TEST_CASE("an insert is named by its number and its name, the master by its word")
{
    daw::testing::Harness harness;
    const auto drums = TrackId::generate();
    const auto bass = TrackId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<AddBus>(drums, "Batterie")).ok());
    REQUIRE(harness.bus.execute(std::make_unique<AddBus>(bass, "Basse")).ok());

    CHECK(daw::ui::inserts::label(harness.state, TrackId{}) == "Master");
    CHECK(daw::ui::inserts::label(harness.state, ProjectState::masterTrackId()) == "Master");
    CHECK(daw::ui::inserts::label(harness.state, drums) == "1 Batterie");
    CHECK(daw::ui::inserts::label(harness.state, bass) == "2 Basse");

    // Its number is its place: the first one gone, the second is 1.
    REQUIRE(harness.state.removeBus(drums).ok());
    CHECK(daw::ui::inserts::label(harness.state, bass) == "1 Basse");
}

// A channel has no effects of its own: one asked for on it
// goes to its insert, made for it when it has none.
TEST_CASE("an effect asked for on a channel goes to its insert, made for it when it sits on the master")
{
    daw::testing::Harness harness;
    const auto kick = TrackId::generate();
    const auto snare = TrackId::generate();
    const auto drums = TrackId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(kick, "Kick", 0.0, drums)).ok());
    REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(snare, "Snare")).ok());

    // An insert and the master keep it.
    CHECK(daw::ui::inserts::effectPlace(harness.state, drums, TrackId::generate()).strip == drums);
    const auto master = daw::ui::inserts::effectPlace(harness.state, ProjectState::masterTrackId(), {});
    CHECK(master.strip == ProjectState::masterTrackId());
    CHECK(master.commands.empty());

    // A channel on an insert gives it there.
    const auto onInsert = daw::ui::inserts::effectPlace(harness.state, kick, TrackId::generate());
    CHECK(onInsert.strip == drums);
    CHECK(onInsert.commands.empty());

    // A channel on the master gets one, at its name, in the same group.
    const auto fresh = TrackId::generate();
    auto onMaster = daw::ui::inserts::effectPlace(harness.state, snare, fresh);
    CHECK(onMaster.strip == fresh);
    GroupOptions group{};
    group.label = "effet";
    REQUIRE(harness.bus.executeGroup(std::move(onMaster.commands), group).ok());
    CHECK(harness.state.findTrack(snare)->output == fresh);
    CHECK(daw::ui::inserts::label(harness.state, fresh) == "2 Snare");
}

TEST_CASE("with every insert taken, an effect asked for on a channel of the master has nowhere to go")
{
    daw::testing::Harness harness;
    const auto snare = TrackId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(snare, "Snare")).ok());
    for (std::size_t index = 0; index < 125; ++index)
        REQUIRE(harness.bus.execute(std::make_unique<AddBus>(TrackId::generate(), "Insert")).ok());

    const auto place = daw::ui::inserts::effectPlace(harness.state, snare, TrackId::generate());
    CHECK(place.strip.isNil());
    CHECK(place.commands.empty());
}

// A project from before schema 11, at its opening.
TEST_CASE("an older project's effects and sends move to an insert per channel, in one undo")
{
    daw::testing::Harness harness;
    auto& bus = harness.bus;
    const auto voice = TrackId::generate();
    const auto dry = TrackId::generate();
    const auto group = TrackId::generate();
    const auto reverb = TrackId::generate();
    REQUIRE(bus.execute(std::make_unique<AddBus>(group, "Groupe")).ok());
    REQUIRE(bus.execute(std::make_unique<AddBus>(reverb, "Réverb")).ok());
    REQUIRE(bus.execute(std::make_unique<AddTrack>(voice, "Voix", -6.0)).ok());
    REQUIRE(bus.execute(std::make_unique<AddTrack>(dry, "Sec")).ok());
    const auto plugin = [](std::string_view format, const char* identifier, const char* name)
    {
        PluginInstance instance{};
        instance.id = PluginId::generate();
        instance.ref = PluginRef{std::string{format}, identifier, name};
        return instance;
    };
    const auto synth = plugin(PluginRef::vst3Format, "abcdefabcdefabcdefabcdefabcdef01", "Synth");
    const auto equaliser = plugin(PluginRef::internalFormat, "daw.eq", "Égaliseur");
    const auto room = plugin(PluginRef::vst3Format, "abcdefabcdefabcdefabcdefabcdef02", "Room");
    REQUIRE(bus.execute(std::make_unique<InsertPlugin>(voice, synth, 0)).ok());
    REQUIRE(bus.execute(std::make_unique<InsertPlugin>(voice, equaliser, 1)).ok());
    REQUIRE(bus.execute(std::make_unique<InsertPlugin>(voice, room, 2)).ok());
    REQUIRE(bus.execute(std::make_unique<SetTrackSend>(voice, reverb, -10.0)).ok());
    REQUIRE(bus.execute(std::make_unique<SetTrackOutput>(voice, group)).ok());
    const auto before = harness.state.toValue();

    const auto isInstrument = [](const PluginRef& ref) { return ref.name == "Synth"; };
    const auto insert = TrackId::generate();
    auto commands = daw::ui::inserts::toInserts(harness.state, isInstrument, [insert] { return insert; });
    GroupOptions options{};
    options.label = "mis aux inserts";
    REQUIRE(bus.executeGroup(std::move(commands), options).ok());

    const auto& state = harness.state;
    const auto* channel = state.findTrack(voice);
    const auto* strip = state.findStrip(insert);
    REQUIRE(strip != nullptr);
    CHECK(strip->name == "Voix");
    CHECK(strip->output == group);
    CHECK(channel->output == insert);
    REQUIRE(channel->plugins.size() == 1);
    CHECK(channel->plugins.front().id == synth.id);
    REQUIRE(strip->plugins.size() == 2);
    CHECK(strip->plugins[0].id == equaliser.id);
    CHECK(strip->plugins[1].id == room.id);
    CHECK(channel->sends.empty());
    REQUIRE(strip->sends.size() == 1);
    CHECK(strip->sends.front().bus == reverb);
    CHECK(strip->sends.front().levelDb == doctest::Approx(-10.0));
    CHECK(channel->volumeDb == doctest::Approx(-6.0));
    // Nothing to move, nothing moved.
    CHECK(state.findTrack(dry)->output.isNil());
    CHECK(state.buses().size() == 3);

    REQUIRE(bus.undo().ok());
    CHECK(harness.state.toValue() == before);

    // Nothing left to move once there: the opening after finds nothing.
    REQUIRE(bus.redo().ok());
    CHECK(
        daw::ui::inserts::toInserts(harness.state, isInstrument, [] { return TrackId::generate(); }).empty());
}
