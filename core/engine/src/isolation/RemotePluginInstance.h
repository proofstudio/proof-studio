// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/engine/Isolation.h"
#include "daw/isolation/SharedBlock.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>
#include <memory>

namespace daw::engine::isolation
{

class Link;
class RemotePluginInstance;

// A parameter of the plugin in its host, seen here. Its identifier is the one
// the plugin gives in its own process (the VST3 or CLAP id): the same string
// as when the plugin ran in Proof, so the journal does not know the difference.
class RemoteParameter final : public juce::HostedAudioProcessorParameter
{
public:
    RemoteParameter(RemotePluginInstance& owner, int index, const juce::ValueTree& info);

    [[nodiscard]] juce::String getParameterID() const override { return id_; }
    [[nodiscard]] float getValue() const override { return value_.load(std::memory_order_relaxed); }
    void setValue(float newValue) override;
    [[nodiscard]] float getDefaultValue() const override { return default_; }
    [[nodiscard]] juce::String getName(int maximumStringLength) const override;
    [[nodiscard]] juce::String getLabel() const override { return label_; }
    [[nodiscard]] int getNumSteps() const override { return steps_; }
    [[nodiscard]] bool isDiscrete() const override { return discrete_; }
    [[nodiscard]] bool isBoolean() const override { return boolean_; }
    [[nodiscard]] bool isAutomatable() const override { return automatable_; }
    [[nodiscard]] juce::String getText(float normalisedValue, int maximumStringLength) const override;
    [[nodiscard]] float getValueForText(const juce::String& text) const override;

    // A knob moved in the plugin's window: kept, and told to the listeners,
    // without being sent back.
    void storeFromHost(float value);

private:
    RemotePluginInstance& owner_;
    int index_;
    juce::String id_;
    juce::String name_;
    juce::String label_;
    float default_;
    int steps_;
    bool discrete_;
    bool boolean_;
    bool automatable_;
    std::atomic<float> value_;
};

// A plugin of the person, in daw-plugin-host.exe, seen by Tracktion as any
// juce::AudioPluginInstance. See daw/engine/Isolation.h.
class RemotePluginInstance final : public juce::AudioPluginInstance, private juce::AsyncUpdater
{
public:
    // Launches the host and loads the plugin in it; nullptr and `error` when
    // either refuses. A host started ahead for the same plugin is taken
    // instead, waited for if it is still starting.
    [[nodiscard]] static std::unique_ptr<RemotePluginInstance>
    create(const juce::PluginDescription& description, const juce::File& hostExecutable, juce::String& error);

    // Hosts started ahead, several at a time, off the message thread; see
    // isolation::startAhead. dropAhead lets go of those no creation took.
    static void startAhead(const juce::File& hostExecutable,
                           const std::vector<juce::PluginDescription>& descriptions);
    static void dropAhead();
    [[nodiscard]] static int takenAhead() noexcept;
    // The host of one plugin added once the projection starts hosts alone,
    // named by `token`: see isolation::startAlone.
    [[nodiscard]] static bool startAlone(const juce::String& token,
                                         const juce::File& hostExecutable,
                                         const juce::PluginDescription& description);
    static void dropAlone(const juce::String& token);
    [[nodiscard]] static bool startingAlone(const juce::String& token);
    ~RemotePluginInstance() override;

    // --- juce::AudioPluginInstance
    void fillInPluginDescription(juce::PluginDescription& description) const override;
    void refreshParameterList() override {}

    // --- juce::AudioProcessor
    [[nodiscard]] const juce::String getName() const override { return name_; }
    void prepareToPlay(double sampleRate, int maximumExpectedSamplesPerBlock) override;
    void releaseResources() override;
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override;
    void processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override;
    using juce::AudioProcessor::processBlock;
    using juce::AudioProcessor::processBlockBypassed;
    void setNonRealtime(bool isNonRealtime) noexcept override;
    [[nodiscard]] bool isBusesLayoutSupported(const BusesLayout& layout) const override;

    [[nodiscard]] double getTailLengthSeconds() const override { return tail_; }
    [[nodiscard]] bool acceptsMidi() const override { return acceptsMidi_; }
    [[nodiscard]] bool producesMidi() const override { return producesMidi_; }
    [[nodiscard]] bool isMidiEffect() const override { return midiEffect_; }

