// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/AudioOutputKeeper.h"
#include "daw/engine/AudioService.h"
#include "daw/engine/AudioSettings.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <algorithm>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>

#include <doctest/doctest.h>

namespace
{

// Two outputs that open without a card, and a default Windows would choose:
// what a machine shows when a headset or a sound card is plugged in. No
// audio thread: the keeper is judged by what it opens, not by what plays.
class FakeOutput final : public juce::AudioIODevice
{
public:
    FakeOutput(const juce::String& name,
               const juce::String& type,
               juce::Array<double> rates,
               int* refusals = nullptr,
               std::function<void()> opened = {})
        : juce::AudioIODevice(name, type)
        , rates_(std::move(rates))
        , refusals_(refusals)
        , opened_(std::move(opened))
    {
    }

    juce::StringArray getOutputChannelNames() override { return {"L", "R"}; }
    juce::StringArray getInputChannelNames() override { return {}; }
    juce::Array<double> getAvailableSampleRates() override { return rates_; }
    juce::Array<int> getAvailableBufferSizes() override { return {480}; }
    int getDefaultBufferSize() override { return 480; }
    juce::String open(const juce::BigInteger&, const juce::BigInteger&, double rate, int) override
    {
        if (refusals_ != nullptr)
        {
            ++*refusals_;
            return "Couldn't open the output device!";
        }
        open_ = true;
        rate_ = rate;
        if (opened_)
            opened_();
        return {};
    }
    juce::String getLastError() override { return {}; }
    void close() override
    {
        // A Bluetooth endpoint's teardown, slow in AudioSes.
        if (open_ && slowClose)
            juce::Thread::sleep(300);
        open_ = false;
    }
    bool slowClose{false};
    bool isOpen() override { return open_; }
    void start(juce::AudioIODeviceCallback*) override { playing_ = true; }
    void stop() override { playing_ = false; }
    bool isPlaying() override { return playing_; }
    int getCurrentBufferSizeSamples() override { return 480; }
    double getCurrentSampleRate() override { return rate_; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return 3; }
    juce::BigInteger getActiveInputChannels() const override { return 0; }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override { return 0; }

private:
    juce::Array<double> rates_;
    int* refusals_{nullptr};
    std::function<void()> opened_;
    double rate_{0.0};
    bool open_{false};
    bool playing_{false};
};

class FakeOutputs final : public juce::AudioIODeviceType
{
public:
    explicit FakeOutputs(const juce::String& type = "Fake", juce::Array<double> rates = {48000.0})
        : juce::AudioIODeviceType(type)
        , rates_(std::move(rates))
    {
    }

    void scanForDevices() override {}
    juce::StringArray getDeviceNames(bool wantInputNames) const override
    {
        if (wantInputNames)
            return {};
        auto shown = names;
        shown.addArray(extra);
        return shown;
    }
    int getDefaultDeviceIndex(bool) const override { return defaultIndex; }
    int getIndexOfDevice(juce::AudioIODevice* device, bool asInput) const override
    {
        return device == nullptr ? -1 : getDeviceNames(asInput).indexOf(device->getName());
    }
    bool hasSeparateInputsAndOutputs() const override { return true; }
    juce::AudioIODevice* createDevice(const juce::String& outputName, const juce::String&) override
    {
        if (!getDeviceNames(false).contains(outputName))
            return nullptr;
        // A hands-free output plays at 16 kHz.
        auto* output = new FakeOutput(
            outputName,
            getTypeName(),
            outputName.containsIgnoreCase("Hands-Free") ? juce::Array<double>{16000.0} : rates_,
            outputName == refused ? &refusals : nullptr,
            [this, outputName]
            {
                ++opens[outputName];
                if (outputName == changesListOnOpen)
                    // Later, as Windows' notification comes from another thread.
                    juce::MessageManager::callAsync([this] { listChanged(); });
            });
        output->slowClose = outputName == closesSlowly;
        return output;
    }

    // What Windows tells when its default output changes.
    void defaultChanged(int index)
    {
        defaultIndex = index;
        callDeviceChangeListeners();
    }

    // What Windows tells when an endpoint changes state: its list of outputs is not the same.
    void listChanged()
    {
        extra = extra.isEmpty() ? juce::StringArray{"Autre"} : juce::StringArray{};
        callDeviceChangeListeners();
    }

