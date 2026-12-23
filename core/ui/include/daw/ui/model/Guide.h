// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace daw::ui::guide
{

// « Montre-moi »: Proof lights the real
// control, says its gesture as F1 writes it, waits for the person to do it, sees
// it done, then goes on. It never does it in the person's place.
//
// What it can show is this table: each target is one line of F1 at one place on
// the screen, and what says it is done. A test keeps every gesture word for word
// equal to F1 (GuideTests), as rule 5 keeps F1 equal to docs/gestes.md.

// What says a step is done, read from what the application already sees.
enum class Done
{
    command, // a command of this type, applied in the person's name
    page,    // this page in front (the subject names it)
    state,   // a state of the screen, by name: "roll", "tool", "recording"...
    undo,    // an undo, asked by the person
};

// What a step names on the screen, when its target needs one.
enum class Subject
{
    none,
    line,    // a line of the canvas, by its name
    channel, // a channel of the rack, by its name
    block,   // a block of the canvas, by its pattern's name
    clip,    // an audio clip, by its sample's name
    insert,  // an insert of the Mixer, by its label (« 6 Lead ») or its name
    tool,    // a tool of the canvas: P, B, C or E
    page,    // a page, by its panel (« mixer »)
};

struct Target
{
    std::string_view id;      // "canvas.line_name"
    std::string_view page;    // the F1 page whose line it is ("canvas")
    std::string_view gesture; // that line's gesture, word for word
    std::string_view what;    // what it is, in words: for the copilot and the search
    std::string_view place;   // the panel that holds it on the screen ("canvas", "transport")
    std::string_view spot;    // what that panel answers guideSpot() with
    Done done{Done::command};
    std::string_view expects; // the command type, or the state, done waits for
    Subject subject{Subject::none};
    // Only a route written by hand names it: the copilot's catalogue and the search keep what
    // the bench of Montre-moi measured.
    bool routeOnly{false};
};

[[nodiscard]] const std::vector<Target>& targets();
[[nodiscard]] const Target* find(std::string_view id);

// The panels a target can sit in, as the workspace names them.
[[nodiscard]] std::string_view pageTitle(std::string_view panel);

struct Step
{
    std::string target;
    std::string subject; // as the screen says it; "$nouveau": the channel the step before added
    std::string phrase;  // the step in one sentence; empty: the target's words
};

// What Proof offers once a plan is done, on a card that stays: the melody after the beat, then
// the mix and the export after the melody.
enum class Offer
{
    none,
    melody,
    after,
};

struct Plan
{
    std::vector<Step> steps;
    std::string next; // the chapters after these, said at the end
    Offer offer{Offer::none};
};

// At most this many steps at once: beyond, chapters.
inline constexpr std::size_t maxSteps = 8;

// Whether a sentence asks to be shown rather than done: « montre-moi »,
// « apprends-moi », « guide-moi », « comment… », « où est… ».
[[nodiscard]] bool asksToBeShown(std::string_view request);

// Whether it asks to take a stopped guide up again: « reprends », « continue ».
[[nodiscard]] bool asksToResume(std::string_view request);

// Without a model: a route written by hand when its words are there (« un beat
// de zéro », « écrire une mélodie »...), each step a target of the table.
[[nodiscard]] std::optional<Plan> route(std::string_view request);

// Without a model: the targets whose words, gesture and F1 effect share the
// most words with the sentence, best first; none share a word: empty.
[[nodiscard]] std::vector<std::string> search(std::string_view request, std::size_t count);

// A sentence in the words a search compares: lower case, without accents, a
// word per run of letters and digits.
[[nodiscard]] std::vector<std::string> words(std::string_view text);

} // namespace daw::ui::guide
