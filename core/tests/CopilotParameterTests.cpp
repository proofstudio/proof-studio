// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/copilot/PluginParameters.h"

#include <string>

#include <doctest/doctest.h>

using namespace daw::domain;
using namespace daw::domain::copilot;
using daw::testing::Harness;

namespace
{

// The plugin: numeric identifiers, a name on screen.
PluginInstance valhalla(PluginId id)
{
    PluginInstance plugin{};
    plugin.id = id;
    plugin.ref.format = std::string{PluginRef::vst3Format};
    plugin.ref.identifier = "56535456565676616c68616c6c615600";
    plugin.ref.name = "ValhallaVintageVerb";
    return plugin;
}

DeclaredParametersOf declaredByValhalla()
{
    return [](const PluginRef& ref) -> std::optional<std::vector<DeclaredParameter>>
    {
        if (ref.name != "ValhallaVintageVerb")
            return std::nullopt;
        return std::vector<DeclaredParameter>{{"0", "Mix"}, {"1", "PreDelay"}, {"2", "Decay"}};
    };
}

CommandQueue::Step setParameter(PluginId id, std::string paramId, double value)
{
    return {"plugin.set_parameter",
            Value::object({{"pluginId", Value{id.toString()}},
                           {"paramId", Value{std::move(paramId)}},
                           {"value", Value{value}}})};
}

CommandQueue::Step insertStep(TrackId track, const PluginInstance& plugin)
{
    return {"plugin.insert",
            Value::object({{"trackId", Value{track.toString()}},
                           {"plugin", plugin.toValue()},
                           {"index", Value{static_cast<std::int64_t>(0)}}})};
}

} // namespace

TEST_CASE("a parameter named by its screen name is refused, and the refusal gives its identifier")
{
    Harness harness;
    const auto id = PluginId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, valhalla(id), 0)).ok());

    const auto refused =
        checkPluginParameters(harness.state, {setParameter(id, "Mix", 0.0)}, declaredByValhalla());

    REQUIRE(refused.has_value());
    CHECK(refused->index == 0);
    CHECK(refused->message.find("0 « Mix »") != std::string::npos);
    CHECK(refused->message.find("PreDelay") == std::string::npos); // only the close ones
}

TEST_CASE("a parameter of a plugin inserted by the same request is checked against that plugin")
{
    Harness harness;
    const auto id = PluginId::generate();

    const std::vector<CommandQueue::Step> steps{
        insertStep(harness.trackId, valhalla(id)), setParameter(id, "0", 0.0), setParameter(id, "Wet", 0.5)};
    const auto refused = checkPluginParameters(harness.state, steps, declaredByValhalla());

    REQUIRE(refused.has_value());
    CHECK(refused->index == 2);
    CHECK(refused->message.find("Ses paramètres") != std::string::npos); // no close name: all of them
}

TEST_CASE("a declared parameter, an internal effect or an unreadable plugin passes the check")
{
    Harness harness;
    const auto id = PluginId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, valhalla(id), 0)).ok());

    CHECK_FALSE(checkPluginParameters(harness.state, {setParameter(id, "0", 0.0)}, declaredByValhalla()));

    auto unknown = valhalla(PluginId::generate());
    unknown.ref.name = "Unreadable";
    REQUIRE(harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, unknown, 0)).ok());
    CHECK_FALSE(
        checkPluginParameters(harness.state, {setParameter(unknown.id, "Mix", 0.0)}, declaredByValhalla()));
}

TEST_CASE("a value the plugin does not play is said, with what it plays")
{
    Harness harness;
    const auto id = PluginId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, valhalla(id), 0)).ok());

    const PlayedParameter played = [](PluginId, const std::string& paramId)
    {
        PlayedReading reading{};
        reading.followed = true;
        if (paramId == "0")
            reading.value = 1.0; // the mix, left at 100 %
        return reading;
    };

    const auto unplayed =
        unplayedParameters(harness.state, {setParameter(id, "0", 0.0), setParameter(id, "Mix", 0.0)}, played);

    REQUIRE(unplayed.size() == 2);
    CHECK(unplayed[0].played == 1.0);
    CHECK_FALSE(unplayed[1].played.has_value());
    const auto said = describeUnplayed(unplayed);
    CHECK(said.find("à 100 %, pas à 0 %") != std::string::npos);
    CHECK(said.find("n'a pas de paramètre « Mix »") != std::string::npos);
}

TEST_CASE("a value the plugin plays, or a plugin not followed, says nothing")
{
    Harness harness;
    const auto id = PluginId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, valhalla(id), 0)).ok());

    const PlayedParameter plays = [](PluginId, const std::string&) { return PlayedReading{true, 0.005}; };
    CHECK(unplayedParameters(harness.state, {setParameter(id, "0", 0.0)}, plays).empty());

    const PlayedParameter notFollowed = [](PluginId, const std::string&) { return PlayedReading{}; };
    CHECK(unplayedParameters(harness.state, {setParameter(id, "0", 0.0)}, notFollowed).empty());
}
