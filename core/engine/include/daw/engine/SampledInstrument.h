// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace daw::engine
{

// The instruments Proof ships: a folder holding
// `instrument.json` and FLAC files, made by `services/tools/piano_reduire.py`, whose `Instrument.note` is
// this player's rule in Python. A sample plays the keys and the velocities its manifest says, read at the
// ratio of the key to its root (four points, Hermite), at a gain that goes in a straight line, in dB, from
// its lowest velocity to its highest; a released note falls 60 dB over the sample's release.

// One sample of an instrument, and where its frames are in the bank.
struct SampleZone
{
    int root{60};
    int lowKey{0};
    int highKey{127};
    int lowVelocity{1};
    int highVelocity{127};
    float gainLowDb{0.0f};
    float gainHighDb{0.0f};
    float releaseSeconds{0.35f};
    std::size_t first{0}; // the frame before the sample's first one (a copy of it), in SampleBank::pcm
    std::size_t frames{0};
};

// A whole instrument in memory: 16 bits, stereo, decoded once for the process and never changed after.
struct SampleBank
{
    double rate{48000.0};
    // Interleaved; each zone is a copy of its first frame, its frames, then two silent frames, so that the
    // four points of the interpolation never ask where the sample ends.
    std::vector<std::int16_t> pcm;
    std::vector<SampleZone> zones;

    [[nodiscard]] const SampleZone* zoneFor(int key, int velocity) const noexcept;

    // Reads a folder: every file checked against the sha256 of the manifest before it is decoded. Empty,
    // with why in `error`, when anything is missing or is not the file of the manifest. `cancel` is read
    // between two files.
    [[nodiscard]] static std::unique_ptr<SampleBank>
    load(const juce::File& folder, juce::String& error, const std::atomic<bool>* cancel = nullptr);
};

// The voices of one channel. Audio thread only; nothing here allocates or locks.
class SampledVoices
{
public:
    static constexpr int count = 48;

    void prepare(double outputRate) noexcept;
    // Offsets are frames from the start of the next render().
    void noteOn(const SampleBank& bank, int key, int velocity, int offset) noexcept;
    void noteOff(int key, int offset) noexcept;
    // Every voice falls in 10 ms: the transport stopped, the graph rebuilt.
    void allOff() noexcept;
    // Adds what the voices play to `left` and `right`.
    void render(const SampleBank& bank, float* left, float* right, int frames) noexcept;
    [[nodiscard]] int playing() const noexcept;

private:
    struct Voice
    {
        const SampleZone* zone{nullptr}; // nullptr: free
        int key{0};
        double position{0.0};
        double step{1.0};
        float gain{1.0f};
        float envelope{1.0f};
        float fall{1.0f}; // the envelope's factor per frame once released
        int startIn{0};
        int releaseIn{-1}; // frames before the release starts; -1: held
        bool released{false};
        std::uint64_t age{0};
    };

    void release(Voice& voice, int offset) noexcept;

    std::array<Voice, count> voices_{};
    double outputRate_{48000.0};
    std::uint64_t clock_{0};
};

// The instruments loaded in this process. One load per folder, on a thread of its own, shared by every
// channel that plays it and by every copy of the Edit (the export, « Mixer »): a bank is never freed nor
// changed once it is there, so the audio thread reads it through one atomic pointer.
namespace instruments
{

enum class State
{
    absent, // never asked for
    loading,
    ready,
    failed // the folder is missing or is not what its manifest says: the channel plays nothing
};

struct Slot
{
    std::atomic<const SampleBank*> bank{nullptr};
    std::atomic<State> state{State::absent};
};

// Message thread, at launch: where the shipped instruments are, one folder each.
void setRoot(const juce::File& root);
[[nodiscard]] juce::File root();

// The slot of an instrument's folder under the root; its load starts the first time it is asked for.
// Message thread. The slot lives as long as the process.
[[nodiscard]] Slot& slot(const juce::String& folder);

[[nodiscard]] State state(const juce::String& folder);
// Whether any instrument asked for is still loading. What makes an offline render wait is
// engine::pluginsStarting (RenderCopy.h), which asks for the instruments of a project; this is for a test.
[[nodiscard]] bool anyLoading();

} // namespace instruments

// The plugin that plays one of them on a channel (`daw.piano`): the first of the channel's chain, in
// Proof's own process. Its only state is the folder it plays, kept in its tree (a render copies the tree).
class SampledInstrumentPlugin final : public tracktion::Plugin
{
public:
    static const char* xmlTypeName;

    explicit SampledInstrumentPlugin(tracktion::PluginCreationInfo info);
    ~SampledInstrumentPlugin() override;

    SampledInstrumentPlugin(const SampledInstrumentPlugin&) = delete;
    SampledInstrumentPlugin& operator=(const SampledInstrumentPlugin&) = delete;
    SampledInstrumentPlugin(SampledInstrumentPlugin&&) = delete;
    SampledInstrumentPlugin& operator=(SampledInstrumentPlugin&&) = delete;

    // Message thread: the folder of the instrument, under instruments::root().
    void setInstrument(const juce::String& folder);
    [[nodiscard]] juce::String instrument() const;

    juce::String getName() const override { return "Instrument"; }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getShortName(int) override { return "Inst"; }
    juce::String getSelectableDescription() override { return "Instrument"; }
    bool canBeAddedToClip() override { return false; }
    bool canBeAddedToRack() override { return false; }
    bool isSynth() override { return true; }
    bool takesMidiInput() override { return true; }
    bool takesAudioInput() override { return true; }
    bool producesAudioWhenNoAudioInput() override { return true; }
    int getNumOutputChannelsGivenInputs(int) override { return 2; }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }

    void initialise(const tracktion::PluginInitialisationInfo& info) override;
    void deinitialise() override {}
    void reset() override;
    void applyToBuffer(const tracktion::PluginRenderContext& context) override;

private:
    SampledVoices voices_;
    std::atomic<instruments::Slot*> slot_{nullptr};
    std::atomic<bool> reset_{false};
};

} // namespace daw::engine
