// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/mix/Reverb.h"

#include <algorithm>
#include <cmath>

namespace daw::domain::mix
{
namespace
{

// At 48 kHz, 30 to 63 ms, no common factor: the echoes of one line never fall on another's.
constexpr std::array<std::size_t, Reverb::lineCount> lineSamples{
    1423, 1637, 1871, 2053, 2311, 2543, 2777, 3023};
constexpr std::array<std::size_t, 2> smearSamples{241, 83};
constexpr float smearGain = 0.6f;
constexpr float outputGain = 0.16f;

} // namespace

void Reverb::prepare(double sampleRate)
{
    rate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
    const auto scaled = [this](std::size_t at48k)
    {
        return std::max<std::size_t>(
            1, static_cast<std::size_t>(std::llround(static_cast<double>(at48k) * rate_ / 48000.0)));
    };
    for (std::size_t index = 0; index < lineCount; ++index)
        lines_[index].samples.assign(scaled(lineSamples[index]), 0.0f);
    for (std::size_t index = 0; index < smear_.size(); ++index)
        smear_[index].samples.assign(scaled(smearSamples[index]), 0.0f);
    preDelay_.assign(
        std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(maxPreDelaySeconds * rate_))), 0.0f);
    reset();
    set(1.2, 0.3, 12.0);
}

void Reverb::set(double decaySeconds, double damping, double preDelayMs) noexcept
{
    const auto decay = std::clamp(decaySeconds, 0.1, 10.0);
    for (auto& line : lines_)
    {
        // A sound that goes round a line of this length loses 60 dB in `decay` seconds.
        const auto seconds = static_cast<double>(line.samples.size()) / rate_;
        line.feedback = static_cast<float>(std::pow(10.0, -3.0 * seconds / decay));
    }
    damping_ = static_cast<float>(std::clamp(damping, 0.0, 1.0) * 0.7);
    const auto wanted = static_cast<std::size_t>(std::llround(std::max(0.0, preDelayMs) / 1000.0 * rate_));
    preLength_ = std::clamp<std::size_t>(wanted, 1, preDelay_.empty() ? 1 : preDelay_.size());
}

void Reverb::reset() noexcept
{
    for (auto& line : lines_)
    {
        std::fill(line.samples.begin(), line.samples.end(), 0.0f);
        line.at = 0;
        line.damped = 0.0f;
    }
    for (auto& pass : smear_)
    {
        std::fill(pass.samples.begin(), pass.samples.end(), 0.0f);
        pass.at = 0;
    }
    std::fill(preDelay_.begin(), preDelay_.end(), 0.0f);
    preAt_ = 0;
}

void Reverb::process(float* left, float* right, std::size_t count) noexcept
{
    if (preDelay_.empty())
        return; // never prepared: nothing is touched
    for (std::size_t index = 0; index < count; ++index)
    {
        // The two sides as one, late by the pre-delay.
        const auto read = (preAt_ + preDelay_.size() - preLength_) % preDelay_.size();
        auto in = preDelay_[read];
        preDelay_[preAt_] = 0.5f * (left[index] + right[index]);
        preAt_ = (preAt_ + 1) % preDelay_.size();

        for (auto& pass : smear_)
        {
            const auto delayed = pass.samples[pass.at];
            const auto fed = in + smearGain * delayed;
            pass.samples[pass.at] = fed;
            pass.at = (pass.at + 1) % pass.samples.size();
            in = delayed - smearGain * fed;
        }

        // What leaves each line, damped; then every line into every other.
        std::array<float, lineCount> out{};
        float sum = 0.0f;
        for (std::size_t line = 0; line < lineCount; ++line)
        {
            auto& each = lines_[line];
            each.damped += (1.0f - damping_) * (each.samples[each.at] - each.damped);
            out[line] = each.damped;
            sum += out[line];
        }
        const auto mixed = sum * (2.0f / static_cast<float>(lineCount));
        float wetLeft = 0.0f;
        float wetRight = 0.0f;
        for (std::size_t line = 0; line < lineCount; ++line)
        {
            auto& each = lines_[line];
            const auto sign = (line % 4 < 2) ? 1.0f : -1.0f;
            each.samples[each.at] = sign * in + each.feedback * (out[line] - mixed);
            each.at = (each.at + 1) % each.samples.size();
            (line % 2 == 0 ? wetLeft : wetRight) += sign * out[line];
        }
        // About the level that went in, for noise: the send sets how much of it is heard.
        left[index] = outputGain * wetLeft;
        right[index] = outputGain * wetRight;
    }
}

} // namespace daw::domain::mix
