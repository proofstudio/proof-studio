// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/AudioOutputKeeper.h"

#include "daw/domain/Tr.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#if JUCE_WINDOWS
#include <objbase.h>
#endif

namespace juce
{
// Defined by docs/correctifs/juce-fermeture-carte.patch: the closes still running, which the device
// manager waits for at the application's end.
extern std::atomic<int> audioDevicesClosing;
} // namespace juce

namespace daw::engine
{
namespace
{

constexpr int lookEveryMs = 1000;

// The last resort when a card goes: the shared driver opens whatever the
// exclusive one could not take.
const juce::String sharedType{"Windows Audio"};

} // namespace

AudioOutputKeeper::AudioOutputKeeper(juce::AudioDeviceManager& devices)
    : devices_(devices)
{
    if (auto* device = devices_.getCurrentAudioDevice(); device != nullptr)
    {
        preferred_ = device->getName();
        typeName_ = device->getTypeName();
    }
    else
    {
        typeName_ = devices_.getCurrentAudioDeviceType();
    }
    devices_.addChangeListener(this);
    startTimer(lookEveryMs);
}

AudioOutputKeeper::~AudioOutputKeeper()
{
    stopTimer();
    devices_.removeChangeListener(this);
}

juce::String AudioOutputKeeper::outputName() const
{
    auto* device = devices_.getCurrentAudioDevice();
    return device != nullptr ? device->getName() : juce::String{};
}

void AudioOutputKeeper::prefer(const juce::String& type, const juce::String& name)
{
    typeName_ = type;
    preferred_ = name;
    following_ = false;
    // The person's choice is tried, whatever it refused before.
    refused_.clear();
    refusedName_.clear();
    // Not the one that refused: the « Audio » window going back to it after a failed change would say it
    // again.
    if (name != toldRefused_)
        toldRefused_.clear();
}

void AudioOutputKeeper::followWindows(const juce::String& type)
{
    typeName_ = type;
    following_ = true;
    if (const auto wanted = windowsDefault(type); wanted.isNotEmpty())
        preferred_ = wanted;
}

void AudioOutputKeeper::windowsDefaultForTest(const juce::String& name)
{
    defaultForTest_ = name;
}

void AudioOutputKeeper::loseOutputForTest()
{
    devices_.closeAudioDevice();
}

void AudioOutputKeeper::moveOutputForTest(const juce::String& type, const juce::String& name)
{
    // As the driver does on its own: the device changed under the keeper, which opened nothing.
    const juce::ScopedValueSetter<bool> guard{opening_, true};
    devices_.setCurrentAudioDeviceType(type, true);
    auto setup = devices_.getAudioDeviceSetup();
    setup.outputDeviceName = name;
    static_cast<void>(devices_.setAudioDeviceSetup(setup, true));
}

void AudioOutputKeeper::addTypeForTest(std::unique_ptr<juce::AudioIODeviceType> type)
{
    devices_.addAudioDeviceType(std::move(type));
}

void AudioOutputKeeper::refuseTypeForTest(const juce::String& type)
{
    refusedType_ = type;
}

void AudioOutputKeeper::changeListenerCallback(juce::ChangeBroadcaster*)
{
    check();
}

void AudioOutputKeeper::timerCallback()
{
    check();
}

void AudioOutputKeeper::check()
{
    // Opening a device sends change messages of its own.
    if (opening_)
        return;

    // Also while another output plays, when it was tried aside: such a try does not cut the
    // output that plays, and a headset back in stereo without Windows changing its list is taken back.
    if (!refused_.isEmpty() && (outputsShown() != shownAtRefusal_ ||
                                ((outputName().isEmpty() || refusedAside_) &&
                                 juce::Time::getMillisecondCounterHiRes() - refusedAtMs_ > retryRefusedMs_)))
    {
        refused_.clear();
        refusedName_.clear();
    }

    const auto current = outputName();
    if (current.isEmpty())
    {
        if (!lost_)
        {
            lost_ = true;
            if (onLost)
                onLost();
            say(tr("sortie perdue"));
        }
        if (!serviceAnswered())
            return;

        // The person's setup, held back while the service did not answer.
        if (openLater_)
        {
            const auto openLater = std::exchange(openLater_, {});
            {
                const juce::ScopedValueSetter<bool> guard{opening_, true};
                openLater();
            }
            if (const auto opened = outputName(); opened.isNotEmpty())
            {
                lost_ = false;
                say(tr("sortie : {1}", opened));
                return;
            }
        }

        // The first one if it is there, the default of Windows in its driver
        // otherwise, the shared driver's default last.
        std::vector<std::pair<juce::String, juce::String>> candidates{
            {typeName_, preferred_},
            {typeName_, windowsDefault(typeName_)},
            {sharedType, windowsDefault(sharedType)}};
        // Past these three, when one refused to open: any
        // other output of these two drivers, rather than a Proof without sound. The list grows while it
        // is walked, by index.
        for (std::size_t index = 0; index < candidates.size(); ++index)
        {
            const auto [type, name] = candidates[index];
            if (name.isNotEmpty() && available(type, name) && open(type, name))
            {
                lost_ = false;
                ++reopened_;
                // Said once per refusal: a later loss of this output says « sortie : … » as before.
                const auto refusedName = std::exchange(refusedName_, {});
                if (refusedName.isNotEmpty() && name != refusedName && refusedName != toldRefused_)
                {
                    toldRefused_ = refusedName;
                    say(refusalSentence(refusedName, name));
                }
                else
                {
                    say(tr("sortie : {1}", name));
                }
                return;
            }
            if (index == 2 && !refused_.isEmpty())
            {
                // A headset's hands-free output last, after every output that sounds right.
                std::vector<std::pair<juce::String, juce::String>> phones;
                for (auto* other : devices_.getAvailableDeviceTypes())
                {
                    if (other != nullptr &&
                        (other->getTypeName() == typeName_ || other->getTypeName() == sharedType))
                        for (const auto& output : other->getDeviceNames(false))
                            (phoneQuality(other->getTypeName(), output) ? phones : candidates)
                                .emplace_back(other->getTypeName(), output);
                }
                candidates.insert(candidates.end(), phones.begin(), phones.end());
            }
        }
        return;
    }

    if (preferred_.isEmpty())
        preferred_ = current;

    // The driver went to another output by itself: a Bluetooth headset switched off, and
    // JUCE's shared device fell back on Windows' default without this keeper opening anything. The sound
    // came back on the speakers after twelve seconds and nothing said so, on the screen or in the log.
    if (known_.isNotEmpty() && current != known_)
        say(tr("sortie : {1}", current));
    known_ = current;
    tellPhone();

    // Following Windows: its default changed, the sound goes there.
    if (following_)
    {
        const auto wanted = windowsDefault(typeName_);
        if (wanted.isNotEmpty() && (wanted != current || devices_.getCurrentAudioDeviceType() != typeName_) &&
            available(typeName_, wanted) && serviceAnswered() && open(typeName_, wanted))
        {
            preferred_ = wanted;
            say(tr("sortie : {1}, celle de Windows", wanted));
            return;
        }
        tellRefusal(current);
        return;
    }

    // On a fallback, and the first one is back.
    const auto currentType = devices_.getCurrentAudioDeviceType();
    if ((current != preferred_ || currentType != typeName_) && available(typeName_, preferred_) &&
        serviceAnswered() && open(typeName_, preferred_))
    {
        ++reopened_;
        say(tr("sortie : {1}", preferred_));
        return;
    }
    tellRefusal(current);
}

void AudioOutputKeeper::tellRefusal(const juce::String& playing)
{
    // Tried while a card plays and refused: said once, not at each change of Windows' list.
    const auto refusedName = std::exchange(refusedName_, {});
    if (refusedName.isEmpty() || refusedName == toldRefused_ || refusedName == playing)
        return;
    toldRefused_ = refusedName;
    say(refusalSentence(refusedName, playing));
}

// A Bluetooth headset's hands-free profile plays at 16 kHz (mSBC) or 8 kHz (CVSD); no card meant for music
// does.
constexpr double phoneRateMost = 16000.0;

bool AudioOutputKeeper::phoneQuality(const juce::String& typeName, const juce::String& name) const
{
    // Making an ASIO device loads its driver, seconds sometimes; no headset plays through ASIO.
    if (typeName == "ASIO")
        return false;
    for (auto* type : devices_.getAvailableDeviceTypes())
    {
        if (type == nullptr || type->getTypeName() != typeName)
            continue;
        const std::unique_ptr<juce::AudioIODevice> device{type->createDevice(name, {})};
        if (device == nullptr)
            return false;
        const auto rates = device->getAvailableSampleRates();
        return !rates.isEmpty() && *std::max_element(rates.begin(), rates.end()) <= phoneRateMost;
    }
    return false;
}

void AudioOutputKeeper::tellPhone()
{
    auto* device = devices_.getCurrentAudioDevice();
    if (device == nullptr || toldPhone_.contains(device->getName()))
        return;
    if (const auto rate = device->getCurrentSampleRate(); rate <= 0.0 || rate > phoneRateMost)
        return;
    toldPhone_.add(device->getName());
    say(tr("le casque est en mains libres : son de téléphone. Ferme ce qui utilise son "
           "micro pour retrouver la stéréo."));
}

juce::String AudioOutputKeeper::refusalSentence(const juce::String& refused, const juce::String& playing)
{
    return tr("« {1} » ne s'ouvre pas : le son sort sur « {2} »", refused, playing);
}

bool AudioOutputKeeper::serviceAnswered()
{
    if (!serviceAnswers || serviceAnswers())
    {
        waitingService_ = false;
        return true;
    }
    if (!waitingService_)
    {
        waitingService_ = true;
        say(tr("le service audio de Windows ne répond pas, Proof réessaie"));
    }
    return false;
}

bool AudioOutputKeeper::available(const juce::String& typeName, const juce::String& name) const
{
    if (refusedType_.isNotEmpty() && typeName == refusedType_)
        return false;
    if (refused_.contains(typeName + " / " + name))
        return false;
    for (auto* type : devices_.getAvailableDeviceTypes())
    {
        if (type != nullptr && type->getTypeName() == typeName)
            return type->getDeviceNames(false).contains(name);
    }
    return false;
}

juce::String AudioOutputKeeper::windowsDefault(const juce::String& typeName) const
{
    if (defaultForTest_.isNotEmpty() && typeName == typeName_)
        return defaultForTest_;
    for (auto* type : devices_.getAvailableDeviceTypes())
    {
        if (type == nullptr || type->getTypeName() != typeName)
            continue;
        const auto names = type->getDeviceNames(false);
        const auto index = type->getDefaultDeviceIndex(false);
        return juce::isPositiveAndBelow(index, names.size()) ? names[index] : juce::String{};
    }
    return {};
}

bool AudioOutputKeeper::open(const juce::String& typeName, const juce::String& name)
{
    const juce::ScopedValueSetter<bool> guard{opening_, true};

    // A card that plays stays open while another is only tried: JUCE closes the open device
    // before it opens the next one, so each refusal cut the sound, at every change of Windows' list.
    const auto triedFrom = juce::Time::getMillisecondCounterHiRes();
    if (const auto aside =
            tryAside(typeName, name, inputFor(typeName, devices_.getAudioDeviceSetup().inputDeviceName));
        aside == Aside::refused || aside == Aside::slow)
    {
        const auto took = juce::String(juce::Time::getMillisecondCounterHiRes() - triedFrom, 1);
        juce::Logger::writeToLog(
            juce::String::fromUTF8("audio: « ") + name +
            (aside == Aside::refused
                 ? juce::String::fromUTF8(" » ne s'ouvre pas, essayée à part en ") + took +
                       juce::String::fromUTF8(" ms : la sortie ouverte reste")
                 : juce::String::fromUTF8(" » essayée à part, sa fermeture dépasse 100 ms : la "
                                          "sortie ouverte reste, réessayée plus tard")));
        refuse(typeName, name);
        refusedAside_ = true;
        // It opened: nothing to tell the person.
        if (aside == Aside::slow)
            refusedName_.clear();
        return false;
    }

    if (devices_.getCurrentAudioDeviceType() != typeName)
        devices_.setCurrentAudioDeviceType(typeName, false);

    auto setup = devices_.getAudioDeviceSetup();
    setup.outputDeviceName = name;
    setup.inputDeviceName = inputFor(typeName, setup.inputDeviceName);

    const auto from = juce::Time::getMillisecondCounterHiRes();
    const auto error = devices_.setAudioDeviceSetup(setup, true);
    // Timed: this open is on the message thread.
    juce::Logger::writeToLog(juce::String::fromUTF8("audio: « ") + name +
                             juce::String::fromUTF8(" » essayée en ") +
                             juce::String(juce::Time::getMillisecondCounterHiRes() - from, 1) +
                             juce::String::fromUTF8(" ms sur le fil des messages"));
    if (error.isNotEmpty())
    {
        juce::Logger::writeToLog(juce::String::fromUTF8("audio: « ") + name +
                                 juce::String::fromUTF8(" » ne s'ouvre pas : ") + error);
        refuse(typeName, name);
        return false;
    }
    if (outputName() != name)
    {
        juce::Logger::writeToLog(juce::String::fromUTF8("audio: « ") + name +
                                 juce::String::fromUTF8(" » demandée, une autre sortie ouverte"));
        refuse(typeName, name);
        return false;
    }
    return true;
}

juce::String AudioOutputKeeper::inputFor(const juce::String& typeName, const juce::String& input) const
{
    // A headset's microphone goes with the headset: an input that is not
    // there any more would fail the whole setup.
    for (auto* type : devices_.getAvailableDeviceTypes())
    {
        if (type != nullptr && type->getTypeName() == typeName && !type->getDeviceNames(true).contains(input))
            return {};
    }
    return input;
}

AudioOutputKeeper::Aside AudioOutputKeeper::tryAside(const juce::String& typeName,
                                                     const juce::String& name,
                                                     const juce::String& input) const
{
    auto* current = devices_.getCurrentAudioDevice();
    // Nothing plays: nothing to keep. The same endpoint in another driver (the exclusive mode coming back
    // from the shared one) would refuse while this one holds it. ASIO opens one driver at a time.
    if (current == nullptr || current->getName() == name || typeName == "ASIO")
        return Aside::notTried;

    for (auto* type : devices_.getAvailableDeviceTypes())
    {
        if (type == nullptr || type->getTypeName() != typeName)
            continue;
        std::shared_ptr<juce::AudioIODevice> trial{type->createDevice(name, input)};
        if (trial == nullptr)
            return Aside::refused;
        // One channel: a hands-free output has only one. The input the real opening will ask for, too.
        juce::BigInteger first;
        first.setBit(0);
        const auto rates = trial->getAvailableSampleRates();
        const auto error = trial->open(input.isNotEmpty() ? first : juce::BigInteger{},
                                       first,
                                       rates.isEmpty() ? 0.0 : rates[0],
                                       trial->getDefaultBufferSize());

        // Closed elsewhere, as JUCE closes a device here (docs/correctifs/juce-fermeture-carte.patch): a
        // Bluetooth endpoint's close once never came back. Waited 100 ms, then left to finish alone; then
        // destroyed on the message thread, a WASAPI device being an AsyncUpdater.
        auto done = std::make_shared<juce::WaitableEvent>(true);
        juce::audioDevicesClosing.fetch_add(1, std::memory_order_acq_rel);
        std::thread{[trial = std::move(trial), done]() mutable
                    {
#if JUCE_WINDOWS
                        const auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
#endif
                        trial->close();
#if JUCE_WINDOWS
                        if (SUCCEEDED(com))
                            CoUninitialize();
#endif
                        juce::audioDevicesClosing.fetch_sub(1, std::memory_order_acq_rel);
                        done->signal();
                        juce::MessageManager::callAsync([trial = std::move(trial)] {});
                    }}
            .detach();
        if (!error.isEmpty())
            return Aside::refused;
        // Still closing: in the exclusive mode it holds the endpoint, and the real opening would be refused
        // after JUCE closed the output that plays. A shared endpoint takes a second client: a headset whose
        // teardown is always slow is still taken.
        if (done->wait(100) || !typeName.containsIgnoreCase("Exclusive"))
            return Aside::opens;
        return Aside::slow;
    }
    return Aside::refused;
}

juce::String AudioOutputKeeper::outputsShown() const
{
    juce::String shown{defaultForTest_};
    for (auto* type : devices_.getAvailableDeviceTypes())
    {
        if (type != nullptr)
            shown << " ; " << type->getTypeName() << ":" << type->getDefaultDeviceIndex(false) << ":"
                  << type->getDeviceNames(false).joinIntoString("|");
    }
    return shown;
}

void AudioOutputKeeper::refuse(const juce::String& typeName, const juce::String& name)
{
    refused_.addIfNotAlreadyThere(typeName + " / " + name);
    refusedAside_ = false;
    refusedName_ = name;
    shownAtRefusal_ = outputsShown();
    refusedAtMs_ = juce::Time::getMillisecondCounterHiRes();
}

void AudioOutputKeeper::say(const juce::String& what)
{
    juce::Logger::writeToLog("audio: " + what);
    // What is open as this is said: an output this keeper opened is not said twice.
    known_ = outputName();
    // The refused output opened at last: a later refusal of it is said again.
    if (known_ == toldRefused_)
        toldRefused_.clear();
    if (onChanged)
        onChanged(what);
}

} // namespace daw::engine
