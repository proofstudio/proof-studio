// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_data_structures/juce_data_structures.h>

namespace daw::isolation
{

// What travels on the control channel between Proof Studio and a plugin's
// host (JUCE's ChildProcessCoordinator, a named pipe): everything but the
// block's sound. One message is one ValueTree; its type says what it is.
//
// Proof asks (each request carries `id`; the host answers with a `reply` of
// the same `id`, `ok` true or false):
//   load        description (the plugin's XML), block (the SharedBlock's name)
//                                    -> name, buses, parameters, programs, latency…
//   prepare     rate, frames         -> samples (the latency), tail (seconds, known with the rate)
//   release
//   realtime    on
//   getState                         -> data
//   setState    data
//   program     index
//   text        index, value         -> text
//   showEditor  owner (the window it stays above), software (draw without the GPU),
// a child « frame »: Proof's frame, from its tokens (daw::ui::FrameLook)
//   closeEditor
// bypassed    on                   the switch in the window's bar, as Proof keeps it
//
// The host tells, unasked:
//   changed     index, value         a knob moved in the plugin's own window
//   gesture     index, begin
//   latency     samples
//   programs    current, names
//   stateCopy   data                 at most once a second, when the plugin changed
//   editorClosed
//   bypass                           the switch in the window's bar clicked: Proof turns the plugin
//   key        key (a Windows virtual key), ctrl, shift, alt: a shortcut of
//               Proof typed in the plugin's window, which does not get it
namespace message
{

// What the host's command line carries for JUCE's ChildProcessWorker, and how
// long either side waits without a ping before taking the other for dead.
inline constexpr const char* commandLineId = "proof-hote-plugin";
inline constexpr int pingTimeoutMs = 10000;

#define DAW_ISOLATION_ID(name) inline const juce::Identifier name{#name};
DAW_ISOLATION_ID(load)
DAW_ISOLATION_ID(prepare)
DAW_ISOLATION_ID(release)
DAW_ISOLATION_ID(realtime)
DAW_ISOLATION_ID(getState)
DAW_ISOLATION_ID(setState)
DAW_ISOLATION_ID(program)
DAW_ISOLATION_ID(text)
DAW_ISOLATION_ID(showEditor)
DAW_ISOLATION_ID(closeEditor)
DAW_ISOLATION_ID(reply)
DAW_ISOLATION_ID(changed)
DAW_ISOLATION_ID(gesture)
DAW_ISOLATION_ID(latency)
DAW_ISOLATION_ID(programs)
DAW_ISOLATION_ID(stateCopy)
DAW_ISOLATION_ID(editorClosed)
DAW_ISOLATION_ID(bypass)
DAW_ISOLATION_ID(bypassed)
DAW_ISOLATION_ID(param)

DAW_ISOLATION_ID(id)
DAW_ISOLATION_ID(ok)
DAW_ISOLATION_ID(error)
DAW_ISOLATION_ID(description)
DAW_ISOLATION_ID(block)
DAW_ISOLATION_ID(rate)
DAW_ISOLATION_ID(frames)
DAW_ISOLATION_ID(on)
DAW_ISOLATION_ID(data)
DAW_ISOLATION_ID(index)
DAW_ISOLATION_ID(value)
DAW_ISOLATION_ID(owner)
DAW_ISOLATION_ID(software)
DAW_ISOLATION_ID(begin)
DAW_ISOLATION_ID(samples)
DAW_ISOLATION_ID(current)
DAW_ISOLATION_ID(names)
DAW_ISOLATION_ID(name)
DAW_ISOLATION_ID(inputs)
DAW_ISOLATION_ID(outputs)
DAW_ISOLATION_ID(acceptsMidi)
DAW_ISOLATION_ID(producesMidi)
DAW_ISOLATION_ID(midiEffect)
DAW_ISOLATION_ID(hasEditor)
DAW_ISOLATION_ID(tail)
DAW_ISOLATION_ID(paramId)
DAW_ISOLATION_ID(label)
DAW_ISOLATION_ID(defaultValue)
DAW_ISOLATION_ID(steps)
DAW_ISOLATION_ID(discrete)
DAW_ISOLATION_ID(boolean)
DAW_ISOLATION_ID(automatable)
DAW_ISOLATION_ID(bus)
DAW_ISOLATION_ID(input)
DAW_ISOLATION_ID(channels)
DAW_ISOLATION_ID(frame)
DAW_ISOLATION_ID(key)
DAW_ISOLATION_ID(ctrl)
DAW_ISOLATION_ID(shift)
DAW_ISOLATION_ID(alt)
#undef DAW_ISOLATION_ID

[[nodiscard]] inline juce::MemoryBlock encode(const juce::ValueTree& tree)
{
    juce::MemoryOutputStream stream;
    tree.writeToStream(stream);
    return stream.getMemoryBlock();
}

[[nodiscard]] inline juce::ValueTree decode(const juce::MemoryBlock& bytes)
{
    return juce::ValueTree::readFromData(bytes.getData(), bytes.getSize());
}

} // namespace message
} // namespace daw::isolation
