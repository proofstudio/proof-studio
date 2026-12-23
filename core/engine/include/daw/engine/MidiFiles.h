// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/midi/Midi.h"

#include <juce_core/juce_core.h>

#include <optional>

namespace daw::engine
{

// A Standard MIDI File, type 1: the first track carries the tempo and the meter, then one track
// per channel, named after it, its notes on MIDI channel 1. 960 ticks per quarter note: a 1/64 lands on a
// tick. What any sequencer reads (FL Studio, Ableton Live, Logic, Reaper…). The song itself is
// domain::midi's.
inline constexpr int midiTicksPerQuarter = 960;

// Writes `song` to `file`, replacing it. False when the file cannot be written.
[[nodiscard]] bool writeMidiFile(const domain::midi::Song& song, const juce::File& file);

// Reads a .mid of type 0 or 1, timed in ticks per quarter note: every track with notes, its name, its notes
// in beats; the tempo map; the first meter. Nothing for a file that is not MIDI, or timed in SMPTE frames.
[[nodiscard]] std::optional<domain::midi::Song> readMidiFile(const juce::File& file);

} // namespace daw::engine
