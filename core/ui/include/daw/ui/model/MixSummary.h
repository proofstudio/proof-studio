// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/mix/Decision.h"

#include <cstddef>
#include <string>
#include <vector>

namespace daw::ui::mixsummary
{

// The mix proposal in few words: three lines at most, written
// from the settings themselves, never from the sentences — a model's sentences change shape with its
// instructions, a setting does not —, and the detail behind a click, one entry per group of strips.

// One entry of the detail: the strips of one stem (the drums, the bass, the voice, the rest) that receive
// the same kinds of settings. Its tick refuses them all.
struct Group
{
    std::string title;                   // « La batterie · 6 pistes », or the strip's name alone
    std::vector<domain::TrackId> tracks; // in the proposal's order
    std::vector<std::string> said;       // their sentences through plain(), each once
};

struct Summary
{
    std::string levels; // « La batterie baissée de 2 à 4 dB, la basse montée de 1,4 dB. » ; empty: no line
    std::string colour; // the equalisers, the compressors, the sidechain, the sends
    std::string master; // what the verification did to the master, as the host says it
    std::vector<Group> groups;
    std::size_t settings{0}; // every change, the master's included

    [[nodiscard]] std::size_t sentences() const;
};

// A sentence without the words of the brief: « other », « drums », « bass », « vocals » become le reste, la
// batterie, la basse, la voix; « un amount de 0,5 » becomes « à mi-chemin ».
[[nodiscard]] std::string plain(std::string sentence);

// The strips' names, roles and faders come from the brief the proposal was decided on; a change whose strip
// the brief does not hold is counted with the rest, its level left unsaid.
[[nodiscard]] Summary
of(const domain::mix::Proposal& proposal, const domain::mix::Brief* brief, const std::string& masterSentence);

} // namespace daw::ui::mixsummary
