// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/engine/AudioSettings.h"

#include <juce_core/juce_core.h>

#include <cstddef>

// The report: one zip a person asks for in Fichier > Signaler, written
// where they can see it, which they send themselves.
//
// What goes in: the log, the five latest crash reports and the five latest minidumps, the machine's
// settings files, a description of the machine, the stops of the message thread; the project's folder
// only when asked.
// What never does: the API key. Every candidate is read in memory and searched for it, in UTF-8 and in
// UTF-16: a text has it replaced, a binary file that holds it stays out and is named in retenus.txt.
// What this does not do: send anything, read any other file of the person's, or find a key that was
// transformed (cut in two, encoded) before it was written.

namespace daw::app::report
{

struct Inputs
{
    juce::File log;                   // daw.log
    juce::File crashFolder;           // plantage-*.txt and *.dmp: the five latest of each
    juce::Array<juce::File> settings; // Settings.xml, plugins.xml, the layout file: as they are
    juce::String machine;             // « machine.txt », composed by the caller
    juce::String stalls;              // « fil-des-messages.txt »
    juce::String key;                 // the key held now, empty without one: looked for, never written
    juce::String runPodKey;           // the RunPod key held now, looked for the same way
    juce::File project;               // the project's folder when the person asked; juce::File{} otherwise
    juce::String sentence;            // « Signaler »: what the person wrote, empty for none
    juce::MemoryBlock capture; // the window as a PNG, taken before « Signaler » opened; empty unless asked
    juce::File target;         // where the zip goes (the desktop)
};

struct Written
{
    juce::File zip;
    juce::StringArray entries;  // the names in the zip
    juce::StringArray withheld; // the names left out: they held the key, or could not be read
    juce::String failure;       // why nothing was written, French; empty when it was
};

// Never throws: a write that fails says so in `failure`.
[[nodiscard]] Written write(const Inputs& inputs);

// True when these bytes hold the key, in UTF-8 or in little-endian UTF-16. An empty key is never found.
[[nodiscard]] bool holdsKey(const void* data, std::size_t size, const juce::String& key);

// Windows, the processor, the memory, each screen with its scale, the sound card, Proof's version.
// Message thread. `audio` may be null: the card is then said unknown.
[[nodiscard]] juce::String machineText(const engine::AudioSettings* audio);

} // namespace daw::app::report