    // The window is the host's: see showEditor.
    [[nodiscard]] bool hasEditor() const override { return false; }
    [[nodiscard]] juce::AudioProcessorEditor* createEditor() override { return nullptr; }

    [[nodiscard]] int getNumPrograms() override;
    [[nodiscard]] int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    [[nodiscard]] const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destination) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // --- isolation
    [[nodiscard]] Health health() const noexcept { return health_.load(std::memory_order_acquire); }
    [[nodiscard]] juce::String why() const;
    [[nodiscard]] std::uint32_t hostProcess() const noexcept;
    void relaunch();

    [[nodiscard]] bool pluginHasEditor() const noexcept { return hasEditor_; }
    void showEditor(void* owner, bool software, const juce::ValueTree& frame);
    // The switch in the window's bar, as Proof keeps it.
    void setEditorBypassed(bool bypassed);
    void closeEditor();
    [[nodiscard]] bool editorIsOpen() const noexcept { return editorOpen_; }

    // --- used by RemoteParameter
    void markChanged(int index) noexcept;
    [[nodiscard]] juce::String textFor(int index, float value);

private:
    RemotePluginInstance(const juce::PluginDescription& description,
                         const juce::File& hostExecutable,
                         std::unique_ptr<Link> link,
                         const juce::ValueTree& loaded);

    void adopt(const juce::ValueTree& loaded);
    // The new host of « Relancer », back on the message thread: `prepared`,
    // `rate` and `frames` are what it was prepared with.
    void relaunched(std::unique_ptr<Link> fresh,
                    const juce::ValueTree& loaded,
                    const juce::String& error,
                    int latency,
                    bool prepared,
                    double rate,
                    int frames);
    void notice(const juce::ValueTree& message);
    void stopped(const juce::String& why) noexcept;
    void handleAsyncUpdate() override;

    // In place: an effect lets its input through, an instrument is silent.
    void bypass(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) const;
    void process(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi, bool bypassed);
    bool waitFor(std::uint32_t number, double callStart, int frames);
    [[nodiscard]] bool mustStayAwake();
    // Below -90 dBFS on the first `channels` channels.
    [[nodiscard]] static bool silent(const juce::AudioBuffer<float>& buffer, int channels);
    int collectChanges(daw::isolation::Block& block) noexcept;
    void writeHead(daw::isolation::PlayHead& head, int offset);
    [[nodiscard]] static BusesProperties busesOf(const juce::ValueTree& loaded);

    juce::PluginDescription description_;
    juce::File hostExecutable_;
    juce::String name_;

    juce::SpinLock linkLock_; // held by the audio thread for a block; taken to swap the host
    std::unique_ptr<Link> link_;

    std::atomic<Health> health_{Health::running};
    std::atomic<bool> healthChanged_{false};
    mutable juce::CriticalSection whyLock_;
    juce::String why_;

    bool acceptsMidi_{false};
    bool producesMidi_{false};
    bool midiEffect_{false};
    bool hasEditor_{false};
    bool instrument_{false};
    double tail_{0.0};
    int inputChannels_{0};

    juce::Array<RemoteParameter*> remoteParameters_;
    std::unique_ptr<std::atomic<bool>[]> changed_;
    std::atomic<bool> anyChanged_{false};

    juce::CriticalSection programsLock_;
    juce::StringArray programNames_;
    int currentProgram_{0};

    juce::CriticalSection shadowLock_;
    juce::MemoryBlock shadow_; // the plugin's last state, for « Relancer »

    double rate_{0.0};
    int frames_{0};
    std::atomic<bool> prepared_{false};
    std::atomic<bool> nonRealtime_{false};
    std::uint32_t sequence_{0};
    // Asleep once this many samples were silent, in and out, with nothing
    // played or changed: its host is not woken for that silence. Audio thread.
    static constexpr double sleepAfterSeconds = 10.0;
    std::int64_t quietSamples_{0};
    juce::MidiBuffer midiOut_;
    // The messages of the blocks the host was too late for, given with the next one. Audio thread only.
    std::array<daw::isolation::MidiEvent, 256> carried_{};
    int carriedCount_{0};
    std::atomic<bool> editorOpen_{false};

    std::shared_ptr<std::atomic<RemotePluginInstance*>> alive_;
};

} // namespace daw::engine::isolation