    juce::StringArray names{"Haut-parleurs", "Casque"};
    juce::StringArray extra;
    int defaultIndex{0};
    // How many times each output opened (a trial included).
    std::map<juce::String, int> opens;
    // An output whose opening changes what Windows lists.
    juce::String changesListOnOpen;
    // An output whose close takes 300 ms.
    juce::String closesSlowly;
    // An output Windows lists and that does not open: a Bluetooth headset's stereo output while the
    // headset is in hands-free.
    juce::String refused;
    int refusals{0};

private:
    juce::Array<double> rates_;
};

struct Machine
{
    Machine()
    {
        auto type = std::make_unique<FakeOutputs>();
        outputs = type.get();
        devices.addAudioDeviceType(std::move(type));
        devices.setCurrentAudioDeviceType("Fake", true);
        auto setup = devices.getAudioDeviceSetup();
        setup.outputDeviceName = "Haut-parleurs";
        REQUIRE(devices.setAudioDeviceSetup(setup, true).isEmpty());
    }

    [[nodiscard]] juce::String open() const
    {
        auto* device = devices.getCurrentAudioDevice();
        return device != nullptr ? device->getName() : juce::String{};
    }

    juce::AudioDeviceManager devices;
    FakeOutputs* outputs{nullptr};
};

} // namespace

TEST_CASE("Celle de Windows: the output follows Windows' default when it changes, a named one stays")
{
    Machine machine;
    daw::engine::AudioOutputKeeper keeper{machine.devices};
    REQUIRE(machine.open() == "Haut-parleurs");

    // Following Windows: a headset plugged in, Windows makes it the default.
    keeper.followWindows("Fake");
    CHECK(keeper.followsWindows());
    machine.outputs->defaultChanged(1);
    keeper.check();
    CHECK(machine.open() == "Casque");

    // And back when it goes.
    machine.outputs->defaultChanged(0);
    keeper.check();
    CHECK(machine.open() == "Haut-parleurs");

    // An output chosen by name stays, whatever Windows says.
    keeper.prefer("Fake", "Haut-parleurs");
    CHECK_FALSE(keeper.followsWindows());
    machine.outputs->defaultChanged(1);
    keeper.check();
    CHECK(machine.open() == "Haut-parleurs");
}

TEST_CASE("Windows' audio service: one question at a time, answered within the wait or not at all")
{
    std::mutex mutex;
    std::condition_variable released;
    bool release = false;
    daw::engine::AudioService service{[&]
                                      {
                                          std::unique_lock lock{mutex};
                                          released.wait(lock, [&] { return release; });
                                      }};

    // It does not answer: no, and no second question piled on the first.
    CHECK_FALSE(service.answers(50));
    CHECK_FALSE(service.answers(50));
    CHECK(service.asked() == 1);

    {
        const std::lock_guard lock{mutex};
        release = true;
    }
    released.notify_all();
    CHECK(service.answers(2000));
    // Just answered: not asked again.
    CHECK(service.answers(0));
    CHECK(service.asked() == 1);
}

TEST_CASE("Windows' audio service silent: the keeper opens nothing and says so once, then opens")
{
    Machine machine;
    daw::engine::AudioOutputKeeper keeper{machine.devices};
    juce::StringArray said;
    keeper.onChanged = [&said](const juce::String& what) { said.add(what); };
    bool answering = false;
    keeper.serviceAnswers = [&answering] { return answering; };
    int opensLater = 0;
    keeper.openWhenAnswered(
        [&]
        {
            ++opensLater;
            auto setup = machine.devices.getAudioDeviceSetup();
            setup.outputDeviceName = "Casque";
            REQUIRE(machine.devices.setAudioDeviceSetup(setup, true).isEmpty());
        });

    machine.devices.closeAudioDevice();
    keeper.check();
    keeper.check();
    CHECK(machine.open().isEmpty());
    CHECK(opensLater == 0);
    CHECK(said.joinIntoString("|") ==
          juce::String::fromUTF8("sortie perdue|le service audio de Windows ne répond pas, Proof réessaie"));

    // It answers: what was held back opens first, once.
    answering = true;
    keeper.check();
    CHECK(opensLater == 1);
    CHECK(machine.open() == "Casque");
    CHECK(said[said.size() - 1] == "sortie : Casque");
}

