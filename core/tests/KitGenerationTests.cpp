// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/kit/Generate.h"

#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain::kit;

// The sounds Proof generates: what the model is asked, and the rules that keep a sound or
// never show it, on measures written by hand.

namespace
{

Features
sound(double centroidHz = 2000.0, double lengthSeconds = 0.3, double tailSeconds = 0.2, double crestDb = 12.0)
{
    Features features;
    features.seconds = 1.0;
    features.lengthSeconds = lengthSeconds;
    features.attackMs = 2.0;
    features.tailSeconds = tailSeconds;
    features.peakDb = -1.0;
    features.rmsDb = -13.0;
    features.crestDb = crestDb;
    features.width = 0.1;
    features.centroidHz = centroidHz;
    features.highShare = 0.1;
    return features;
}

Features bass(int pitchClass, double hz)
{
    auto features = sound(300.0, 3.8, 3.0, 9.0);
    features.seconds = 4.0;
    features.pitched = true;
    features.pitchClass = pitchClass;
    features.pitchHz = hz;
    return features;
}

std::vector<std::string> pathsOf(const Replacement& replacement)
{
    std::vector<std::string> paths;
    for (const auto& proposal : replacement.proposals)
        paths.push_back(proposal.path);
    return paths;
}

} // namespace

TEST_CASE("Replace open keeps the steps past the bounds the person's samples keep")
{
    const std::vector<Sample> library{
        {"a-clair.wav", Role::snare, sound(2400.0)}, // ×1.2
        {"b-loin.wav", Role::snare, sound(5000.0)},  // ×2.5: past the bound of ×2
        {"c-trop-pres.wav", Role::snare, sound(2100.0)},
    };
    CHECK(pathsOf(replacements(sound(), Role::snare, library, {Word::brighter})) ==
          std::vector<std::string>{"a-clair.wav"});
    CHECK(pathsOf(replacements(sound(), Role::snare, library, {Word::brighter}, Bounds::open)) ==
          std::vector<std::string>{"a-clair.wav", "b-loin.wav"});

    const std::vector<Sample> lengths{
        {"court.wav", Role::percussion, sound(2000.0, 0.3)},
        {"trop-court.wav", Role::percussion, sound(2000.0, 0.15)}, // under half
        {"presque.wav", Role::percussion, sound(2000.0, 0.35)},
    };
    const auto shorter =
        replacements(sound(2000.0, 0.4), Role::percussion, lengths, {Word::shorter}, Bounds::open);
    CHECK(pathsOf(shorter) == std::vector<std::string>{"court.wav", "trop-court.wav"});

    const std::vector<Sample> tails{{"trop-sec.wav", Role::clap, sound(2000.0, 0.3, 0.2)}};
    CHECK(replacements(sound(2000.0, 0.3, 0.5), Role::clap, tails, {Word::drier}).proposals.empty());
    CHECK(pathsOf(replacements(sound(2000.0, 0.3, 0.5), Role::clap, tails, {Word::drier}, Bounds::open)) ==
          std::vector<std::string>{"trop-sec.wav"});

    const std::vector<Sample> crests{{"ecrase.wav", Role::snare, sound(2000.0, 0.3, 0.2, 2.0)}};
    CHECK(replacements(sound(), Role::snare, crests, {Word::softer}).proposals.empty());
    CHECK(pathsOf(replacements(sound(), Role::snare, crests, {Word::softer}, Bounds::open)) ==
          std::vector<std::string>{"ecrase.wav"});

    // Eight semitones down: past the seven of a sample, kept for a generated 808.
    const std::vector<Sample> low{{"grave.wav", Role::bass808, bass(9, 55.0)}};
    CHECK(replacements(bass(5, 87.31), Role::bass808, low, {Word::lower}).proposals.empty());
    CHECK(pathsOf(replacements(bass(5, 87.31), Role::bass808, low, {Word::lower}, Bounds::open)) ==
          std::vector<std::string>{"grave.wav"});
}

