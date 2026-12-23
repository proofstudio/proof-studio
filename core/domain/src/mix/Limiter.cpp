// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/mix/Limiter.h"

#include <algorithm>
#include <cmath>

namespace daw::domain::mix
{

void Limiter::prepare(double sampleRate)
{
    rate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
    ahead_ = std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(lookAheadSeconds * rate_)));
    delayLeft_.assign(ahead_, 0.0f);
    delayRight_.assign(ahead_, 0.0f);
    queueGain_.assign(ahead_ + 1, 1.0f);
    queueIndex_.assign(ahead_ + 1, 0);
    held_.assign(ahead_, 1.0f);
    reset();
}

void Limiter::set(double gainDb, double ceilingDb, double releaseMs) noexcept
{
    gain_ = static_cast<float>(std::pow(10.0, gainDb / 20.0));
    ceiling_ = static_cast<float>(std::pow(10.0, ceilingDb / 20.0));
    // 99 % of the way back after releaseMs.
    const auto samples = std::max(1.0, releaseMs / 1000.0 * rate_);
    recover_ = static_cast<float>(1.0 - std::pow(0.01, 1.0 / samples));
}

void Limiter::reset() noexcept
{
    std::fill(delayLeft_.begin(), delayLeft_.end(), 0.0f);
    std::fill(delayRight_.begin(), delayRight_.end(), 0.0f);
    std::fill(held_.begin(), held_.end(), 1.0f);
    delayAt_ = 0;
    queueHead_ = 0;
    queueSize_ = 0;
    clock_ = 0;
    heldAt_ = 0;
    heldSum_ = static_cast<double>(held_.size());
    wanted_ = 1.0f;
    deepest_ = 1.0f;
}

void Limiter::process(float* left, float* right, std::size_t count) noexcept
{
    if (ahead_ == 0)
        return; // never prepared: nothing is touched
    const auto ring = queueGain_.size();
    for (std::size_t index = 0; index < count; ++index)
    {
        const auto inLeft = left[index] * gain_;
        const auto inRight = right[index] * gain_;

        // The gain this sample needs, and never faster back up than the release.
        const auto peak = std::max(std::abs(inLeft), std::abs(inRight));
        const auto needed = peak > ceiling_ ? ceiling_ / peak : 1.0f;
        wanted_ = std::min(needed, wanted_ + (1.0f - wanted_) * recover_);

        // Its lowest over the look-ahead: every sample still in the delay is covered.
        // The oldest leaves first: the ring holds ahead_ + 1 at most, and would wrap onto it.
        if (queueSize_ > 0 && clock_ - queueIndex_[queueHead_] > ahead_)
        {
            queueHead_ = (queueHead_ + 1) % ring;
            --queueSize_;
        }
        while (queueSize_ > 0 && queueGain_[(queueHead_ + queueSize_ - 1) % ring] >= wanted_)
            --queueSize_;
        const auto tail = (queueHead_ + queueSize_) % ring;
        queueGain_[tail] = wanted_;
        queueIndex_[tail] = clock_;
        ++queueSize_;
        const auto lowest = queueGain_[queueHead_];

        // Averaged over the look-ahead: a ramp down that ends when the peak leaves the delay.
        heldSum_ += static_cast<double>(lowest) - static_cast<double>(held_[heldAt_]);
        held_[heldAt_] = lowest;
        heldAt_ = (heldAt_ + 1) % ahead_;
        const auto applied = std::min(1.0f, static_cast<float>(heldSum_ / static_cast<double>(ahead_)));
        deepest_ = std::min(deepest_, applied);

        left[index] = delayLeft_[delayAt_] * applied;
        right[index] = delayRight_[delayAt_] * applied;
        delayLeft_[delayAt_] = inLeft;
        delayRight_[delayAt_] = inRight;
        delayAt_ = (delayAt_ + 1) % ahead_;
        ++clock_;
    }
}

double Limiter::deepestReductionDb() const noexcept
{
    return deepest_ > 0.0f ? -20.0 * std::log10(static_cast<double>(deepest_)) : 120.0;
}

} // namespace daw::domain::mix
