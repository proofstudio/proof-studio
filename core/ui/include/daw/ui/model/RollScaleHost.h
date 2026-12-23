// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <string>

namespace daw::ui
{

// The scale the unfolded piano roll lights, as a setting of this machine:
// kept between two launches, never in the project.
// How it is kept stops at the application; the text is RollScale.h's.
// The height of the roll's rows too (Ctrl and the wheel on its keyboard),
// the same for the unfolded roll and the big window.
class RollScaleHost
{
public:
    RollScaleHost() = default;
    virtual ~RollScaleHost() = default;
    RollScaleHost(const RollScaleHost&) = delete;
    RollScaleHost& operator=(const RollScaleHost&) = delete;
    RollScaleHost(RollScaleHost&&) = delete;
    RollScaleHost& operator=(RollScaleHost&&) = delete;

    // What was kept; empty when nothing was.
    [[nodiscard]] virtual std::string choice() const = 0;
    virtual void setChoice(const std::string& text) = 0;

    // A row's height in logical pixels; zero when nothing was kept.
    [[nodiscard]] virtual int rowHeight() const = 0;
    virtual void setRowHeight(int height) = 0;
    // The height of the roll's velocities, pulled by their top edge; 0 when nothing is kept.
    [[nodiscard]] virtual int velocityHeight() const = 0;
    virtual void setVelocityHeight(int height) = 0;
    // The magnets of the roll and of the canvas, by their key (Magnet.h); empty when nothing is
    // kept.
    [[nodiscard]] virtual std::string magnet(bool roll) const = 0;
    virtual void setMagnet(bool roll, const std::string& key) = 0;
};

} // namespace daw::ui
