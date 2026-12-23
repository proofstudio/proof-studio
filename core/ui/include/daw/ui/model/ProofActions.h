// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/generation/Constraints.h"
#include "daw/domain/generation/Transform.h"
#include "daw/domain/project/ProjectState.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace daw::ui::proof
{

// The Proof panel:
// what is chosen, said in words, and at most five doors to the AI that
// already exists for it. No AI here: which doors, in which order, and the
// line that says what is chosen. Pure, so a test pins it down.

enum class Action : std::uint8_t
{
    // On the notes of a block (generation/Transform.h), and the chords under them;
    // « Humaniser », the trial of Ctrl+H (domain::humanize).
    variation,
    chordsBelow,
    darker,
    brighter,
    humanize,
    calmer,
    busier,
    sameRhythm,  // Transform::keepRhythm
    otherRhythm, // Transform::keepPitches
                 // On an audio clip.
    separateStems,
    makeReference,
    mixLikeThis,
    // On a strip, and on the song.
    mixStrip,
    mixSong,
    startFromSong,
    arrange,
    kit,
    buses,
    // What comes after the notes of a block, in grey: first on every block.
    suite,
    // A sampler channel's sample to C, measured: first on it.
    tune,
    // Another sample of the person's for a sampler channel, asked for by words: after its tuning.
    replace,
    // An audio clip as notes on a new channel: after the stems.
    transcribe,
    // A row of notes that has lyrics, sung on a track of its own: first on
    // it.
    sing,
    // « Lire mon morceau »: the song read and said, first
    // whenever nothing is chosen and the song has something in it.
    readSong
};

// What was chosen last, wherever it was: a block or notes in the canvas, a
// channel of the rack, an audio clip, a strip of the mixer. A state of the
// screen, never of the project.
struct Focus
{
    enum class Kind : std::uint8_t
    {
        nothing,
        block,     // placement
        notes,     // placement, track (their row), fromBeats..toBeats in the pattern, count
        channel,   // track; pattern, else the first of the channel's with notes
        audioClip, // audio
        strip,     // track: a bus, or the master's identifier
        several    // count
    };

    Kind kind{Kind::nothing};
    domain::PlacementId placement{};
    domain::PatternId pattern{};
    domain::TrackId track{};
    domain::AudioClipId audio{};
    double fromBeats{0.0};
    double toBeats{0.0};
    int count{0};
    // A channel's sample has a clear pitch: measured by whoever shows the
    // doors, since measuring reads the sound. Without one, no « Accorder ».
    bool pitched{false};

    friend bool operator==(const Focus& lhs, const Focus& rhs) = default;
};

// Where an action on notes acts: a pattern, the track whose row it reworks,
// and a range of the pattern. Nothing when the focus is not on notes.
struct Target
{
    domain::PatternId pattern{};
    domain::TrackId track{};
    double fromBeats{0.0};
    double toBeats{0.0};
};
[[nodiscard]] std::optional<Target> targetOf(const domain::ProjectState& state, const Focus& focus);

// The line at the top: « Bloc « 808 » », then « 2 mesures · basse · la mineur ».
struct Headline
{
    std::string title;
    std::string detail;
};
// `unkept`: the channels whose card still waits for « Garder », which say no key.
[[nodiscard]] Headline headline(const domain::ProjectState& state,
                                const Focus& focus,
                                const std::vector<domain::TrackId>& unkept = {});

// Every action for what is chosen, in the default order. Empty when there is
// nothing to act on (an empty block, several blocks).
[[nodiscard]] std::vector<Action> candidates(const domain::ProjectState& state, const Focus& focus);

// How many times each action was kept on this machine, by key().
using Kept = std::map<std::string, int, std::less<>>;
inline constexpr std::size_t shownAtMost = 5;
// Under this many kept in all, the default order: a count of two says nothing.
inline constexpr int keptBeforeOrdering = 5;

// At most five, the most kept first, the default order on a tie.
[[nodiscard]] std::vector<Action>
shown(const domain::ProjectState& state, const Focus& focus, const Kept& kept);

[[nodiscard]] std::string_view label(Action action) noexcept;
// What is counted: the transformation's own name (« darker »), or a word of ours.
[[nodiscard]] std::string_view key(Action action) noexcept;
[[nodiscard]] std::optional<domain::generation::Transform> transformOf(Action action) noexcept;
// The mixes: by the remote model when a key is there, else by the rules.
[[nodiscard]] bool mixes(Action action) noexcept;

// No music yet: the starter channel and its empty pattern are not music (the departures of an empty project).
[[nodiscard]] bool noMusic(const domain::ProjectState& state);

// The cards of the copilot's tab: the doors
// shown, as they run today; on a project with no music, « Fais-moi un beat » and « Ton premier beat » first;
// with a key, one sentence for the copilot when the table has one for what is chosen.
struct Prompt
{
    enum class Kind : std::uint8_t
    {
        door,      // `door`, tried as its door is
        beat,      // « Fais-moi un beat », Proof's rules, on a project with no music
        firstBeat, // « Ton premier beat », Montre-moi's written route
        resume,    // the guide stopped by Échap, taken up where it was
        ask        // `sentence` laid in the field of the person's AI
    };
    Kind kind{Kind::door};
    Action door{Action::variation};
    std::string title;
    std::string sentence;

    friend bool operator==(const Prompt& lhs, const Prompt& rhs) = default;
};
inline constexpr std::size_t promptsAtMost = shownAtMost + 1;
[[nodiscard]] std::vector<Prompt>
prompts(const domain::ProjectState& state, const Focus& focus, const Kept& kept);

// The project's channel that plays chords, other than that one: its role in
// the mix says so, else its name or its sound. None: a channel « Accords » is
// made with the chords.
[[nodiscard]] domain::TrackId chordsChannel(const domain::ProjectState& state, domain::TrackId besides);

} // namespace daw::ui::proof
