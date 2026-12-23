// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "ProcessOutput.h"

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace daw::app
{

// The singer on this machine, kept loaded: one `daw-services chant --port`
// process, which loads its model once (over a minute on a laptop) and sings the phrases it is given one at a
// time, as the service of sounds does (SoundService); let go of keptLoadedMs after the last phrase, or with
// its owner. One JSON object a line on a local socket, both ways; every line the service says is heard on
// this object's thread.
class ChantProcess final : private juce::Thread, private juce::Timer
{
public:
    using Heard = std::function<void(const juce::var& event)>;

    static constexpr double keptLoadedMs = 5.0 * 60.0 * 1000.0;

    ChantProcess();
    ~ChantProcess() override;

    ChantProcess(const ChantProcess&) = delete;
    ChantProcess& operator=(const ChantProcess&) = delete;
    ChantProcess(ChantProcess&&) = delete;
    ChantProcess& operator=(ChantProcess&&) = delete;

    // Started for `command` (the Python and its arguments, without --port), unless it already runs for the
    // same one. The process is launched on this object's thread (579 ms on the message thread); one
    // that cannot start is heard as an error « gone ».
    void ensure(const juce::StringArray& command, Heard heard);
    // A line to the service: sent once it has called, kept until then.
    void send(const juce::String& line);
    // The model let go of keptLoadedMs from now unless a phrase comes first (message thread).
    void keepFromNow();
    void stop();
    [[nodiscard]] bool running() const;

private:
    void run() override;
    void timerCallback() override;

    mutable std::mutex mutex_; // guards everything below
    juce::StringArray command_;
    Heard heard_;
    std::unique_ptr<juce::StreamingSocket> listener_;
    std::unique_ptr<juce::StreamingSocket> connection_;
    std::unique_ptr<juce::ChildProcess> process_;
    std::unique_ptr<ProcessOutput> output_;
    std::uint32_t processId_{0};
    std::vector<juce::String> unsent_;
};

} // namespace daw::app
