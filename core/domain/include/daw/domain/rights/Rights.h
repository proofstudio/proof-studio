// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <string>

namespace daw::domain::rights
{

// « Ai-je le droit ? » — the one place a feature asks it.
//
// Every answer is yes, for everyone. Each feature asks once, where it starts;
// on a no, which only a check gives, it says refusal() and changes nothing.
enum class Feature
{
    copilot,    // the copilot answering a request
    mixByModel, // the mix decided by the model
    mix,        // the mix by the rules
    generation, // notes generated on the machine
    stems,      // a clip separated into stems
    voice,      // the push-to-talk
    kit,        // a kit chosen from the person's samples
    buses,      // the smart buses
    direction,  // the direction read from references
    singing,    // a melody and its lyrics, sung
};

enum class Route
{
    api,    // through a model's API
    local,  // on this machine
    rented, // on a machine rented by the second (the singer)
};

[[nodiscard]] Route routeOf(Feature feature) noexcept;

// Yes.
[[nodiscard]] bool allows(Feature feature) noexcept;

// What a feature says when it is refused, in French, one line.
[[nodiscard]] std::string refusal(Feature feature);

// For a check only (--verify-droits): every answer becomes no, then yes again.
void refuseAllForCheck(bool refuse) noexcept;

} // namespace daw::domain::rights
