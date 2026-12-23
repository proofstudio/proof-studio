// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

// daw-plugin-host: one plugin, in a process of its own. Launched by
// Proof Studio only; run by hand, it finds no pipe and quits.

#include "Host.h"
#include "daw/domain/Tr.h"
#include "daw/isolation/Messages.h"

#include <DawWordsData.h>

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <cstdlib>

#include <windows.h>
#endif

namespace daw::host
{

class HostApplication final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return "daw-plugin-host"; }
    const juce::String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise(const juce::String& commandLine) override
    {
#if JUCE_WINDOWS
        // A plugin that crashes takes this process down at once, without the
        // dialog Windows would leave open in front of the person: Proof sees
        // the process gone and says so on the plugin's strip.
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
        SetUnhandledExceptionFilter(
            [](EXCEPTION_POINTERS*) -> LONG
            {
                TerminateProcess(GetCurrentProcess(), 3);
                return EXCEPTION_EXECUTE_HANDLER;
            });
        _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
        // The language of Proof, which started this process (Main.cpp, speak).
        if (juce::SystemStats::getEnvironmentVariable("DAW_IA_LANGUE", {}) == "en")
            setLanguage(Language::english,
                        {DawWordsData::anglais_txt, static_cast<std::size_t>(DawWordsData::anglais_txtSize)});
        host_ = std::make_unique<Host>();
        if (!host_->initialiseFromCommandLine(
                commandLine, isolation::message::commandLineId, isolation::message::pingTimeoutMs))
        {
            host_.reset();
            quit();
        }
    }

    void shutdown() override { host_.reset(); }
    void systemRequestedQuit() override { quit(); }
    void anotherInstanceStarted(const juce::String&) override {}

private:
    std::unique_ptr<Host> host_;
};

} // namespace daw::host

START_JUCE_APPLICATION(daw::host::HostApplication)
