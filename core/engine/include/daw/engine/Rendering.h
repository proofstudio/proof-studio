// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include <functional>
#include <optional>

namespace daw::engine
{

// Renders the whole Edit into a WAV file, the way it plays.
//
// Not through Renderer::renderToFile(Edit&, File, bool): that one is the freeze
// path, and it unmutes every track it renders before it starts — a muted track
// is heard in it. The meters found it, the first time anything rendered
// a mute. This one mutes what is muted, keeps the master plugins, and writes
// 32-bit samples, so a level past full scale is kept rather than clipped.
//
// At measureRate, whatever card is open: this render is the
// one a verification measures, and a reading of it changed with the card
// (--verify-proof read A minor on a 48 kHz card, B flat major on a 44.1 kHz
// one, in the same notes). An export keeps the card's rate: renderTracks.
//
// Run on the calling thread, which has to be the message thread.
inline constexpr double measureRate = 48000.0;
[[nodiscard]] bool renderAsPlayed(tracktion::Edit& edit, const juce::File& file);

// A stretch of the timeline, in beats: the loop an export renders alone.
struct BeatSpan
{
    double startBeats{0.0};
    double endBeats{0.0};
};

// The same render, of the audio tracks `include` keeps, with or without the
// master chain: a stem.
//
// With `loop`, only that stretch, and seamless: what plays
// on past its end — a reverb, an echo, a note held — is rendered for up to
// tailSeconds and folded back onto its start (Tracktion's wrapRemainder), the
// way it sounds when the loop goes round. Only the clips that start before the
// loop's end play: the song after it stays out of the tail. A clip that
// crosses the end plays on into the tail, which looping playback cuts.
inline constexpr double loopTailSeconds = 10.0;

// What renderTracks gives the renderer, for a render task run elsewhere (the export's copy).
// None when the loop is empty.
[[nodiscard]] std::optional<tracktion::Renderer::Parameters>
renderParameters(tracktion::Edit& edit,
                 const juce::File& file,
                 const std::function<bool(const tracktion::AudioTrack&)>& include,
                 bool masterPlugins,
                 const std::optional<BeatSpan>& loop,
                 double sampleRate);

[[nodiscard]] bool renderTracks(tracktion::Edit& edit,
                                const juce::File& file,
                                const std::function<bool(const tracktion::AudioTrack&)>& include,
                                bool masterPlugins,
                                const std::optional<BeatSpan>& loop = std::nullopt,
                                double sampleRate = 0.0); // 0: the rate of the card that is open

} // namespace daw::engine
