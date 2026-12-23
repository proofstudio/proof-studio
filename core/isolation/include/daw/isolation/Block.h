// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <atomic>
#include <cstdint>

namespace daw::isolation
{

// The memory one plugin's block crosses, between Proof Studio and the process
// that hosts the plugin.
//
// Proof writes the inputs, the notes, the parameters the automation moved and
// the playhead, raises `request` to a new block number and wakes the host. The
// host processes in place, writes the outputs and the notes the plugin sent,
// sets `done` to that number and wakes Proof. Nothing here allocates or locks:
// both sides are audio threads.
//
// The layout is the protocol: a change to it is a change of `version`, and a
// host of another version is refused at loading.

inline constexpr std::uint32_t version = 1;

inline constexpr int maxChannels = 32;
inline constexpr int maxFrames = 4096; // a longer block is sent in parts
inline constexpr int maxMidi = 2048;
inline constexpr int maxChanges = 4096;

// The number Proof writes to tell the host's audio thread to stop.
inline constexpr std::uint32_t stopRequest = 0xFFFFFFFFu;

// A MIDI message of up to 12 bytes; longer ones (system exclusive) are not
// carried, and say so by their count.
struct MidiEvent
{
    std::int32_t sample;
    std::uint16_t size;
    std::uint8_t bytes[12];
    std::uint8_t unused[2];
};

struct ParameterChange
{
    std::int32_t index;
    float value;
};

struct PlayHead
{
    enum Flags : std::uint32_t
    {
        valid = 1,
        playing = 2,
        recording = 4,
        looping = 8,
        hasTempo = 16,
        hasBars = 32,
        hasSignature = 64,
    };

    double bpm;
    double ppq;
    double ppqOfLastBar;
    double seconds;
    double loopStartPpq;
    double loopEndPpq;
    std::int64_t samples;
    std::int32_t numerator;
    std::int32_t denominator;
    std::uint32_t flags;
};

struct Block
{
    std::uint32_t layoutVersion;
    std::atomic<std::uint32_t> hostProcess; // the host's process id, written once it runs

    std::atomic<std::uint32_t> request;
    std::atomic<std::uint32_t> done;

    std::int32_t frames;
    std::int32_t channels; // in place: the inputs on the way in, the outputs on the way out
    std::int32_t midiIn;
    std::int32_t midiOut;
    std::int32_t changes;
    std::int32_t bypassed; // Tracktion bypasses the plugin: its own bypass, latency kept
    PlayHead head;

    float audio[maxChannels][maxFrames];
    MidiEvent midiInEvents[maxMidi];
    MidiEvent midiOutEvents[maxMidi];
    ParameterChange changeList[maxChanges];
};

static_assert(std::atomic<std::uint32_t>::is_always_lock_free, "the block is shared between processes");

} // namespace daw::isolation
