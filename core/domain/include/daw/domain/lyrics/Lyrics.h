// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/project/ProjectState.h"

#include <string>
#include <string_view>
#include <vector>

namespace daw::domain::lyrics
{

// The lyrics under the notes. A note sings one syllable, as a
// score writes it: « pa- » then « pers » are one word on two notes, a « - » alone holds the syllable
// before, nothing is no word. Pure functions of text: the roll writes them with note.set_lyrics, the
// door that sings reads them back.

// A typed line cut in syllables, one per note, in order: spaces part the words, a hyphen inside a word
// parts its syllables (« Count-ing pa-pers » is Count-, ing, pa-, pers), a « - » alone stays one.
[[nodiscard]] std::vector<std::string> split(std::string_view line);

// The line that split() would cut back into these syllables: what the field shows when it opens.
[[nodiscard]] std::string line(const std::vector<std::string>& syllables);

// The word each note sings, whole, for a model that sings by word: « Count- », « ing » are « Counting »
// twice; a held or empty syllable repeats the word before; before any word, nothing (a rest).
[[nodiscard]] std::vector<std::string> words(const std::vector<std::string>& syllables);

// What a row of notes sings, for the door « Chanter »: each note that has a word, in the order of time
// (the lower first when two start together), with the whole word it sings. A note before any word is
// left out: the voice rests there.
struct Sung
{
    double startBeats{0.0};
    double lengthBeats{0.0};
    int pitch{60};
    std::string word;
    // The note goes on with the word of the note before (its next syllable, or a held one): « la la »,
    // two words, is not « la » held.
    bool held{false};

    friend bool operator==(const Sung&, const Sung&) = default;
};
[[nodiscard]] std::vector<Sung> sung(std::vector<Note> notes);

} // namespace daw::domain::lyrics
