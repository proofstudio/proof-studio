// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/BlobRef.h"
#include "daw/domain/Result.h"
#include "daw/domain/kit/Features.h"

#include <juce_events/juce_events.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace daw::ui
{

// The sounds Proof generates, as « Remplacer ce son » is
// allowed to see them: a machine setting that makes the row exist, a model that loads while the card is open
// and goes when it closes, one sound asked at a time and heard back as a file measured by kit::measure, the
// cache and the seeds of each phrase on the machine, never in the project. The process, its socket and the
// files stop at the application (daw-services sons).
class SoundHost : public juce::ChangeBroadcaster
{
public:
    enum class Stage
    {
        closed,   // no card asks: no process, no memory
        checking, // the weights' digests read, the first time (megabytes())
        loading,  // the model loads: 20 s warm, a minute cold
        ready,
        failed // why in status(); not again until the card opens again
    };

    struct Sound
    {
        std::string file; // the WAV in the cache, 32-bit float
        domain::kit::Features features;
        std::string phrase;
        int seed{0};
        int seconds{0};
        double renderSeconds{0.0}; // 0 from the cache
        bool fromCache{false};
    };
    using Arrived = std::function<void(domain::Result<Sound>)>;

    SoundHost() = default;
    ~SoundHost() override = default;
    SoundHost(const SoundHost&) = delete;
    SoundHost& operator=(const SoundHost&) = delete;
    SoundHost(SoundHost&&) = delete;
    SoundHost& operator=(SoundHost&&) = delete;

    // The machine setting (Fichier > Génération > Générer des sons): without it, the row does not exist.
    [[nodiscard]] virtual bool enabled() const = 0;
    virtual void setEnabled(bool on) = 0;
    // Why this machine cannot generate, in French (light mode, under 8 GB, no weights folder); empty when it
    // can.
    [[nodiscard]] virtual std::string refusal() const = 0;

    // A card opens with the row: the process starts and the model loads. A card closes: the process ends, the
    // sound in flight with it, its memory given back.
    virtual void open() = 0;
    virtual void close() = 0;
    [[nodiscard]] virtual Stage stage() const = 0;
    [[nodiscard]] virtual std::string status() const = 0; // French, one line; the failure when failed

    // One sound: from the cache when its key is there, else rendered. `arrived` is called once
    // on the message thread, later, never during ask(); one already handed over when cancel() or close() runs
    // still comes: the caller checks it is the one it asked. Returns what cancel() takes.
    virtual std::uint64_t ask(const std::string& phrase, int seconds, int seed, Arrived arrived) = 0;
    // The sound asked stops between two steps of its render; the model stays.
    virtual void cancel(std::uint64_t asked) = 0;
    // How far the render of `asked` is, 0 to 1, from the steps the model says: eight steps,
    // an eighth each. None before its first step, or once it is no longer asked.
    [[nodiscard]] virtual std::optional<double> doneOf(std::uint64_t asked) const = 0;

    // Where the last batch of a phrase started (3.5): a card reopened on the same words takes it up again.
    [[nodiscard]] virtual int firstSeed(const std::string& phrase) const = 0;
    virtual void setFirstSeed(const std::string& phrase, int seed) = 0;

    // What a sound kept is said to be in the group's provenance (3.6), stored by digest: the model, its
    // weights, the LoRA and its strength, the phrase, the seed, the seconds, the steps, the guidance, the
    // margin, the threads, the machine, the measures. Nothing when the store refuses.
    [[nodiscard]] virtual std::optional<domain::BlobRef> provenance(const Sound& sound) = 0;

    // The rented GPU: offered when a RunPod key and an endpoint are
    // there; chosen once by the first-send box (none before it answered), changed in Fichier > Génération;
    // remoteNow() while this card is on it. Without it, nothing leaves the machine.
    [[nodiscard]] virtual bool remoteOffered() const { return false; }
    [[nodiscard]] virtual std::optional<bool> remoteChosen() const { return std::nullopt; }
    virtual void chooseRemote(bool /*remote*/) {}
    [[nodiscard]] virtual bool remoteNow() const { return false; }
    // This machine renders no sound itself (the installed application, no model): the rented GPU only.
    [[nodiscard]] virtual bool remoteOnly() const { return false; }
};

} // namespace daw::ui
