// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/command/Command.h"
#include "daw/domain/project/ProjectState.h"

#include <memory>
#include <optional>
#include <string>

namespace daw::domain
{

// The verbs of the pattern model.
//
// A pattern is content; a placement is where that content is played. Keeping
// them apart is what makes "modify a pattern laid eight times" one command:
// the eight placements hold no note, so there is nothing to modify eight
// times. Everything the playlist does — laying a pattern again, dragging it,
// taking it off — is a placement and never a note.
//
// There is no placement.resize that would stretch a pattern: the length
// belongs to the pattern, and stretching one laying out of eight must not
// stretch the seven others. A laying cut short (placement.trim)
// keeps a part of its pattern, a length of its own on the placement,
// never more than the pattern holds.

// pattern.create — an empty pattern, of a given length.
//
// Empty and not "one row per track": a pattern that filled itself from the
// track list would mean something different depending on when it ran, and a
// replayed payload must not.
class CreatePattern final : public Command
{
public:
    static constexpr std::string_view commandType = "pattern.create";

    // ownLane: whether the pattern comes with a line of its own, at the end
    // of the pattern lines — what every pattern had in earlier versions, and what a
    // payload without the field still means. A pattern made to be laid on an
    // existing line (the multi-track zone) says false.
    CreatePattern(PatternId patternId, std::string name, double lengthBeats, bool ownLane = true);

    [[nodiscard]] static Result<std::unique_ptr<Command>> fromPayload(const Value& payload);

    [[nodiscard]] std::string_view type() const noexcept override { return commandType; }
    [[nodiscard]] Value payload() const override;
    [[nodiscard]] Result<Value> apply(ProjectState& state) const override;
    [[nodiscard]] Result<void> revert(ProjectState& state, const Value& undoRecord) const override;

    [[nodiscard]] PatternId patternId() const noexcept { return patternId_; }

private:
    PatternId patternId_;
    std::string name_;
    double lengthBeats_;
    bool ownLane_;
};

// pattern.place — lays a pattern on the timeline at a beat.
//
// The placement carries no track: the pattern already says it. Laying the same
// pattern eight times is eight of these and copies no note, which is the whole
// reason the model was split. A copy of a cut block, or the second half of a
// cut, also says which part of the pattern it plays; a payload that says
// nothing plays the whole pattern, as every payload did before.
class PlacePattern final : public Command
{
public:
    static constexpr std::string_view commandType = "pattern.place";

    // A nil line — or a payload written in earlier versions, which names none — lays it
    // on the line of its pattern, creating that line if it is missing.
    // repeats: whether the block plays its pattern again past its end
    // (schema 10). A command made since says false unless asked; a payload
    // written before, which names nothing, means true, as it then did.
    PlacePattern(PlacementId placementId,
                 PatternId patternId,
                 double startBeats,
                 LaneId laneId = {},
                 double offsetBeats = 0.0,
                 std::optional<double> lengthBeats = {},
                 bool repeats = false);

    [[nodiscard]] static Result<std::unique_ptr<Command>> fromPayload(const Value& payload);

    [[nodiscard]] std::string_view type() const noexcept override { return commandType; }
    [[nodiscard]] Value payload() const override;
    [[nodiscard]] Result<Value> apply(ProjectState& state) const override;
    [[nodiscard]] Result<void> revert(ProjectState& state, const Value& undoRecord) const override;

    [[nodiscard]] PlacementId placementId() const noexcept { return placementId_; }

private:
    PlacementId placementId_;
    PatternId patternId_;
    double startBeats_;
    LaneId laneId_;
    double offsetBeats_;
    std::optional<double> lengthBeats_;
    bool repeats_;
};

// pattern.add_track — opens a track's row in a pattern.
//
// The row starts empty. Lighting the first cell of a track that has no row yet
// is therefore two commands in one group, and one Ctrl+Z: the row, then the
// note. Splitting them is what keeps note.add meaning exactly one thing.
class AddPatternTrack final : public Command
{
public:
    static constexpr std::string_view commandType = "pattern.add_track";