TEST_CASE("Replace open with no word keeps the role and says what it is heard by")
{
    const std::vector<Sample> one{{"un.wav", Role::kick, sound(800.0, 0.2)}};
    const auto open = replacements(sound(800.0, 0.3), Role::kick, one, {}, Bounds::open);
    REQUIRE(open.proposals.size() == 1);
    CHECK(open.proposals[0].said == "100 ms plus court");
    CHECK(replacements(sound(800.0, 0.3), Role::kick, one, {}).said == "Aucun mot que je sache mesurer.");

    const std::vector<Sample> same{{"pareil.wav", Role::kick, sound(810.0, 0.301)}};
    CHECK(replacements(sound(800.0, 0.3), Role::kick, same, {}, Bounds::open).proposals[0].said ==
          "presque le même");
    const std::vector<Sample> snare{{"caisse.wav", Role::snare, sound(800.0, 0.2)}};
    CHECK(replacements(sound(800.0, 0.3), Role::kick, snare, {}, Bounds::open).proposals.empty());
}

TEST_CASE("Generation asks the model only the words it follows")
{
    using namespace generated;
    CHECK(phrase(Role::kick, {}, 0) == "kick drum one shot");
    CHECK(phrase(Role::kick, {Word::darker, Word::softer, Word::shorter}, 0) ==
          "kick drum one shot, dark, short");
    CHECK(phrase(Role::clap, {Word::shorter, Word::drier}, 0) == "hand clap one shot, short");
    CHECK(phrase(Role::openHat, {Word::brighter, Word::longer}, 0) == "open hi-hat one shot, bright, long");
    CHECK(phrase(Role::bass808, {}, 5) == "808 bass one shot, tuned to F");
    CHECK(phrase(Role::bass808, {Word::shorter, Word::darker, Word::lower}, 3) ==
          "808 bass one shot, dark, tuned to D#");

    CHECK(notFollowed(Word::shorter, Role::bass808) ==
          std::optional<std::string>{"sur une 808, la longueur se règle à la page du sample"});
    CHECK(notFollowed(Word::longer, Role::bass808).has_value());
    CHECK(notFollowed(Word::drier, Role::bass808).has_value());
    CHECK_FALSE(notFollowed(Word::lower, Role::bass808).has_value());
    CHECK_FALSE(notFollowed(Word::shorter, Role::kick).has_value());
    for (const auto word : {Word::softer, Word::alike})
        CHECK(notFollowed(word, Role::snare) ==
              std::optional<std::string>{"le modèle n'a appris aucun mot pour ça"});
    CHECK(notFollowed(Word::lower, Role::kick).has_value());
    CHECK(followed(Role::bass808, {Word::shorter, Word::higher, Word::darker, Word::darker}) ==
          std::vector{Word::higher, Word::darker});

    CHECK(secondsOf(Role::kick) == 1);
    CHECK(secondsOf(Role::openHat) == 2);
    CHECK(secondsOf(Role::bass808) == 4);
}

TEST_CASE("Generation says the note of an 808: the sound's, the Direction's tonic, or C")
{
    using namespace generated;
    CHECK(noteOf(bass(5, 87.31), 9) == 5);
    CHECK(noteOf(sound(), 9) == 9);
    CHECK(noteOf(sound(), std::nullopt) == 0);
    CHECK(askedNote(5, {}) == 5);
    CHECK(askedNote(0, {Word::lower}) == 10);
    CHECK(askedNote(11, {Word::higher}) == 1);
}

TEST_CASE("Generation never shows a sound out of its role, off its note, or short of a word")
{
    using namespace generated;
    const auto kick = sound(800.0, 0.4);
    CHECK(judged(kick, Role::kick, sound(800.0, 0.2), {Word::shorter}, 0) ==
          std::optional<std::string>{"200 ms plus court"});
    CHECK_FALSE(
        judged(kick, Role::kick, sound(800.0, 0.38), {Word::shorter}, 0).has_value()); // not 15 % shorter
    CHECK_FALSE(judged(kick, Role::kick, sound(3000.0, 0.2), {Word::shorter}, 0)
                    .has_value()); // no kick above 2.5 kHz
    // A word not followed is not judged: softer would refuse every sound.
    CHECK(judged(kick, Role::kick, sound(800.0, 0.2), {Word::softer, Word::shorter}, 0).has_value());

    const auto current = bass(5, 87.31);
    CHECK(judged(current, Role::bass808, bass(5, 87.4), {}, 5) ==
          std::optional<std::string>{"en fa · presque le même"});
    CHECK_FALSE(judged(current, Role::bass808, bass(7, 98.0), {}, 5).has_value()); // asked F, heard G
    auto flat = bass(5, 87.31);
    flat.pitched = false;
    CHECK_FALSE(judged(current, Role::bass808, flat, {}, 5).has_value());
    CHECK(judged(current, Role::bass808, bass(3, 77.78), {Word::lower}, 3)->find("en ré#") == 0);
}

