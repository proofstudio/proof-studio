// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/Motion.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace daw::ui
{

double Glide::at(double nowMs) const noexcept
{
    if (durationMs <= 0.0 || nowMs >= startMs + durationMs)
        return to;
    if (nowMs <= startMs)
        return from;

    const auto t = (nowMs - startMs) / durationMs;
    const auto left = 1.0 - t;
    return from + (to - from) * (1.0 - left * left * left);
}

bool Glide::done(double nowMs) const noexcept
{
    return durationMs <= 0.0 || nowMs >= startMs + durationMs;
}

namespace
{

// The gap to the target and its speed, `t` seconds after the start, for x'' = -k x - 2ζω x'.
// `bound` is a gap no later time exceeds: what `done` waits under.
struct SpringState
{
    double gap{0.0};
    double speed{0.0};
    double bound{0.0};
    double speedBound{0.0};
};

SpringState springAt(const Spring& s, double t) noexcept
{
    const auto a = s.from - s.to;
    const auto v0 = s.velocity;
    const auto omega = std::sqrt(std::max(s.stiffness, 1e-9));
    const auto zeta = std::max(s.damping, 0.0);
    if (zeta < 1.0)
    {
        const auto omegaD = omega * std::sqrt(1.0 - zeta * zeta);
        const auto b = (v0 + zeta * omega * a) / omegaD;
        const auto decay = std::exp(-zeta * omega * t);
        const auto c = std::cos(omegaD * t), sn = std::sin(omegaD * t);
        const auto gap = decay * (a * c + b * sn);
        const auto speed =
            decay * ((b * omegaD - zeta * omega * a) * c - (a * omegaD + zeta * omega * b) * sn);
        const auto envelope = decay * std::sqrt(a * a + b * b);
        return {gap, speed, envelope, envelope * (zeta * omega + omegaD)};
    }
    if (zeta == 1.0)
    {
        const auto b = v0 + omega * a;
        const auto decay = std::exp(-omega * t);
        const auto gap = (a + b * t) * decay;
        const auto speed = (b - omega * (a + b * t)) * decay;
        // (|a| + |b| t) e^(-ωt) only falls once past 1/ω: before that, nothing is promised.
        const auto past = t >= 1.0 / omega;
        const auto envelope =
            past ? (std::abs(a) + std::abs(b) * t) * decay : std::numeric_limits<double>::max();
        return {gap,
                speed,
                envelope,
                past ? (std::abs(b) + omega * (std::abs(a) + std::abs(b) * t)) * decay : envelope};
    }
    const auto root = omega * std::sqrt(zeta * zeta - 1.0);
    const auto r1 = -zeta * omega + root, r2 = -zeta * omega - root;
    const auto c2 = (v0 - r1 * a) / (r2 - r1), c1 = a - c2;
    const auto e1 = std::exp(r1 * t), e2 = std::exp(r2 * t);
    const auto envelope = std::abs(c1) * e1 + std::abs(c2) * e2;
    return {c1 * e1 + c2 * e2,
            r1 * c1 * e1 + r2 * c2 * e2,
            envelope,
            std::abs(r1 * c1) * e1 + std::abs(r2 * c2) * e2};
}

double secondsFrom(double startMs, double nowMs) noexcept
{
    return std::max(0.0, (nowMs - startMs) / 1000.0);
}

} // namespace

double Spring::at(double nowMs) const noexcept
{
    if (nowMs <= startMs)
        return from;
    if (done(nowMs))
        return to;
    return to + springAt(*this, secondsFrom(startMs, nowMs)).gap;
}

double Spring::speedAt(double nowMs) const noexcept
{
    if (nowMs < startMs)
        return 0.0;
    if (done(nowMs))
        return 0.0;
    return springAt(*this, secondsFrom(startMs, nowMs)).speed;
}

bool Spring::done(double nowMs, double near, double slow) const noexcept
{
    const auto state = springAt(*this, secondsFrom(startMs, nowMs));
    return state.bound < near && state.speedBound < slow;
}

Spring Spring::towards(double target, double nowMs) const noexcept
{
    auto next = *this;
    next.from = at(nowMs);
    next.velocity = speedAt(nowMs);
    next.to = target;
    next.startMs = nowMs;
    return next;
}

double PlayLight::head(double phase) const noexcept
{
    return phase * (1.0 + trail);
}

double PlayLight::alongAt(double where, double phase, double level) const noexcept
{
    const auto behind = head(phase) - where;
    if (behind < 0.0 || behind > trail || trail <= 0.0)
        return 0.0;
    const auto tail = 1.0 - behind / trail;
    return tail * tail * (floor + (1.0 - floor) * std::clamp(level, 0.0, 1.0));
}

double PlayLight::arrival(double phase, double level) const noexcept
{
    const auto arrives = 1.0 / (1.0 + trail);
    const auto since = phase >= arrives ? phase - arrives : phase + 1.0 - arrives;
    return std::exp(-since * 6.0) * (floor + (1.0 - floor) * std::clamp(level, 0.0, 1.0));
}

float FallingLevel::advance(
    float readDb, double nowMs, float dbPerSecond, double holdMs, float floorDb) noexcept
{
    const auto elapsed = std::max(0.0, nowMs - lastMs);
    lastMs = nowMs;

    if (readDb >= db)
    {
        db = readDb;
        risenAtMs = nowMs;
        return db;
    }

    // Held where it rose, then falling: the part of the elapsed time spent
    // past the hold is what it falls by.
    const auto fallingFor = std::min(elapsed, std::max(0.0, nowMs - (risenAtMs + holdMs)));
    const auto fallen = static_cast<float>(fallingFor / 1000.0) * dbPerSecond;
    db = std::max({readDb, db - fallen, floorDb});
    return db;
}

double DrawnPlayhead::advance(double engineSeconds, double nowMs) noexcept
{
    if (!started)
    {
        started = true;
        moving = false;
        seen = drawn = engineSeconds;
        seenAtMs = lastMs = nowMs;
        return drawn;
    }

    const auto elapsed = std::clamp((nowMs - lastMs) / 1000.0, 0.0, blockSeconds);
    lastMs = nowMs;

    if (engineSeconds != seen)
    {
        const auto wentBack = engineSeconds < seen;
        seen = engineSeconds;
        seenAtMs = nowMs;

        // The first block that moves: from here on, the playhead runs.
        if (!moving)
        {
            moving = true;
            drawn = std::max(drawn, engineSeconds);
            return drawn;
        }

        if (wentBack && drawn - engineSeconds > blockSeconds)
        {
            drawn = engineSeconds;
            return drawn;
        }
    }

    if (!moving)
        return drawn;

    const auto estimate = seen + std::min((nowMs - seenAtMs) / 1000.0, blockSeconds);
    const auto predicted = drawn + elapsed;
    const auto error = estimate - predicted;

    // The engine ahead by more than a block is a jump forward: follow it.
    if (error > blockSeconds)
    {
        drawn = estimate;
        return drawn;
    }

    const auto pulled = predicted + error * std::min(1.0, elapsed * 1000.0 / pullMs);
    drawn = std::max(drawn, std::min(pulled, seen + blockSeconds));
    return drawn;
}

void DrawnPlayhead::stop() noexcept
{
    started = false;
    moving = false;
}

} // namespace daw::ui
