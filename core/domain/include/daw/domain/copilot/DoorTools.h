// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/Result.h"
#include "daw/domain/Value.h"
#include "daw/domain/copilot/NotesWriting.h"
#include "daw/domain/copilot/Tools.h"
#include "daw/domain/humanize/Humanize.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/domain/sample/SampleEdit.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace daw::domain::copilot
{

// The tools of the MCP door: what a whole prod needs that the commands alone do not say — a
// sound of the person's folders on a channel, the sample page, a drum line, Ctrl+H. None of them is a
// command: each is turned, before anything reaches the bus, into commands the registry already holds, as
// notes.write is (CopilotRequest::expand). No verb, no schema. Offered only at the door: the copilot that
// holds a key keeps its table until its bench says otherwise.

inline constexpr std::string_view samplerAddName = "sampler.add";
inline constexpr std::string_view samplerReplaceName = "sampler.replace";
inline constexpr std::string_view sampleSetName = "sample.set";
inline constexpr std::string_view sampleTuneName = "sample.tune";
inline constexpr std::string_view drumsWriteName = "drums.write";
inline constexpr std::string_view drumsStyleName = "drums.style";
inline constexpr std::string_view notesHumanizeName = "notes.humanize";

[[nodiscard]] std::vector<Tool> doorTools();
[[nodiscard]] bool isDoorTool(std::string_view type) noexcept;

// The table as the door serves it: every identifier of a command also takes the $new: of something created
// earlier in the same list (the server mints it before the payload reaches Proof), and the door's tools
// follow. The copilot's own table is not touched.
[[nodiscard]] Value doorTable(const Value& tools);

// sample.set: the sample a channel (trackId) or an audio clip (clipId) plays, and its edit once the asked
// fields are changed, the others kept, as the page changes one field at a time.
struct SampleSet
{
    std::optional<TrackId> trackId;
    std::optional<AudioClipId> clipId;
    sample::SampleEdit edit;
};
[[nodiscard]] Result<SampleSet> readSampleSet(const ProjectState& state, const Value& payload);

// drums.write: hits on one row, at the channel's pitch, checked as notes.write checks its notes. Either
// `steps`, the grammar of the starting drums (x accent, o hit, - ghost, r two thirty-seconds, t a triplet,
// . nothing, | between bars) on a grid of sixteenths or of sixteenth triplets, or `hits`, [start,
// velocity] in beats.
[[nodiscard]] Result<WrittenNotes> readDrumsWrite(const ProjectState& state, const Value& payload);

// drums.style: a drum of the hand-written table (base::startingDrums and the styles only the door
// offers), each of its rows written on the row of the pattern whose channel plays that part. A row whose
// part the style does not play, or whose channel plays no drum, is not touched.
struct StyledDrums
{
    std::string name; // « drill 1 »
    std::vector<WrittenNotes> rows;
    std::vector<std::string> parts; // « kick sur « Kick » », in the order of `rows`
};
[[nodiscard]] Result<StyledDrums> readDrumsStyle(const ProjectState& state, const Value& payload);

// The styles drums.style knows, as the model writes them.
[[nodiscard]] std::vector<std::string> drumStyles();

// notes.humanize: Ctrl+H's rules on the notes of a row (clipId), or of every row of a pattern
// (patternId), with the seed the caller drew.
[[nodiscard]] Result<std::vector<std::unique_ptr<Command>>>
readHumanize(const ProjectState& state, const Value& payload, std::uint64_t seed);

} // namespace daw::domain::copilot
