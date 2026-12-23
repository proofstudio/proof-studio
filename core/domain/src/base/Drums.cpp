// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/base/Base.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace daw::domain::base
{

// The starting drums: written by hand,
// from what each genre is known for, never transcribed from a record. One
// entry a pattern.
const std::vector<DrumPattern>& startingDrums()
{
    static const std::vector<DrumPattern> table{
        {Family::trap,
         "trap 1",
         120.0,
         170.0,
         0.0,
         "x......x..x.....|x..x......x.x...",
         "........x.......|........x.......",
         "x.x.x.x.x.x.x.x.|x.x.x.x.x.x.rrrr",
         "",
         "",
         "écrit par Claude d'après la convention trap : caisse claire au troisième temps (demi-temps), "
         "charleys en croches, un roulement de triples-croches en fin de phrase"},
        {Family::trap,
         "trap 2",
         120.0,
         170.0,
         0.0,
         "x.........x.....|x.....x.x.......",
         "........x.......|........x.....-.",
         "xoxoxoxoxoxoxoxo|xoxoxoxottttxoxo",
         "",
         "...o...........o|..........o.....",
         "écrit par Claude d'après la convention trap : charleys en doubles-croches et un triolet de "
         "triples-croches, une caisse claire fantôme avant la reprise"},
        {Family::drill,
         "drill 1",
         135.0,
         150.0,
         0.0,
         "x.....x.........|..x.......x.....",
         "........x.......|........x.....x.",
         "x..x..x.x..x..x.|x..x..x.x..x.x..",
         "",
         "..............o.|.....o..........",
         "écrit par Claude d'après la convention drill : caisse claire au troisième temps et une seconde en "
         "fin "
         "de deuxième mesure, charleys groupés 3-3-2, kicks rares et décalés"},
        {Family::drill,
         "drill 2",
         135.0,
         150.0,
         0.0,
         "x.........x...x.|....x.....x.....",
         "........x.......|...-....x.......",
         "x..x..x...x..x..|x..x..x...x.x..x",
         "......o.........|................",
         "",
         "écrit par Claude d'après la convention drill : charleys en groupes de trois qui glissent sur la "
         "mesure, une caisse claire fantôme avant le troisième temps"},
        {Family::boomBap,
         "boom bap 1",
         80.0,
         100.0,
         0.16,
         "x......x..x.....|x.x.......x.....",
         "....x.......x...|....x.......x..-",
         "x.o.x.o.x.o.x.o.|x.o.x.o.x.o.x.ox",
         "",
         "",
         "écrit par Claude d'après la convention boom bap : caisse claire aux temps 2 et 4, charleys en "
         "croches, "
         "un swing de 58 % à la manière d'une MPC"},
        {Family::boomBap,
         "boom bap 2",
         80.0,
         100.0,
         0.16,
         "x.........x..x..|x.....x...x.....",
         "....x.......x...|....x.......x...",
         "x.x.x.x.x.x.x...|x.x.x.x.x.x.x.x.",
         "..............o.|................",
         "......-.........|......-.........",
         "écrit par Claude d'après la convention boom bap : kick qui répond sur le contretemps, un charley "
         "ouvert en fin de mesure, un rimshot fantôme"},
        {Family::afro,
         "afro 1",
         95.0,
         120.0,
         0.0,
         "x.....x...x.....",
         "....x.......x...",
         "x.xxx.xxx.xxx.xx",
         "",
         "..x..x....x..x..",
         "écrit par Claude d'après la convention afrobeats : kick en tresillo (3-3-2), claps aux temps 2 et "
         "4, "
         "shaker serré, percussion en réponse"},
        {Family::afro,
         "afro 2",
         95.0,
         120.0,
         0.0,
         "x......x..x.....|x......x..x...x.",
         "...-x.......x...|...-x.......x...",
         "x.o.x.o.x.o.x.o.|x.o.x.o.x.o.x.o.",
         "",
         "...o..o....o..o.|...o..o....o.o..",
         "écrit par Claude d'après la convention afrobeats : percussion en 3-3-2 qui se déplace à la seconde "
         "mesure, caisse claire précédée d'un fantôme"},
        {Family::pop,
         "pop 1",
         90.0,
         130.0,
         0.0,
         "x...x...x...x...",
         "....x.......x...",
         "xx.xxx.xxx.xxx.x",
         "..o...o...o...o.",
         "",
         "écrit par Claude d'après la convention pop dansante : kick à chaque temps, clap aux temps 2 et 4, "
         "charley ouvert sur les contretemps"},
        {Family::pop,
         "pop 2",
         90.0,
         130.0,
         0.0,
         "x.......x.x.....|x.......x.......",
         "....x.......x...|....x.......x.x.",
         "x.x.x.x.x.x.x.x.|x.x.x.x.x.x.x.x.",
         "",
         "",
         "écrit par Claude d'après la convention pop : kick aux temps 1 et 3, caisse claire aux temps 2 et "
         "4, "
         "charleys en croches, une caisse claire doublée en fin de phrase"},
        {Family::lofi,
         "lo-fi 1",
         60.0,
         90.0,
         0.22,
         "x......x..x.....|x.......x.x.....",
         "....x.......x...|....x.......x.-.",
         "x-o-x-o-x-o-x-o-|x-o-x-o-x-o-x-o-",
         "",
         "",
         "écrit par Claude d'après la convention lo-fi : charleys en doubles-croches avec fantômes, un swing "
         "lâche (61 %), caisse claire aux temps 2 et 4"},
        {Family::lofi,
         "lo-fi 2",
         60.0,
         90.0,
         0.22,
         "x.........x.....|x.....x...x.....",
         "....x.......x...|....x.......x...",
         "x.o.x.o.x.o.x.o.|x.o.x.o.x.o.xoo.",
         "",
         "..........-.....|................",
         "écrit par Claude d'après la convention lo-fi : kick paresseux, rimshot fantôme, charleys en "
         "croches qui "
         "se pressent en fin de phrase"},
    };
    return table;
}

const std::vector<DrumPattern>& doorDrums()
{
    static const std::vector<DrumPattern> table{
        {Family::drillFr,
         "drill FR 1",
         138.0,
         148.0,
         0.0,
         "x.......x.x.....|x.....x.....x...",
         "........x.......|........x.......",
         "x..x..x.x..x.r..|x..x..x.x..t..x.",
         "",
         "......o.........|..........o.....",
         "écrit par Claude d'après la convention de la drill française : caisse claire au troisième temps, "
         "kicks qui suivent la 808, charleys 3-3-2 avec un roulement"},
        {Family::drillFr,
         "drill FR 2",
         138.0,
         148.0,
         0.0,
         "x.....x...x.....|x.......x.....x.",
         "........x.......|........x.....-.",
         "x..x..x.x.r.x..x|x..x..x.t...x.x.",
         "",
         "",
         "écrit par Claude d'après la convention de la drill française : kicks décalés, une caisse claire "
         "fantôme en fin de phrase, charleys coupés de roulements et de triolets"},
        {Family::reggaeton,
         "reggaeton 1",
         88.0,
         100.0,
         0.0,
         "x...x...x...x...|x...x...x...x...",
         "...x..x....x..x.|...x..x....x..x.",
         "x.x.x.x.x.x.x.x.|x.x.x.x.x.x.x.x.",
         "",
         "..o.......o.....|..o.......o..o..",
         "écrit par Claude d'après la convention du dembow : kick sur chaque temps, caisse claire sur le "
         "quatrième et le septième seizième de chaque demi-mesure, charleys en croches"},
        {Family::reggaeton,
         "reggaeton 2",
         88.0,
         100.0,
         0.0,
         "x...x...x...x...|x...x...x...x.x.",
         "...x..x....x..x.|...x..x....x.xx.",
         "x.-.x.-.x.-.x.-.|x.-.x.-.x.-.x.r.",
         "......o.......o.|......o.......o.",
         "",
         "écrit par Claude d'après la convention du dembow : le même squelette, un charley ouvert sur le "
         "contretemps et une relance en fin de deuxième mesure"},
    };
    return table;
}

std::string_view nameOf(Family family) noexcept
{
    switch (family)
    {
    case Family::drillFr:
        return "drill FR";
    case Family::reggaeton:
        return "reggaeton";
    case Family::trap:
        return "trap";
    case Family::drill:
        return "drill";
    case Family::boomBap:
        return "boom bap";
    case Family::afro:
        return "afro";
    case Family::pop:
        return "pop";
    case Family::lofi:
    default:
        return "lo-fi";
    }
}

std::vector<const DrumPattern*> drumsFor(double bpm)
{
    std::vector<const DrumPattern*> out;
    for (const auto& pattern : startingDrums())
        if (bpm >= pattern.fromBpm && bpm <= pattern.toBpm)
            out.push_back(&pattern);
    if (!out.empty())
        return out;

    // Outside every range: the family whose range is nearest, ties to the first.
    auto nearest = std::numeric_limits<double>::max();
    Family chosen{};
    for (const auto& pattern : startingDrums())
    {
        const auto distance = bpm < pattern.fromBpm ? pattern.fromBpm - bpm : bpm - pattern.toBpm;
        if (distance < nearest)
        {
            nearest = distance;
            chosen = pattern.family;
        }
    }
    for (const auto& pattern : startingDrums())
        if (pattern.family == chosen)
            out.push_back(&pattern);
    return out;
}

int barsOf(std::string_view row) noexcept
{
    return row.empty() ? 0 : static_cast<int>(std::count(row.begin(), row.end(), '|')) + 1;
}

std::vector<Hit> hitsOf(std::string_view row, double swing, int bars, double stepBeats)
{
    std::vector<Hit> out;
    const auto own = barsOf(row);
    if (own == 0 || bars <= 0)
        return out;

    std::vector<char> steps;
    for (const auto step : row)
        if (step != '|')
            steps.push_back(step);
    const auto sixteenth = stepBeats;
    const auto period = static_cast<double>(own) * 4.0;
    for (int bar = 0; bar < bars; bar += own)
        for (std::size_t index = 0; index < steps.size(); ++index)
        {
            auto at = static_cast<double>(bar) * 4.0 + static_cast<double>(index) * sixteenth;
            if (at >= static_cast<double>(bars) * 4.0 || at >= static_cast<double>(bar) * 4.0 + period)
                break;
            if (index % 2 == 1)
                at += swing * sixteenth;
            switch (steps[index])
            {
            case 'x':
                out.push_back({at, 110, sixteenth});
                break;
            case 'o':
                out.push_back({at, 90, sixteenth});
                break;
            case '-':
                out.push_back({at, 55, sixteenth});
                break;
            case 'r':
                out.push_back({at, 85, sixteenth / 2.0});
                out.push_back({at + sixteenth / 2.0, 75, sixteenth / 2.0});
                break;
            case 't':
                for (int third = 0; third < 3; ++third)
                    out.push_back({at + sixteenth * third / 3.0, 80 - 5 * third, sixteenth / 3.0});
                break;
            default:
                break;
            }
        }
    return out;
}

} // namespace daw::domain::base
