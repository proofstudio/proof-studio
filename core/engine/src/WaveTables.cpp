// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/WaveTables.h"

#include <algorithm>
#include <iterator>

namespace daw::engine
{

WaveTables::WaveTables()
{
    // A rate neither of these (96 kHz) is made as before, when it is first asked.
    for (std::size_t at = 0; at < std::size(rates); ++at)
        threads_.emplace_back(
            [this, at]
            {
                auto table = tracktion::engine::BandlimitedWaveLookupTables::getLookupTables(rates[at]);
                const std::lock_guard lock{mutex_};
                held_[at] = std::move(table);
                made_.notify_all();
            });
}

WaveTables::~WaveTables()
{
    for (auto& thread : threads_)
        thread.join();
}

void WaveTables::wait(double rate)
{
    const auto at = std::find(std::begin(rates), std::end(rates), rate);
    std::unique_lock lock{mutex_};
    made_.wait(lock,
               [this, at]
               {
                   if (at != std::end(rates))
                       return held_[static_cast<std::size_t>(std::distance(std::begin(rates), at))] !=
                              nullptr;
                   return std::all_of(
                       std::begin(held_), std::end(held_), [](const auto& t) { return t != nullptr; });
               });
}

} // namespace daw::engine
