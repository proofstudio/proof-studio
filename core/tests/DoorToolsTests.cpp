// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

// The MCP door's own tools: each one applied as one group, the state it leaves read, and one
// Ctrl+Z giving the state back to the byte. The tools that import a sound (sampler.add, sampler.replace,
// sample.tune) need Proof's library: --verify-mcp plays them.

#include "TestSupport.h"
#include "daw/domain/commands/MixCommands.h"
#include "daw/domain/commands/NoteCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/copilot/DoorTools.h"
#include "daw/domain/copilot/Tools.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/model/CopilotRequest.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;
namespace request = daw::ui::copilot;
namespace door = daw::domain::copilot;

namespace
{

struct Kit
{
    daw::testing::Harness harness;
    PatternId pattern{PatternId::generate()};
    std::vector<std::pair<std::string, ClipId>> rows; // channel name, its row

    Kit() { REQUIRE(harness.bus.execute(std::make_unique<CreatePattern>(pattern, "Beat", 4.0)).ok()); }

    ClipId channel(const std::string& name, std::optional<MixRole> role = std::nullopt)
    {
        const auto track = TrackId::generate();
        REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(track, name)).ok());
        if (role.has_value())
            REQUIRE(harness.bus.execute(std::make_unique<SetTrackRole>(track, role)).ok());
        const auto clip = ClipId::generate();
        REQUIRE(harness.bus.execute(std::make_unique<AddPatternTrack>(pattern, clip, track)).ok());
        rows.emplace_back(name, clip);
        return clip;
    }

    // Expanded, applied as one group, the expansion given back; REQUIREs it was accepted.
    request::Expansion apply(const std::string& type, Value payload)
    {
        const std::vector<CommandQueue::Step> steps{{type, std::move(payload)}};
        auto expansion =
            request::expand(harness.state, harness.registry, steps, generation::StyleModel::fallback());
        REQUIRE_MESSAGE(expansion.ok(), (expansion.refusal ? expansion.refusal->message : std::string{}));
        std::vector<std::unique_ptr<Command>> commands;
        for (const auto& step : expansion.steps)
        {
            auto created = harness.registry.create(step.type, step.payload);
            REQUIRE(created.ok());
            commands.push_back(std::move(created).value());
        }
        GroupOptions group{};
        group.label = "porte";
        group.origin.actor = Actor::copilot;
        const auto depth = harness.bus.undoDepth();
        REQUIRE(harness.bus.executeGroup(std::move(commands), group).ok());
        CHECK(harness.bus.undoDepth() == depth + 1);
        return expansion;
    }

    std::optional<std::string> refused(const std::string& type, Value payload)
    {
        const std::vector<CommandQueue::Step> steps{{type, std::move(payload)}};
        const auto expansion =
            request::expand(harness.state, harness.registry, steps, generation::StyleModel::fallback());
        if (expansion.ok())
            return std::nullopt;
        return expansion.refusal->message;
    }

    const Clip& row(ClipId id) { return *harness.state.findClip(id); }
    std::string state() { return json::write(harness.state.toValue()); }
};

} // namespace

TEST_CASE("the door's table holds its tools and opens every identifier to a $new name")
{
    const auto registry = CommandRegistry::withBuiltinCommands();
    const auto tools = door::toolsFor(registry);
    REQUIRE(tools.ok());
    const auto table = door::doorTable(door::toValue(tools.value()));
    const auto* listed = table.asArray();
    REQUIRE(listed != nullptr);
    std::set<std::string> names;
    for (const auto& tool : *listed)
        names.insert(tool.stringAt("name").value());
    for (const auto& tool : door::doorTools())
        CHECK(names.count(tool.name) == 1);

    // track.add's identifier: the ULID of the state, or a $new: name.
    const auto text = json::write(table);
    CHECK(text.find("^\\\\$new:") != std::string::npos);
}

TEST_CASE("drums.write writes a row of the starting drums' grammar, and one Ctrl+Z takes it back")
{
    Kit kit;
    const auto kick = kit.channel("Kick", MixRole::kick);
    const auto before = kit.state();

    const auto expansion = kit.apply(std::string{door::drumsWriteName},
                                     Value::object({{"clipId", Value{kick.toString()}},
                                                    {"steps", Value{std::string{"x..x..x...x.o..."}}}}));
    CHECK(expansion.told.size() == 1);
    const auto& notes = kit.row(kick).notes;
    REQUIRE(notes.size() == 5);
    std::vector<double> starts;
    for (const auto& note : notes)
        starts.push_back(note.startBeats);
    std::sort(starts.begin(), starts.end());
    CHECK(starts == std::vector<double>{0.0, 0.75, 1.5, 2.5, 3.0});
    // The channel's own key (a sampler plays its sound there).
    CHECK(std::all_of(notes.begin(), notes.end(), [](const Note& note) { return note.pitch == 60; }));

    REQUIRE(kit.harness.bus.undo().ok());
    CHECK(kit.state() == before);
}

