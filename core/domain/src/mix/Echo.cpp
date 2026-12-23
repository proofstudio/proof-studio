// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/mix/Echo.h"

#include <algorithm>
#include <cmath>

namespace daw::domain::mix
{

void Echo::prepare(double sampleRate)
{
    rate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
    const auto longest = std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(maxSeconds * rate_)));
    left_.assign(longest, 0.0f);
    right_.assign(longest, 0.0f);
    at_ = 0;
    length_ = std::min(length_, longest);
}

void Echo::set(double timeMs, double feedbackDb) noexcept
{
    const auto wanted = static_cast<std::size_t>(std::llround(std::max(1.0, timeMs) / 1000.0 * rate_));
    length_ = std::clamp<std::size_t>(wanted, 1, left_.empty() ? 1 : left_.size());
    feedback_ =
        feedbackDb > -30.0 ? static_cast<float>(std::pow(10.0, std::min(feedbackDb, -0.5) / 20.0)) : 0.0f;
}

void Echo::reset() noexcept
{
    std::fill(left_.begin(), left_.end(), 0.0f);
    std::fill(right_.begin(), right_.end(), 0.0f);
    at_ = 0;
}

void Echo::process(float* left, float* right, std::size_t count) noexcept
{
    if (left_.empty())
        return; // never prepared: nothing is touched
    for (std::size_t index = 0; index < count; ++index)
    {
        // What went in `length_` samples ago, with its own repeats.
        const auto read = (at_ + left_.size() - length_) % left_.size();
        const auto repeatLeft = left_[read];
        const auto repeatRight = right_[read];
        left_[at_] = left[index] + feedback_ * repeatLeft;
        right_[at_] = right[index] + feedback_ * repeatRight;
        at_ = (at_ + 1) % left_.size();
        left[index] = repeatLeft;
        right[index] = repeatRight;
    }
}

} // namespace daw::domain::mix
