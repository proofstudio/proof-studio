// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "EngineTestSupport.h"

#include <atomic>
#include <chrono>
#include <thread>

#include <doctest/doctest.h>

using namespace daw::domain;
using daw::testing::EngineHarness;

TEST_CASE("Windows' audio service silent at the start: no card until it answers, then the person's")
{
    // Settings with the card chosen (the « Audio » window writes one), and
    // settings with none (a new machine: Tracktion opens Windows' default and
    // writes nothing).
    bool chosen = false;
    SUBCASE("a card chosen")
    {
        chosen = true;
    }
    SUBCASE("no card ever chosen") {}
    const auto folder = daw::testing::engineSettingsFolder().getChildFile(chosen ? "choisie" : "aucune");
    const auto appName = juce::String{"daw_engine_tests"};

    // A first session: Tracktion opens Windows' default output, and no input
    // (nothing reads the engine's input).
    juce::String output;
    {
        daw::engine::EngineHost first{appName, folder};
        auto& devices = first.engine().getDeviceManager().deviceManager;
        REQUIRE(devices.getCurrentAudioDevice() != nullptr);
        output = devices.getAudioDeviceSetup().outputDeviceName;
        CHECK(devices.getAudioDeviceSetup().inputDeviceName.isEmpty());
        if (chosen)
            REQUIRE(devices.setAudioDeviceSetup(devices.getAudioDeviceSetup(), true).isEmpty());
        first.engine().getDeviceManager().saveSettings();
    }

    // The question outlives the session that asked it: what it waits on too.
    const auto silence = [](std::shared_ptr<std::atomic<bool>> answer)
    {
        return [answer]
        {
            while (!answer->load())
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
        };
    };

    // A session the service never answers: no card, and what Tracktion
    // writes then — no card — is not kept.
    {
        const auto answer = std::make_shared<std::atomic<bool>>(false);
        daw::engine::EngineHost host{appName, folder, silence(answer)};
        CHECK(host.engine().getDeviceManager().deviceManager.getCurrentAudioDevice() == nullptr);
        host.output().check();
        CHECK(host.engine().getDeviceManager().deviceManager.getCurrentAudioDevice() == nullptr);
        host.engine().getDeviceManager().saveSettings();
        answer->store(true);
    }

    // The next one is silent at its start, then answers: the person's card,
    // still without an input.
    const auto answer = std::make_shared<std::atomic<bool>>(false);
    daw::engine::EngineHost host{appName, folder, silence(answer)};
    auto& devices = host.engine().getDeviceManager().deviceManager;
    CHECK(devices.getCurrentAudioDevice() == nullptr);
    answer->store(true);
    for (int look = 0; look < 40 && devices.getCurrentAudioDevice() == nullptr; ++look)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        host.output().check();
    }
    REQUIRE(devices.getCurrentAudioDevice() != nullptr);
    CHECK(devices.getAudioDeviceSetup().outputDeviceName == output);
    CHECK(devices.getAudioDeviceSetup().inputDeviceName.isEmpty());
}

TEST_CASE("A card kept with an input, as an earlier Proof did: the same output opens, without the input")
{
    const auto folder = daw::testing::engineSettingsFolder().getChildFile("avec-entree");
    const auto appName = juce::String{"daw_engine_tests"};

    // Settings written as a Proof Studio in earlier versions wrote them: the output
    // and Windows' default input, both open.
    juce::String output;
    {
        daw::engine::EngineHost first{appName, folder};
        auto& devices = first.engine().getDeviceManager().deviceManager;
        auto* type = devices.getCurrentDeviceTypeObject();
        REQUIRE(type != nullptr);
        const auto inputs = type->getDeviceNames(true);
        REQUIRE(!inputs.isEmpty()); // a machine with a microphone: the case to prove
        auto setup = devices.getAudioDeviceSetup();
        setup.inputDeviceName = inputs[juce::jmax(0, type->getDefaultDeviceIndex(true))];
        setup.useDefaultInputChannels = true;
        REQUIRE(devices.setAudioDeviceSetup(setup, true).isEmpty());
        REQUIRE(devices.getAudioDeviceSetup().inputDeviceName.isNotEmpty());
        output = devices.getAudioDeviceSetup().outputDeviceName;
        first.engine().getDeviceManager().saveSettings();
    }

    daw::engine::EngineHost host{appName, folder};
    auto& devices = host.engine().getDeviceManager().deviceManager;
    REQUIRE(devices.getCurrentAudioDevice() != nullptr);
    CHECK(devices.getAudioDeviceSetup().outputDeviceName == output);
    CHECK(devices.getAudioDeviceSetup().inputDeviceName.isEmpty());
}

TEST_CASE("The engine has its outputs as soon as the host is constructed")
{
    EngineHarness harness;
    auto& deviceManager = harness.host.engine().getDeviceManager();

    // Tracktion builds its wave device list from an async update, so without an
    // explicit flush the list is still empty when the constructor returns. The
    // Edit then plays into nothing: the transport says it runs, and not a
    // single sample leaves the machine.
    CHECK(deviceManager.getNumWaveOutDevices() > 0);
    CHECK(deviceManager.getDefaultWaveOutDevice() != nullptr);
}

TEST_CASE(
    "No MIDI output is opened: Proof sends nothing there, and Windows' synth crashed a headset's arrival")
{
    EngineHarness harness;
    auto& deviceManager = harness.host.engine().getDeviceManager();
    // Tracktion lays its MIDI devices from a timer: the message loop runs until they are there.
    deviceManager.rescanMidiDeviceList();
    for (int waited = 0; waited < 100 && deviceManager.getNumMidiOutDevices() == 0; ++waited)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);

    // Windows always lists « Microsoft GS Wavetable Synth »: there is one to leave closed.
    REQUIRE(deviceManager.getNumMidiOutDevices() > 0);
    for (int index = 0; index < deviceManager.getNumMidiOutDevices(); ++index)
    {
        INFO(deviceManager.getMidiOutDevice(index)->getName());
        CHECK_FALSE(deviceManager.getMidiOutDevice(index)->isEnabled());
    }
}

TEST_CASE("Playing produces a playback context bound to an output")
{
    EngineHarness harness;

    const auto clipId = ClipId::generate();
    REQUIRE(harness.bus.execute(harness.createClip(clipId)).ok());
    REQUIRE(harness.bus.execute(EngineHarness::addNote(clipId, NoteId::generate(), 60)).ok());
    REQUIRE(harness.bus.execute(std::make_unique<TransportPlay>()).ok());

    CHECK(harness.host.edit().getTransport().isPlayContextActive());
    CHECK(harness.host.engine().getDeviceManager().getDefaultWaveOutDevice() != nullptr);
}
