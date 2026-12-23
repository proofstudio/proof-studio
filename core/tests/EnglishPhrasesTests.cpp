// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

// The rules that read French phrases read the same ones in English, on either screen: each
// English phrase of these frozen lists is read exactly as its French twin.
#include "daw/domain/base/Beat.h"
#include "daw/domain/generation/Constraints.h"
#include "daw/domain/generation/Transform.h"
#include "daw/domain/kit/Replace.h"

#include <array>
#include <string>
#include <utility>

#include <doctest/doctest.h>

using namespace daw::domain;

namespace
{
using Twins = std::pair<const char*, const char*>;
}

TEST_CASE("English constraints are read as their French twins")
{
    for (const auto& [french, english] : std::array<Twins, 9>{{
             {"mélodie en la mineur, croches", "melody in A minor, eighth notes"},
             {"basse en fa dièse mineur", "bassline in F sharp minor"},
             {"accords en si bémol majeur", "chords in Bb major"},
             {"accords en si bémol majeur", "chords in B flat major"},
             {"batterie dense", "busy drums"},
             {"mélodie aéré aigu", "sparse high melody"},
             {"mélodie en doubles-croches", "melody in sixteenth notes"},
             {"mélodie varié", "varied melody"},
             {"basse grave répété", "repeated low bass"},
         }})
    {
        CAPTURE(std::string{french});
        CAPTURE(std::string{english});
        const auto read = generation::LocalInterpreter::parse(english);
        CHECK(read.constraints == generation::LocalInterpreter::parse(french).constraints);
        CHECK(read.conflicts.empty());
    }
}

TEST_CASE("An English article is not the note A")
{
    CHECK_FALSE(generation::LocalInterpreter::parse("write a melody").constraints.key.has_value());
    CHECK_FALSE(generation::LocalInterpreter::parse("a dark melody").constraints.key.has_value());
    CHECK_FALSE(generation::LocalInterpreter::parse("melody in a dark mood").constraints.key.has_value());
    CHECK(generation::LocalInterpreter::parse("a melody in a minor").constraints.key.has_value());
    for (const auto* keyed : {"melody in A, eighth notes", "mélodie en A, croches", "mélodie en a, croches"})
    {
        CAPTURE(keyed);
        CHECK(generation::LocalInterpreter::parse(keyed).constraints.key.has_value());
    }
    const auto a = generation::Key{9, generation::Mode::minor};
    CHECK(beat::readSentence("trap in the key of A 140").reading ==
          beat::readSentence("trap en la 140").reading);
    CHECK(beat::readSentence("a major banger in F minor").key != a);
}

TEST_CASE("English reworkings are read as their French twins")
{
    for (const auto& [french, english] : std::array<Twins, 9>{{
             {"plus sombre", "darker"},
             {"plus joyeux", "make it happier"},
             {"plus rythmé", "busier"},
             {"plus calme", "calmer"},
             {"une variante", "a variation"},
             {"garde les notes", "keep the notes"},
             {"garde le rythme", "keep the rhythm"},
             {"change les notes", "change the notes"},
             {"change le rythme", "change the rhythm"},
         }})
    {
        CAPTURE(std::string{french});
        CAPTURE(std::string{english});
        const auto read = generation::readTransform(english);
        const auto twin = generation::readTransform(french);
        REQUIRE(twin.has_value());
        REQUIRE(read.has_value());
        CHECK(read->transform == twin->transform);
    }
    CHECK_FALSE(generation::readTransform("a varied melody in A minor").has_value());
    // Whole words, and « less » asks for the opposite.
    CHECK_FALSE(generation::readTransform("make it slower").has_value());
    CHECK_FALSE(generation::readTransform("an unhappy one").has_value());
    CHECK(generation::readTransform("less dark, please")->transform == generation::Transform::brighter);
    CHECK(generation::readTransform("less energetic")->transform == generation::Transform::calmer);
    CHECK(generation::readTransform("Darker!")->transform == generation::Transform::darker);
    CHECK(generation::readHumanize("humanize").has_value());
}

TEST_CASE("English words for a sound are read as their French twins")
{
    for (const auto& [french, english] : std::array<Twins, 9>{{
             {"plus clair", "brighter"},
             {"plus sombre", "darker"},
             {"plus court", "shorter"},
             {"plus long", "longer"},
             {"plus grave", "deeper"},
             {"plus aigu", "higher"},
             {"moins agressif", "less aggressive"},
             {"moins de reverb", "less reverb"},
             {"comme celui ci", "like this one"},
         }})
    {
        CAPTURE(std::string{french});
        CAPTURE(std::string{english});
        const auto read = kit::read(english);
        CHECK(read.words == kit::read(french).words);
        CHECK(read.refused.empty());
        CHECK(read.unknown.empty());
    }
    // Two wishes in one phrase, and what cannot be measured, refused in English too.
    CHECK(kit::read("darker and shorter").words.size() == 2);
    CHECK_FALSE(kit::read("more vintage").refused.empty());
}

TEST_CASE("An English beat is asked for and read as its French twin")
{
    for (const auto& [french, english] : std::array<Twins, 4>{{
             {"fais-moi un beat trap sombre à 140", "make me a dark trap beat at 140"},
             {"fais-moi un beat drill en fa mineur", "make me a drill beat in F minor"},
             {"fais-moi un beat lofi à 80 bpm", "give me a lofi beat at 80 bpm"},
             {"fais-moi un beat afro", "make me an afro beat"},
         }})
    {
        CAPTURE(std::string{french});
        CAPTURE(std::string{english});
        const auto read = beat::readSentence(english);
        const auto twin = beat::readSentence(french);
        CHECK(read.family == twin.family);
        CHECK(read.bpm == doctest::Approx(twin.bpm));
        CHECK(read.key == twin.key);
        CHECK(read.words == twin.words);
    }
    for (const auto* asked : {"make me a beat",
                              "Make me a beat: dark trap",
                              "give me a song",
                              "make a beat",
                              "make me a dark trap beat at 140",
                              "make me an afro beat"})
    {
        CAPTURE(asked);
        CHECK(beat::asksForBeat(asked));
    }
    for (const auto* other : {"make the kick louder",
                              "make me a coffee",
                              "make me a kick for this song",
                              "make me a drum beat",
                              "make me a track called Lead",
                              "make a song shorter",
                              "make a chorus like that song",
                              "how do I make a beat"})
    {
        CAPTURE(other);
        CHECK_FALSE(beat::asksForBeat(other));
    }
    CHECK(beat::asksForDrums("make me some drums"));
    CHECK(beat::asksForDrums("give me a drum loop, please"));
    CHECK_FALSE(beat::asksForDrums("make me drums and an 808"));
}
