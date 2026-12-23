// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_events/juce_events.h>

#include <functional>

namespace daw::ui
{

// The Mixer's « Tranches » view, an option of this machine:
// switched by Fichier > Affichage > Vue Tranches
// du Mixer; on by default and the view the Mixer opens in
// (the application loads it). Without it the Mixer has two
// views, the flux and the buses. How it is kept stops at the application.
class MixerStripsHost final : public juce::ChangeBroadcaster
{
public:
    [[nodiscard]] bool offered() const noexcept { return offered_; }
    void setOffered(bool offered)
    {
        if (offered_ == offered)
            return;
        offered_ = offered;
        if (onSwitched)
            onSwitched(offered);
        // The Mixer shows or hides its button now: the menu runs on the
        // message thread, and a verification reads the button right after.
        sendSynchronousChangeMessage();
    }

    // What the machine kept, at launch: no callback.
    void load(bool offered) noexcept { offered_ = offered; }

    std::function<void(bool offered)> onSwitched;

private:
    bool offered_{false};
};

} // namespace daw::ui
