// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <cstddef>
#include <vector>

namespace daw::domain::mix
{

// The echo of the DAW: a delay line that feeds back, the repeats alone, for a bus strips
// send to. Ours and not Tracktion's delay, which grows its buffer on the audio thread when its time
// is raised. prepare() allocates the longest time once; set(), reset() and process() never do.
class Echo
{
public:
    static constexpr double maxSeconds = 2.0;

    void prepare(double sampleRate);
    // feedbackDb: how much of each repeat comes back, under 0; -30 dB and under: one repeat.
    void set(double timeMs, double feedbackDb) noexcept;
    void reset() noexcept;

    // In place: what comes out is the repeats alone.
    void process(float* left, float* right, std::size_t count) noexcept;

private:
    double rate_{48000.0};
    std::vector<float> left_, right_;
    std::size_t at_{0};
    std::size_t length_{1};
    float feedback_{0.0f};
};

} // namespace daw::domain::mix
