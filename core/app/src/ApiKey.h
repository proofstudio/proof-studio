// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_core/juce_core.h>

namespace daw::app
{

// The Anthropic API key.
//
// Read first from DAW_IA_ANTHROPIC_API_KEY, as it was set when the process
// started. Else from Windows' credential vault
// (Credential Manager, a generic credential, kept for this Windows session on
// this machine and encrypted by Windows under it): what a person typed in
// Fichier > Clé d'API. Never in a file, never in daw.log, never in an
// argument of a process.
//
// The key is held in this process's memory, and handed to the copilot alone,
// on its socket once it has said who it is. The
// variable, when it was set, is taken out of this process's environment at
// start: no other process it starts (the voice, the stems, uv, the plugin
// scanner) inherits it.
class ApiKey final
{
public:
    static constexpr const char* variable = "DAW_IA_ANTHROPIC_API_KEY";

    enum class Source
    {
        none,
        environment, // the variable, set before this process started
        vault,       // typed in the application, kept by Windows
    };

    // `target` names the vault's entry: a verification uses its own, and
    // never reads, writes or removes the person's.
    explicit ApiKey(juce::String target = defaultTarget);

    // Once, at start: remembers whether the variable was set, and takes it
    // out of the environment; when it was not, reads the vault's key.
    // `readKey` false (a verification without --avec-cle): the
    // variable is taken out all the same, and no key is held.
    void load(bool readKey = true);

    // The variable was set, and load(false) ignored it.
    [[nodiscard]] bool ignoredVariable() const noexcept { return ignored_; }

    // The key held now, empty when there is none: what the copilot is given.
    [[nodiscard]] static juce::String held();

    // Around the start of the process taking over from this one (another
    // project): the variable this process started with, put back for it to
    // inherit, then taken out again. Nothing when the key came from the vault.
    void lendVariable(bool lend) const;

    [[nodiscard]] Source source() const noexcept { return source_; }
    [[nodiscard]] bool present() const noexcept { return source_ != Source::none; }

    // Keeps `key` in the vault and holds it. When the
    // variable was set at start, it still wins: said by `error`, and the
    // vault keeps the typed key for a start without the variable.
    bool store(const juce::String& key, juce::String& error);

    // Removes the vault's key, and the key held unless the variable set it.
    bool remove(juce::String& error);

    // The vault's key, empty when there is none. For the checks.
    [[nodiscard]] juce::String readVault() const;

    // True when the entry is the person's, not a verification's own.
    [[nodiscard]] bool persons() const { return target_ == defaultTarget; }

    // For a check only: this process forgets the variable it started with,
    // the way a machine without it would start.
    void forgetEnvironmentForTest();

    static constexpr const char* defaultTarget = "DAW IA/anthropic";

    // A variable of the environment Windows hands to the processes this one starts, read, and set (empty:
    // taken out). The RunPod key's too (RunPodKey).
    [[nodiscard]] static juce::String variableValue(const char* name);
    static void setVariable(const char* name, const juce::String& value);

    // Windows' vault, entry by entry: what the RunPod key shares with this one. Nothing here
    // holds a key: RunPodKey keeps its own, and never the copilot's.
    [[nodiscard]] static juce::String readVault(const juce::String& target);
    static bool writeVault(const juce::String& target, const juce::String& value, juce::String& error);
    static bool removeVault(const juce::String& target, juce::String& error);

private:
    static void hold(const juce::String& key);

    juce::String target_;
    Source source_{Source::none};
    bool fromEnvironment_{false};
    bool ignored_{false};
};

} // namespace daw::app
