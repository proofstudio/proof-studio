// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/command/CommandRegistry.h"
#include "daw/domain/commands/MixCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/mix/Decision.h"
#include "daw/domain/mix/Measurement.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/domain/serialization/Json.h"

#include <cmath>
#include <map>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;
using namespace daw::domain::mix;
using daw::testing::Harness;

// The mix on inserts (as FL): a channel's effects
// live on its insert; channels sharing an insert are mixed as one.

namespace
{

// A sine measured as a render hands it over: what combine() sums is there.
StreamMeasure sine(double frequency, double levelDb)
{
    constexpr double rate = 48000.0;
    StreamAnalyser analyser{rate};
    std::vector<float> block(512);
    const auto amplitude = std::pow(10.0, levelDb / 20.0);
    double phase = 0.0;
    for (std::size_t done = 0; done < static_cast<std::size_t>(4.0 * rate); done += block.size())
    {
        for (auto& sample : block)
        {
            sample = static_cast<float>(amplitude * std::sin(phase));
            phase += 2.0 * std::numbers::pi * frequency / rate;
        }
        analyser.process(block.data(), block.data(), block.size());
    }
    return analyser.finish();
}

struct Drums
{
    Drums()
    {
        add(snare, "Snare", sine(200.0, -12.0));
        add(hat, "Hi-hat", sine(8000.0, -20.0));
        add(lead, "Lead", sine(1000.0, -14.0));
    }

    void add(TrackId id, const std::string& name, StreamMeasure measured)
    {
        Track track{};
        track.id = id;
        track.name = name;
        REQUIRE(harness.state.addTrack(track).ok());
        measures[id.toString()] = std::move(measured);
    }

    void insert(TrackId bus, const std::string& name, std::vector<TrackId> channels)
    {
        REQUIRE(harness.bus.execute(std::make_unique<AddBus>(bus, name)).ok());
        for (const auto channel : channels)
            REQUIRE(harness.bus.execute(std::make_unique<SetTrackOutput>(channel, bus)).ok());
    }

    [[nodiscard]] Brief brief() const
    {
        return briefOf(harness.state, measures, sine(1000.0, -10.0), Axes{}, Target{});
    }

    Harness harness;
    std::map<std::string, StreamMeasure> measures;
    TrackId snare{TrackId::generate()};
    TrackId hat{TrackId::generate()};
    TrackId lead{TrackId::generate()};
};

Proposal equalise(TrackId unit)
{
    Change change;
    change.track = unit;
    change.kind = Change::Kind::equaliser;
    change.parameters = {{std::string{internal::highPassFrequency}, 200.0}};
    change.sentence = "coupe-bas";
    Proposal proposal;
    proposal.changes.push_back(change);
    return proposal;
}

GroupOptions mixGroup()
{
    GroupOptions group{};
    group.label = "Mixer";
    return group;
}

std::function<PluginId()> pluginIds()
{
    return [] { return PluginId::generate(); };
}

std::function<TrackId()> insertIds()
{
    return [] { return TrackId::generate(); };
}

} // namespace

TEST_CASE("a channel alone on its insert: one strip, its equaliser on the insert, its fader its own")
{
    Drums drums;
    const auto insert = TrackId::generate();
    drums.insert(insert, "Lead", {drums.lead});
    const auto brief = drums.brief();
    REQUIRE(brief.find(drums.lead) != nullptr);
    CHECK(brief.find(insert) == nullptr);

    auto commands = compile(drums.harness.state, equalise(drums.lead), pluginIds(), insertIds());
    REQUIRE(drums.harness.bus.executeGroup(std::move(commands), mixGroup()).ok());
    CHECK(drums.harness.state.findTrack(drums.lead)->plugins.empty());
    const auto* bus = drums.harness.state.findStrip(insert);
    REQUIRE(bus != nullptr);
    REQUIRE(bus->plugins.size() == 1);
    CHECK(bus->plugins.front().ref.identifier == internal::equaliser);
}

