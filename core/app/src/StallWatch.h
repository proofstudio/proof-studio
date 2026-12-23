// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_events/juce_events.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace daw::app
{

// Watches the message thread while armed: a thread of its
// own sees it stop answering for longer than a threshold, suspends it for the
// time of a stack walk, and says, once it answers again, how long it stopped
// and where it stood — the stacks named from the executable's PDB.
//
// Made for --verify-lecture: with the display off, the message thread stopped
// for about 450 ms right after the transport started, and the meters went
// unread through the loud part of a beat. Windows only; elsewhere it watches
// nothing and reports nothing.
//
// The sentinel: the application's watcher sees every stop past
// 50 ms, writes each to the log with what was being done and where the thread
// stood, and keeps them for the process: counts() and ranked() say how many,
// the worst, and which function held the thread longest in total. Nothing of
// it runs on the audio thread.
class StallWatch final : private juce::Thread, private juce::Timer
{
public:
    // Message thread. The PDB is loaded for each stop it names (about 500 ms),
    // or once for its whole life with holdSymbolsWhileAlive: --verify-lecture
    // counts its stops as they end, and a watcher busy loading would miss them.
    // keepsStops: its stops go to the process's tally (the application's
    // watcher only: two watchers would count one stop twice).
    explicit StallWatch(double thresholdMs, bool holdSymbolsWhileAlive = false, bool keepsStops = false);
    ~StallWatch() override;

    StallWatch(const StallWatch&) = delete;
    StallWatch& operator=(const StallWatch&) = delete;
    StallWatch(StallWatch&&) = delete;
    StallWatch& operator=(StallWatch&&) = delete;

    void arm(bool armed) noexcept { armed_.store(armed); }

    // The verification's own work on the message thread (a snapshot of the window), not the application's:
    // not counted, by any watcher. Message thread; the watch starts again from the moment it is
    // over.
    static void excuse(bool excused) noexcept;

    // A wait the screen announces (the opening): while it lasts a stop counts only past 2 s,
    // as before the sentinel. Message thread.
    static void announce(bool announced) noexcept;
    // --profil-ouverture: the message thread's stack every 5 ms while the opening is announced,
    // then the functions it was in, by time, written to the log once. A diagnosis, never a measure.
    static void profileOpening() noexcept;

    // What the message thread is doing, said with each stop: a step of a verification, the last command.
    // Message thread; cut at 159 bytes.
    static void context(std::string_view what) noexcept;
    // The command the bus just applied, said after the context until the next one. Message thread.
    static void command(std::string_view type) noexcept;

    struct Counts
    {
        int over50{0};
        int over250{0};
        double worstMs{0.0};
        std::string worstContext;
        double lastMs{0.0};
        std::string lastContext;
    };
    // The stops kept since the process started. Any thread.
    // For --verify-qualite only: the next walks stay this long inside the suspension, as one waiting for a
    // lock the message thread holds would; the guard must give the thread back after 100 ms. 0 ends it.
    static void holdWalkForTest(int milliseconds) noexcept;

    [[nodiscard]] static Counts counts();
    // The functions that held the thread, by total time, the first `top`; named from the PDB when it is
    // beside the executable, by offset otherwise. French, a Markdown list. Any thread.
    [[nodiscard]] static std::string ranked(int top = 10);

    // What was seen since the last call, one text per stop, French.
    [[nodiscard]] std::vector<std::string> take();

private:
    void timerCallback() override;
    void run() override;

    struct Native;
    std::unique_ptr<Native> native_;
    double thresholdMs_;
    bool holdsSymbols_;
    bool keepsStops_;
    std::atomic<double> lastBeatMs_{0.0};
    std::atomic<bool> armed_{false};
    std::mutex mutex_;
    std::vector<std::string> reports_;
};

} // namespace daw::app
