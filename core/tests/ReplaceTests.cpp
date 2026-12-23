// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/kit/Replace.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain::kit;

// « Remplacer ce son »: the words read, and the samples proposed from
// a library whose answer is known, measured by hand.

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

Features pitched(double hz, int pitchClass)
{
    auto features = sound(400.0, 0.8, 0.6, 9.0);
    features.pitched = true;
    features.pitchHz = hz;
    features.pitchClass = pitchClass;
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

TEST_CASE("Replace reads the safe words and refuses the others")
{
    const auto first = read("Un kick plus sombre, moins long et un peu sale");
    CHECK(first.words == std::vector{Word::darker, Word::shorter});
    CHECK(first.refused == std::vector<std::string>{"sale"});
    CHECK(first.unknown.empty());

    const auto second = read("« Plus Grave », vintage, zorglub");
    CHECK(second.words == std::vector{Word::lower});
    CHECK(second.refused == std::vector<std::string>{"vintage"});
    CHECK(second.unknown == std::vector<std::string>{"zorglub"});

    // A word before the refused word it holds; the same word once.
    const auto third = read("moins agressif, plus doux");
    CHECK(third.words == std::vector{Word::softer});
    CHECK(third.refused.empty());

    CHECK(read("une caisse claire plus sèche, sans réverb").words == std::vector{Word::drier});
    CHECK(read("Comme celui-ci").words == std::vector{Word::alike});
    CHECK(read("ÉTOUFFÉ").words.empty());
    CHECK(read("plus étouffée").words == std::vector{Word::darker});
}

TEST_CASE("Replace brighter keeps the role and a step heard but near")
{
    const std::vector<Sample> library{
        {"a-trop-pres.wav", Role::snare, sound(2100.0)}, // ×1.05
        {"b-loin.wav", Role::snare, sound(5000.0)},      // ×2.5
        {"c-plus-clair.wav", Role::snare, sound(3000.0)},
        {"d-clair.wav", Role::snare, sound(2400.0)},
        {"e-clap.wav", Role::clap, sound(2400.0)},
        {"f-plus-sombre.wav", Role::snare, sound(1500.0)},
    };
    const auto replacement = replacements(sound(), Role::snare, library, {Word::brighter});
    // Both as near on what was not asked: the smaller step first.
    CHECK(pathsOf(replacement) == std::vector<std::string>{"d-clair.wav", "c-plus-clair.wav"});
    CHECK(replacement.proposals[0].said == "400 Hz plus clair");
    CHECK(replacement.said.empty());
}

TEST_CASE("Replace ranks by what was not asked and says the largest other difference")
{
    const std::vector<Sample> library{
        {"long.wav", Role::kick, sound(3000.0, 0.6)},
        {"pareil.wav", Role::kick, sound(3000.0, 0.3)},
    };
    const auto replacement = replacements(sound(), Role::kick, library, {Word::brighter});
    CHECK(pathsOf(replacement) == std::vector<std::string>{"pareil.wav", "long.wav"});
    CHECK(replacement.proposals[0].said == "1,0 kHz plus clair");
    CHECK(replacement.proposals[1].said == "1,0 kHz plus clair · 300 ms plus long");
}

TEST_CASE("Replace says contradictory words and an empty request")
{
    const std::vector<Sample> library{{"a.wav", Role::snare, sound(3000.0)}};
    const auto contradicted = replacements(sound(), Role::snare, library, {Word::brighter, Word::darker});
    CHECK(contradicted.proposals.empty());
    CHECK(contradicted.said == "« plus clair » et « plus sombre » se contredisent.");

    const auto nothing = replacements(sound(), Role::snare, library, {});
    CHECK(nothing.proposals.empty());
    CHECK(nothing.said == "Aucun mot que je sache mesurer.");

    const auto noRole = replacements(sound(), Role::openHat, library, {Word::brighter});
    CHECK(noRole.said == "Aucun autre « charley ouvert » parmi tes samples mesurés.");

    const auto noStep = replacements(sound(), Role::snare, library, {Word::darker});
    CHECK(noStep.proposals.empty());
    CHECK(noStep.said == "Aucun « caisse claire » de tes samples n'est plus sombre d'un pas qui s'entend "
                         "sans trop s'éloigner.");
}

TEST_CASE("Replace lower on a pitched 808 counts its semitones")
{
    auto unpitched = pitched(55.0, 9);
    unpitched.pitched = false;
    unpitched.pitchHz = 0.0;
    const std::vector<Sample> library{
        {"mi.wav", Role::bass808, pitched(41.2, 4)},   // 5 semitones under
        {"sol.wav", Role::bass808, pitched(49.0, 7)},  // 2 under
        {"si.wav", Role::bass808, pitched(30.87, 11)}, // 10 under
        {"si-bemol.wav", Role::bass808, pitched(58.27, 10)},
        {"presque.wav", Role::bass808, pitched(53.28, 9)}, // half a semitone under: not one
        {"sans.wav", Role::bass808, unpitched},
    };
    const auto replacement = replacements(pitched(55.0, 9), Role::bass808, library, {Word::lower});
    CHECK(pathsOf(replacement) == std::vector<std::string>{"sol.wav", "mi.wav"});
    CHECK(replacement.proposals[0].said == "2 demi-tons plus grave (la → sol)");

    CHECK(pathsOf(replacements(pitched(55.0, 9), Role::bass808, library, {Word::higher})) ==
          std::vector<std::string>{"si-bemol.wav"});
}

TEST_CASE("Replace lower without a pitch takes the low peak of a kick and else the centroid")
{
    auto kick = sound(800.0);
    kick.lowPeakHz = 60.0;
    auto lowerKick = kick;
    lowerKick.lowPeakHz = 50.4;
    lowerKick.centroidHz = 790.0;
    const auto kicks = replacements(kick, Role::kick, {{"bas.wav", Role::kick, lowerKick}}, {Word::lower});
    CHECK(pathsOf(kicks) == std::vector<std::string>{"bas.wav"});
    CHECK(kicks.proposals[0].said == "3 demi-tons plus grave (le grave de 60 Hz à 50 Hz)");

    const std::vector<Sample> snares{
        {"sombre.wav", Role::snare, sound(1500.0)},
        {"clair.wav", Role::snare, sound(3000.0)},
    };
    const auto lowered = replacements(sound(), Role::snare, snares, {Word::lower});
    CHECK(pathsOf(lowered) == std::vector<std::string>{"sombre.wav"});
    CHECK(lowered.proposals[0].said == "sans hauteur : 500 Hz plus sombre");
}

TEST_CASE("Replace drier softer and shorter keep their bounds")
{
    const std::vector<Sample> tails{
        {"presque.wav", Role::clap, sound(2000.0, 0.3, 0.45)},
        {"sec.wav", Role::clap, sound(2000.0, 0.3, 0.35)},
        {"trop-sec.wav", Role::clap, sound(2000.0, 0.3, 0.2)},
    };
    const auto drier = replacements(sound(2000.0, 0.3, 0.5), Role::clap, tails, {Word::drier});
    CHECK(pathsOf(drier) == std::vector<std::string>{"sec.wav"});
    CHECK(drier.proposals[0].said == "plus sec : 150 ms de queue en moins");

    auto brightAndSoft = sound(2000.0, 0.3, 0.2, 9.0);
    brightAndSoft.highShare = 0.3;
    const std::vector<Sample> crests{
        {"presque.wav", Role::snare, sound(2000.0, 0.3, 0.2, 11.0)},
        {"doux.wav", Role::snare, sound(2000.0, 0.3, 0.2, 9.0)},
        {"ecrase.wav", Role::snare, sound(2000.0, 0.3, 0.2, 2.0)},
        {"sature.wav", Role::snare, brightAndSoft},
    };
    const auto softer = replacements(sound(), Role::snare, crests, {Word::softer});
    CHECK(pathsOf(softer) == std::vector<std::string>{"doux.wav"});
    CHECK(softer.proposals[0].said == "plus doux : 3,0 dB de crête en moins");

    const std::vector<Sample> lengths{
        {"presque.wav", Role::percussion, sound(2000.0, 0.35)},
        {"court.wav", Role::percussion, sound(2000.0, 0.3)},
        {"trop-court.wav", Role::percussion, sound(2000.0, 0.15)},
    };
    const auto shorter = replacements(sound(2000.0, 0.4), Role::percussion, lengths, {Word::shorter});
    CHECK(pathsOf(shorter) == std::vector<std::string>{"court.wav"});
    CHECK(shorter.proposals[0].said == "100 ms plus court");
}

TEST_CASE("Replace never proposes the sound itself and alike takes the nearest")
{
    const auto current = sound(2000.0, 0.3, 0.2);
    const std::vector<Sample> library{
        {"loin.wav", Role::closedHat, sound(6000.0, 0.1, 0.05)},
        {"lui-meme.wav", Role::closedHat, current},
        {"proche.wav", Role::closedHat, sound(2100.0, 0.31, 0.2)},
    };
    const auto alike = replacements(current, Role::closedHat, library, {Word::alike});
    CHECK(pathsOf(alike) == std::vector<std::string>{"proche.wav", "loin.wav"});
    CHECK(alike.proposals[0].said == "le plus proche · presque le même");
    CHECK(alike.proposals[1].said.starts_with("le plus proche · "));
}

TEST_CASE("Replace gives five at most and the same five whatever the order of the library")
{
    // Each tail 30 % longer than the one before: every kick heard apart from the others.
    std::vector<Sample> library;
    for (int index = 0; index < 9; ++index)
        library.push_back({"k" + std::to_string(index) + ".wav",
                           Role::kick,
                           sound(3000.0, 0.3, 0.2 * std::pow(1.3, static_cast<double>(index)))});
    const auto replacement = replacements(sound(), Role::kick, library, {Word::brighter});
    CHECK(pathsOf(replacement) == std::vector<std::string>{"k0.wav", "k1.wav", "k2.wav", "k3.wav", "k4.wav"});

    std::reverse(library.begin(), library.end());
    CHECK(pathsOf(replacements(sound(), Role::kick, library, {Word::brighter})) == pathsOf(replacement));
}

TEST_CASE("Replace words have the tokens the copilot answers with")
{
    for (const auto word : {Word::brighter,
                            Word::darker,
                            Word::shorter,
                            Word::longer,
                            Word::lower,
                            Word::higher,
                            Word::softer,
                            Word::drier,
                            Word::alike})
        CHECK(wordFromToken(tokenOf(word)) == word);
    CHECK(std::string{tokenOf(Word::brighter)} == "brighter");
    CHECK(std::string{tokenOf(Word::alike)} == "alike");
    CHECK_FALSE(wordFromToken("dirtier").has_value());
    CHECK_FALSE(wordFromToken("").has_value());
}

TEST_CASE("Replace without a role looks among every sample, by the measures alone")
{
    const std::vector<Sample> library{
        {"caisse.wav", Role::snare, sound(2400.0)},
        {"kick.wav", Role::kick, sound(3000.0)},
        {"lui.wav", Role::clap, sound()},
        {"sombre.wav", Role::snare, sound(1500.0)},
    };
    CHECK(pathsOf(replacements(sound(), std::nullopt, library, {Word::brighter})) ==
          std::vector<std::string>{"caisse.wav", "kick.wav"});
    // Every role, never the sound itself, the nearest first.
    const auto alike = replacements(sound(), std::nullopt, library, {Word::alike});
    CHECK(pathsOf(alike) == std::vector<std::string>{"caisse.wav", "sombre.wav", "kick.wav"});
    CHECK(alike.proposals[0].said == "le plus proche · 400 Hz plus clair");

    // Nothing is said of a role it does not have.
    CHECK(replacements(sound(), std::nullopt, {}, {Word::alike}).said ==
          "Aucun autre son parmi tes samples mesurés.");
    CHECK(replacements(sound(), std::nullopt, {{"clair.wav", Role::kick, sound(3000.0)}}, {Word::darker})
              .said == "Aucun de tes samples n'est plus sombre d'un pas qui s'entend sans trop s'éloigner.");

    // A low peak is read as a kick's only when the sound is a kick.
    auto low = sound();
    low.lowPeakHz = 60.0;
    auto lower = sound(1500.0);
    lower.lowPeakHz = 50.4;
    CHECK(
        replacements(low, std::nullopt, {{"bas.wav", Role::kick, lower}}, {Word::lower}).proposals[0].said ==
        "sans hauteur : 500 Hz plus sombre");
}

TEST_CASE("Replace keeps the same five whatever the order of a large library")
{
    std::vector<Sample> library;
    for (int index = 0; index < 40; ++index)
        library.push_back({"s" + std::to_string(index) + ".wav", Role::snare, sound(2100.0 + index * 25.0)});
    const auto forward = replacements(sound(), std::nullopt, library, {Word::alike});
    std::reverse(library.begin(), library.end());
    CHECK(pathsOf(replacements(sound(), std::nullopt, library, {Word::alike})) == pathsOf(forward));
    // 25 Hz apart, the near-doubles go: the nearest, then the first ×1.15 brighter, and again.
    CHECK(pathsOf(forward) == std::vector<std::string>{"s0.wav", "s13.wav", "s28.wav"});
}
