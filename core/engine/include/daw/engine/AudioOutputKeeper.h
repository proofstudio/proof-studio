// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <tracktion_engine/tracktion_engine.h>

#include <functional>
#include <memory>

namespace daw::engine
{

// Keeps a sound card open for as long as the application runs.
//
// A silent playback was this: the output — a Bluetooth
// headset — went away during the session. JUCE closes a device that has gone
// and tries the one it remembers, and when that fails it leaves no device
// open at all; from then on it reopens nothing, not even when a card comes
// back, because it only looks again while a device is open. The transport
// went on "playing" for minutes without a single block reaching the speakers.
//
// What it does instead, the way every other application of the machine does:
//   - no device open: the first one if it is there, the default output of
//     Windows in the same driver otherwise, the shared « Windows Audio »
//     last — a headset lost in exclusive mode must not leave the machine
//     silent —, tried again every second until one opens;
//   - a fallback open and the first one back: back to the first one.
// The first one is the output the session started on, until the « Audio »
// window chooses another: the person's choice is what it comes back to.
// The song is not stopped: Tracktion restarts its playback on the new device.
// Every change goes to the log and to onChanged, which the screen shows.
//
// The message thread only.
class AudioOutputKeeper final : private juce::ChangeListener, private juce::Timer
{
public:
    explicit AudioOutputKeeper(juce::AudioDeviceManager& devices);
    ~AudioOutputKeeper() override;

    AudioOutputKeeper(const AudioOutputKeeper&) = delete;
    AudioOutputKeeper& operator=(const AudioOutputKeeper&) = delete;
    AudioOutputKeeper(AudioOutputKeeper&&) = delete;
    AudioOutputKeeper& operator=(AudioOutputKeeper&&) = delete;

    // The output now open, empty when there is none.
    [[nodiscard]] juce::String outputName() const;

    // The output it goes back to, and in which driver: the one the session
    // started on, or the one the « Audio » window chose.
    [[nodiscard]] const juce::String& preferredName() const noexcept { return preferred_; }
    [[nodiscard]] const juce::String& preferredType() const noexcept { return typeName_; }

    // The « Audio » window's choice becomes the first one. Said before
    // the device is opened: a change message arriving after the opening must
    // not take the card back to the old one. A named output stops following
    // Windows.
    void prefer(const juce::String& type, const juce::String& name);

    // « Celle de Windows »:
    // the output follows the default output of Windows in
    // `type`, during playback too — a headset plugged in, the sound goes
    // there. JUCE rescans the outputs when Windows says its default changed,
    // and sends the change this keeper listens to.
    void followWindows(const juce::String& type);
    [[nodiscard]] bool followsWindows() const noexcept { return following_; }
    // The default output of Windows in a driver, empty when it has none.
    [[nodiscard]] juce::String windowsDefault(const juce::String& type) const;

    // What the keeper takes for the default of Windows, made on purpose: for
    // --verify-audio, a change of the default output simulated. Empty gives
    // Windows' own back.
    void windowsDefaultForTest(const juce::String& name);

    // How many times an output was reopened after being lost, or given back.
    [[nodiscard]] int reopenCount() const noexcept { return reopened_; }

    // Said once per change: « sortie perdue », « sortie : Haut-parleurs », « "Casque" ne s'ouvre pas : le
    // son sort sur "Haut-parleurs" ».
    std::function<void(const juce::String& what)> onChanged;

    // Told once when the output is lost, before onChanged: what plays live
    // is silenced there, so that no note is left sounding when a card
    // opens again.
    std::function<void()> onLost;

    // Asked before any card is opened: opening one while Windows' audio
    // service does not answer stops the message thread until it does. While
    // it says no, nothing is opened, and « le service audio de Windows ne
    // répond pas » is said once. Unset, every look may open (a test).
    std::function<bool()> serviceAnswers;

    // What to open first, once, when the service answers: the person's
    // setup, held back when the session started without a card.
    void openWhenAnswered(std::function<void()> open) { openLater_ = std::move(open); }

