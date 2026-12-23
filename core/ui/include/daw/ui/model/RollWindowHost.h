// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"

#include <functional>
#include <optional>
#include <vector>

namespace daw::ui
{

// The big window of the piano roll: a second view of
// the same canvas, in a window of its own that can sit on a second screen, as
// FL's piano roll « detached ». The roll is in one place at a time: unfolded in a
// band of the Toile page, or in that window. Nothing of it is in the project.

// A note picked in the roll, by the block it was picked in.
struct RollPick
{
    domain::PlacementId placement{};
    domain::ClipId clip{};
    domain::NoteId note{};
};

// What the roll is when it moves from one view to the other: its line and its
// channel, the highest pitch it shows, where the time starts and the zoom, and
// the notes picked. The scale it lights is the machine's (RollScaleHost), the
// same for both.
struct RollHandover
{
    domain::LaneId lane{};
    domain::TrackId track{};
    int top{0};
    double firstBeat{0.0};
    std::optional<double> zoom;
    std::vector<RollPick> picked;
};

class RollWindowHost
{
public:
    RollWindowHost() = default;
    virtual ~RollWindowHost() = default;
    RollWindowHost(const RollWindowHost&) = delete;
    RollWindowHost& operator=(const RollWindowHost&) = delete;
    RollWindowHost(RollWindowHost&&) = delete;
    RollWindowHost& operator=(RollWindowHost&&) = delete;

    // The canvas of the Toile page, as the window reaches it: `give` folds its
    // roll and says what it was (nothing without one), `take` unfolds the one
    // handed back. Docked by that canvas, undocked by it with its own address.
    struct Dock
    {
        const void* owner{nullptr};
        std::function<std::optional<RollHandover>()> give;
        std::function<void(const RollHandover&)> take;
    };
    virtual void dock(Dock dock) = 0;
    virtual void undock(const void* owner) = 0;

    // « Détacher »: the roll, as the canvas had it, into the window.
    virtual void detach(const RollHandover& roll) = 0;
    // « Rattacher », the window closed: its roll back into the canvas.
    virtual void attach() = 0;
    // The window closed and its roll dropped: another roll unfolds in the canvas.
    virtual void close() = 0;
    // F7, as FL's « Toggle Piano roll »: the roll unfolded on the Toile page into
    // the window, the window's back; nothing without one. True when it did something.
    virtual bool toggle() = 0;
    [[nodiscard]] virtual bool detached() const = 0;
    // The window's canvas unfolded a roll, handed or its own (the « Canal » menu,
    // a double-click on another band): the window's bar says its channel.
    virtual void rollShown(domain::TrackId track) = 0;
};

} // namespace daw::ui