    AddPatternTrack(PatternId patternId, ClipId clipId, TrackId trackId);

    [[nodiscard]] static Result<std::unique_ptr<Command>> fromPayload(const Value& payload);

    [[nodiscard]] std::string_view type() const noexcept override { return commandType; }
    [[nodiscard]] Value payload() const override;
    [[nodiscard]] Result<Value> apply(ProjectState& state) const override;
    [[nodiscard]] Result<void> revert(ProjectState& state, const Value& undoRecord) const override;

    [[nodiscard]] ClipId clipId() const noexcept { return clipId_; }

private:
    PatternId patternId_;
    ClipId clipId_;
    TrackId trackId_;
};

// pattern.set_length — how long the pattern is, in beats.
//
// The grid of the channel rack follows this value; it does not set it. That is
// the choice made: the pattern stays the truth, and the
// number of steps on screen is a reading of it.
//
// Notes past the new length are kept, never cut. Shortening a pattern by
// accident and undoing it has to give them back.
//
// Coalesces per pattern: dragging the length through several bars is one
// history entry.
class SetPatternLength final : public Command
{
public:
    static constexpr std::string_view commandType = "pattern.set_length";

    // fixed (schema 10): true, the length is the person's and no longer
    // follows the notes; false, it follows them again; absent, unchanged.
    SetPatternLength(PatternId patternId, double lengthBeats, std::optional<bool> fixed = {});

    [[nodiscard]] static Result<std::unique_ptr<Command>> fromPayload(const Value& payload);

    [[nodiscard]] std::string_view type() const noexcept override { return commandType; }
    [[nodiscard]] Value payload() const override;
    [[nodiscard]] Result<Value> apply(ProjectState& state) const override;
    [[nodiscard]] Result<void> revert(ProjectState& state, const Value& undoRecord) const override;

    [[nodiscard]] bool canCoalesceWith(const Command& newer) const noexcept override;

    [[nodiscard]] PatternId patternId() const noexcept { return patternId_; }

private:
    PatternId patternId_;
    double lengthBeats_;
    std::optional<bool> fixed_;
};

// pattern.rename — what the pattern is called. An empty name is allowed and
// means "shown by its rank", exactly as at creation.
class RenamePattern final : public Command
{
public:
    static constexpr std::string_view commandType = "pattern.rename";

    RenamePattern(PatternId patternId, std::string name);

    [[nodiscard]] static Result<std::unique_ptr<Command>> fromPayload(const Value& payload);

    [[nodiscard]] std::string_view type() const noexcept override { return commandType; }
    [[nodiscard]] Value payload() const override;
    [[nodiscard]] Result<Value> apply(ProjectState& state) const override;
    [[nodiscard]] Result<void> revert(ProjectState& state, const Value& undoRecord) const override;

private:
    PatternId patternId_;
    std::string name_;
};

// pattern.remove — the pattern, its rows, and every placement of it.
//
// A placement of a pattern that is gone would name nothing, so they leave
// together. The undo record carries all of it, with the ranks, so an undo puts
// back the same arrangement and not merely an equivalent one.
//
// The pattern's own line goes too when it is left empty and unnamed: the
// playlist lost that line with the pattern, and a line the user named or
// filed something else on is the user's.
class RemovePattern final : public Command
{
public:
    static constexpr std::string_view commandType = "pattern.remove";

    explicit RemovePattern(PatternId patternId);

    [[nodiscard]] static Result<std::unique_ptr<Command>> fromPayload(const Value& payload);

