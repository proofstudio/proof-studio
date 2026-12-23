// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/live/Router.h"
#include "daw/domain/live/Timeline.h"

#include <tracktion_engine/tracktion_engine.h>

#include <array>
#include <atomic>
#include <bitset>
#include <cstdint>

namespace daw::engine
{

// The notes played live, handed to the instrument of a track.
//
// First in the chain of every track that plays notes, before the 4OSC
// fallback, the sampler or the person's instrument. At each block it takes
// what the input threads pushed into its track's queue (domain::live::Router)
// and adds it to the block's MIDI, each message at its place on the regular
// timeline — one block and a margin after it was played. It writes nothing into the project: a
// projection artefact, like the
// meter tap, placed by the projector, never in the domain.
//
// Tracktion's own ways in were not used: AudioTrack::injectLiveMidiMessage
// takes a lock and only reaches a track that holds clips; its MIDI input
// devices take mutexes on the audio thread and keep their routing in the
// Edit.
//
// What it also does: while a note played live is held, the cuts Tracktion
// makes for its clips — a release of the same pitch, the pedal lifted, an
// all-notes-off when the loop goes round — are kept from the instrument, so
// that a chord held over the end of the loop goes on sounding until its keys
// come up. When the song starts or stops, or the playhead is moved while it
// is stopped, Tracktion turns every voice of every instrument off, past this
// plugin's reach: the notes still held are struck again in that block. A
// held note is heard again from its attack, rather than cut.
//
// Two of its own messages never share a sample: Tracktion sorts a release
// before an attack at the same instant, and a key struck again (a release
// and an attack) right after its first attack would leave a voice behind.
//
// The audio thread reads; nothing below allocates, locks or waits, except
// Tracktion's MIDI array, which keeps its storage from one block to the next
// and may grow once, the first time a note comes through.
class LiveInputPlugin final : public tracktion::Plugin
{
public:
    static const char* xmlTypeName;
    static const juce::Identifier trackProperty;

    // How the plugin reads the time of a message. The input clock in the
    // application; the Edit's own time in a render, for a test that plays
    // notes at known instants of a rendered song (a render runs faster than
    // the clock, and has no device to keep time).
    enum class Clock
    {
        input,
        edit
    };

    explicit LiveInputPlugin(tracktion::PluginCreationInfo info);
    ~LiveInputPlugin() override;

    LiveInputPlugin(const LiveInputPlugin&) = delete;
    LiveInputPlugin& operator=(const LiveInputPlugin&) = delete;
    LiveInputPlugin(LiveInputPlugin&&) = delete;
    LiveInputPlugin& operator=(LiveInputPlugin&&) = delete;

    [[nodiscard]] static juce::ValueTree create(const juce::String& track);
    [[nodiscard]] juce::String track() const;

    // Where its messages come from. Set by the projector on the message
    // thread; a plugin in a copy of the Edit (a render of the mix, a stem)
    // has none and does nothing.
    void bind(domain::live::TrackQueue* queue, domain::live::Router* router) noexcept
    {
        router_.store(router, std::memory_order_release);
        queue_.store(queue, std::memory_order_release);
    }
    [[nodiscard]] bool bound() const noexcept { return queue_.load(std::memory_order_acquire) != nullptr; }

    static void setClock(Clock clock) noexcept { clock_.store(clock, std::memory_order_relaxed); }
    [[nodiscard]] static Clock clock() noexcept { return clock_.load(std::memory_order_relaxed); }

    // How long a note waits between being played and being heard, beyond
    // the sound card's own latency: the regular timeline's delay at the last
    // block, in seconds. Zero before the first block.
    [[nodiscard]] double wait() const noexcept { return wait_.load(std::memory_order_relaxed); }
    // How many times its timeline started again from the clock (domain::live::Timeline::restarts).
    [[nodiscard]] int restarts() const noexcept { return restarts_.load(std::memory_order_relaxed); }

    // The last note-on it placed: when it was played, and when its first
    // sample is rendered, both on the input clock — the latency from the key
    // to the instrument, before the sound card adds its own. Zero until one.
    // And its pitch.
    struct Placed
    {
        double played{0.0};
        double rendered{0.0};
        int note{-1};
    };
    [[nodiscard]] Placed lastPlaced() const noexcept
    {
        return {placedPlayed_.load(std::memory_order_relaxed),
                placedRendered_.load(std::memory_order_relaxed),
                placedNote_.load(std::memory_order_relaxed)};
    }

    // How many notes it holds as played live and not released, at the end of
    // its last block: what a verification reads when a track will not fall
    // silent — this plugin's state, or the instrument's.
    [[nodiscard]] int heldNow() const noexcept { return heldNow_.load(std::memory_order_relaxed); }

    // --- tracktion::Plugin
    juce::String getName() const override { return "DAW IA jeu"; }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getShortName(int) override { return "Jeu"; }
    juce::String getSelectableDescription() override { return "DAW IA jeu"; }
    bool canBeDisabled() override { return false; }
    bool shouldMeasureCpuUsage() const noexcept override { return false; }
    bool canBeAddedToClip() override { return false; }
    bool canBeAddedToRack() override { return false; }
    bool takesMidiInput() override { return true; }
    int getNumOutputChannelsGivenInputs(int numInputChannels) override { return numInputChannels; }
    BusLayout getBusses() const override { return BusLayout::singlePassThrough(); }

    void initialise(const tracktion::PluginInitialisationInfo& info) override;
    void deinitialise() override {}
    void applyToBuffer(const tracktion::PluginRenderContext& context) override;

private:
    void keepHeldNotesSounding(tracktion::MidiMessageArray& midi) const;
    bool strikeHeldAgain(tracktion::MidiMessageArray& midi, int startSample);
    void remember(const domain::live::Event& event) noexcept;

    std::atomic<domain::live::TrackQueue*> queue_{nullptr};
    // Told where the song is, at each block, for a take.
    std::atomic<domain::live::Router*> router_{nullptr};
    inline static std::atomic<Clock> clock_{Clock::input};

    // The audio thread's own.
    domain::live::Timeline timeline_;
    domain::live::Event next_{};
    bool hasNext_{false};
    std::array<std::bitset<128>, 16> held_{}; // per channel, the notes played live and not released
    std::array<std::array<std::uint8_t, 128>, 16> velocity_{}; // and the velocity each was played at
    std::bitset<16> pedal_{}; // per channel, the sustain pedal played live, down
    double sampleRate_{44100.0};
    tracktion::MPESourceID source_;

    // Where the last block started, and whether the song played: a start, a
    // stop or a playhead moved while stopped is when Tracktion turns every
    // voice of the instrument off.
    bool seen_{false};
    bool lastPlaying_{false};
    double lastEditStart_{0.0};

    std::atomic<double> wait_{0.0};
    std::atomic<int> restarts_{0};
    std::atomic<double> placedPlayed_{0.0};
    std::atomic<double> placedRendered_{0.0};
    std::atomic<int> placedNote_{-1};
    std::atomic<int> heldNow_{0};
};

} // namespace daw::engine
