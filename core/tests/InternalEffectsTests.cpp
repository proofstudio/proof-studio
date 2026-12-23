// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/command/CommandRegistry.h"
#include "daw/domain/commands/MixCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/domain/serialization/Json.h"

#include <cmath>
#include <memory>
#include <string>

#include <doctest/doctest.h>

using namespace daw::domain;
using daw::testing::Harness;

namespace
{

PluginInstance effect(std::string_view identifier)
{
    PluginInstance instance{};
    instance.id = PluginId::generate();
    instance.ref = PluginRef{std::string{PluginRef::internalFormat}, std::string{identifier}, "effet"};
    return instance;
}

PluginInstance hosted()
{
    PluginInstance instance{};
    instance.id = PluginId::generate();
    instance.ref = PluginRef{std::string{PluginRef::vst3Format}, "uid", "Synthé"};
    return instance;
}

// The journal, replayed from its text on a fresh project holding the same
// track: the track comes back to the byte.
bool replayedTrackMatches(const Harness& recorded)
{
    ProjectState state;
    const auto registry = CommandRegistry::withBuiltinCommands();
    CommandBus bus{state, registry, BusLimits{}};
    Track track{};
    track.id = recorded.trackId;
    track.name = "Piste 1";
    REQUIRE(state.addTrack(track).ok());
    for (const auto& envelope : recorded.bus.journal())
    {
        const auto value = json::read(json::write(envelope));
        REQUIRE(value.ok());
        REQUIRE(bus.executeSerialized(value.value()).ok());
    }
    return json::write(state.findTrack(recorded.trackId)->toValue()) ==
           json::write(recorded.state.findTrack(recorded.trackId)->toValue());
}

} // namespace

TEST_CASE("an internal effect enters the chain by plugin.insert, and only a known one")
{
    Harness harness;
    CHECK(harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, effect(internal::equaliser), 0))
              .ok());
    CHECK(
        harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, effect(internal::compressor), 1))
            .ok());
    CHECK_FALSE(
        harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, effect("daw.chorus"), 2)).ok());
    CHECK(harness.state.findTrack(harness.trackId)->plugins.size() == 2);
}

TEST_CASE("an internal parameter is in its own unit, bounded by the effect, and a hosted one stays 0..1")
{
    Harness harness;
    const auto eq = effect(internal::equaliser);
    const auto synth = hosted();
    REQUIRE(harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, eq, 0)).ok());
    REQUIRE(harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, synth, 1)).ok());

    CHECK(harness.bus.execute(std::make_unique<SetPluginParameter>(eq.id, "mid1_freq", 1000.0)).ok());
    CHECK(harness.bus.execute(std::make_unique<SetPluginParameter>(eq.id, "mid1_gain", -6.0)).ok());
    CHECK_FALSE(harness.bus.execute(std::make_unique<SetPluginParameter>(eq.id, "mid1_gain", -21.0)).ok());
    CHECK_FALSE(harness.bus.execute(std::make_unique<SetPluginParameter>(eq.id, "hp_freq", 5000.0)).ok());
    CHECK_FALSE(harness.bus.execute(std::make_unique<SetPluginParameter>(eq.id, "drive", 0.5)).ok());

    CHECK(harness.bus.execute(std::make_unique<SetPluginParameter>(synth.id, "cutoff", 0.5)).ok());
    CHECK_FALSE(harness.bus.execute(std::make_unique<SetPluginParameter>(synth.id, "cutoff", 1000.0)).ok());

    const auto* held = harness.state.findPlugin(eq.id);
    REQUIRE(held != nullptr);
    CHECK(internalValue(*held, "mid1_gain") == -6.0);
    CHECK(internalValue(*held, "mid1_q") == 1.0); // the default, never written
}

TEST_CASE("an internal effect holds no blob")
{
    Harness harness;
    const auto eq = effect(internal::equaliser);
    REQUIRE(harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, eq, 0)).ok());
    CHECK_FALSE(harness.bus
                    .execute(std::make_unique<CapturePluginState>(
                        eq.id, StateBlobRef{std::string(BlobRef::digestLength, 'a'), 12}))
                    .ok());

    auto withBlob = effect(internal::compressor);
    withBlob.state = StateBlobRef{std::string(BlobRef::digestLength, 'b'), 4};
    CHECK_FALSE(harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, withBlob, 1)).ok());
}

