// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/generation/Constraints.h"

#include <map>
#include <string>
#include <string_view>

namespace daw::ui::suite
{

// The count of the suites in grey: on this machine, never in the
// project. By source and role, « markov.melody »: how many were shown, kept
// with Tab, and erased without being kept. It compares the
// Markov chain with a model of notes.
enum class Outcome
{
    shown,
    kept,
    refused
};

struct Count
{
    int shown{0};
    int kept{0};
    int refused{0};

    friend bool operator==(const Count& lhs, const Count& rhs) = default;
};

using Counts = std::map<std::string, Count>;

[[nodiscard]] std::string keyOf(std::string_view source, domain::generation::Role role);
void add(Counts& counts, const std::string& key, Outcome outcome);

// As the machine's settings keep it: « markov.melody=3/1/2;markov.bass=1/0/1 ».
// A pair that does not read is left out.
[[nodiscard]] std::string write(const Counts& counts);
[[nodiscard]] Counts read(std::string_view text);

} // namespace daw::ui::suite