    // What a lost card leaves behind, made on purpose: the device closed the
    // way JUCE closes one that has gone. For --verify-lecture; the next look,
    // within a second, must reopen it.
    void loseOutputForTest();
    // Another output opened behind the keeper's back, as a driver falling back by itself.
    void moveOutputForTest(const juce::String& type, const juce::String& name);

    // A driver that no longer opens anything, made on purpose: the
    // keeper takes it for gone until it is given back with an empty name.
    // For --verify-audio: an exclusive card lost, the exclusive driver gone
    // with it, must fall back on the shared driver, and come back after.
    void refuseTypeForTest(const juce::String& type);

    // A driver of the verification's own, among the device manager's: --verify-audio's card
    // that comes and goes (PassingCardType).
    void addTypeForTest(std::unique_ptr<juce::AudioIODeviceType> type);

    // How long a refused output is put aside when Windows shows nothing new, made short for a test.
    static constexpr double retryRefusedMs = 30000.0;
    void retryRefusedAfterForTest(double ms) noexcept { retryRefusedMs_ = ms; }

    // Looks now rather than at the next tick.
    void check();

private:
    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void timerCallback() override;

    [[nodiscard]] bool available(const juce::String& type, const juce::String& name) const;
    [[nodiscard]] bool serviceAnswered();
    bool open(const juce::String& type, const juce::String& name);
    void say(const juce::String& what);
    // Every driver's outputs and default, as one string: what Windows shows.
    [[nodiscard]] juce::String outputsShown() const;
    void refuse(const juce::String& type, const juce::String& name);
    // `name` tried on a device of its own while another output plays. Not tried when nothing
    // plays, when it is the same endpoint in another driver, or with ASIO: the real opening decides then.
    // Slow: it opened, but its close outlived the wait and may still hold the endpoint.
    enum class Aside
    {
        notTried,
        opens,
        refused,
        slow
    };
    [[nodiscard]] Aside
    tryAside(const juce::String& type, const juce::String& name, const juce::String& input) const;
    // The input a setup keeps in `type`: none when it is not there any more.
    [[nodiscard]] juce::String inputFor(const juce::String& type, const juce::String& input) const;
    void tellRefusal(const juce::String& playing);
    // A headset's hands-free output: 16 kHz at most, or one channel. Asked of a device made, never opened.
    [[nodiscard]] bool phoneQuality(const juce::String& type, const juce::String& name) const;
    // The output open is one: said once.
    void tellPhone();
    [[nodiscard]] static juce::String refusalSentence(const juce::String& refused,
                                                      const juce::String& playing);

    juce::AudioDeviceManager& devices_;
    juce::String preferred_;
    juce::String typeName_;
    bool lost_{false};
    // The output last seen open: one that changes without this keeper opening it is said.
    juce::String known_;
    bool opening_{false};
    bool waitingService_{false};
    std::function<void()> openLater_;
    int reopened_{0};
    juce::String refusedType_;
    // Outputs Windows lists and that did not open (a Bluetooth headset's stereo output
    // while the headset is in hands-free). A failed opening sends a change message, which tried the same
    // output again at once: 11 037 times in one pass, on the message thread. Put aside until what Windows
    // shows changes, the person chooses one, or, with nothing open, thirty seconds have passed.
    juce::StringArray refused_;
    // The last one that refused, until it is said once: « "X" ne s'ouvre pas : le son sort sur "Y" ».
    juce::String refusedName_;
    // The last refusal said, not said again until that output opens or the person chooses one.
    juce::String toldRefused_;
    juce::String shownAtRefusal_;
    double refusedAtMs_{0.0};
    // Then tried again, on a device of its own while another output plays.
    double retryRefusedMs_{retryRefusedMs};
    // The last refusal came from a try aside: retrying it after the wait cuts nothing.
    bool refusedAside_{false};
    // Phone-quality outputs already said (a headset in hands-free), once each for the session.
    juce::StringArray toldPhone_;
    bool following_{false};
    juce::String defaultForTest_;
};

} // namespace daw::engine