TEST_CASE("drums.write reads triplets on the 1/16T grid and refuses a row it cannot read")
{
    Kit kit;
    const auto hats = kit.channel("Hats", MixRole::hats);
    kit.apply(std::string{door::drumsWriteName},
              Value::object({{"clipId", Value{hats.toString()}},
                             {"grid", Value{std::string{"1/16T"}}},
                             {"steps", Value{std::string{"x.....x.....x.....x....."}}}}));
    std::vector<double> starts;
    for (const auto& note : kit.row(hats).notes)
        starts.push_back(note.startBeats);
    std::sort(starts.begin(), starts.end());
    REQUIRE(starts.size() == 4);
    CHECK(starts[1] == doctest::Approx(1.0));

    const auto before = kit.state();
    CHECK(kit.refused(
                 std::string{door::drumsWriteName},
                 Value::object({{"clipId", Value{hats.toString()}}, {"steps", Value{std::string{"x..q"}}}}))
              .has_value());
    CHECK(kit.refused(std::string{door::drumsWriteName},
                      Value::object({{"clipId", Value{hats.toString()}},
                                     {"steps", Value{std::string{"x..............."}}},
                                     {"hits", Value::array({})}}))
              .has_value());
    CHECK(kit.state() == before);
}

TEST_CASE("drums.style writes each part of a style on the channel that plays it")
{
    Kit kit;
    const auto kick = kit.channel("Kick", MixRole::kick);
    const auto snare = kit.channel("Snare drill");
    const auto hats = kit.channel("HH closed");
    const auto bass = kit.channel("808 glide", MixRole::bass);
    const auto before = kit.state();

    const auto expansion = kit.apply(std::string{door::drumsStyleName},
                                     Value::object({{"patternId", Value{kit.pattern.toString()}},
                                                    {"style", Value{std::string{"drill uk"}}}}));
    CHECK_FALSE(kit.row(kick).notes.empty());
    CHECK_FALSE(kit.row(snare).notes.empty());
    CHECK_FALSE(kit.row(hats).notes.empty());
    CHECK(kit.row(bass).notes.empty()); // an 808 is never a part of the drums
    REQUIRE(expansion.told.size() == 1);
    CHECK(expansion.told.front().find("kick") != std::string::npos);

    REQUIRE(kit.harness.bus.undo().ok());
    CHECK(kit.state() == before);

    // The door's own styles: drill FR and reggaeton.
    for (const auto* style : {"drill fr", "reggaeton"})
    {
        kit.apply(std::string{door::drumsStyleName},
                  Value::object(
                      {{"patternId", Value{kit.pattern.toString()}}, {"style", Value{std::string{style}}}}));
        CHECK_FALSE(kit.row(snare).notes.empty());
        REQUIRE(kit.harness.bus.undo().ok());
    }
    CHECK(kit.refused(std::string{door::drumsStyleName},
                      Value::object({{"patternId", Value{kit.pattern.toString()}},
                                     {"style", Value{std::string{"polka"}}}}))
              .has_value());
}

TEST_CASE("notes.humanize moves and weighs the notes as Ctrl+H, in one Ctrl+Z")
{
    Kit kit;
    const auto hats = kit.channel("Hats", MixRole::hats);
    kit.apply(std::string{door::drumsWriteName},
              Value::object(
                  {{"clipId", Value{hats.toString()}}, {"steps", Value{std::string{"xxxxxxxxxxxxxxxx"}}}}));
    const auto before = kit.state();
    const auto played = kit.row(hats).notes;

    kit.apply(std::string{door::notesHumanizeName},
              Value::object({{"clipId", Value{hats.toString()}}, {"amount", Value{1.0}}}));
    const auto& now = kit.row(hats).notes;
    REQUIRE(now.size() == played.size());
    const auto changed = std::count_if(now.begin(),
                                       now.end(),
                                       [&played](const Note& note)
                                       {
                                           const auto was = std::find_if(played.begin(),
                                                                         played.end(),
                                                                         [&note](const Note& old)
                                                                         { return old.id == note.id; });
                                           return was == played.end() || was->startBeats != note.startBeats ||
                                                  was->velocity != note.velocity;
                                       });
    CHECK(changed > 0);

    REQUIRE(kit.harness.bus.undo().ok());
    CHECK(kit.state() == before);
    CHECK(kit.refused(std::string{door::notesHumanizeName},
                      Value::object(
                          {{"clipId", Value{hats.toString()}}, {"patternId", Value{kit.pattern.toString()}}}))
              .has_value());
}

