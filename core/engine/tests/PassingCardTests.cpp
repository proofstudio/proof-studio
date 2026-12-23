// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "EngineTestSupport.h"
#include "daw/engine/AudioOutputKeeper.h"
#include "daw/engine/AudioSettings.h"
#include "daw/engine/PassingCard.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <functional>
#include <memory>
#include <string>

#include <doctest/doctest.h>

namespace
{

using daw::engine::PassingCardType;

constexpr const char* typeName = PassingCardType::typeName;
constexpr const char* outputName = PassingCardType::outputName;

// The device manager on the card alone: no driver of the machine is created, the test is the same on
// every machine.
PassingCardType& openOn(juce::AudioDeviceManager& devices)
{
    auto card = std::make_unique<PassingCardType>();
    auto& kept = *card;
    devices.addAudioDeviceType(std::move(card));
    kept.appear();
    devices.setCurrentAudioDeviceType(typeName, false);
    auto setup = devices.getAudioDeviceSetup();
    setup.outputDeviceName = outputName;
    setup.inputDeviceName = {};
    REQUIRE(devices.setAudioDeviceSetup(setup, false).isEmpty());
    REQUIRE(devices.getCurrentAudioDevice() != nullptr);
    return kept;
}

bool within(double ms, const std::function<bool()>& done)
{
    const auto until = juce::Time::getMillisecondCounterHiRes() + ms;
    while (!done())
    {
        if (juce::Time::getMillisecondCounterHiRes() > until)
            return false;
        juce::Thread::sleep(5);
    }
    return true;
}

} // namespace

TEST_CASE("passing card: it plays, and the device manager hears it leave")
{
    juce::AudioDeviceManager devices;
    auto& card = openOn(devices);
    CHECK(within(2000.0, [&card] { return card.blocks() >= 20; }));

    card.leave();
    CHECK(devices.getCurrentAudioDevice() == nullptr);
    CHECK(card.getDeviceNames(false).isEmpty());
    const auto played = card.blocks();
    juce::Thread::sleep(100);
    CHECK(card.blocks() == played);
}

// --verify-audio's song never moved on the card (« still not playing after 3002 ms »): the Edit must play
// on it as on a card of Windows.
TEST_CASE("passing card: an Edit plays on it")
{
    // As --verify-audio opens it: through the keeper and the « Audio » window's settings.
    daw::testing::EngineHarness harness;
    auto owned = std::make_unique<PassingCardType>();
    auto& card = *owned;
    harness.host.output().addTypeForTest(std::move(owned));
    card.appear();
    REQUIRE(harness.host.audio().apply({typeName, {}, 480, true}));
    // The card opens when the keeper is answered, and Tracktion settles on it after: a play asked in
    // between is stopped by it. Played once the card plays, as a person who switched the output.
    for (int waited = 0; card.blocks() < 10 && waited < 3000; waited += 20)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
    harness.host.engine().getDeviceManager().dispatchPendingUpdates();

    const auto clipId = daw::domain::ClipId::generate();
    REQUIRE(harness.bus.execute(harness.createClip(clipId)).ok());
    REQUIRE(harness.bus.execute(std::make_unique<daw::domain::TransportPlay>()).ok());
    juce::MessageManager::getInstance()->runDispatchLoopUntil(1000);

    const auto& transport = harness.host.edit().getTransport();
    auto& tracktionDevices = harness.host.engine().getDeviceManager();
    const auto* out = tracktionDevices.getDefaultWaveOutDevice();
    INFO("blocs joués : " << card.blocks() << ", position : " << transport.getPosition().inSeconds()
                          << " s, bloc " << tracktionDevices.getBlockSize() << ", sorties "
                          << tracktionDevices.getNumWaveOutDevices() << ", défaut "
                          << (out != nullptr ? out->getName().toStdString() : std::string("aucune"))
                          << ", contexte " << (transport.getCurrentPlaybackContext() != nullptr));
    CHECK(card.blocks() > 50);
    CHECK(transport.isPlaying());
    CHECK(transport.getPosition().inSeconds() > 0.5);
}

// The freeze of a Bluetooth headset: the close of a card that went never came back, and JUCE closed
// it on the message thread. Held here 2 s by the card itself: the device manager must not wait for it.
TEST_CASE("passing card: a close held by its driver does not hold the device manager's thread")
{
    juce::AudioDeviceManager devices;
    auto& card = openOn(devices);
    REQUIRE(within(2000.0, [&card] { return card.blocks() >= 5; }));

    card.holdClose(2000);
    const auto from = juce::Time::getMillisecondCounterHiRes();
    card.leave();
    const auto leftMs = juce::Time::getMillisecondCounterHiRes() - from;
    CHECK(devices.getCurrentAudioDevice() == nullptr);
    CHECK(leftMs < 250.0);

    // The held close ends on its own, elsewhere.
    CHECK(within(4000.0, [&card] { return card.closesWaiting() == 0; }));
}
