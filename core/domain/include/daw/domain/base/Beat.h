// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/base/Base.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace daw::domain::beat
{

// « Fais-moi un beat »: a song made from a plan the
// model read from one sentence. The model chose the plan; everything here is rules, pure: the
// same plan, kit, notes and identifiers give the same groups, byte for byte. Existing commands
// only: no verb, no schema. Unlike the front door, it writes the main melody;
// the voice is sung after, by the singing door, on these notes.

enum class Length : std::uint8_t
{
    shortForm,
    standard
};

inline constexpr double leastBpm = 60.0;
inline constexpr double mostBpm = 180.0;

struct Plan
{
    base::Family family{base::Family::trap};
    double bpm{140.0};
    generation::Key key{};
    std::vector<std::string> words; // « dark », « bright », « short », « long »: for the kit
    Length length{Length::standard};
    std::vector<std::string> lyrics; // the chorus, a line a phrase, sung after
    std::string sentence;            // what the person said, kept in the provenance
    std::string reading; // what the rules read and chose, the card's words; empty when the model read

    // The plan from beat.plan's answer (the service's `checked`); an error when a field is out of
    // its list: the DAW never builds what it does not understand.
    [[nodiscard]] static Result<Plan> fromValue(const Value& value);
    [[nodiscard]] Value toValue() const;
};

// « fais-moi un beat… », « fais moi un morceau… »: a song asked for, in words (BeatReading.cpp).
[[nodiscard]] bool asksForBeat(std::string_view sentence);

// « fais-moi une batterie », « fais-moi un rythme », « fais-moi des drums »: drums alone,
// written by the DAW with or without the copilot; false when the sentence asks for more (« … et une 808 »).
[[nodiscard]] bool asksForDrums(std::string_view sentence);

// The plan a sentence says, read by rules, without a model; what it does not say has a default.
[[nodiscard]] Plan readSentence(std::string_view sentence);

// What plays in a section: written by hand, the same table for every family (step 1).
struct Section
{
    const char* name; // « Intro », « Couplet », « Refrain », « Outro »
    int bars;
    bool drums;
    bool chorusDrums; // the family's second starting drums, busier, for the chorus
    bool bass;
    bool chords;
    bool melody;
};

[[nodiscard]] const std::vector<Section>& formOf(Length length);

inline constexpr double patternBeats = base::patternBeats;

struct Request
{
    Plan plan;
    std::vector<base::Sound> kit; // a role without a sound has no channel; the 808 plays on 4OSC
    std::uint64_t seed{0};
};

// The notes the source of notes is asked for, in the plan's key, four bars.
[[nodiscard]] generation::RangeRequest chordsRequest(const Request& request);
[[nodiscard]] generation::RangeRequest melodyRequest(const Request& request);

// One step, one group of the history, shown and checked off one after the other.
struct Step
{
    std::string label; // « Fais-moi un beat : la batterie »
    std::string said;  // a sentence written from what was laid, with the gesture that redoes it
    std::vector<std::unique_ptr<Command>> commands;
};

struct Song
{
    std::vector<Step> steps;
    Value provenance;
    TrackId bassTrack;   // where the son phare goes, after
    TrackId melodyTrack; // where the voice is sung, after
    PatternId melodyPattern;
    ClipId melodyClip;
    double firstChorusBeats{0.0}; // where the voice starts
    int bars{0};
};

// The groups, in their order: the tempo, the drums, the 808 and the chords, the melody. Each step
// lays its blocks along the form, a lane a part. `chords` and `melody` are what the source answered.
[[nodiscard]] Song compose(const Request& request,
                           const std::vector<generation::GhostNote>& chords,
                           const std::vector<generation::GhostNote>& melody,
                           const std::function<Ulid()>& nextId);

// The chorus's lyrics laid on the melody, a syllable a note in the order of time (lyrics::split
// cuts each line); a note past the last syllable holds it (« - »), a syllable past the last note
// is dropped. Null without lyrics or notes.
[[nodiscard]] std::unique_ptr<Command> lyricsOn(const Plan& plan, ClipId clip, std::vector<Note> notes);

} // namespace daw::domain::beat
