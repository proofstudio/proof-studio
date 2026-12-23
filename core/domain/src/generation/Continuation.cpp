// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/generation/Continuation.h"

#include "daw/domain/generation/Harmony.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace daw::domain::generation
{
namespace
{

constexpr double epsilon = 1e-6;

// Notes of the person or of the generator, as a process of notes reads them.
template <typename Notes>
[[nodiscard]] Value notesValue(const Notes& notes)
{
    Value::Array out;
    for (const auto& note : notes)
        out.push_back(Value::object({{"pitch", Value{note.pitch}},
                                     {"velocity", Value{note.velocity}},
                                     {"startBeats", Value{note.startBeats}},
                                     {"lengthBeats", Value{note.lengthBeats}}}));
    return Value::array(std::move(out));
}

// The resolved values, as a request sends them.
[[nodiscard]] Constraints plain(const ResolvedConstraints& constraints)
{
    Constraints out;
    out.key = constraints.key.value;
    out.resolution = constraints.resolution.value;
    out.density = constraints.density.value;
    out.reg = constraints.reg.value;
    out.role = constraints.role.value;
    out.form = constraints.form.value;
    return out;
}

} // namespace

std::optional<SuiteRange> suiteRange(const std::vector<Note>& row, double beatsPerBar, double roomBeats)
{
    if (row.empty() || beatsPerBar <= 0.0)
        return std::nullopt;

    auto first = row.front().startBeats;
    auto last = 0.0;
    for (const auto& note : row)
    {
        first = std::min(first, note.startBeats);
        last = std::max(last, note.startBeats + note.lengthBeats);
    }

    SuiteRange range{};
    range.unitFromBeats = std::floor(first / beatsPerBar + epsilon) * beatsPerBar;
    range.fromBeats =
        std::max(range.unitFromBeats + beatsPerBar, std::ceil(last / beatsPerBar - epsilon) * beatsPerBar);
    const auto written = static_cast<int>(std::lround((range.fromBeats - range.unitFromBeats) / beatsPerBar));
    range.unitBars = suiteBars(written);
    range.unitsWritten = written / range.unitBars;
    range.toBeats = std::min(range.fromBeats + range.unitBars * beatsPerBar, roomBeats);
    if (range.toBeats - range.fromBeats < stepBeats - epsilon)
        return std::nullopt;
    return range;
}

Value SuiteRequest::toValue() const
{
    return Value::object({{"beatsPerBar", Value{context.beatsPerBar}},
                          {"patternLength", Value{context.patternLength}},
                          {"bpm", Value{bpm}},
                          {"unitFromBeats", Value{range.unitFromBeats}},
                          {"fromBeats", Value{range.fromBeats}},
                          {"toBeats", Value{range.toBeats}},
                          {"unitBars", Value{range.unitBars}},
                          {"unitsWritten", Value{range.unitsWritten}},
                          {"row", notesValue(context.row)},
                          {"harmony", notesValue(context.harmony)},
                          {"trackName", Value{context.trackName}},
                          {"sampleChannel", Value{context.sampleChannel}},
                          {"channelPitch", Value{context.channelPitch}},
                          {"constraints", plain(constraints).toValue()},
                          {"variant", Value{variant}}});
}

Value RangeRequest::toValue() const
{
    return Value::object({{"beatsPerBar", Value{context.beatsPerBar}},
                          {"patternLength", Value{context.patternLength}},
                          {"fromBeats", Value{context.fromBeats}},
                          {"toBeats", Value{context.toBeats}},
                          {"harmony", notesValue(context.harmony)},
                          {"trackName", Value{context.trackName}},
                          {"sampleChannel", Value{context.sampleChannel}},
                          {"channelPitch", Value{context.channelPitch}},
                          {"constraints", plain(constraints).toValue()},
                          {"variant", Value{variant}}});
}

Result<SuiteRequest> SuiteRequest::fromValue(const Value& value)
{
    const auto number = [&value](std::string_view key) { return value.doubleAt(key); };
    auto beatsPerBar = number("beatsPerBar");
    auto patternLength = number("patternLength");
    auto bpm = number("bpm");
    auto unitFrom = number("unitFromBeats");
    auto from = number("fromBeats");
    auto to = number("toBeats");
    auto unitBars = value.intAt("unitBars");
    auto unitsWritten = value.intAt("unitsWritten");
    auto trackName = value.stringAt("trackName");
    auto sampleChannel = value.boolAt("sampleChannel");
    auto channelPitch = value.intAt("channelPitch");
    auto variant = value.intAt("variant");
    if (!beatsPerBar || !patternLength || !bpm || !unitFrom || !from || !to || !unitBars || !unitsWritten ||
        !trackName || !sampleChannel || !channelPitch || !variant)
        return fail(ErrorCode::invalidPayload, "a suite request misses a field");

    const auto* row = value.find("row");
    const auto* harmony = value.find("harmony");
    const auto* asked = value.find("constraints");
    if (row == nullptr || harmony == nullptr || asked == nullptr)
        return fail(ErrorCode::invalidPayload, "a suite request needs row, harmony and constraints");

    const auto notesOf = [](const Value& notes) -> Result<std::vector<Note>>
    {
        auto ghosts = ghostsFromValue(notes);
        if (!ghosts)
            return ghosts.error();
        std::vector<Note> out;
        for (const auto& ghost : ghosts.value())
        {
            Note note{};
            note.pitch = ghost.pitch;
            note.velocity = ghost.velocity;
            note.startBeats = ghost.startBeats;
            note.lengthBeats = ghost.lengthBeats;
            out.push_back(note);
        }
        return out;
    };
    auto rowNotes = notesOf(*row);
    if (!rowNotes)
        return rowNotes.error();
    auto harmonyNotes = notesOf(*harmony);
    if (!harmonyNotes)
        return harmonyNotes.error();
    auto constraints = Constraints::fromValue(*asked);
    if (!constraints)
        return constraints.error();
    const auto& read = constraints.value();
    if (!read.key || !read.resolution || !read.density || !read.reg || !read.role || !read.form)
        return fail(ErrorCode::invalidPayload,
                    "a suite request's constraints are resolved: every field is given");
    if (beatsPerBar.value() <= 0.0 || bpm.value() <= 0.0 || unitBars.value() < 1 ||
        unitsWritten.value() < 1 || to.value() <= from.value())
        return fail(ErrorCode::invalidPayload, "a suite request is out of range");

    SuiteRequest out{};
    out.context.patternLength = patternLength.value();
    out.context.beatsPerBar = beatsPerBar.value();
    out.context.fromBeats = unitFrom.value();
    out.context.toBeats = to.value();
    out.context.row = std::move(rowNotes).value();
    out.context.harmony = std::move(harmonyNotes).value();
    out.context.trackName = trackName.value();
    out.context.sampleChannel = sampleChannel.value();
    out.context.channelPitch = static_cast<int>(channelPitch.value());
    out.range.unitFromBeats = unitFrom.value();
    out.range.fromBeats = from.value();
    out.range.toBeats = to.value();
    out.range.unitBars = static_cast<int>(unitBars.value());
    out.range.unitsWritten = static_cast<int>(unitsWritten.value());
    out.constraints.key = {*read.key, Source::imposed};
    out.constraints.resolution = {*read.resolution, Source::imposed};
    out.constraints.density = {*read.density, Source::imposed};
    out.constraints.reg = {*read.reg, Source::imposed};
    out.constraints.role = {*read.role, Source::imposed};
    out.constraints.form = {*read.form, Source::imposed};
    out.variant = static_cast<int>(variant.value());
    out.bpm = bpm.value();
    return out;
}

namespace
{

// The Direction's key when every note of the row is in it: what the suite is asked for.
Constraints askedOf(const Context& context)
{
    Constraints asked{};
    const auto& row = context.row;
    if (const auto directed = context.directedKey;
        directed.has_value() && !context.sampleChannel &&
        std::all_of(
            row.begin(), row.end(), [&directed](const Note& note) { return isLegal(note.pitch, *directed); }))
        asked.key = directed;
    return asked;
}

} // namespace

std::optional<Key>
keyOfRow(const ProjectState& state, PatternId pattern, TrackId track, const std::vector<TrackId>& unkept)
{
    const auto* found = state.findPattern(pattern);
    if (found == nullptr)
        return std::nullopt;
    const auto context = Context::of(state, pattern, track, 0.0, found->lengthBeats, unkept);
    if (!context)
        return std::nullopt;
    return resolve(askedOf(context.value()), context.value()).key.value;
}

std::optional<Key> keyOfSong(const ProjectState& state, const std::vector<TrackId>& unkept)
{
    if (const auto& direction = state.direction(); !direction.empty() && direction.amount > 0.0)
    {
        if (const auto key = direction::combine(direction).key; key.has_value())
            return key;
    }
    // Any row of any pattern sees the whole song's pitched notes as its context's `project`.
    for (const auto& pattern : state.patterns())
    {
        for (const auto& clip : pattern.clips)
        {
            const auto context =
                Context::of(state, pattern.id, clip.trackId, 0.0, pattern.lengthBeats, unkept);
            if (!context)
                continue;
            std::vector<TimedPitch> pitches;
            for (const auto& note : context.value().project)
                pitches.push_back({note.pitch, note.startBeats, note.lengthBeats});
            return detectKey(pitches, context.value().beatsPerBar);
        }
    }
    return std::nullopt;
}

Result<SuiteRequest> suiteRequest(const ProjectState& state,
                                  PatternId pattern,
                                  TrackId track,
                                  const SuiteRange& range,
                                  const std::vector<TrackId>& unkept)
{
    const auto* found = state.findPattern(pattern);
    if (found == nullptr)
        return fail(ErrorCode::notFound, "no such pattern");
    auto context = Context::of(state, pattern, track, 0.0, found->lengthBeats, unkept);
    if (!context)
        return context.error();

    SuiteRequest request{};
    request.context = std::move(context).value();
    request.context.fromBeats = range.unitFromBeats;
    request.context.toBeats = range.toBeats;
    request.range = range;

    auto asked = askedOf(request.context);
    if (playsDrums(state, track))
        asked.role = Role::rhythm;
    request.constraints = resolve(asked, request.context);
    if (asked.key.has_value())
        request.constraints.key.source = Source::directed;

    // Where the pattern is first played, the suite's tempo; a pattern laid nowhere plays at the origin's.
    auto firstStart = 0.0;
    if (const auto blocks = state.placementsOf(pattern); !blocks.empty())
        firstStart = (*std::min_element(blocks.begin(),
                                        blocks.end(),
                                        [](const Placement* a, const Placement* b)
                                        { return a->startBeats < b->startBeats; }))
                         ->startBeats;
    request.bpm = state.tempoAt(firstStart);
    return request;
}

Value toValue(const std::vector<GhostNote>& notes)
{
    return notesValue(notes);
}

Result<std::vector<GhostNote>> ghostsFromValue(const Value& value)
{
    const auto* items = value.asArray();
    if (items == nullptr)
        return fail(ErrorCode::invalidPayload, "the notes must be an array");

    std::vector<GhostNote> out;
    for (const auto& item : *items)
    {
        auto pitch = item.intAt("pitch");
        auto velocity = item.intAt("velocity");
        auto start = item.doubleAt("startBeats");
        auto length = item.doubleAt("lengthBeats");
        if (!pitch || !velocity || !start || !length)
            return fail(ErrorCode::invalidPayload,
                        "a note needs pitch, velocity, startBeats and lengthBeats");

        GhostNote note{};
        note.pitch = static_cast<int>(pitch.value());
        note.velocity = static_cast<int>(velocity.value());
        note.startBeats = start.value();
        note.lengthBeats = length.value();
        // A process is a trust boundary: what it answers is checked as a note the person wrote.
        if (note.pitch < Note::lowestPitch || note.pitch > Note::highestPitch ||
            note.velocity < Note::lowestVelocity || note.velocity > Note::highestVelocity ||
            note.startBeats < 0.0 || note.lengthBeats <= 0.0 || !std::isfinite(note.startBeats) ||
            !std::isfinite(note.lengthBeats))
            return fail(ErrorCode::invalidPayload, "a note is out of range");
        out.push_back(note);
    }
    return out;
}

MarkovSource::MarkovSource(std::shared_ptr<const StyleModel> model)
    : model_{std::move(model)}
{
}

void MarkovSource::suite(const SuiteRequest& request, Done done)
{
    done(continueRow(request, *model_));
}

void NoteSource::range(const RangeRequest& /*request*/, Done done)
{
    done(fail(ErrorCode::invalidArgument, "this source fills no range"));
}

void MarkovSource::range(const RangeRequest& request, Done done)
{
    done(generate(request.context, request.constraints, *model_, request.variant));
}

} // namespace daw::domain::generation
