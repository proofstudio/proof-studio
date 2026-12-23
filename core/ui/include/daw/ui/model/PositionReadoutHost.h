// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

namespace daw::ui
{

// How the transport shows the position, in bars or in time:
// a setting of this machine, kept between two
// launches, never in the project. How it is kept stops at the application.
class PositionReadoutHost
{
public:
    PositionReadoutHost() = default;
    virtual ~PositionReadoutHost() = default;
    PositionReadoutHost(const PositionReadoutHost&) = delete;
    PositionReadoutHost& operator=(const PositionReadoutHost&) = delete;
    PositionReadoutHost(PositionReadoutHost&&) = delete;
    PositionReadoutHost& operator=(PositionReadoutHost&&) = delete;

    [[nodiscard]] virtual bool inSeconds() const = 0;
    virtual void setInSeconds(bool seconds) = 0;
};

} // namespace daw::ui