TEST_CASE("a project with internal effects replays to the byte")
{
    Harness harness;
    const auto eq = effect(internal::equaliser);
    REQUIRE(harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, eq, 0)).ok());
    REQUIRE(harness.bus.execute(std::make_unique<SetPluginParameter>(eq.id, "hp_freq", 80.0)).ok());
    REQUIRE(harness.bus.execute(std::make_unique<SetPluginParameter>(eq.id, "low_gain", -3.5)).ok());

    const auto written = json::write(harness.state.toValue());
    auto read = ProjectState::fromValue(harness.state.toValue());
    REQUIRE(read.ok());
    CHECK(json::write(read.value().toValue()) == written);
    CHECK(replayedTrackMatches(harness));
}

TEST_CASE("the equaliser's curve: a bell of -6 dB at 1 kHz is -6 dB there and nothing far away")
{
    auto eq = effect(internal::equaliser);
    eq.params = {{"mid1_freq", 1000.0}, {"mid1_gain", -6.0}, {"mid1_q", 1.0}};
    CHECK(equaliserGainDb(eq, 1000.0) == doctest::Approx(-6.0).epsilon(0.001));
    CHECK(std::abs(equaliserGainDb(eq, 40.0)) < 0.1);
    CHECK(std::abs(equaliserGainDb(eq, 16000.0)) < 0.2);

    // A second-order high-pass is 3 dB down at its frequency, 12 dB an octave
    // further down... give or take the bilinear warping at 48 kHz.
    auto cut = effect(internal::equaliser);
    cut.params = {{"hp_freq", 100.0}};
    CHECK(equaliserGainDb(cut, 100.0) == doctest::Approx(-3.01).epsilon(0.01));
    CHECK(equaliserGainDb(cut, 25.0) < -20.0);
    CHECK(std::abs(equaliserGainDb(cut, 1000.0)) < 0.05);

    // Bypassed, it does nothing.
    eq.bypassed = true;
    CHECK(equaliserGainDb(eq, 1000.0) == 0.0);
}

// The instruments of Proof (schema 17): the same format and the same verb as an effect.
TEST_CASE("the piano enters a channel by plugin.insert: first of its chain, one per channel, no parameter")
{
    Harness harness;
    const auto eq = effect(internal::equaliser);
    REQUIRE(harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, eq, 0)).ok());

    // Asked at the end, it goes first: what follows an instrument treats its sound.
    const auto piano = effect(internal::piano);
    REQUIRE(harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, piano, 9)).ok());
    const auto& plugins = harness.state.findTrack(harness.trackId)->plugins;
    REQUIRE(plugins.size() == 2);
    CHECK(plugins[0].id == piano.id);
    CHECK(isInternalInstrument(plugins[0]));
    CHECK_FALSE(isInternalInstrument(plugins[1]));

    // Not an effect: no list of effects shows it, and it has nothing to set.
    CHECK(findInternalEffect(internal::piano) == nullptr);
    CHECK(findInternalInstrument(internal::piano) != nullptr);
    CHECK_FALSE(harness.bus.execute(std::make_unique<SetPluginParameter>(piano.id, "gain_db", 0.0)).ok());

    // A second one is refused; an effect asked before it lands after it; nothing moves it or passes it.
    CHECK_FALSE(
        harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, effect(internal::piano), 0))
            .ok());
    const auto comp = effect(internal::compressor);
    REQUIRE(harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, comp, 0)).ok());
    CHECK(plugins[0].id == piano.id);
    CHECK(plugins[1].id == comp.id);
    CHECK_FALSE(harness.bus.execute(std::make_unique<MovePlugin>(piano.id, 2)).ok());
    REQUIRE(harness.bus.execute(std::make_unique<MovePlugin>(eq.id, 0)).ok());
    CHECK(plugins[0].id == piano.id);
    CHECK(plugins[1].id == eq.id);
    CHECK_FALSE(
        harness.bus.execute(std::make_unique<MovePlugin>(piano.id, 0, ProjectState::masterTrackId())).ok());

    // Every step undone gives the chain of before; the whole replays to the byte.
    CHECK(replayedTrackMatches(harness));
    REQUIRE(harness.bus.undo().ok());
    REQUIRE(harness.bus.undo().ok());
    REQUIRE(harness.bus.undo().ok());
    REQUIRE(plugins.size() == 1);
    CHECK(plugins[0].id == eq.id);
    REQUIRE(harness.bus.redo().ok());
    CHECK(plugins[0].id == piano.id);

    const auto written = json::write(harness.state.toValue());
    auto read = ProjectState::fromValue(harness.state.toValue());
    REQUIRE(read.ok());
    CHECK(json::write(read.value().toValue()) == written);
}

