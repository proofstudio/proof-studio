// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "Installed.h"

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cstdlib>
#endif

namespace daw::app::installed
{

namespace
{

// The environment the processes this one starts inherit.
void setVariable(const char* name, const juce::String& value)
{
#if JUCE_WINDOWS
    SetEnvironmentVariableW(juce::String{name}.toWideCharPointer(), value.toWideCharPointer());
#else
    setenv(name, value.toRawUTF8(), 1);
#endif
}

} // namespace

juce::File useShippedPython()
{
    const auto folder =
        juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
    const auto python = folder.getChildFile("python");
    if (!python.getChildFile("python.exe").existsAsFile())
        return {};

    setVariable("UV_PYTHON", python.getChildFile("python.exe").getFullPathName());
    setVariable("UV_PYTHON_DOWNLOADS", "never");
    setVariable("UV_CACHE_DIR", folder.getChildFile("cache-uv").getFullPathName());
    setVariable("UV_FROZEN", "1");
    setVariable("UV_NO_DEV", "1");
    // A uv.toml of the person's must not change what installs.
    setVariable("UV_NO_CONFIG", "1");
    // The services are built from the shipped cache alone: otherwise uv asks the index again for
    // hatchling once its cached answer is a few minutes old, and fails without a network. Only
    // installing the voice or the separator goes online (--no-offline).
    setVariable("UV_OFFLINE", "1");
    return python;
}

void prepareServices()
{
    const auto folder =
        juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
    if (!folder.getChildFile("python").getChildFile("python.exe").existsAsFile())
        return;
    juce::Thread::launch(
        [folder]
        {
            const auto services = folder.getChildFile("services");
            const auto python =
                services.getChildFile(".venv").getChildFile("Scripts").getChildFile("python.exe");
            const auto runs = [](const juce::StringArray& command, int waitMs)
            {
                juce::ChildProcess process;
                return process.start(command, 0) && process.waitForProcessToFinish(waitMs) &&
                       process.getExitCode() == 0;
            };
            // python.exe comes first in a venv being built: the import says it is whole.
            if (python.existsAsFile() &&
                runs({python.getFullPathName(), "-c", "import daw_services.mcp"}, 60000))
                return;
            const auto built = runs({folder.getChildFile("uv.exe").getFullPathName(),
                                     "sync",
                                     "--inexact",
                                     "--project",
                                     services.getFullPathName()},
                                    300000);
            juce::Logger::writeToLog(built ? juce::String::fromUTF8("services : environnement prêt")
                                           : juce::String::fromUTF8("services : uv sync a échoué"));
        });
}

juce::File shippedSounds()
{
    const auto folder =
        juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
    // Installed only: beside a Python of its own, as useShippedPython tells it.
    if (!folder.getChildFile("python").getChildFile("python.exe").existsAsFile())
        return {};
    const auto sounds = folder.getChildFile("demo").getChildFile("sons").getChildFile("batterie");
    return sounds.isDirectory() ? sounds : juce::File{};
}

} // namespace daw::app::installed
