// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/kit/Features.h"
#include "daw/domain/kit/Loop.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace daw::ui
{

// The browser's search: "kick house" finds the kicks of a house pack first,
// then the kicks that are close — "Kick Club 01", "Kick Techno" — then what
// matches only half the query.
//
// A first approximation, local and deterministic: no model is called, nothing
// leaves the machine, the same query over the same folders always answers the
// same list. It reads names only, the file's and the folders' above it,
// because that is where a sample pack says what a sample is — "Drums/Kicks/
// Club 01.wav" is a kick even though its file name does not say so.
//
// A query word meets a name word in one of five ways, from best to worst:
//   the same word                        "kick"  / "kick"
//   one is the start of the other        "kick"  / "kicks", "hous" / "house"
//   one typo apart                       "kcik"  / "kick"
//   the same family, in a table          "house" / "club", "kick" / "bd"
//   nothing
// The family table is written by hand, below the header, and is the part that
// knows music: "house" and "club" share no letter, so no string distance can
// relate them. What a model would add later — "dark", "punchy", a sound
// rather than a name — is not here.

// Lowercase words of a name: split on anything that is not a letter or a
// digit, and between letters and digits ("Kick808" is "kick" and "808").
// Letters outside ASCII are kept as they are.
[[nodiscard]] std::vector<std::string> searchWords(std::string_view text);

// How well one query word matches one name word, from 0 (not at all) to 1.
[[nodiscard]] double wordMatch(std::string_view query, std::string_view word);

// What the index measured of a sample. `bright`, `length` and `ample`
// are where it stands among the samples of its own role, by thirds: a dark hat is
// dark among hats, and is still brighter than any kick.
struct SoundFacts
{
    std::optional<domain::kit::Role> role;
    domain::kit::Features features;
    double seconds{0.0}; // the whole file
    domain::kit::LoopReading loop;
    std::array<std::uint8_t, 48> shape{};
    int bright{0}; // -1 sombre, +1 clair
    int length{0}; // -1 court, +1 long
    int ample{0};  // -1 sec, +1 ample
};

// One sample the search can find.
struct SearchEntry
{
    std::string path;                     // what is auditioned and dragged
    std::vector<std::string> nameWords;   // the file name, without extension
    std::vector<std::string> folderWords; // the folders between the root and the file
    std::optional<SoundFacts> facts{};    // nothing until the index has measured it
};

struct SearchHit
{
    std::size_t entry{0}; // index into the entries searched
    double score{0.0};    // 1 when every query word is found as is in the name
};

// The entries that match at least one query word, best first, at most
// `limit` of them. Ties go to the shorter name, then to the path, so the
// order never depends on the order the disk listed the files in.
[[nodiscard]] std::vector<SearchHit>
searchSamples(const std::vector<SearchEntry>& entries, std::string_view query, std::size_t limit);

// Sets `bright`, `length` and `ample` of every measured entry, from the others of
// its role. Fewer than three of a role: none of them is said to stand out.
void rankFacts(std::vector<SearchEntry>& entries);

// The words of the browser's search read for what the index can answer:
// « kick sombre court », « boucle 140 », « 808 en la ». What is left goes to the names.
struct SoundQuery
{
    std::vector<domain::kit::Role> roles; // any of them: « charley » is both hats
    int bright{0};
    int length{0};
    int ample{0};
    std::optional<int> pitchClass;
    std::optional<double> bpm;
    bool loop{false};
    std::vector<std::string> names;    // read against the names, as searchSamples does
    std::vector<std::string> readings; // the words read as a filter, as typed, in order
    std::vector<std::string>
        nameFallback; // the words of `roles`, `bpm` and `loop`, for a sample not measured

    [[nodiscard]] bool empty() const noexcept { return names.empty() && readings.empty(); }
};
[[nodiscard]] SoundQuery readQuery(std::string_view text);

// How close to the asked tempo a loop answers « 140 ».
inline constexpr double bpmTolerance = 1.0;

// The entries that answer, best first. A sample not yet measured answers only by
// its name, and never to a word the name cannot say (sombre, court, en la). No
// query: every entry `within` keeps, by name. A tie goes as in searchSamples.
[[nodiscard]] std::vector<std::size_t> searchSounds(const std::vector<SearchEntry>& entries,
                                                    const SoundQuery& query,
                                                    const std::function<bool(const SearchEntry&)>& within);

// The columns of the browser's table, and the order they sort in: what was not
// measured, or has no such value, always last.
enum class SoundColumn
{
    relevance, // the order given
    name,
    role,
    pitch,
    seconds,
    brightness,
    tempo,
};
void sortSounds(const std::vector<SearchEntry>& entries,
                std::vector<std::size_t>& indices,
                SoundColumn column,
                bool ascending);

} // namespace daw::ui
