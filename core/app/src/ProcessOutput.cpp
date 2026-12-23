// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "ProcessOutput.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"

#include <juce_core/juce_core.h>

#include <algorithm>
#include <string>

namespace daw::app
{
namespace
{

// How often the wait for a service's call looks whether its process is still there.
constexpr int callLookMs = 200;
// What is left to read once the process has ended: its last words reach the reader.
constexpr int lastWordsMs = 300;

} // namespace

ProcessOutput::ProcessOutput(juce::ChildProcess& process, std::function<void(const juce::String&)> line)
    : juce::Thread{"Proof sortie d'un service"}
    , process_{process}
    , line_{std::move(line)}
{
    startThread(juce::Thread::Priority::low);
}

ProcessOutput::~ProcessOutput()
{
    // The read returns once the process its owner has killed is gone and the pipe is empty; a child it left
    // behind that still writes (the launcher of a venv's python) would hold it: the reader stops at the next
    // byte, 2 s at most.
    stopThread(2000);
}

juce::String ProcessOutput::lastLine() const
{
    const std::scoped_lock hold{lock_};
    return last_;
}

void ProcessOutput::run()
{
    // One byte at a time: on Windows, juce::ChildProcess::readProcessOutput returns only once the buffer it
    // was given is full or the process is gone (StemSeparation).
    std::string pending;
    char byte = 0;
    const auto said = [this](const std::string& text)
    {
        const auto line = juce::String::fromUTF8(text.c_str()).trim();
        if (line.isEmpty())
            return;
        {
            const std::scoped_lock hold{lock_};
            last_ = line;
        }
        if (line_)
            line_(line);
    };
    while (!threadShouldExit() && process_.readProcessOutput(&byte, 1) == 1)
    {
        if (byte == '\n' || byte == '\r')
        {
            said(pending);
            pending.clear();
        }
        else
            pending.push_back(byte);
    }
    said(pending);
}

bool ProcessOutput::waitForCall(juce::StreamingSocket& listener,
                                const juce::ChildProcess& process,
                                int timeoutMs,
                                const std::function<bool()>& stop)
{
    for (int waited = 0; waited < timeoutMs; waited += callLookMs)
    {
        if (listener.waitUntilReady(true, callLookMs) > 0)
            return true;
        if ((stop && stop()) || !process.isRunning())
            return false;
    }
    return false;
}

juce::String ProcessOutput::endedBeforeCall(const juce::String& what) const
{
    juce::Thread::sleep(lastWordsMs);
    const auto last = lastLine();
    return tr("{1} s'est arrêté avant de se connecter{2}",
              what,
              (last.isEmpty() ? tr(", sans rien dire.") : juce::String{domain::colon()} + last));
}

} // namespace daw::app
