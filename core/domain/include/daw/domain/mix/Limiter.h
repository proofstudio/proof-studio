// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <cstddef>
#include <vector>

namespace daw::domain::mix
{

// The limiter of the master: a gain in, then a ceiling no sample passes. Stereo linked,
// 5 ms of look-ahead: the gain is already down when a peak arrives, and comes back over `releaseMs`.
//
// One kernel, two callers: the engine's plugin on the audio thread, and the dry run of the mix on a
// rendered file. prepare() allocates; set(), reset() and process() never do, and take no lock.
class Limiter
{
public:
    static constexpr double lookAheadSeconds = 0.005;

    void prepare(double sampleRate);
    void set(double gainDb, double ceilingDb, double releaseMs) noexcept;
    void reset() noexcept;

    // In place. What comes out is what went in latency() samples earlier, limited.
    void process(float* left, float* right, std::size_t count) noexcept;

    [[nodiscard]] std::size_t latency() const noexcept { return ahead_; }
    // The deepest gain reduction since reset(), dB, 0 or more.
    [[nodiscard]] double deepestReductionDb() const noexcept;

private:
    double rate_{48000.0};
    std::size_t ahead_{0};
    float gain_{1.0f};
    float ceiling_{1.0f};
    float recover_{0.0f}; // per sample, the share of the way back to 1

    std::vector<float> delayLeft_, delayRight_; // ahead_ samples
    std::size_t delayAt_{0};

    // The lowest wanted gain over the last ahead_ + 1 samples: a monotonic queue in a ring.
    std::vector<float> queueGain_;
    std::vector<std::size_t> queueIndex_;
    std::size_t queueHead_{0};
    std::size_t queueSize_{0};
    std::size_t clock_{0};

    // Its mean over ahead_ samples: the ramp down before a peak.
    std::vector<float> held_;
    std::size_t heldAt_{0};
    double heldSum_{0.0};

    float wanted_{1.0f};
    float deepest_{1.0f};
};

} // namespace daw::domain::mix