TEST_CASE("Windows' audio service silent: the 'Audio' window changes no card")
{
    Machine machine;
    daw::engine::AudioOutputKeeper keeper{machine.devices};
    daw::engine::AudioSettings audio{machine.devices, keeper, juce::File{}};
    bool answering = false;
    keeper.serviceAnswers = [&answering] { return answering; };

    CHECK_FALSE(audio.apply({"Fake", "Casque", 480}));
    CHECK(machine.open() == "Haut-parleurs");

    answering = true;
    CHECK(audio.apply({"Fake", "Casque", 480}));
    CHECK(machine.open() == "Casque");
}

TEST_CASE(
    "The 'Audio' window: another driver keeps the rate the card plays at, one left goes back to its own")
{
    // Windows mixes at 48 kHz; the exclusive mode offers 44.1 kHz as well,
    // which JUCE takes first when no rate is asked.
    Machine machine;
    machine.devices.addAudioDeviceType(
        std::make_unique<FakeOutputs>("Exclusif", juce::Array<double>{44100.0, 48000.0}));
    daw::engine::AudioOutputKeeper keeper{machine.devices};
    daw::engine::AudioSettings audio{machine.devices, keeper, juce::File{}};
    REQUIRE(machine.devices.getCurrentAudioDevice()->getCurrentSampleRate() == 48000.0);

    CHECK(audio.apply({"Exclusif", "Haut-parleurs", 480}));
    CHECK(machine.devices.getCurrentAudioDeviceType() == "Exclusif");
    CHECK(machine.devices.getCurrentAudioDevice()->getCurrentSampleRate() == 48000.0);

    // A driver left at its own rate goes back to it, not to the one just left.
    auto setup = machine.devices.getAudioDeviceSetup();
    setup.sampleRate = 44100.0;
    REQUIRE(machine.devices.setAudioDeviceSetup(setup, true).isEmpty());
    CHECK(audio.apply({"Fake", "Haut-parleurs", 480}));
    CHECK(machine.devices.getCurrentAudioDevice()->getCurrentSampleRate() == 48000.0);
    CHECK(audio.apply({"Exclusif", "Haut-parleurs", 480}));
    CHECK(machine.devices.getCurrentAudioDevice()->getCurrentSampleRate() == 44100.0);
}

TEST_CASE("A listed output that does not open: tried once, again when Windows' default changes")
{
    // The CI: Windows' default was the stereo output of a Bluetooth headset then in
    // hands-free. It was in the list and refused to open, 11 037 times in one pass, on the message
    // thread, with the speakers there all along.
    Machine machine;
    daw::engine::AudioOutputKeeper keeper{machine.devices};
    keeper.followWindows("Fake");
    machine.outputs->refused = "Casque";
    machine.outputs->defaultChanged(1);
    machine.devices.closeAudioDevice();

    juce::MessageManager::getInstance()->runDispatchLoopUntil(3500);

    CHECK(machine.open() == "Haut-parleurs");
    // Once: not once per change message, nor once per look.
    CHECK(machine.outputs->refusals == 1);

    // What Windows shows changes: the output is tried again, and it opens now.
    machine.outputs->refused = {};
    machine.outputs->defaultChanged(0);
    keeper.check();
    machine.outputs->defaultChanged(1);
    keeper.check();
    CHECK(machine.open() == "Casque");
    CHECK(machine.outputs->refusals == 1);
}

TEST_CASE("A start without a card, Windows' default refusing to open: tried once, another output opened")
{
    // As that CI started: « carte : aucune », then the keeper, which has no first output to go back to.
    Machine machine;
    machine.outputs->refused = "Casque";
    machine.outputs->defaultIndex = 1;
    machine.devices.closeAudioDevice();
    daw::engine::AudioOutputKeeper keeper{machine.devices};
    juce::StringArray said;
    keeper.onChanged = [&said](const juce::String& what) { said.add(what); };

    juce::MessageManager::getInstance()->runDispatchLoopUntil(3500);

    CHECK(machine.outputs->refusals == 1);
    // Another output rather than no sound, and said.
    CHECK(machine.open() == "Haut-parleurs");
    CHECK(said[said.size() - 1] ==
          juce::String::fromUTF8("« Casque » ne s'ouvre pas : le son sort sur « Haut-parleurs »"));

    // Said once: the fallback lost and reopened says what it always said (--verify-lecture reads it).
    machine.devices.closeAudioDevice();
    keeper.check();
    CHECK(machine.open() == "Haut-parleurs");
    CHECK(said[said.size() - 1] == "sortie : Haut-parleurs");
    CHECK(machine.outputs->refusals == 1);

    // The person chooses it in the « Audio » window: tried again.
    keeper.prefer("Fake", "Casque");
    machine.devices.closeAudioDevice();
    keeper.check();
    CHECK(machine.outputs->refusals == 2);
    CHECK(machine.open() == "Haut-parleurs");
}

