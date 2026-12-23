// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_core/juce_core.h>

namespace daw::app::installed
{

// The application as the installer lays it out:
//
//   DAW IA.exe, uv.exe, licences.txt
//   python\       Python 3.12, python-build-standalone
//   services\     the services' sources and uv.lock; .venv is built there
//   cache-uv\     uv's cache, inside the application's folder
//   demo\         the demonstration project and its sounds
//
// When python\python.exe is beside the executable, every process the DAW
// starts is told so: uv (found beside the executable, where Windows looks
// first) installs with that Python and never downloads another, keeps its
// cache in cache-uv (on the same disk as .venv, so the two share their files
// by hard links and an uninstall takes both), reads the lock as it is, and
// leaves the development tools out. In the repository nothing changes.
//
// The folder of the shipped Python; empty when the application is not
// installed that way.
juce::File useShippedPython();

// The services' environment (services\.venv) built once, offline from cache-uv, on a thread of its own:
// « Brancher Claude » gives that Python to the Claude app, and without a key nothing
// else builds it. Nothing when it already imports daw_services.mcp. Installed only.
void prepareServices();

// « Les sons de Proof »: the drums the installer ships with the demonstration (demo\sons\batterie,
// made by Proof, free of rights), a place of the browser while it has none; empty when not installed.
juce::File shippedSounds();

} // namespace daw::app::installed
