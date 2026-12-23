// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"

#include <algorithm>
#include <string>
#include <string_view>

namespace daw::ui
{

// What a person pastes in Fichier > Génération > Clé de RunPod:
// one line, « the singer's identifier, a
// colon, the sounds' identifier and a colon when there is one, the key ». Spaces and line ends taken out
// wherever they are (a line copied from a message brings them).

// A RunPod endpoint's identifier: lower-case letters and digits, at least one.
[[nodiscard]] inline bool singerPoint(std::string_view point)
{
    return !point.empty() && std::all_of(point.begin(),
                                         point.end(),
                                         [](char character) {
                                             return (character >= 'a' && character <= 'z') ||
                                                    (character >= '0' && character <= '9');
                                         });
}

struct SingerLine
{
    std::string point;       // not a secret: kept in the machine's settings
    std::string soundsPoint; // the sounds' endpoint, empty in a line of the singing alone
    std::string key;         // kept by Windows' vault, nowhere else
    // UTF-8, Proof's « tu »; empty when the line is whole; never a word of what was pasted.
    std::string refusal;
};

[[nodiscard]] inline SingerLine singerLine(std::string_view pasted)
{
    std::string line;
    for (const auto character : pasted)
        if (character != ' ' && character != '\t' && character != '\r' && character != '\n')
            line += character;
    const auto colon = line.find(':');
    SingerLine read;
    if (colon != std::string::npos)
    {
        read.point = line.substr(0, colon);
        read.key = line.substr(colon + 1);
        // « chant:sons:key »: a second identifier, then the key (a key of RunPod starts
        // « rpa_ », never an identifier). The line still reads as it did.
        if (const auto second = read.key.find(':');
            second != std::string::npos && singerPoint(std::string_view{read.key}.substr(0, second)) &&
            second + 1 < read.key.size())
        {
            read.soundsPoint = read.key.substr(0, second);
            read.key = read.key.substr(second + 1);
        }
    }
    if (!singerPoint(read.point) || read.key.empty())
        return {{}, {}, {}, tr("Il manque l'identifiant ou la clé : colle la ligne entière.")};
    return read;
}

} // namespace daw::ui
