// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

namespace daw::ui::glasspace
{

// When the glass is too slow for this machine:
// `run` freezes in a row, each longer than `limit` ms. One slow freeze alone (a disk, a launch)
// never turns it off: a quick one starts the count again.
class Judge
{
public:
    Judge(double limit, int run) noexcept
        : limit_(limit)
        , run_(run)
    {
    }

    // True at the freeze that makes the run; the count starts again after it (the glass turned back on).
    [[nodiscard]] bool tooSlow(double ms) noexcept
    {
        count_ = ms > limit_ ? count_ + 1 : 0;
        if (count_ < run_)
            return false;
        count_ = 0;
        return true;
    }

private:
    double limit_;
    int run_;
    int count_{0};
};

} // namespace daw::ui::glasspace
