// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include <condition_variable>
#include <iterator>
#include <mutex>
#include <thread>
#include <vector>

namespace daw::engine
{

// The tables of Tracktion's oscillators (the 4OSC every new channel plays), made ahead and kept.
// Tracktion computes them the first time a synth is prepared at a sample rate, on the message
// thread, 400 to 800 ms on the reference laptop, and again once the last synth is gone: the sentinel saw
// the screen stop at the opening and at the first channel added. Made here on a thread of their own while
// the card opens, for the two rates a card opens at; held for the session, so they are never made twice.
//
// Tracktion's cache of tables is guarded by docs/correctifs/tracktion-tables-verrou.patch: each
// rate is made on a thread of its own, and the opening waits only for the card's.
class WaveTables final
{
public:
    WaveTables();
    ~WaveTables();

    WaveTables(const WaveTables&) = delete;
    WaveTables& operator=(const WaveTables&) = delete;
    WaveTables(WaveTables&&) = delete;
    WaveTables& operator=(WaveTables&&) = delete;

    // Returns once the table for this rate is made; for a rate it does not make, once all are. Message
    // thread.
    void wait(double rate);

    static constexpr double rates[] = {44100.0, 48000.0};

private:
    std::mutex mutex_;
    std::condition_variable made_;
    tracktion::engine::BandlimitedWaveLookupTables::Ptr held_[std::size(rates)];
    std::vector<std::thread> threads_;
};

} // namespace daw::engine