TEST_CASE("the piano is refused where no note gets, and never plays beside a sample")
{
    Harness harness;
    CHECK_FALSE(harness.bus
                    .execute(std::make_unique<InsertPlugin>(
                        ProjectState::masterTrackId(), effect(internal::piano), 0))
                    .ok());

    SampleRef kick{};
    kick.blob.digest = std::string(BlobRef::digestLength, 'a');
    kick.blob.byteCount = 44100;
    kick.name = "Kick 01.wav";
    kick.format = "wav";
    kick.seconds = 0.5;

    // On a channel that plays a sample: refused until the sample is gone.
    REQUIRE(harness.bus.execute(std::make_unique<SetTrackSample>(harness.trackId, kick)).ok());
    CHECK_FALSE(
        harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, effect(internal::piano), 0))
            .ok());
    REQUIRE(harness.bus.execute(std::make_unique<SetTrackSample>(harness.trackId, std::nullopt)).ok());
    REQUIRE(harness.bus.execute(std::make_unique<InsertPlugin>(harness.trackId, effect(internal::piano), 0))
                .ok());

    // Never on an insert either; an effect moved from an insert to the channel lands after the piano; the
    // piano taken away comes back first by Ctrl+Z.
    const auto insert = TrackId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<AddBus>(insert, "1 Piste")).ok());
    CHECK_FALSE(harness.bus.execute(std::make_unique<InsertPlugin>(insert, effect(internal::piano), 0)).ok());
    const auto eq = effect(internal::equaliser);
    REQUIRE(harness.bus.execute(std::make_unique<InsertPlugin>(insert, eq, 0)).ok());
    REQUIRE(harness.bus.execute(std::make_unique<MovePlugin>(eq.id, 0, harness.trackId)).ok());
    const auto& plugins = harness.state.findTrack(harness.trackId)->plugins;
    REQUIRE(plugins.size() == 2);
    CHECK(isInternalInstrument(plugins[0]));
    CHECK(plugins[1].id == eq.id);
    const auto piano = plugins[0].id;
    REQUIRE(harness.bus.execute(std::make_unique<RemovePlugin>(piano)).ok());
    REQUIRE(harness.bus.undo().ok());
    CHECK(plugins[0].id == piano);

    // And the other way round: a sample is refused on a channel that plays the piano.
    CHECK_FALSE(harness.bus.execute(std::make_unique<SetTrackSample>(harness.trackId, kick)).ok());
    CHECK_FALSE(harness.state.findTrack(harness.trackId)->sample.has_value());
}

TEST_CASE("track.set_role: chosen, undone to the byte, and absent from a project that never chose one")
{
    Harness harness;
    const auto before = json::write(harness.state.toValue());
    CHECK(before.find("\"role\"") == std::string::npos);

    REQUIRE(harness.bus.execute(std::make_unique<SetTrackRole>(harness.trackId, MixRole::bass)).ok());
    CHECK(harness.state.findTrack(harness.trackId)->role == MixRole::bass);
    CHECK(replayedTrackMatches(harness));

    REQUIRE(harness.bus.execute(std::make_unique<SetTrackRole>(harness.trackId, std::nullopt)).ok());
    CHECK_FALSE(harness.state.findTrack(harness.trackId)->role.has_value());

    REQUIRE(harness.bus.undo().ok());
    REQUIRE(harness.bus.undo().ok());
    CHECK(json::write(harness.state.toValue()) == before);

    auto refused = SetTrackRole::fromPayload(Value::object(
        {{"trackId", Value{harness.trackId.toString()}}, {"role", Value{std::string{"guitar"}}}}));
    CHECK_FALSE(refused.ok());
}
