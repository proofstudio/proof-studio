// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/command/Command.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/ui/model/Guide.h"

#include <memory>
#include <string>
#include <vector>

// The chapter after « Ton premier beat »: a melody
// the person writes, on their beat. All of it is said in FirstMelody.cpp: what is laid, the steps, the cards.
// Proof lays an empty table and never writes a note.
namespace daw::ui::firstMelody
{

struct Table
{
    std::vector<std::unique_ptr<domain::Command>> commands; // one group, one Ctrl+Z
    std::string line;                                       // the name the steps ask for
    bool lit{false};                                        // the Direction says it: the roll lights its rows
};

// A pattern of one bar on a line of its own, the piano's row in it, at bars 1 and 3; the piano when the
// project has none; and A minor in the Direction when neither it nor the notes written say a key. `unkept`:
// as domain::generation::keyOfSong takes it.
[[nodiscard]] Table lay(const domain::ProjectState& state, const std::vector<domain::TrackId>& unkept = {});

// The steps, on the line laid, the commands done with.
[[nodiscard]] guide::Plan steps(const Table& table);

// The card that stays once a chapter is done: what it says, and its buttons, the first one first.
struct Card
{
    std::string title;
    std::string line;
    std::vector<std::string> choices;
};
[[nodiscard]] Card card(guide::Offer offer);

} // namespace daw::ui::firstMelody
