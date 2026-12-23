// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "EngineTestSupport.h"
#include "daw/engine/Rendering.h"

#include <tracktion_engine/utilities/tracktion_TestUtilities.h>

#include <algorithm>
#include <cmath>
#include <memory>

using namespace daw::domain;
using daw::testing::EngineHarness;

// 4OSC, the fallback instrument, past its 32 voices:
// it steals a voice, fades it out and starts it again for the new
// note. A release of the new note that arrives during the fade leaves the
// restart pending, and the voice never stops (tracktion_FourOscPlugin.cpp,
// noteStopped does not clear `retrigger`). A defect of Tracktion, patched at
// configure time (docs/correctifs, cmake/DawExternal.cmake):
// this test fails on a Tracktion without the patch.
TEST_CASE("33 notes on 4OSC, the last one short: silence once every note has ended")
{
    EngineHarness harness;
    const auto clipId = ClipId::generate();
    REQUIRE(harness.bus.execute(harness.createClip(clipId, 0.0, 8.0)).ok());
    for (int voice = 0; voice < 32; ++voice)
    {
        Note note{};
        note.id = NoteId::generate();
        note.pitch = 40 + voice;
        note.velocity = 100;
        note.startBeats = 0.0;
        note.lengthBeats = 5.0;
        REQUIRE(harness.bus.execute(std::make_unique<AddNote>(clipId, note)).ok());
    }
    Note stealer{};
    stealer.id = NoteId::generate();
    stealer.pitch = 80;
    stealer.velocity = 100;
    stealer.startBeats = 1.0;
    stealer.lengthBeats = 0.01; // released while the stolen voice still fades
    REQUIRE(harness.bus.execute(std::make_unique<AddNote>(clipId, stealer)).ok());

    auto file = std::make_unique<juce::TemporaryFile>(".wav");
    REQUIRE(daw::engine::renderAsPlayed(harness.host.edit(), file->getFile()));
    const auto rendered = tracktion::test_utilities::loadBufferAndSampleRate(std::move(file));
    const auto& buffer = rendered.buffer;
    REQUIRE(buffer.getNumSamples() > 0);

    // The last half second: three beats after the last note ended.
    const auto from = std::max(0, buffer.getNumSamples() - static_cast<int>(rendered.sampleRate * 0.5));
    const auto rms = buffer.getRMSLevel(0, from, buffer.getNumSamples() - from);
    const auto db = rms > 0.0f ? 20.0f * std::log10(rms) : -200.0f;
    MESSAGE("the last half second: " << db << " dBFS");
    CHECK(db < -60.0f);
}
