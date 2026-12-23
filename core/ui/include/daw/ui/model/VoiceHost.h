// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_events/juce_events.h>

#include <string>
#include <vector>

namespace daw::ui
{

// The push-to-talk, as the Proof panel and the « Audio » window are
// allowed to see it: what the microphone hears, why a phrase is doubtful, and
// the few gestures around it. The microphone, the key read by Raw Input and
// the transcriber's process stop at the application.
//
// Nothing leaves by itself: a phrase, sure or
// doubtful, is laid in the field of the terminal's AI, and goes at the
// person's Entrée.
class VoiceHost : public juce::ChangeBroadcaster
{
public:
    enum class Stage
    {
        absent,       // not installed: the button offers to install it
        installing,   // progress() moves
        idle,         // ready to listen
        opening,      // the key is down, the microphone not yet heard
        listening,    // the microphone is heard: level() and elapsed() move
        transcribing, // released, the transcriber works
        failed        // message() says why
    };

    VoiceHost() = default;
    ~VoiceHost() override = default;
    VoiceHost(const VoiceHost&) = delete;
    VoiceHost& operator=(const VoiceHost&) = delete;
    VoiceHost(VoiceHost&&) = delete;
    VoiceHost& operator=(VoiceHost&&) = delete;

    [[nodiscard]] virtual Stage stage() const = 0;
    [[nodiscard]] virtual std::string message() const = 0; // French; the reasons of a doubt, a refusal
    [[nodiscard]] virtual float levelDb() const = 0;       // the microphone, last tenth of a second
    [[nodiscard]] virtual double elapsed() const = 0;      // seconds held
    [[nodiscard]] virtual double progress() const = 0;     // the install, 0 to 1
    // The button on the screen, held with the mouse.
    virtual void press() = 0;
    virtual void release() = 0;

    virtual void install() = 0;

    // The microphones of this machine, and the one used: a setting of the
    // machine, never of the project.
    struct Microphone
    {
        std::string name;
        bool bluetooth{false};
    };
    [[nodiscard]] virtual std::vector<Microphone> microphones() const = 0;
    [[nodiscard]] virtual std::string microphone() const = 0;
    virtual void chooseMicrophone(const std::string& name) = 0;
};

} // namespace daw::ui