    [[nodiscard]] std::string_view type() const noexcept override { return commandType; }
    [[nodiscard]] Value payload() const override;
    [[nodiscard]] Result<Value> apply(ProjectState& state) const override;
    [[nodiscard]] Result<void> revert(ProjectState& state, const Value& undoRecord) const override;

private:
    PatternId patternId_;
};

// placement.move — lays an existing placement at another beat, and,
// on another line.
//
// Coalesces per placement: dragging a block across the playlist, sideways or
// up and down, is one history entry, and the undo puts it back where the drag
// started. A nil line keeps the line it had, which is what a payload written
// in earlier versions means.
class MovePlacement final : public Command
{
public:
    static constexpr std::string_view commandType = "placement.move";

    MovePlacement(PlacementId placementId, double startBeats, LaneId laneId = {});

    [[nodiscard]] static Result<std::unique_ptr<Command>> fromPayload(const Value& payload);

    [[nodiscard]] std::string_view type() const noexcept override { return commandType; }
    [[nodiscard]] Value payload() const override;
    [[nodiscard]] Result<Value> apply(ProjectState& state) const override;
    [[nodiscard]] Result<void> revert(ProjectState& state, const Value& undoRecord) const override;

    [[nodiscard]] bool canCoalesceWith(const Command& newer) const noexcept override;

private:
    PlacementId placementId_;
    double startBeats_;
    LaneId laneId_;
};

// placement.trim — keeps a part of a block's pattern: where
// the block sits, where it starts in its pattern, and how much of it it plays.
// Dragging the right edge changes the length; dragging the left edge moves the
// start and the offset together, so the notes stay where they sound. A cut is
// a group: this on the left half, a pattern.place of the right half.
//
// No length (absent from the payload) plays to the pattern's end. Coalesces
// per placement, like placement.move: one drag of an edge, one history entry.
class TrimPlacement final : public Command
{
public:
    static constexpr std::string_view commandType = "placement.trim";

    TrimPlacement(PlacementId placementId,
                  double startBeats,
                  double offsetBeats,
                  std::optional<double> lengthBeats);

    [[nodiscard]] static Result<std::unique_ptr<Command>> fromPayload(const Value& payload);

    [[nodiscard]] std::string_view type() const noexcept override { return commandType; }
    [[nodiscard]] Value payload() const override;
    [[nodiscard]] Result<Value> apply(ProjectState& state) const override;
    [[nodiscard]] Result<void> revert(ProjectState& state, const Value& undoRecord) const override;

    [[nodiscard]] bool canCoalesceWith(const Command& newer) const noexcept override;

private:
    PlacementId placementId_;
    double startBeats_;
    double offsetBeats_;
    std::optional<double> lengthBeats_;
};

// placement.set_repeat — whether a block longer than its pattern plays it
// again (schema 10): the explicit gesture, « Répéter le
// pattern ». A block stretched never repeats on its own.
class SetPlacementRepeat final : public Command
{
public:
    static constexpr std::string_view commandType = "placement.set_repeat";

    SetPlacementRepeat(PlacementId placementId, bool repeats);

    [[nodiscard]] static Result<std::unique_ptr<Command>> fromPayload(const Value& payload);

    [[nodiscard]] std::string_view type() const noexcept override { return commandType; }
    [[nodiscard]] Value payload() const override;
    [[nodiscard]] Result<Value> apply(ProjectState& state) const override;
    [[nodiscard]] Result<void> revert(ProjectState& state, const Value& undoRecord) const override;

private:
    PlacementId placementId_;
    bool repeats_;
};

// placement.remove — takes one laying off the timeline. The pattern stays: it
// is material, and the seven other layings still play it.
class RemovePlacement final : public Command
{
public:
    static constexpr std::string_view commandType = "placement.remove";

    explicit RemovePlacement(PlacementId placementId);

    [[nodiscard]] static Result<std::unique_ptr<Command>> fromPayload(const Value& payload);

    [[nodiscard]] std::string_view type() const noexcept override { return commandType; }
    [[nodiscard]] Value payload() const override;
    [[nodiscard]] Result<Value> apply(ProjectState& state) const override;
    [[nodiscard]] Result<void> revert(ProjectState& state, const Value& undoRecord) const override;

private:
    PlacementId placementId_;
};

} // namespace daw::domain
