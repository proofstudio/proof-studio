// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "ApiKey.h"
#include "daw/domain/Tr.h"

#include <juce_core/juce_core.h>

namespace daw::app
{

// The RunPod key: Proof itself calls the remote singer's endpoint
// with it, and the sounds' (SoundService), each on a thread of its own. Read once at start from
// DAW_IA_RUNPOD_API_KEY, else RUNPOD_API_KEY (RunPod's own name); both are taken out of this
// process's environment at once, so no process it starts (the services, uv, the singer) inherits it. Else
// from Windows' vault: what a person pasted
// in Fichier > Génération > Clé de RunPod, an entry of its own, as the API key's. Held here, in memory: never
// in a file, never in daw.log, never in an argument of a process, never the copilot's.
class RunPodKey final
{
public:
    static constexpr const char* variable = "DAW_IA_RUNPOD_API_KEY";
    static constexpr const char* toolsVariable = "RUNPOD_API_KEY";
    static constexpr const char* defaultTarget = "DAW IA/runpod";

    // `readKey` false (a verification that did not ask for the remote singer): the variables are taken out
    // all the same, and neither they nor the vault are read. `target` names the vault's entry: a
    // verification has its own, never the person's.
    void load(bool readKey, juce::String target = defaultTarget)
    {
        target_ = std::move(target);
        const auto own = ApiKey::variableValue(variable).trim();
        const auto tools = ApiKey::variableValue(toolsVariable).trim();
        ApiKey::setVariable(variable, {});
        ApiKey::setVariable(toolsVariable, {});
        named_ = own.isNotEmpty() ? variable : tools.isNotEmpty() ? toolsVariable : nullptr;
        key_ = readKey ? (own.isNotEmpty() ? own : tools) : juce::String{};
        // The next Proof (another project) starts as this one did; a check that ignored it lends nothing (a
        // relaunched check is a full Proof that would wake the endpoint). A key of the vault is not lent:
        // the next Proof reads the vault itself.
        lent_ = key_;
        fromEnvironment_ = key_.isNotEmpty();
        if (readKey && key_.isEmpty())
            key_ = ApiKey::readVault(target_);
    }

    [[nodiscard]] const juce::String& held() const noexcept { return key_; }

    // The variable that gave the key held, nullptr when none did: it wins over a key pasted here.
    [[nodiscard]] const char* winningVariable() const noexcept { return fromEnvironment_ ? named_ : nullptr; }

    // Keeps `key` in the vault, and holds it unless a variable gave one at start.
    bool store(const juce::String& key, juce::String& error)
    {
        const auto trimmed = key.trim();
        if (trimmed.isEmpty())
        {
            error = tr("la clé est vide");
            return false;
        }
        if (!ApiKey::writeVault(target_, trimmed, error))
            return false;
        if (!fromEnvironment_)
            key_ = trimmed;
        return true;
    }

    // Removes the vault's key, and the key held unless a variable gave it.
    bool remove(juce::String& error)
    {
        if (!ApiKey::removeVault(target_, error))
            return false;
        if (!fromEnvironment_)
            key_.clear();
        return true;
    }

    // The vault's key, empty when there is none. For the box and the checks.
    [[nodiscard]] juce::String readVault() const { return ApiKey::readVault(target_); }

    // True when the entry is the person's, not a verification's own.
    [[nodiscard]] bool persons() const { return target_ == defaultTarget; }

    // The key a Proof started now would hold, read as load() reads it at start (this process's variables
    // are already out of its environment): a check that the pasted key survives a relaunch.
    [[nodiscard]] juce::String heldAtStart() const
    {
        RunPodKey fresh;
        fresh.load(true, target_);
        return fresh.held();
    }

    // Around the start of the process taking over from this one, as ApiKey::lendVariable.
    void lendVariable(bool lend) const
    {
        if (named_ != nullptr)
            ApiKey::setVariable(named_, lend ? lent_ : juce::String{});
    }

private:
    juce::String key_;
    juce::String lent_;
    juce::String target_{defaultTarget};
    const char* named_{nullptr};
    bool fromEnvironment_{false};
};

} // namespace daw::app