TEST_CASE("sample.set changes only the fields given, and one Ctrl+Z gives the sound back untouched")
{
    Kit kit;
    const auto track = TrackId::generate();
    REQUIRE(kit.harness.bus.execute(std::make_unique<AddTrack>(track, "808")).ok());
    SampleRef sample{};
    sample.blob = BlobRef{std::string(BlobRef::digestLength, 'a'), 1000};
    sample.name = "808";
    sample.format = "wav";
    sample.seconds = 2.0;
    REQUIRE(kit.harness.bus.execute(std::make_unique<SetTrackSample>(track, sample)).ok());
    const auto before = kit.state();

    kit.apply(std::string{door::sampleSetName},
              Value::object({{"trackId", Value{track.toString()}},
                             {"semitones", Value{std::int64_t{-3}}},
                             {"fadeOutSeconds", Value{0.1}}}));
    const auto& edit = kit.harness.state.findTrack(track)->sample->edit;
    REQUIRE(edit.has_value());
    CHECK(edit->pitchCents == doctest::Approx(-300.0));
    CHECK(edit->fadeOutSeconds == doctest::Approx(0.1));
    CHECK(edit->startSeconds == doctest::Approx(0.0));

    // The cents alone keep the semitones already there.
    kit.apply(std::string{door::sampleSetName},
              Value::object({{"trackId", Value{track.toString()}}, {"cents", Value{std::int64_t{20}}}}));
    CHECK(kit.harness.state.findTrack(track)->sample->edit->pitchCents == doctest::Approx(-280.0));

    REQUIRE(kit.harness.bus.undo().ok());
    REQUIRE(kit.harness.bus.undo().ok());
    CHECK(kit.state() == before);
    CHECK(kit.refused(std::string{door::sampleSetName},
                      Value::object({{"trackId", Value{track.toString()}}, {"endSeconds", Value{9.0}}}))
              .has_value());
}

// The door's tools beside CommandFuzz (which plays the registry's commands): any payload a client may send,
// malformed or not, is refused or expanded on the copy, never a crash nor a change of the project.
TEST_CASE("the door's tools refuse what they cannot read and never touch the project when trying")
{
    Kit kit;
    const auto kick = kit.channel("Kick", MixRole::kick);
    const auto before = kit.state();
    std::mt19937 draw{20261216};
    const std::vector<Value> values{Value{},
                                    Value{true},
                                    Value{std::int64_t{-1}},
                                    Value{1e300},
                                    Value{std::string{}},
                                    Value{std::string{"x|x|"}},
                                    Value{std::string{"$new:rien"}},
                                    Value{kick.toString()},
                                    Value{kit.pattern.toString()},
                                    Value::array({Value{0.0}, Value{std::int64_t{200}}}),
                                    Value::array({Value::array({Value{-4.0}, Value{std::int64_t{100}}})}),
                                    Value::object({})};
    const std::vector<std::string> keys{"clipId",     "patternId", "trackId",   "steps",  "hits",
                                        "grid",       "swing",     "bars",      "style",  "variant",
                                        "amount",     "feel",      "semitones", "cents",  "startSeconds",
                                        "endSeconds", "reverse",   "target",    "sample", "role"};
    // Each tool from a request it accepts, then one to three fields changed or taken away: the fuzz reaches
    // past the first field it checks.
    const auto kickTrack = kit.harness.state.findClip(kick)->trackId.toString();
    const std::map<std::string, std::map<std::string, Value>> accepted{
        {std::string{door::drumsWriteName},
         {{"clipId", Value{kick.toString()}}, {"steps", Value{std::string{"x...x...x...x..."}}}}},
        {std::string{door::drumsStyleName},
         {{"patternId", Value{kit.pattern.toString()}}, {"style", Value{std::string{"trap"}}}}},
        {std::string{door::notesHumanizeName}, {{"clipId", Value{kick.toString()}}}},
        {std::string{door::sampleSetName}, {{"trackId", Value{kickTrack}}, {"reverse", Value{true}}}},
        {std::string{door::sampleTuneName},
         {{"trackId", Value{kickTrack}}, {"target", Value{std::string{"tonique"}}}}},
        {std::string{door::samplerAddName},
         {{"trackId", Value{TrackId::generate().toString()}}, {"sample", Value{std::string{"C:\\a.wav"}}}}},
        {std::string{door::samplerReplaceName},
         {{"trackId", Value{kickTrack}}, {"sample", Value{std::string{"C:\\a.wav"}}}}}};
    for (int round = 0; round < 2000; ++round)
    {
        auto picked = accepted.begin();
        std::advance(picked, static_cast<std::ptrdiff_t>(draw() % accepted.size()));
        auto fields = picked->second;
        const auto changes = 1 + draw() % 3;
        for (std::size_t change = 0; change < changes; ++change)
        {
            if (draw() % 3 == 0 && !fields.empty())
            {
                auto gone = fields.begin();
                std::advance(gone, static_cast<std::ptrdiff_t>(draw() % fields.size()));
                fields.erase(gone);
            }
            else
                fields[keys[draw() % keys.size()]] = values[draw() % values.size()];
        }
        Value::Object payload(fields.begin(), fields.end());
        const std::vector<CommandQueue::Step> steps{{picked->first, Value::object(std::move(payload))}};
        const auto expansion = request::expand(
            kit.harness.state, kit.harness.registry, steps, generation::StyleModel::fallback());
        for (const auto& step : expansion.steps)
            CHECK(kit.harness.registry.create(step.type, step.payload).ok());
    }
    CHECK(kit.state() == before);
}

TEST_CASE("the tools that import a sound are refused where there is no library")
{
    Kit kit;
    CHECK(kit.refused(std::string{door::samplerAddName},
                      Value::object({{"trackId", Value{TrackId::generate().toString()}},
                                     {"sample", Value{std::string{"C:\\sons\\kick.wav"}}}}))
              .has_value());
}