TEST_CASE("Encore varies the phrase with the words the model follows, never against what was asked")
{
    using namespace generated;
    CHECK(varied(Role::kick, {}, 0).empty());
    CHECK(varied(Role::kick, {}, 1) == std::vector{Word::darker});
    CHECK(varied(Role::kick, {}, 4) == std::vector{Word::longer});
    CHECK(varied(Role::kick, {}, 8) == std::vector{Word::longer, Word::brighter});
    CHECK(varied(Role::kick, {}, 9) == std::vector{Word::darker}); // in turn again
    // « short » asked: neither « short » nor « long » added, and the dark or bright pairs go with them.
    CHECK(varied(Role::snare, {Word::shorter}, 1) == std::vector{Word::darker});
    CHECK(varied(Role::snare, {Word::shorter}, 2) == std::vector{Word::brighter});
    CHECK(varied(Role::snare, {Word::shorter}, 3) == std::vector{Word::darker});
    CHECK(varied(Role::snare, {Word::drier, Word::darker}, 1).empty());
    // An 808 follows no length: dark, then bright; its note asked changes nothing.
    CHECK(varied(Role::bass808, {Word::lower}, 1) == std::vector{Word::darker});
    CHECK(varied(Role::bass808, {Word::lower}, 2) == std::vector{Word::brighter});
    CHECK(varied(Role::bass808, {Word::lower}, 3) == std::vector{Word::darker});
}

TEST_CASE("Two sounds are heard apart by one step replacements measures, either way")
{
    CHECK_FALSE(heardApart(sound(2000.0, 0.3), sound(2100.0, 0.31)));
    CHECK(heardApart(sound(2000.0), sound(2400.0)));           // the centre ×1.2
    CHECK(heardApart(sound(2400.0), sound(2000.0)));           // either way
    CHECK(heardApart(sound(2000.0, 0.3), sound(2000.0, 0.2))); // 100 ms shorter
    CHECK(heardApart(sound(2000.0, 0.3, 0.2, 12.0), sound(2000.0, 0.3, 0.2, 9.0)));
    CHECK_FALSE(heardApart(sound(2000.0, 0.3, 0.2, 12.0), sound(2000.0, 0.3, 0.2, 11.0)));
    CHECK(heardApart(bass(5, 87.31), bass(7, 98.0)));       // two notes, the rest alike
    CHECK_FALSE(heardApart(bass(5, 87.31), bass(5, 88.0))); // a few cents
    auto low = sound(800.0);
    low.lowPeakHz = 60.0;
    auto lower = low;
    lower.lowPeakHz = 53.5; // two semitones under, the rest alike
    CHECK(heardApart(low, lower));
    lower.lowPeakHz = 59.0;
    CHECK_FALSE(heardApart(low, lower));
}

TEST_CASE("The library proposes the nearest, then only sounds heard apart from those before them")
{
    const std::vector<Sample> library{
        {"a.wav", Role::snare, sound(2050.0)},
        {"a-double.wav", Role::snare, sound(2060.0, 0.301)}, // nearer to a than any step
        {"b.wav", Role::snare, sound(2600.0)},
        {"b-double.wav", Role::snare, sound(2610.0)},
        {"c.wav", Role::snare, sound(2050.0, 0.5)},
    };
    CHECK(pathsOf(replacements(sound(), Role::snare, library, {Word::alike})) ==
          std::vector<std::string>{"a.wav", "b.wav", "c.wav"});
}