TEST_CASE("channels sharing an insert are one strip, measured together, with the role of the loudest")
{
    Drums drums;
    const auto insert = TrackId::generate();
    drums.insert(insert, "Batterie", {drums.snare, drums.hat});
    const auto brief = drums.brief();
    CHECK(brief.find(drums.snare) == nullptr);
    CHECK(brief.find(drums.hat) == nullptr);
    const auto* shared = brief.find(insert);
    REQUIRE(shared != nullptr);
    CHECK(shared->name == "Batterie");
    CHECK(shared->role.role == MixRole::snare);
    // Louder than the louder of the two, never more than twice it.
    const auto snare = drums.measures.at(drums.snare.toString()).integratedLufs;
    CHECK(shared->measure.integratedLufs > snare);
    CHECK(shared->measure.integratedLufs < snare + 3.1);
    CHECK(brief.find(drums.lead) != nullptr);

    // Its volume and its equaliser are the insert's.
    auto proposal = equalise(insert);
    Change level;
    level.track = insert;
    level.kind = Change::Kind::volume;
    level.value = -3.0;
    level.sentence = "plus bas";
    proposal.changes.push_back(level);
    auto commands = compile(drums.harness.state, proposal, pluginIds(), insertIds());
    REQUIRE(drums.harness.bus.executeGroup(std::move(commands), mixGroup()).ok());
    const auto* bus = drums.harness.state.findStrip(insert);
    CHECK(bus->volumeDb == doctest::Approx(-3.0));
    REQUIRE(bus->plugins.size() == 1);
    CHECK(drums.harness.state.findTrack(drums.snare)->volumeDb == doctest::Approx(0.0));
}

TEST_CASE("a channel straight to the master: an equaliser gives it an insert of its own, one Ctrl+Z")
{
    Drums drums;
    const auto before = json::write(drums.harness.state.toValue());
    auto commands = compile(drums.harness.state, equalise(drums.lead), pluginIds(), insertIds());
    GroupOptions group{};
    group.label = "Mixer";
    REQUIRE(drums.harness.bus.executeGroup(std::move(commands), group).ok());

    const auto* lead = drums.harness.state.findTrack(drums.lead);
    REQUIRE(drums.harness.state.isBus(lead->output));
    const auto* insert = drums.harness.state.findStrip(lead->output);
    CHECK(insert->name == "Lead");
    REQUIRE(insert->plugins.size() == 1);
    CHECK(insert->plugins.front().ref.identifier == internal::equaliser);
    CHECK(lead->plugins.empty());

    REQUIRE(drums.harness.bus.undo().ok());
    CHECK(json::write(drums.harness.state.toValue()) == before);
}

TEST_CASE("a channel that only plays the reference of the direction is not mixed")
{
    Drums drums;
    const auto song = TrackId::generate();
    drums.add(song, "morceau", sine(400.0, -8.0));
    SampleRef sample{};
    sample.blob.digest = std::string(BlobRef::digestLength, 'a');
    sample.blob.byteCount = 4800;
    sample.name = "morceau.wav";
    sample.format = "wav";
    sample.seconds = 180.0;
    AudioClip clip{};
    clip.id = AudioClipId::generate();
    clip.trackId = song;
    clip.sample = sample;
    REQUIRE(drums.harness.state.addAudioClip(clip).ok());
    CHECK(drums.brief().find(song) != nullptr); // no reference yet: a track like the others

    direction::Direction direction;
    direction::Reference other;
    other.reading.digest = std::string(BlobRef::digestLength, 'b');
    direction.references.push_back(other);
    drums.harness.state.setDirection(direction);
    CHECK(drums.brief().find(song) != nullptr); // another song for reference

    direction::Reference itself;
    itself.reading.digest = sample.blob.digest;
    direction.references.push_back(itself);
    drums.harness.state.setDirection(direction);
    const auto brief = drums.brief();
    CHECK(brief.find(song) == nullptr);
    CHECK(brief.find(drums.lead) != nullptr);
    CHECK(brief.strips.size() == 3);
}
