// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_core/juce_core.h>

#include <functional>
#include <mutex>

namespace daw::app
{

// What a service's process says on its output and its errors, read on a thread of its own so that its pipe
// never fills, its last line kept: a service that dies
// before it connects says why, in the journal and on its card, instead of « ne s'est pas connecté » after 30
// s.
//
// The process is started with wantStdOut | wantStdErr and outlives this reader: its owner kills it, then lets
// go of the reader (which stops at its next byte, 2 s at most), then of the process.
class ProcessOutput final : private juce::Thread
{
public:
    // `line`, when given, hears each line on the reader's thread: the journal.
    ProcessOutput(juce::ChildProcess& process, std::function<void(const juce::String&)> line = {});
    ~ProcessOutput() override;

    ProcessOutput(const ProcessOutput&) = delete;
    ProcessOutput& operator=(const ProcessOutput&) = delete;

    // The last line it said that was not empty. Any thread.
    [[nodiscard]] juce::String lastLine() const;

    // The service's call, waited for at most `timeoutMs`; given up sooner when its process ends, or when
    // `stop` says so. True when a connection is there to accept.
    [[nodiscard]] static bool waitForCall(juce::StreamingSocket& listener,
                                          const juce::ChildProcess& process,
                                          int timeoutMs,
                                          const std::function<bool()>& stop);

    // What a service that ended before calling says: « <what> s'est arrêté avant de se connecter : <its last
    // line> », or « … sans rien dire ».
    [[nodiscard]] juce::String endedBeforeCall(const juce::String& what) const;

private:
    void run() override;

    juce::ChildProcess& process_;
    std::function<void(const juce::String&)> line_;
    mutable std::mutex lock_;
    juce::String last_;
};

} // namespace daw::app
