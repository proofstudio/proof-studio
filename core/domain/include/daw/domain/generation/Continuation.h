// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/Result.h"
#include "daw/domain/Value.h"
#include "daw/domain/generation/Constraints.h"
#include "daw/domain/generation/Form.h"
#include "daw/domain/generation/Generator.h"
#include "daw/domain/generation/StyleModel.h"
#include "daw/domain/project/ProjectState.h"

#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace daw::domain::generation
{

// The suite: what
// comes after the notes a person just wrote in a row, proposed in grey.
// The generator writes a range it is given, and its form repeats
// a unit it drew itself. The suite answers the unit the person wrote: it lays
// their notes again at the next place of the form, as an A, an A' or a B, in the
// key, over the chords of the other rows.

// Where the suite of a row goes, in the beats of its pattern.
struct SuiteRange
{
    double unitFromBeats{0.0}; // the bar of the first note written: the unit imitated starts there
    double fromBeats{0.0};     // the bar line after the end of the last note
    double toBeats{0.0};       // the suite's end, cut by the room the row has
    int unitBars{1};           // the unit, and the suite: one to four bars
    int unitsWritten{1};       // how many units are written before the suite

    friend bool operator==(const SuiteRange& lhs, const SuiteRange& rhs) = default;
};

// How many bars a suite lasts after that many written: 1, 2, 1, 4, then the
// same on the rest by four. Always one to four, always towards an even phrase.
[[nodiscard]] int suiteBars(int written) noexcept;

// The suite of these notes. roomBeats: how far a note may start in the
// pattern (the block that ends first, the pattern's length when it is fixed).
// Nothing for no note, or for less than a sixteenth of room.
[[nodiscard]] std::optional<SuiteRange>
suiteRange(const std::vector<Note>& row, double beatsPerBar, double roomBeats);

// The letter of the form the suite takes: the default form of the role over
// one unit more than written for the first variant, then B and A' in turn.
[[nodiscard]] Letter suiteLetter(Role role, int unitsWritten, int variant) noexcept;

// What a generator is asked for a suite. Copied out of the project, like a
// Context: the context reads from the unit imitated to the end of the suite.
struct SuiteRequest
{
    Context context;
    SuiteRange range;
    ResolvedConstraints constraints;
    int variant{0};

    // The tempo where the pattern is first played: a model that counts in
    // seconds needs it. The rules do not read it.
    double bpm{120.0};

    // What a process of notes receives (daw-services notes): the row, the other
    // rows, the range and the resolved constraints, never the project.
    [[nodiscard]] Value toValue() const;

    // Read back, as the bench of notes replays a request without a project.
    // The direction is not in the value: a request read from a project
    // with references draws from another seed than in Proof.
    [[nodiscard]] static Result<SuiteRequest> fromValue(const Value& value);
};

// A range to fill from nothing written (the base of the front door):
// what generate() receives. The context is built by the caller, never read
// from the project here.
struct RangeRequest
{
    Context context;
    ResolvedConstraints constraints;
    int variant{0};

    [[nodiscard]] Value toValue() const;
};

// Built from the project. The key is the Direction's when every note of the
// row is in it, else the one the generation reads (resolve). `unkept`: the
// channels whose card still waits for « Garder », left out as by keyOfRow.
[[nodiscard]] Result<SuiteRequest> suiteRequest(const ProjectState& state,
                                                PatternId pattern,
                                                TrackId track,
                                                const SuiteRange& range,
                                                const std::vector<TrackId>& unkept = {});

// The key Proof reads, the same wherever it says one: the panel said
// « Do majeur » on a block and « Mi mineur » on its suite. A row: the key its suite
// is written in. The song: the Direction's, else the one its pitched notes say.
// `unkept`: the channels whose card still waits for « Garder », left out (a transcription not yet
// kept can make a song read in B-flat minor).
[[nodiscard]] std::optional<Key> keyOfRow(const ProjectState& state,
                                          PatternId pattern,
                                          TrackId track,
                                          const std::vector<TrackId>& unkept = {});
[[nodiscard]] std::optional<Key> keyOfSong(const ProjectState& state,
                                           const std::vector<TrackId>& unkept = {});

// The suite by the rules, the form and the style model: deterministic, the
// same request gives the same notes on any machine.
[[nodiscard]] std::vector<GhostNote> continueRow(const SuiteRequest& request, const StyleModel& model);

// The notes of an answer, as a process of notes sends them back:
// [{"pitch", "velocity", "startBeats", "lengthBeats"}], in the pattern's beats.
[[nodiscard]] Value toValue(const std::vector<GhostNote>& notes);
[[nodiscard]] Result<std::vector<GhostNote>> ghostsFromValue(const Value& value);

// The generator the suite asks: where a model of notes comes
// in, in place of the Markov chain, without the trigger or the grey notes
// changing. Asynchronous in shape, as ConstraintInterpreter: the local source
// answers before returning, a process answers later, on the message thread,
// once. A caller that no longer wants the answer ignores it.
class NoteSource
{
public:
    using Done = std::function<void(Result<std::vector<GhostNote>>)>;

    virtual ~NoteSource() = default;
    virtual void suite(const SuiteRequest& request, Done done) = 0;

    // A range from nothing written. Not every source serves it: the
    // default answers with an error, and the caller generates on the machine.
    virtual void range(const RangeRequest& request, Done done);

    // Who answered, for the count of suites kept on the machine: « markov ».
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
};

// Today's source: continueRow on the style model, on this machine, 0 € a use.
class MarkovSource final : public NoteSource
{
public:
    explicit MarkovSource(std::shared_ptr<const StyleModel> model);

    void suite(const SuiteRequest& request, Done done) override;
    void range(const RangeRequest& request, Done done) override;
    [[nodiscard]] std::string_view name() const noexcept override { return "markov"; }

private:
    std::shared_ptr<const StyleModel> model_;
};

} // namespace daw::domain::generation
