// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/live/Router.h"
#include "daw/engine/AudioOutputKeeper.h"
#include "daw/engine/AudioService.h"
#include "daw/engine/AudioSettings.h"
#include "daw/engine/PluginCatalogue.h"

#include <tracktion_engine/tracktion_engine.h>

#include <functional>
#include <memory>

namespace daw::engine
{

// Owns the Tracktion Engine and the Edit. This is the only place in the whole
// project that constructs an Engine: the app asks this class, it does not build
// one itself.
//
// The Edit lives in memory and is never written to disk. Saving belongs
// to the versioning layer, which will persist the command journal, not an
// Edit file — the Edit is a projection, not the truth.
class EngineHost
{
public:
    // The engine's settings and the list of plugins live in
    // %APPDATA%\<applicationName>: the person's, kept from one session to the
    // next.
    explicit EngineHost(const juce::String& applicationName);

    // The same, kept in `settingsFolder` instead. A test run passes a
    // folder of its own: it never reads what an earlier run, an old copy of
    // the repository or the application left in %APPDATA%.
    EngineHost(const juce::String& applicationName, const juce::File& settingsFolder);

    // What the start says and decides while the card opens (the opening
    // window): the card about to be opened, by its name (empty while it is
    // not known); and, while Windows' audio service does not answer, whether
    // to wait on. Without it, the start waits 2 s, then goes without a card.
    struct Opening
    {
        std::function<void(const juce::String& card)> card;
        // Asked every quarter of a second past the first 2 s, with the time
        // waited; false starts the engine without a card, as.
        std::function<bool(double waitedMs)> keepWaiting;
    };

    // The same, Windows' audio service asked by `question`: a test gives
    // one that does not answer, and the engine starts without a card.
    EngineHost(const juce::String& applicationName,
               const juce::File& settingsFolder,
               AudioService::Question question,
               Opening opening = {});
    ~EngineHost();

    EngineHost(const EngineHost&) = delete;
    EngineHost& operator=(const EngineHost&) = delete;
    EngineHost(EngineHost&&) = delete;
    EngineHost& operator=(EngineHost&&) = delete;

    // Every VST3 or CLAP plugin created from now on runs in a process of its
    // own, `hostExecutable` (daw/engine/Isolation.h). Before the
    // project is projected; the application does it, a test may.
    void isolatePlugins(const juce::File& hostExecutable);

    [[nodiscard]] tracktion::Engine& engine() noexcept { return *engine_; }
    [[nodiscard]] tracktion::Edit& edit() noexcept { return *edit_; }

    // The plugins installed on this machine. This one really is machine state:
    // it outlives a project and it is never part of one.
    //
    // The content store used to live here too, and it does not any more: the
    // blobs of a project belong to the project folder, so the application owns
    // the store and hands it to the projector.
    [[nodiscard]] PluginCatalogue& catalogue() noexcept { return *catalogue_; }

    // The sound card, kept open for the whole session: a headset that
    // goes away hands the song to the default output of Windows, and gets it
    // back when it returns. See AudioOutputKeeper.h.
    [[nodiscard]] AudioOutputKeeper& output() noexcept { return *output_; }

    // The driver, the output and the buffer, as the « Audio » window chooses
    // them. See AudioSettings.h.
    [[nodiscard]] AudioSettings& audio() noexcept { return *audio_; }

    // %APPDATA%\<applicationName>: where the person's settings are kept.
    [[nodiscard]] static juce::File personalFolder(const juce::String& applicationName);

    // Where this machine's settings are kept: %APPDATA%\<applicationName>, or
    // the folder a verification or a test gave. The index of the samples
    // lives there too.
    [[nodiscard]] const juce::File& settingsFolder() const noexcept { return settingsFolder_; }

    // Where the notes played live go: the keys of the computer and of
    // a MIDI keyboard push into it, the projector binds each track's live
    // input to it. Made first and kept last: a track's plugin reads its
    // queue on the audio thread until the Edit is gone.
    [[nodiscard]] domain::live::Router& live() noexcept { return live_; }

    // True when a command line asks this process to be a plugin scanner rather
    // than the application. Call it first in main(): the child process must not
    // build an Engine, an Edit or a window.
    [[nodiscard]] static bool runAsPluginScannerIfAsked(const juce::String& commandLine);

    // The questions this process has put to Windows' audio service so far,
    // through JUCE (docs/correctifs/juce-wasapi-questions.patch).
    [[nodiscard]] static int serviceQuestions();

    // The card as it is open: the driver, the output and the input with their
    // channels, the rate, the buffer, and what the driver offers. Written at
    // each start: two builds open the same card the same way.
    [[nodiscard]] juce::String describeCard();

private:
    domain::live::Router live_;
    // Asked before the card is opened, at the start and by the keeper.
    AudioService service_;
    std::unique_ptr<tracktion::Engine> engine_;
    juce::File settingsFolder_;
    std::unique_ptr<tracktion::Edit> edit_;
    std::unique_ptr<PluginCatalogue> catalogue_;

    // Last, so the first to go: it listens to the engine's device manager.
    std::unique_ptr<AudioOutputKeeper> output_;

    // After the keeper, so gone before it: it tells the keeper what to keep.
    std::unique_ptr<AudioSettings> audio_;
};

} // namespace daw::engine
