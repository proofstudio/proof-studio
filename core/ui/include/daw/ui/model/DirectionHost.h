// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/direction/Direction.h"

#include <juce_events/juce_events.h>

#include <optional>
#include <string>
#include <vector>

namespace daw::ui
{

// What a panel may ask of the direction by references.
//
// Reading a reference separates it into stems and measures them, in another
// process and on a thread of its own, for a minute or more: not a panel's
// job. What the direction says is in the project (ProjectState::direction),
// which a panel reads like the rest; every change is written by direction.set,
// one Ctrl+Z each.
class DirectionHost : public juce::ChangeBroadcaster
{
public:
    enum class Stage
    {
        idle,
        reading, // a reference is being separated and measured
        failed   // why in status()
    };

    DirectionHost() = default;
    ~DirectionHost() override = default;
    DirectionHost(const DirectionHost&) = delete;
    DirectionHost& operator=(const DirectionHost&) = delete;
    DirectionHost(DirectionHost&&) = delete;
    DirectionHost& operator=(DirectionHost&&) = delete;

    [[nodiscard]] virtual Stage stage() const = 0;
    [[nodiscard]] virtual double progress() const = 0;    // 0..1, below 0 while nothing counts yet
    [[nodiscard]] virtual std::string status() const = 0; // French, one line

    // Reads an audio file and adds it to the project's direction, weight 1.
    // Returns at once; the direction changes when the reading ends. Named
    // after the file, or after `name` when given: a clip's sound is kept
    // under its digest, and the reference takes the clip's name.
    virtual void addReference(const std::string& path, const std::string& name = {}) = 0;
    virtual void cancel() = 0;

    // Each a direction.set of the direction as it now stands, changed.
    virtual void removeReference(const std::string& digest) = 0;
    virtual void setWeight(const std::string& digest, double weight) = 0;
    virtual void setAmount(double amount) = 0;
    virtual void correctTempo(std::optional<double> bpm) = 0;
    virtual void correctKey(std::optional<domain::generation::Key> key) = 0;
    virtual void clear() = 0; // no reference, no correction: the project as without one

    // The reference read last, written when its reading ended, still to keep
    // or refuse (the Proof panel's card), as an arrangement is.
    [[nodiscard]] virtual bool referencePending() const { return false; }
    virtual void keepReference() {}
    [[nodiscard]] virtual std::string refuseReference() { return {}; }

    // « Arranger comme la référence »: the project's
    // patterns laid along the reference's sections, by the rules of
    // domain::direction::arrangeLikeReference, in one group written at once,
    // so that it plays; then kept, or refused (the group undone). Returns why
    // nothing was laid; empty when it was.
    virtual std::string arrange() = 0;
    [[nodiscard]] virtual bool arrangementPending() const = 0;
    [[nodiscard]] virtual std::vector<std::string> arrangementSaid() const = 0; // a sentence per section
    virtual void keepArrangement() = 0;
    // Undone when it is still the last thing done; else it stays, and the
    // returned sentence says why.
    virtual std::string refuseArrangement() = 0;
};

} // namespace daw::ui
