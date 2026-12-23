// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

namespace daw::ui
{

// The arithmetic of what moves on screen in the fluid mode: a value
// that glides to another, a level that falls. Pure C++, no JUCE, no clock of
// its own: every call is handed the time, so a test decides what time it is.
//
// The durations and rates come from the tokens (motion.*); none is written
// here.

// A value on its way from one place to another: fast at the start, slowing
// down as it arrives (a cubic ease-out). Used for the page that turns under
// the playhead and for the zoom.
struct Glide
{
    double from{0.0};
    double to{0.0};
    double startMs{0.0};
    double durationMs{0.0};

    // Where the value is at `nowMs`: `from` at the start, `to` from the end
    // on, and `to` at once for a glide of no duration.
    [[nodiscard]] double at(double nowMs) const noexcept;
    [[nodiscard]] bool done(double nowMs) const noexcept;
};

// A value pulled to its target by a spring: what opens or is chosen
// overshoots a little and comes back, and a movement interrupted starts again from where it is, at the speed
// it had. Its place is computed in closed form from the time it is handed, never by steps: the same time
// gives the same place, whatever the pace of the images. `stiffness` is k (per second squared), `damping` is
// ζ; both come from the tokens (motion.spring.*).
struct Spring
{
    double from{0.0};
    double to{0.0};
    double velocity{0.0}; // at the start, in units per second
    double startMs{0.0};
    double stiffness{420.0};
    double damping{1.0};

    // Where the value is at `nowMs`: `from` until the start, then on its way; exactly `to` once settled.
    [[nodiscard]] double at(double nowMs) const noexcept;
    // Its speed at `nowMs`, in units per second; 0 once settled.
    [[nodiscard]] double speedAt(double nowMs) const noexcept;
    // Settled: closer to `to` than `near` and slower than `slow` per second, and it stays so. In pixels:
    // half a pixel and one pixel per second.
    [[nodiscard]] bool done(double nowMs, double near = 0.5, double slow = 1.0) const noexcept;
    // A new spring towards `target`, from the place and speed this one has at `nowMs`: nothing jumps.
    [[nodiscard]] Spring towards(double target, double nowMs) const noexcept;
};

// A level as a meter shows it: it rises at once to what was read, and falls
// at a fixed rate, after holding for a while when it is a peak. The meter
// shows the fall between two readings, which arrive less often than images.
struct FallingLevel
{
    float db{-100.0f};
    double lastMs{0.0};
    double risenAtMs{0.0};

    // Moves the level towards `readDb` and returns it. `holdMs` is how long
    // a level stays where it rose before it starts to fall; never below
    // `floorDb`.
    float advance(float readDb, double nowMs, float dbPerSecond, double holdMs, float floorDb) noexcept;
};

// The light that goes through the play button: a place on the
// stroke of the logo, from 0 at its start to 1 at its point, and how bright it is there. Its place
// comes from the time of the song, its brightness from the Master. Pure: a test decides both.
struct PlayLight
{
    double trail{0.31}; // how much of the stroke its tail covers
    double floor{0.3};  // how bright it stays over silence, of its brightness over a full Master

    // Where its head is: it starts off the stroke and leaves it, its tail following, over one pass.
    [[nodiscard]] double head(double phase) const noexcept;
    // Its brightness at `where` on the stroke, from 0 to 1: full at the head, gone at the end of the tail.
    [[nodiscard]] double alongAt(double where, double phase, double level) const noexcept;
    // How much it wakes the point, from 0 to 1: at once when it arrives, then fading.
    [[nodiscard]] double arrival(double phase, double level) const noexcept;
};

// The playhead as drawn, in seconds of the song, between the positions the
// engine gives once per audio block.
//
// Carrying the last position forward by the time since it was seen, and never
// backwards, left an image without movement each time a block came
// in behind that guess: one image in twenty, a jolt the eye catches. Here the
// playhead moves on by the time that passed since the last image, and is
// pulled towards the engine's position a little at each image, over
// `pullMs`. It never goes back, but for the engine going back by more than a
// block (a loop, a click on the ruler), and it never runs more than a block
// ahead of the engine: a device that stalls is waited for.
//
// Before the engine has moved once, the playhead waits where it is: the
// device takes a few hundred milliseconds to start, and the playhead has
// nowhere to go until it does.
struct DrawnPlayhead
{
    static constexpr double blockSeconds = 0.05;
    static constexpr double pullMs = 100.0;

    // Where to draw the playhead, given the engine's position and the time.
    // Called as often as anyone draws; the result depends on the time, not on
    // how many calls there were.
    double advance(double engineSeconds, double nowMs) noexcept;

    // Stopped: the next call starts from the engine's position.
    void stop() noexcept;

    bool started{false};
    bool moving{false};
    double seen{0.0};
    double seenAtMs{0.0};
    double lastMs{0.0};
    double drawn{0.0};
};

} // namespace daw::ui
