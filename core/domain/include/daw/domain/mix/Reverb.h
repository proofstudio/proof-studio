// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <array>
#include <cstddef>
#include <vector>

namespace daw::domain::mix
{

// The reverb of the DAW, ours: a short plate for a send. Eight delay lines fed back
// through a Householder mix (every line into every other, energy kept), a damping in each loop, two
// all-passes that smear the input, a pre-delay. It gives the wet sound only: it sits on a bus a strip
// sends to, the dry sound stays on the strip.
//
// One kernel, the engine's plugin on the audio thread and the tests: prepare() allocates; set(),
// reset() and process() never do, and take no lock.
class Reverb
{
public:
    static constexpr std::size_t lineCount = 8;
    static constexpr double maxPreDelaySeconds = 0.1;

    void prepare(double sampleRate);
    // decaySeconds: the time the tail takes to fall 60 dB. damping 0 (bright) to 1 (dark).
    void set(double decaySeconds, double damping, double preDelayMs) noexcept;
    void reset() noexcept;

    // In place: what comes out is the reverberated sound alone.
    void process(float* left, float* right, std::size_t count) noexcept;

private:
    struct Line
    {
        std::vector<float> samples;
        std::size_t at{0};
        float feedback{0.0f};
        float damped{0.0f};
    };
    struct AllPass
    {
        std::vector<float> samples;
        std::size_t at{0};
    };

    double rate_{48000.0};
    std::array<Line, lineCount> lines_;
    std::array<AllPass, 2> smear_;
    std::vector<float> preDelay_;
    std::size_t preAt_{0};
    std::size_t preLength_{1};
    float damping_{0.3f};
};

} // namespace daw::domain::mix
