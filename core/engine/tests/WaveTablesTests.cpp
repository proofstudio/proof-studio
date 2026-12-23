// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/WaveTables.h"

#include <doctest/doctest.h>

// The oscillators' tables: each rate made on a thread of its own, the opening waiting only
// for the card's. Once wait() has returned for a rate, Tracktion finds that table in its cache instead of
// making it again (400 to 800 ms on the reference laptop). Without a clock: the table found in the cache is
// held by Tracktion's cache, WaveTables and the caller (three references); one Tracktion has just made, by
// the cache and the caller (two). The cache keeps a table for the process: each case runs in a process of
// its own under ctest.
TEST_CASE("WaveTables: after waiting for a rate, its table is in Tracktion's cache")
{
    for (const auto rate : daw::engine::WaveTables::rates)
    {
        daw::engine::WaveTables tables;
        tables.wait(rate);
        const auto table = tracktion::engine::BandlimitedWaveLookupTables::getLookupTables(rate);
        CHECK(table->sampleRate == rate);
        CHECK(table->getReferenceCount() >= 3);
    }
}

// A rate it does not make: wait() returns once all are made, as in earlier versions.
TEST_CASE("WaveTables: waiting for another rate waits for all of them")
{
    daw::engine::WaveTables tables;
    tables.wait(96000.0);
    for (const auto rate : daw::engine::WaveTables::rates)
    {
        const auto table = tracktion::engine::BandlimitedWaveLookupTables::getLookupTables(rate);
        CHECK(table->sampleRate == rate);
        CHECK(table->getReferenceCount() >= 3);
    }
}
