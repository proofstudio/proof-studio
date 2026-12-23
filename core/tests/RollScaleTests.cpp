// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/RollScale.h"

#include <set>
#include <string>

#include <doctest/doctest.h>

namespace scale = daw::ui::rollScale;
using daw::domain::generation::Key;
using daw::domain::generation::Mode;

TEST_CASE("a scale choice is kept as a short text and read back, a text that is no choice is the Direction's")
{
    scale::Choice none;
    none.kind = scale::Choice::Kind::none;
    scale::Choice custom;
    custom.kind = scale::Choice::Kind::custom;
    custom.key = Key{10, Mode::minor};

    for (const auto& choice : {scale::Choice{}, none, custom})
    {
        const auto again = scale::fromText(scale::toText(choice));
        CHECK(again.kind == choice.kind);
        if (choice.kind == scale::Choice::Kind::custom)
            CHECK(again.key == choice.key);
    }

    CHECK(scale::fromText("").kind == scale::Choice::Kind::direction);
    CHECK(scale::fromText("n'importe quoi").kind == scale::Choice::Kind::direction);
    CHECK(scale::fromText("12:major").kind == scale::Choice::Kind::direction); // no such pitch class
    CHECK(scale::fromText("3:dorian").kind == scale::Choice::Kind::direction); // no such mode
}

TEST_CASE("the scale shown is the Direction's by default, none on request, the chosen one otherwise")
{
    const std::optional<Key> direction = Key{9, Mode::minor};
    const std::optional<Key> empty;

    CHECK(scale::effective(scale::Choice{}, direction) == direction);
    CHECK_FALSE(scale::effective(scale::Choice{}, empty).has_value());

    scale::Choice none;
    none.kind = scale::Choice::Kind::none;
    CHECK_FALSE(scale::effective(none, direction).has_value());

    scale::Choice custom;
    custom.kind = scale::Choice::Kind::custom;
    custom.key = Key{2, Mode::major};
    CHECK(scale::effective(custom, direction) == std::optional<Key>{Key{2, Mode::major}});
    CHECK(scale::effective(custom, empty) == std::optional<Key>{Key{2, Mode::major}});
}

TEST_CASE("the menu offers twenty-four scales, each named once, and the Direction's is named as it reads")
{
    const auto& all = scale::customKeys();
    CHECK(all.size() == 24);
    std::set<std::string> names;
    for (const auto& key : all)
        CHECK(names.insert(scale::keyLabel(key)).second);

    CHECK(scale::noteName(1) == "do#");
    CHECK(scale::keyLabel(Key{9, Mode::minor}) == "la mineur");
    CHECK(scale::keyLabel(Key{0, Mode::major}) == "do majeur");
    CHECK(scale::noteName(-1) == "si"); // a pitch class is read modulo twelve
}

TEST_CASE("the tonic of a scale is every octave of its pitch class")
{
    const Key key{9, Mode::minor};
    CHECK(scale::isTonic(57, key));
    CHECK(scale::isTonic(69, key));
    CHECK_FALSE(scale::isTonic(60, key));
}
