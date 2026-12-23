// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/ui/model/NewProject.h"

#include <memory>
#include <string>

#include <doctest/doctest.h>

using namespace daw::domain;
namespace newProject = daw::ui::newProject;

namespace
{

// A project with one channel that plays nothing of its own.
struct OneChannel
{
    ProjectState state;
    CommandRegistry registry{CommandRegistry::withBuiltinCommands()};
    CommandBus bus{state, registry};

    OneChannel() { REQUIRE(bus.execute(std::make_unique<AddTrack>(TrackId::generate(), "Synth", 0.0)).ok()); }
};

SampleRef sound(std::string name)
{
    SampleRef sample{};
    sample.blob.digest = std::string(BlobRef::digestLength, 'c');
    sample.blob.byteCount = 44100;
    sample.name = std::move(name);
    sample.format = "wav";
    sample.seconds = 0.5;
    return sample;
}

} // namespace

TEST_CASE("a channel still called after its sound follows the sound that replaces it, in one entry")
{
    OneChannel one;
    const auto id = one.state.tracks().front().id;
    const auto give = [&](std::string name)
    {
        REQUIRE(one.bus
                    .executeGroup(newProject::sampleOn(one.state.tracks().front(), sound(std::move(name))),
                                  GroupOptions{"son"})
                    .ok());
    };

    // A channel the person named keeps its name.
    give("Kick 01.wav");
    CHECK(one.state.findTrack(id)->name == "Synth");

    REQUIRE(one.bus.execute(std::make_unique<RenameTrack>(id, "Kick 01")).ok());
    const auto before = one.state.toValue();
    give("Snare sec.wav");
    CHECK(one.state.findTrack(id)->name == "Snare sec");
    CHECK(one.state.findTrack(id)->sample->name == "Snare sec.wav");
    REQUIRE(one.bus.undo().ok());
    CHECK(one.state.toValue() == before);
}

TEST_CASE("a new project starts with one channel, the piano of Proof, on its own insert, and stays untouched")
{
    ProjectState state;
    CommandRegistry registry{CommandRegistry::withBuiltinCommands()};
    CommandBus bus{state, registry};
    GroupOptions group{};
    group.label = newProject::starterLabel();
    REQUIRE(bus.executeGroup(newProject::starter(), group).ok());

    REQUIRE(state.tracks().size() == 1);
    CHECK(state.tracks().front().name == newProject::starterName);
    REQUIRE(state.tracks().front().plugins.size() == 1);
    CHECK(isInternalInstrument(state.tracks().front().plugins.front()));
    CHECK(state.tracks().front().plugins.front().ref.identifier == internal::piano);
    CHECK_FALSE(state.tracks().front().sample.has_value());
    REQUIRE(state.buses().size() == 1);
    CHECK(state.tracks().front().output == state.buses().front().id);
    CHECK(newProject::untouched(state));

    // An effect on that insert is something done.
    PluginInstance instance{};
    instance.id = PluginId::generate();
    instance.ref.format = std::string{PluginRef::internalFormat};
    instance.ref.identifier = "daw.eq";
    instance.ref.name = "EQ";
    REQUIRE(bus.execute(std::make_unique<InsertPlugin>(state.buses().front().id, instance, 0)).ok());
    CHECK_FALSE(newProject::untouched(state));
}

TEST_CASE("a project is untouched while nothing was done in it but its start")
{
    ProjectState empty;
    CHECK(newProject::untouched(empty));

    OneChannel one;
    CHECK(newProject::untouched(one.state));
}

TEST_CASE("a pattern, a second channel or an instrument on the channel make a project touched")
{
    {
        OneChannel one;
        REQUIRE(
            one.bus.execute(std::make_unique<CreatePattern>(PatternId::generate(), "Pattern 1", 16.0)).ok());
        CHECK_FALSE(newProject::untouched(one.state));
    }
    {
        OneChannel one;
        REQUIRE(one.bus.execute(std::make_unique<AddTrack>(TrackId::generate(), "Kick", 0.0)).ok());
        CHECK_FALSE(newProject::untouched(one.state));
    }
    {
        OneChannel one;
        PluginInstance instance{};
        instance.id = PluginId::generate();
        instance.ref.format = std::string{PluginRef::internalFormat};
        instance.ref.identifier = "daw.eq";
        instance.ref.name = "EQ";
        REQUIRE(
            one.bus.execute(std::make_unique<InsertPlugin>(one.state.tracks().front().id, instance, 0)).ok());
        CHECK_FALSE(newProject::untouched(one.state));
    }
}
