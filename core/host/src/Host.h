// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "EditorWindow.h"
#include "daw/isolation/SharedBlock.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace daw::host
{

// One plugin, in a process of its own.
//
// Proof Studio launches this program through JUCE's ChildProcessCoordinator
// and drives it with the control messages of daw/isolation/Messages.h; the
// sound crosses the SharedBlock. When Proof goes, the pipe breaks and this
// process quits; when the plugin crashes, only this process goes.
//
// Three threads matter:
//   the pipe's    receives Proof's messages and hands them to the message thread
//   the message   loads the plugin, prepares it, its state, its window: the
//                 thread a plugin expects for all of that
//   the audio     waits for a block, processes it, wakes Proof; at
//                 THREAD_PRIORITY_TIME_CRITICAL, never MMCSS, whose throttling
//                 was measured as the 2 ms that lose blocks on a full processor
class Host final : public juce::ChildProcessWorker,
                   private juce::AudioProcessorListener,
                   private juce::AudioProcessorParameter::Listener,
                   private juce::AsyncUpdater,
                   private juce::Timer
{
public:
    Host();
    ~Host() override;

    void handleMessageFromCoordinator(const juce::MemoryBlock& bytes) override;
    void handleConnectionLost() override;

    // A key going to the plugin's window, seen before the plugin (the thread's
    // message hook): Proof's shortcuts go to Proof instead, unless the plugin
    // waits for text — a caret is shown.
    // True when the key is taken from the plugin.
    bool takeShortcut(unsigned message, std::uintptr_t virtualKey, std::intptr_t flags);

private:
    class AudioThread;
    class SharedPlayHead;

    void handle(const juce::ValueTree& request);
    juce::ValueTree load(const juce::ValueTree& request);
    void prepare(double rate, int frames);
    void release();
    void showEditor(const juce::ValueTree& request);
    void closeEditor();

    void send(const juce::ValueTree& message);
    void answer(const juce::ValueTree& request, juce::ValueTree reply);
    [[nodiscard]] juce::ValueTree programs();

    // The audio thread's work, on one block.
    void process(isolation::Block& block);

    // juce::AudioProcessorListener
    void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override {}
    void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails& details) override;

    // juce::AudioProcessorParameter::Listener: a knob moved in the plugin's
    // own window, on whatever thread the plugin says it.
    void parameterValueChanged(int index, float value) override;
    void parameterGestureChanged(int index, bool starting) override;

    // Sends what the listeners queued, on the message thread.
    void handleAsyncUpdate() override;

    // The copy of the state, at most once a second.
    void timerCallback() override;

    juce::AudioPluginFormatManager formats_;
    std::unique_ptr<juce::AudioPluginInstance> plugin_;
    std::unique_ptr<isolation::SharedBlock> shared_;
    std::unique_ptr<SharedPlayHead> head_;
    std::unique_ptr<AudioThread> audio_;
    std::unique_ptr<EditorWindow> editor_;
    juce::MidiBuffer midi_;

    // The value Proof last sent for each parameter: the plugin saying it back
    // is not a knob moved. Written by the audio thread, read by the plugin's.
    std::unique_ptr<std::atomic<float>[]> fromProof_;
    int parameterCount_{0};
    int latencySent_{0};

    struct Movement
    {
        int index;
        float value;
        int kind; // 0 value, 1 gesture begins, 2 gesture ends
    };
    juce::SpinLock movementsLock_;
    std::vector<Movement> movements_;
    std::atomic<bool> stateChanged_{false};
    std::atomic<int> latency_{0};
    std::atomic<bool> programsChanged_{false};
    std::array<bool, 256> shortcutsDown_{}; // the shortcuts taken, until their key comes up
    void* keyHook_{nullptr};

    JUCE_DECLARE_WEAK_REFERENCEABLE(Host)
};

} // namespace daw::host
