// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/RollScale.h"

#include "daw/domain/Tr.h"
#include "daw/domain/kit/Choice.h"

#include <cstdlib>

namespace daw::ui::rollScale
{

using domain::generation::Key;
using domain::generation::Mode;

std::string toText(const Choice& choice)
{
    switch (choice.kind)
    {
    case Choice::Kind::none:
        return "none";
    case Choice::Kind::custom:
        return std::to_string(choice.key.tonic) + (choice.key.mode == Mode::major ? ":major" : ":minor");
    case Choice::Kind::direction:
        break;
    }
    return {};
}

Choice fromText(const std::string& text)
{
    if (text == "none")
    {
        Choice choice;
        choice.kind = Choice::Kind::none;
        return choice;
    }

    const auto colon = text.find(':');
    if (colon == std::string::npos || colon == 0 || colon > 2)
        return {};
    const auto digits = text.substr(0, colon);
    if (digits.find_first_not_of("0123456789") != std::string::npos)
        return {};
    const auto tonic = std::atoi(digits.c_str());
    const auto mode = text.substr(colon + 1);
    if (tonic < 0 || tonic > 11 || (mode != "major" && mode != "minor"))
        return {};

    Choice choice;
    choice.kind = Choice::Kind::custom;
    choice.key = Key{tonic, mode == "major" ? Mode::major : Mode::minor};
    return choice;
}

std::optional<Key> effective(const Choice& choice, const std::optional<Key>& direction)
{
    switch (choice.kind)
    {
    case Choice::Kind::none:
        return std::nullopt;
    case Choice::Kind::custom:
        return choice.key;
    case Choice::Kind::direction:
        break;
    }
    return direction;
}

const std::vector<Key>& customKeys()
{
    static const std::vector<Key> keys = []
    {
        std::vector<Key> made;
        for (const auto mode : {Mode::major, Mode::minor})
            for (int tonic = 0; tonic < 12; ++tonic)
                made.push_back(Key{tonic, mode});
        return made;
    }();
    return keys;
}

std::string noteName(int pitchClass)
{
    return domain::kit::noteName(pitchClass);
}

std::string keyLabel(const Key& key)
{
    return tr(key.mode == Mode::major ? "{1} majeur" : "{1} mineur", noteName(key.tonic));
}

bool isTonic(int pitch, const Key& key) noexcept
{
    return ((pitch % 12) + 12) % 12 == key.tonic;
}

} // namespace daw::ui::rollScale
