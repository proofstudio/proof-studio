// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/commands/SampleCommands.h"

#include <algorithm>
#include <cstdint>
#include <utility>

namespace daw::domain
{
namespace
{

template <typename IdType>
Result<IdType> idAt(const Value& value, std::string_view key)
{
    auto text = value.stringAt(key);
    if (!text)
        return text.error();

    auto parsed = IdType::parse(text.value());
    if (!parsed)
        return fail(parsed.error().code, std::string{key} + ": " + parsed.error().message);

    return parsed.value();
}

Result<LaneId> optionalLaneAt(const Value& value)
{
    if (value.find("laneId") == nullptr)
        return LaneId{};
    return idAt<LaneId>(value, "laneId");
}

bool flagAt(const Value& record, std::string_view key)
{
    const auto* value = record.find(key);
    if (value == nullptr)
        return false;
    auto flag = value->asBool();
    return flag.ok() && flag.value();
}

// A sample, or null: the one payload of this file where "nothing" is a value.
Result<std::optional<SampleRef>> optionalSampleAt(const Value& value, std::string_view key)
{
    const auto* found = value.find(key);
    if (found == nullptr)
        return fail(ErrorCode::invalidPayload, "missing key: " + std::string{key});

    if (found->isNull())
        return std::optional<SampleRef>{};

    auto sample = SampleRef::fromValue(*found);
    if (!sample)
        return sample.error();

    return std::optional<SampleRef>{std::move(sample).value()};
}

Value optionalSampleValue(const std::optional<SampleRef>& sample)
{
    return sample.has_value() ? sample->toValue() : Value{};
}

} // namespace

// ---------------------------------------------------------------------------
// track.set_sample
// ---------------------------------------------------------------------------

SetTrackSample::SetTrackSample(TrackId trackId, std::optional<SampleRef> sample)
    : trackId_{trackId}
    , sample_{std::move(sample)}
{
}

Result<std::unique_ptr<Command>> SetTrackSample::fromPayload(const Value& payload)
{
    auto trackId = idAt<TrackId>(payload, "trackId");
    if (!trackId)
        return trackId.error();

    auto sample = optionalSampleAt(payload, "sample");
    if (!sample)
        return sample.error();

    return std::unique_ptr<Command>{new SetTrackSample{trackId.value(), std::move(sample).value()}};
}

Value SetTrackSample::payload() const
{
    return Value::object({{"trackId", Value{trackId_.toString()}}, {"sample", optionalSampleValue(sample_)}});
}

Result<Value> SetTrackSample::apply(ProjectState& state) const
{
    const auto* track = state.findTrack(trackId_);
    if (track == nullptr)
        return fail(ErrorCode::notFound, "no such track: " + trackId_.toString());

    auto previous = optionalSampleValue(track->sample);

    if (auto applied = state.setTrackSample(trackId_, sample_); !applied)
        return applied.error();

    return Value::object({{"trackId", Value{trackId_.toString()}}, {"previousSample", std::move(previous)}});
}

Result<void> SetTrackSample::revert(ProjectState& state, const Value& undoRecord) const
{
    auto trackId = idAt<TrackId>(undoRecord, "trackId");
    if (!trackId)
        return trackId.error();

    auto previous = optionalSampleAt(undoRecord, "previousSample");
    if (!previous)
        return previous.error();

    return state.setTrackSample(trackId.value(), std::move(previous).value());
}

// ---------------------------------------------------------------------------
// audio.place
// ---------------------------------------------------------------------------

PlaceAudio::PlaceAudio(
    AudioClipId clipId, TrackId trackId, SampleRef sample, double startBeats, LaneId laneId)
    : clipId_{clipId}
    , trackId_{trackId}
    , sample_{std::move(sample)}
    , startBeats_{startBeats}
    , laneId_{laneId}
{
}

Result<std::unique_ptr<Command>> PlaceAudio::fromPayload(const Value& payload)
{
    auto clipId = idAt<AudioClipId>(payload, "clipId");
    if (!clipId)
        return clipId.error();

    auto trackId = idAt<TrackId>(payload, "trackId");
    if (!trackId)
        return trackId.error();

    const auto* sampleValue = payload.find("sample");
    if (sampleValue == nullptr)
        return fail(ErrorCode::invalidPayload, "missing key: sample");

    auto sample = SampleRef::fromValue(*sampleValue);
    if (!sample)
        return sample.error();

    auto startBeats = payload.doubleAt("startBeats");
    if (!startBeats)
        return startBeats.error();

    auto laneId = optionalLaneAt(payload);
    if (!laneId)
        return laneId.error();

    return std::unique_ptr<Command>{new PlaceAudio{
        clipId.value(), trackId.value(), std::move(sample).value(), startBeats.value(), laneId.value()}};
}

Value PlaceAudio::payload() const
{
    Value::Object members{{"clipId", Value{clipId_.toString()}},
                          {"trackId", Value{trackId_.toString()}},
                          {"sample", sample_.toValue()},
                          {"startBeats", Value{startBeats_}}};
    if (!laneId_.isNil())
        members.emplace_back("laneId", Value{laneId_.toString()});
    return Value::object(std::move(members));
}

Result<Value> PlaceAudio::apply(ProjectState& state) const
{
    AudioClip clip{};
    clip.id = clipId_;
    clip.trackId = trackId_;
    clip.sample = sample_;
    clip.startBeats = startBeats_;
    clip.laneId = laneId_;

    auto laneCreated = false;
    if (laneId_.isNil())
    {
        if (state.findTrack(trackId_) == nullptr)
            return fail(ErrorCode::notFound, "no such track: " + trackId_.toString());
        auto ensured = state.ensureLaneOfTrack(trackId_);
        if (!ensured)
            return ensured.error();
        laneCreated = ensured.value();
        clip.laneId = ProjectState::laneOfTrack(trackId_);
    }

    const auto laneId = clip.laneId;
    if (auto added = state.insertAudioClip(std::move(clip), state.audioClips().size()); !added)
    {
        if (laneCreated)
            static_cast<void>(state.removeLane(laneId));
        return added.error();
    }

    return Value::object({{"clipId", Value{clipId_.toString()}},
                          {"laneId", Value{laneId.toString()}},
                          {"laneCreated", Value{laneCreated}}});
}

Result<void> PlaceAudio::revert(ProjectState& state, const Value& undoRecord) const
{
    auto clipId = idAt<AudioClipId>(undoRecord, "clipId");
    if (!clipId)
        return clipId.error();

    if (auto removed = state.removeAudioClip(clipId.value()); !removed)
        return removed;

    if (flagAt(undoRecord, "laneCreated"))
    {
        auto laneId = idAt<LaneId>(undoRecord, "laneId");
        if (!laneId)
            return laneId.error();
        return state.removeLane(laneId.value());
    }
    return {};
}

// ---------------------------------------------------------------------------
// audio.move
// ---------------------------------------------------------------------------

MoveAudio::MoveAudio(AudioClipId clipId, double startBeats, LaneId laneId)
    : clipId_{clipId}
    , startBeats_{startBeats}
    , laneId_{laneId}
{
}

Result<std::unique_ptr<Command>> MoveAudio::fromPayload(const Value& payload)
{
    auto clipId = idAt<AudioClipId>(payload, "clipId");
    if (!clipId)
        return clipId.error();

    auto startBeats = payload.doubleAt("startBeats");
    if (!startBeats)
        return startBeats.error();

    auto laneId = optionalLaneAt(payload);
    if (!laneId)
        return laneId.error();

    return std::unique_ptr<Command>{new MoveAudio{clipId.value(), startBeats.value(), laneId.value()}};
}

Value MoveAudio::payload() const
{
    Value::Object members{{"clipId", Value{clipId_.toString()}}, {"startBeats", Value{startBeats_}}};
    if (!laneId_.isNil())
        members.emplace_back("laneId", Value{laneId_.toString()});
    return Value::object(std::move(members));
}

Result<Value> MoveAudio::apply(ProjectState& state) const
{
    const auto* clip = state.findAudioClip(clipId_);
    if (clip == nullptr)
        return fail(ErrorCode::notFound, "no such audio clip: " + clipId_.toString());

    const auto previous = clip->startBeats;
    const auto previousLane = clip->laneId;

    if (auto moved = state.moveAudioClip(clipId_, startBeats_, laneId_); !moved)
        return moved.error();

    return Value::object({{"clipId", Value{clipId_.toString()}},
                          {"previousStartBeats", Value{previous}},
                          {"previousLaneId", Value{previousLane.toString()}}});
}

Result<void> MoveAudio::revert(ProjectState& state, const Value& undoRecord) const
{
    auto clipId = idAt<AudioClipId>(undoRecord, "clipId");
    if (!clipId)
        return clipId.error();

    auto previous = undoRecord.doubleAt("previousStartBeats");
    if (!previous)
        return previous.error();

    LaneId previousLane{};
    if (undoRecord.find("previousLaneId") != nullptr)
    {
        auto lane = idAt<LaneId>(undoRecord, "previousLaneId");
        if (!lane)
            return lane.error();
        previousLane = lane.value();
    }

    return state.moveAudioClip(clipId.value(), previous.value(), previousLane);
}

bool MoveAudio::canCoalesceWith(const Command& newer) const noexcept
{
    const auto* other = dynamic_cast<const MoveAudio*>(&newer);
    return other != nullptr && other->clipId_ == clipId_;
}

// ---------------------------------------------------------------------------
// audio.remove
// ---------------------------------------------------------------------------

RemoveAudio::RemoveAudio(AudioClipId clipId)
    : clipId_{clipId}
{
}

Result<std::unique_ptr<Command>> RemoveAudio::fromPayload(const Value& payload)
{
    auto clipId = idAt<AudioClipId>(payload, "clipId");
    if (!clipId)
        return clipId.error();

    return std::unique_ptr<Command>{new RemoveAudio{clipId.value()}};
}

Value RemoveAudio::payload() const
{
    return Value::object({{"clipId", Value{clipId_.toString()}}});
}

Result<Value> RemoveAudio::apply(ProjectState& state) const
{
    const auto* clip = state.findAudioClip(clipId_);
    if (clip == nullptr)
        return fail(ErrorCode::notFound, "no such audio clip: " + clipId_.toString());

    auto index = state.audioClipIndex(clipId_);
    if (!index)
        return index.error();

    auto record = Value::object(
        {{"clip", clip->toValue()}, {"index", Value{static_cast<std::int64_t>(index.value())}}});

    if (auto removed = state.removeAudioClip(clipId_); !removed)
        return removed.error();

    return record;
}

Result<void> RemoveAudio::revert(ProjectState& state, const Value& undoRecord) const
{
    const auto* clipValue = undoRecord.find("clip");
    if (clipValue == nullptr)
        return fail(ErrorCode::invalidPayload, "missing key: clip");

    auto clip = AudioClip::fromValue(*clipValue);
    if (!clip)
        return clip.error();

    auto index = undoRecord.intAt("index");
    if (!index)
        return index.error();

    return state.insertAudioClip(std::move(clip).value(),
                                 static_cast<std::size_t>(std::max<std::int64_t>(0, index.value())));
}

// ---------------------------------------------------------------------------
// sample.edit
// ---------------------------------------------------------------------------

namespace
{

Value optionalEditValue(const std::optional<sample::SampleEdit>& edit)
{
    return edit.has_value() && !edit->isNeutral() ? edit->toValue() : Value{};
}

Result<std::optional<sample::SampleEdit>> optionalEditAt(const Value& value, std::string_view key)
{
    const auto* found = value.find(key);
    if (found == nullptr)
        return fail(ErrorCode::invalidPayload, "missing key: " + std::string{key});
    if (found->isNull())
        return std::optional<sample::SampleEdit>{};
    auto edit = sample::SampleEdit::fromValue(*found);
    if (!edit)
        return edit.error();
    return std::optional<sample::SampleEdit>{edit.value()};
}

const SampleRef* sampleOf(const ProjectState& state, TrackId trackId, AudioClipId clipId)
{
    if (!clipId.isNil())
    {
        const auto* clip = state.findAudioClip(clipId);
        return clip != nullptr ? &clip->sample : nullptr;
    }
    const auto* track = state.findTrack(trackId);
    return track != nullptr && track->sample.has_value() ? &*track->sample : nullptr;
}

Result<void>
setEdit(ProjectState& state, TrackId trackId, AudioClipId clipId, std::optional<sample::SampleEdit> edit)
{
    return clipId.isNil() ? state.setTrackSampleEdit(trackId, std::move(edit))
                          : state.setAudioClipEdit(clipId, std::move(edit));
}

} // namespace

EditSample::EditSample(TrackId trackId, std::optional<sample::SampleEdit> edit)
    : trackId_{trackId}
    , edit_{std::move(edit)}
{
}

EditSample::EditSample(AudioClipId clipId, std::optional<sample::SampleEdit> edit)
    : clipId_{clipId}
    , edit_{std::move(edit)}
{
}

Result<std::unique_ptr<Command>> EditSample::fromPayload(const Value& payload)
{
    auto edit = optionalEditAt(payload, "edit");
    if (!edit)
        return edit.error();

    if (payload.find("clipId") != nullptr)
    {
        auto clipId = idAt<AudioClipId>(payload, "clipId");
        if (!clipId)
            return clipId.error();
        return std::unique_ptr<Command>{new EditSample{clipId.value(), std::move(edit).value()}};
    }
    auto trackId = idAt<TrackId>(payload, "trackId");
    if (!trackId)
        return trackId.error();
    return std::unique_ptr<Command>{new EditSample{trackId.value(), std::move(edit).value()}};
}

Value EditSample::payload() const
{
    if (!clipId_.isNil())
        return Value::object({{"clipId", Value{clipId_.toString()}}, {"edit", optionalEditValue(edit_)}});
    return Value::object({{"trackId", Value{trackId_.toString()}}, {"edit", optionalEditValue(edit_)}});
}

Result<Value> EditSample::apply(ProjectState& state) const
{
    const auto* sample = sampleOf(state, trackId_, clipId_);
    if (sample == nullptr)
        return fail(ErrorCode::notFound,
                    clipId_.isNil() ? "no sampler channel: " + trackId_.toString()
                                    : "no such audio clip: " + clipId_.toString());

    auto previous = optionalEditValue(sample->edit);
    if (auto applied = setEdit(state, trackId_, clipId_, edit_); !applied)
        return applied.error();

    return Value::object({{"previousEdit", std::move(previous)}});
}

Result<void> EditSample::revert(ProjectState& state, const Value& undoRecord) const
{
    auto previous = optionalEditAt(undoRecord, "previousEdit");
    if (!previous)
        return previous.error();
    return setEdit(state, trackId_, clipId_, std::move(previous).value());
}

} // namespace daw::domain