TEST_CASE("Windows' refusing default tried again: the output that plays stays open, said once")
{
    // A Bluetooth headset in hands-free, its stereo output Windows' default: every change of what Windows
    // lists tries it again. JUCE closes the open card before it opens the next one, so each try cut the
    // speakers, said « sortie perdue » and opened them again.
    Machine machine;
    daw::engine::AudioOutputKeeper keeper{machine.devices};
    int lost = 0;
    keeper.onLost = [&lost] { ++lost; };
    juce::StringArray said;
    keeper.onChanged = [&said](const juce::String& what) { said.add(what); };
    machine.outputs->refused = "Casque";
    keeper.followWindows("Fake");
    machine.outputs->defaultChanged(1);
    keeper.check();
    for (int change = 0; change < 5; ++change)
    {
        machine.outputs->listChanged();
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
    }

    CHECK(machine.open() == "Haut-parleurs");
    CHECK(machine.outputs->opens["Haut-parleurs"] == 1);
    CHECK(lost == 0);
    CHECK(machine.outputs->refusals == 6);
    CHECK(said.joinIntoString("|") ==
          juce::String::fromUTF8("« Casque » ne s'ouvre pas : le son sort sur « Haut-parleurs »"));
}

TEST_CASE("A refused output, Windows showing nothing new: tried again later while another plays, then taken")
{
    // The headset back in stereo without Windows changing its list or its default:
    // it was taken back only with nothing open, because a try cut the output that played.
    Machine machine;
    daw::engine::AudioOutputKeeper keeper{machine.devices};
    keeper.retryRefusedAfterForTest(200.0);
    int lost = 0;
    keeper.onLost = [&lost] { ++lost; };
    machine.outputs->refused = "Casque";
    keeper.followWindows("Fake");
    machine.outputs->defaultChanged(1);
    keeper.check();
    REQUIRE(machine.open() == "Haut-parleurs");

    machine.outputs->refused = {};
    juce::MessageManager::getInstance()->runDispatchLoopUntil(1500);

    CHECK(machine.open() == "Casque");
    CHECK(machine.outputs->opens["Haut-parleurs"] == 1);
    CHECK(lost == 0);
}

TEST_CASE("A hands-free output whose opening changes Windows' list: opened once, not again and again")
{
    // If opening a headset's hands-free output changes the state of its stereo one, as Windows shows it,
    // each opening asked for the stereo one again, which closed the hands-free one to try it: a loop.
    Machine machine;
    machine.outputs->names = {"Casque Hands-Free", "Casque"};
    machine.outputs->defaultIndex = 1;
    machine.outputs->refused = "Casque";
    machine.outputs->changesListOnOpen = "Casque Hands-Free";
    machine.devices.closeAudioDevice();
    daw::engine::AudioOutputKeeper keeper{machine.devices};
    juce::StringArray said;
    keeper.onChanged = [&said](const juce::String& what) { said.add(what); };
    keeper.followWindows("Fake");

    juce::MessageManager::getInstance()->runDispatchLoopUntil(3500);

    CHECK(machine.open() == "Casque Hands-Free");
    CHECK(machine.outputs->opens["Casque Hands-Free"] == 1);
    // Once at the start, once after the hands-free one changed the list: never in a loop.
    CHECK(machine.outputs->refusals == 2);
    // Nothing else to take: the hands-free one, and the phone sound said once.
    const auto phone = juce::String::fromUTF8("le casque est en mains libres : son de téléphone. Ferme ce "
                                              "qui utilise son micro pour retrouver la stéréo.");
    CHECK(std::count(said.begin(), said.end(), phone) == 1);
}

