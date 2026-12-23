// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/lyrics/Lyrics.h"

#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;
using Syllables = std::vector<std::string>;

TEST_CASE("a typed line is cut in syllables, one per note, as a score writes them")
{
    CHECK(lyrics::split("Count-ing pa-pers in the light") ==
          Syllables{"Count-", "ing", "pa-", "pers", "in", "the", "light"});
    // A hyphen alone holds the syllable before, and stays one syllable.
    CHECK(lyrics::split("  down   -  - ") == Syllables{"down", "-", "-"});
    // No empty syllable from a doubled or a leading hyphen, and the last hyphen of a word is kept.
    CHECK(lyrics::split("no--bod-y -else wait-") == Syllables{"no-", "bod-", "y", "else", "wait-"});
    CHECK(lyrics::split("").empty());
}

TEST_CASE("the syllables under the notes read back as the line that was typed")
{
    const Syllables written{"Count-", "ing", "pa-", "pers", "down", "-"};
    CHECK(lyrics::line(written) == "Count-ing pa-pers down -");
    CHECK(lyrics::split(lyrics::line(written)) == written);
    // A note that sings nothing leaves no hole in the line.
    CHECK(lyrics::line({"I", "", "keep"}) == "I keep");
    // A note held inside a word keeps its place when the line is read back and cut again.
    const Syllables inside{"Count-", "-", "ing"};
    CHECK(lyrics::line(inside) == "Count- - ing");
    CHECK(lyrics::split(lyrics::line(inside)) == inside);
}

TEST_CASE("each note knows the whole word it sings, held notes and rests too")
{
    CHECK(lyrics::words({"", "no-", "bod-", "y", "-", "else", ""}) ==
          Syllables{"", "nobody", "nobody", "nobody", "nobody", "else", "else"});
    // A note held inside a word belongs to it, and a word left open at the end is sung as it is.
    CHECK(lyrics::words({"fi-", "-", "re", "wait-"}) == Syllables{"fire", "fire", "fire", "wait"});
}

TEST_CASE("a row of notes is the phrase it sings, in the order of time, its rests left out")
{
    const auto note = [](double start, int pitch, std::string lyric)
    {
        Note made{};
        made.id = NoteId::generate();
        made.startBeats = start;
        made.lengthBeats = 0.5;
        made.pitch = pitch;
        made.lyric = std::move(lyric);
        return made;
    };
    // Written out of order, with a note before any word and one held at the end.
    const auto phrase =
        lyrics::sung({note(2.0, 64, "pers"), note(0.0, 60, ""), note(1.0, 62, "pa-"), note(3.0, 65, "-")});
    CHECK(phrase == std::vector<lyrics::Sung>{{1.0, 0.5, 62, "papers", false},
                                              {2.0, 0.5, 64, "papers", true},
                                              {3.0, 0.5, 65, "papers", true}});
    CHECK(lyrics::sung({note(0.0, 60, ""), note(1.0, 62, "")}).empty());
    // The same word twice is two words, not one held.
    const auto twice = lyrics::sung({note(0.0, 60, "la"), note(1.0, 62, "la")});
    REQUIRE(twice.size() == 2);
    CHECK_FALSE(twice[1].held);
}
