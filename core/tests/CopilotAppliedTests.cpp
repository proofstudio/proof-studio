// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/copilot/Applied.h"
#include "daw/domain/project/InternalEffects.h"

#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;
using namespace daw::domain::copilot;
using daw::testing::Harness;

namespace
{

std::string labelOf(std::string_view type)
{
    return "étiquette " + std::string{type};
}

// The steps applied as the copilot's group is, then described from the
// project after them.
std::vector<std::string> applied(Harness& harness, const std::vector<CommandQueue::Step>& steps)
{
    for (const auto& step : steps)
    {
        auto command = harness.registry.create(step.type, step.payload);
        REQUIRE(command.ok());
        REQUIRE(harness.bus.execute(std::move(command).value()).ok());
    }
    return describeApplied(harness.state, steps, labelOf);
}

} // namespace

TEST_CASE("what the copilot's group applied is said from the project, not from the model")
{
    Harness harness;
    const auto track = harness.trackId.toString();
    const auto compressor = PluginId::generate();

    PluginInstance plugin{};
    plugin.id = compressor;
    plugin.ref.format = std::string{PluginRef::internalFormat};
    plugin.ref.identifier = std::string{internal::compressor};

    const std::vector<CommandQueue::Step> steps{
        {"plugin.insert",
         Value::object({{"trackId", Value{track}},
                        {"plugin", plugin.toValue()},
                        {"index", Value{static_cast<std::int64_t>(0)}}})},
        {"plugin.set_parameter",
         Value::object({{"pluginId", Value{compressor.toString()}},
                        {"paramId", Value{std::string{internal::threshold}}},
                        {"value", Value{-12.0}}})},
        {"plugin.set_parameter",
         Value::object({{"pluginId", Value{compressor.toString()}},
                        {"paramId", Value{std::string{internal::threshold}}},
                        {"value", Value{-18.0}}})},
        {"track.set_volume", Value::object({{"trackId", Value{track}}, {"volumeDb", Value{-6.5}}})},
        {"track.set_pan", Value::object({{"trackId", Value{track}}, {"pan", Value{-0.3}}})},
        {"track.set_muted", Value::object({{"trackId", Value{track}}, {"muted", Value{true}}})},
    };

    const auto phrases = applied(harness, steps);
    const auto* effect = findInternalEffect(internal::compressor);
    REQUIRE(effect != nullptr);
    const auto name = std::string{effect->name};
    const auto label = std::string{effect->find(internal::threshold)->label};

    REQUIRE(phrases.size() == 5);
    CHECK(phrases[0] == name + " posé sur « Piste 1 »");
    // Written twice: said once, with the value it kept.
    CHECK(phrases[1] == label + " de " + name +
                            " sur « Piste 1 » : \xE2\x88\x92"
                            "18 dB");
    CHECK(phrases[2] == "volume de « Piste 1 » : \xE2\x88\x92"
                        "6,5 dB");
    CHECK(phrases[3] == "pan de « Piste 1 » : 30 % à gauche");
    CHECK(phrases[4] == "« Piste 1 » coupée");
}

TEST_CASE("the notes of a group are counted, not said once")
{
    Harness harness;
    const CommandQueue::Step note{"note.add", Value::object({})};
    const CommandQueue::Step other{"clip.create_midi", Value::object({})};

    CHECK(describeApplied(harness.state, {other, note, note}, labelOf) ==
          std::vector<std::string>{"étiquette clip.create_midi", "2 notes ajoutées"});
    CHECK(describeApplied(harness.state, {note}, labelOf) == std::vector<std::string>{"étiquette note.add"});
}

TEST_CASE("a glide is said with what will play it")
{
    Harness harness;
    const auto clip = ClipId::generate();
    REQUIRE(harness.bus.execute(harness.createClip(clip)).ok());
    Note note{};
    note.id = NoteId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<AddNote>(clip, note)).ok());
    const auto glide = [&](bool on)
    {
        return CommandQueue::Step{"note.set_glide",
                                  Value::object({{"clipId", Value{clip.toString()}},
                                                 {"noteIds", Value::array({Value{note.id.toString()}})},
                                                 {"glide", Value{on}}})};
    };

    // No sample on the channel: Fait does not promise a glide it cannot hear.
    CHECK(applied(harness, {glide(true)}) ==
          std::vector<std::string>{
              "1 note de « Piste 1 » glisse (sans sample sur ce canal : le synthé ou le plugin glisse "
              "s'il le sait)"});
    SampleRef sample{};
    sample.blob = BlobRef{std::string(BlobRef::digestLength, 'a'), 12};
    sample.name = "808.wav";
    sample.format = "wav";
    sample.seconds = 1.0;
    REQUIRE(harness.bus.execute(std::make_unique<SetTrackSample>(harness.trackId, sample)).ok());
    CHECK(applied(harness, {glide(true)}) == std::vector<std::string>{"1 note de « Piste 1 » glisse"});
    CHECK(applied(harness, {glide(false)}) ==
          std::vector<std::string>{"1 note de « Piste 1 » ne glisse plus"});
}

TEST_CASE("a step the DAW has no phrase for is named by its history label")
{
    Harness harness;
    const std::vector<CommandQueue::Step> steps{
        {"track.rename",
         Value::object(
             {{"trackId", Value{harness.trackId.toString()}}, {"name", Value{std::string{"808"}}}})}};
    const auto phrases = applied(harness, steps);
    REQUIRE(phrases.size() == 1);
    CHECK(phrases[0] == "étiquette track.rename sur « 808 »");
}