TEST_CASE(
    "Windows' default refusing, a hands-free output listed first: the speakers taken, not the phone sound")
{
    // An output that sounds right before a headset's hands-free one,
    // whatever the order Windows lists them in.
    Machine machine;
    machine.outputs->names = {"Casque Hands-Free", "Haut-parleurs", "Casque"};
    machine.outputs->defaultIndex = 2;
    machine.outputs->refused = "Casque";
    machine.devices.closeAudioDevice();
    daw::engine::AudioOutputKeeper keeper{machine.devices};
    keeper.followWindows("Fake");

    juce::MessageManager::getInstance()->runDispatchLoopUntil(1500);

    CHECK(machine.open() == "Haut-parleurs");
    CHECK(machine.outputs->opens["Casque Hands-Free"] == 0);
}

TEST_CASE(
    "The same output refused in another driver: not tried again after the wait while the fallback plays")
{
    // The exclusive mode chosen, held by another application: the keeper plays the same endpoint in the
    // shared driver. That one cannot be tried aside (the endpoint is ours), so a timed retry would cut it
    // every time.
    juce::AudioDeviceManager devices;
    auto shared = std::make_unique<FakeOutputs>("Windows Audio");
    auto exclusive = std::make_unique<FakeOutputs>("Exclusif");
    auto* sharedOutputs = shared.get();
    exclusive->refused = "Haut-parleurs";
    devices.addAudioDeviceType(std::move(shared));
    devices.addAudioDeviceType(std::move(exclusive));
    devices.setCurrentAudioDeviceType("Windows Audio", true);
    auto setup = devices.getAudioDeviceSetup();
    setup.outputDeviceName = "Haut-parleurs";
    REQUIRE(devices.setAudioDeviceSetup(setup, true).isEmpty());
    daw::engine::AudioOutputKeeper keeper{devices};
    keeper.retryRefusedAfterForTest(200.0);

    keeper.prefer("Exclusif", "Haut-parleurs");
    keeper.check();
    juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
    REQUIRE(devices.getCurrentAudioDeviceType() == "Windows Audio");
    const auto opened = sharedOutputs->opens["Haut-parleurs"];

    juce::MessageManager::getInstance()->runDispatchLoopUntil(2500);

    CHECK(devices.getCurrentAudioDeviceType() == "Windows Audio");
    CHECK(sharedOutputs->opens["Haut-parleurs"] == opened);
}

TEST_CASE("A try aside whose close is slow, in the exclusive mode: the output that plays stays, nothing said")
{
    // In the exclusive mode, an endpoint slow to close still holds itself when the real opening comes, after
    // JUCE closed the output that plays.
    juce::AudioDeviceManager devices;
    auto type = std::make_unique<FakeOutputs>("Windows Audio (Exclusive Mode)");
    auto* outputs = type.get();
    outputs->closesSlowly = "Casque";
    devices.addAudioDeviceType(std::move(type));
    devices.setCurrentAudioDeviceType("Windows Audio (Exclusive Mode)", true);
    auto setup = devices.getAudioDeviceSetup();
    setup.outputDeviceName = "Haut-parleurs";
    REQUIRE(devices.setAudioDeviceSetup(setup, true).isEmpty());
    daw::engine::AudioOutputKeeper keeper{devices};
    int lost = 0;
    keeper.onLost = [&lost] { ++lost; };
    juce::StringArray said;
    keeper.onChanged = [&said](const juce::String& what) { said.add(what); };
    keeper.followWindows("Windows Audio (Exclusive Mode)");
    outputs->defaultChanged(1);
    keeper.check();

    CHECK(devices.getCurrentAudioDevice()->getName() == "Haut-parleurs");
    CHECK(outputs->opens["Haut-parleurs"] == 1);
    CHECK(lost == 0);
    CHECK(said.isEmpty());
}

TEST_CASE("A try aside whose close is slow, in the shared mode: the output is taken all the same")
{
    // A shared endpoint takes a second client: a headset whose teardown is always slow is not left aside for
    // good.
    Machine machine;
    machine.outputs->closesSlowly = "Casque";
    daw::engine::AudioOutputKeeper keeper{machine.devices};
    keeper.followWindows("Fake");
    machine.outputs->defaultChanged(1);
    keeper.check();

    CHECK(machine.open() == "Casque");
}
