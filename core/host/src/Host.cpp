// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "Host.h"

#include "daw/domain/Tr.h"
#include "daw/engine/ClapPluginFormat.h"
#include "daw/isolation/Messages.h"

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <cmath>
#include <cstring>
#include <utility>

namespace daw::host
{

namespace message = isolation::message;

namespace
{

#if JUCE_WINDOWS
Host* hookedHost = nullptr;

// Every message the window thread takes, before it is translated and
// dispatched: a shortcut taken is turned into nothing.
LRESULT CALLBACK seeKeys(int code, WPARAM removed, LPARAM data)
{
    if (code == HC_ACTION && removed == PM_REMOVE && hookedHost != nullptr)
    {
        auto* message = reinterpret_cast<MSG*>(data);
        if (hookedHost->takeShortcut(message->message, message->wParam, message->lParam))
            message->message = WM_NULL;
    }
    return CallNextHookEx(nullptr, code, removed, data);
}
#endif

} // namespace

// The playhead Proof wrote in the block, read by the plugin on the audio thread.
class Host::SharedPlayHead final : public juce::AudioPlayHead
{
public:
    void set(const isolation::PlayHead& head) noexcept { head_ = head; }

    [[nodiscard]] juce::Optional<PositionInfo> getPosition() const override
    {
        using Flags = isolation::PlayHead::Flags;
        if ((head_.flags & Flags::valid) == 0)
            return {};
        PositionInfo info;
        info.setIsPlaying((head_.flags & Flags::playing) != 0);
        info.setIsRecording((head_.flags & Flags::recording) != 0);
        info.setIsLooping((head_.flags & Flags::looping) != 0);
        if ((head_.flags & Flags::hasTempo) != 0)
            info.setBpm(head_.bpm);
        info.setTimeInSamples(head_.samples);
        info.setTimeInSeconds(head_.seconds);
        info.setPpqPosition(head_.ppq);
        if ((head_.flags & Flags::hasBars) != 0)
            info.setPpqPositionOfLastBarStart(head_.ppqOfLastBar);
        if ((head_.flags & Flags::hasSignature) != 0)
            info.setTimeSignature(juce::AudioPlayHead::TimeSignature{head_.numerator, head_.denominator});
        if ((head_.flags & Flags::looping) != 0)
            info.setLoopPoints(juce::AudioPlayHead::LoopPoints{head_.loopStartPpq, head_.loopEndPpq});
        return info;
    }

private:
    isolation::PlayHead head_{};
};

// Waits for a block, processes it, wakes Proof.
class Host::AudioThread final : public juce::Thread
{
public:
    AudioThread(Host& host, isolation::SharedBlock& shared)
        : juce::Thread("Proof hote audio")
        , host_(host)
        , shared_(shared)
    {
    }

    ~AudioThread() override
    {
        signalThreadShouldExit();
        stopThread(2000);
    }

    void run() override
    {
#if JUCE_WINDOWS
        // Not MMCSS: under a full processor its throttling held a woken thread
        // 2 ms in a hundred.
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
#endif
        auto& block = shared_.block();
        while (!threadShouldExit())
        {
            if (!shared_.waitForRequest(100))
                continue;
            const auto wanted = block.request.load(std::memory_order_acquire);
            if (wanted == isolation::stopRequest)
                return;
            if (wanted == block.done.load(std::memory_order_relaxed))
                continue; // a wake for a block already answered
            host_.process(block);
            block.done.store(wanted, std::memory_order_release);
            shared_.wakeProof();
        }
    }

private:
    Host& host_;
    isolation::SharedBlock& shared_;
};

Host::Host()
{
    formats_.addFormat(std::make_unique<juce::VST3PluginFormat>());
    formats_.addFormat(std::make_unique<engine::ClapPluginFormat>());
    movements_.reserve(4096);
#if JUCE_WINDOWS
    // On the message thread, where the plugin's window lives.
    hookedHost = this;
    keyHook_ = SetWindowsHookExW(WH_GETMESSAGE, seeKeys, nullptr, GetCurrentThreadId());
#endif
}

Host::~Host()
{
#if JUCE_WINDOWS
    if (keyHook_ != nullptr)
        UnhookWindowsHookEx(static_cast<HHOOK>(keyHook_));
    hookedHost = nullptr;
#endif
    stopTimer();
    cancelPendingUpdate();
    editor_.reset();
    audio_.reset();
    if (plugin_ != nullptr)
    {
        plugin_->removeListener(this);
        for (auto* parameter : plugin_->getParameters())
            parameter->removeListener(this);
        plugin_->releaseResources();
        plugin_.reset();
    }
    shared_.reset();
}

void Host::handleMessageFromCoordinator(const juce::MemoryBlock& bytes)
{
    // The pipe's thread: everything a plugin is asked goes to the message thread.
    auto request = message::decode(bytes);
    if (!request.isValid())
        return;
    juce::MessageManager::callAsync(
        [weak = juce::WeakReference<Host>(this), request]
        {
            if (auto* host = weak.get())
                host->handle(request);
        });
}

void Host::handleConnectionLost()
{
    // Proof is gone: so is the reason to run.
    juce::MessageManager::callAsync([] { juce::JUCEApplicationBase::quit(); });
}

void Host::send(const juce::ValueTree& message)
{
    static_cast<void>(sendMessageToCoordinator(message::encode(message)));
}

void Host::answer(const juce::ValueTree& request, juce::ValueTree reply)
{
    if (!reply.hasProperty(message::ok))
        reply.setProperty(message::ok, true, nullptr);
    reply.setProperty(message::id, request[message::id], nullptr);
    send(reply);
}

void Host::handle(const juce::ValueTree& request)
{
    const auto type = request.getType();
    juce::ValueTree reply{message::reply};

    if (type == message::load)
    {
        answer(request, load(request));
        return;
    }
    if (plugin_ == nullptr)
    {
        reply.setProperty(message::ok, false, nullptr);
        reply.setProperty(message::error, "aucun plugin", nullptr);
        answer(request, reply);
        return;
    }

    if (type == message::prepare)
    {
        prepare(static_cast<double>(request[message::rate]), static_cast<int>(request[message::frames]));
        reply.setProperty(message::samples, plugin_->getLatencySamples(), nullptr);
        reply.setProperty(message::tail, plugin_->getTailLengthSeconds(), nullptr);
    }
    else if (type == message::release)
        release();
    else if (type == message::realtime)
        plugin_->setNonRealtime(!static_cast<bool>(request[message::on]));
    else if (type == message::getState)
    {
        juce::MemoryBlock data;
        plugin_->getStateInformation(data);
        reply.setProperty(message::data, juce::var(data), nullptr);
    }
    else if (type == message::setState)
    {
        if (const auto* data = request[message::data].getBinaryData(); data != nullptr)
            plugin_->setStateInformation(data->getData(), static_cast<int>(data->getSize()));
    }
    else if (type == message::program)
        plugin_->setCurrentProgram(static_cast<int>(request[message::index]));
    else if (type == message::text)
    {
        const auto index = static_cast<int>(request[message::index]);
        const auto& parameters = plugin_->getParameters();
        if (juce::isPositiveAndBelow(index, parameters.size()))
            reply.setProperty(message::text,
                              parameters[index]->getText(static_cast<float>(request[message::value]), 64),
                              nullptr);
    }
    else if (type == message::showEditor)
        showEditor(request);
    else if (type == message::closeEditor)
        closeEditor();
    else if (type == message::bypassed)
    {
        // The switch in the window's bar, as Proof keeps it.
        if (editor_ != nullptr)
            editor_->setBypassed(static_cast<bool>(request[message::on]));
        return;
    }
    else
        return;

    answer(request, reply);
}

juce::ValueTree Host::load(const juce::ValueTree& request)
{
    juce::ValueTree reply{message::reply};
    auto fail = [&reply](const juce::String& why)
    {
        reply.setProperty(message::ok, false, nullptr);
        reply.setProperty(message::error, why, nullptr);
        return reply;
    };

    if (plugin_ != nullptr)
        return fail(juce::String{tr("un plugin est déjà chargé")});

    juce::PluginDescription description;
    const auto xml = juce::parseXML(request[message::description].toString());
    if (xml == nullptr || !description.loadFromXml(*xml))
        return fail(juce::String{tr("description illisible")});

    shared_ = isolation::SharedBlock::open(request[message::block].toString());
    if (shared_ == nullptr)
        return fail(juce::String{tr("mémoire partagée introuvable")});

    juce::String error;
    plugin_ = formats_.createPluginInstance(description, 44100.0, 512, error);
    if (plugin_ == nullptr)
        return fail(error.isNotEmpty() ? error : juce::String{tr("le plugin ne se charge pas")});

    // What Tracktion asks of a plugin it hosts itself (ExternalPlugin).
    plugin_->enableAllBuses();
    head_ = std::make_unique<SharedPlayHead>();
    plugin_->setPlayHead(head_.get());
    plugin_->addListener(this);

    const auto& parameters = plugin_->getParameters();
    parameterCount_ = parameters.size();
    fromProof_ =
        std::make_unique<std::atomic<float>[]>(static_cast<std::size_t>(juce::jmax(1, parameterCount_)));
    for (int index = 0; index < parameterCount_; ++index)
    {
        auto* parameter = parameters[index];
        fromProof_[static_cast<std::size_t>(index)].store(-1.0f, std::memory_order_relaxed);
        parameter->addListener(this);

        juce::ValueTree entry{message::param};
        if (const auto* hosted = dynamic_cast<const juce::HostedAudioProcessorParameter*>(parameter))
            entry.setProperty(message::paramId, hosted->getParameterID(), nullptr);
        else
            entry.setProperty(message::paramId, juce::String(index), nullptr);
        entry.setProperty(message::name, parameter->getName(256), nullptr);
        entry.setProperty(message::label, parameter->getLabel(), nullptr);
        entry.setProperty(message::defaultValue, parameter->getDefaultValue(), nullptr);
        entry.setProperty(message::value, parameter->getValue(), nullptr);
        entry.setProperty(message::steps, parameter->getNumSteps(), nullptr);
        entry.setProperty(message::discrete, parameter->isDiscrete(), nullptr);
        entry.setProperty(message::boolean, parameter->isBoolean(), nullptr);
        entry.setProperty(message::automatable, parameter->isAutomatable(), nullptr);
        reply.appendChild(entry, nullptr);
    }

    for (const auto isInput : {true, false})
    {
        for (int index = 0; index < plugin_->getBusCount(isInput); ++index)
        {
            const auto* bus = plugin_->getBus(isInput, index);
            juce::ValueTree entry{message::bus};
            entry.setProperty(message::input, isInput, nullptr);
            entry.setProperty(message::name, bus->getName(), nullptr);
            entry.setProperty(message::channels, bus->getNumberOfChannels(), nullptr);
            reply.appendChild(entry, nullptr);
        }
    }

    shared_->block().hostProcess.store(static_cast<std::uint32_t>(
#if JUCE_WINDOWS
                                           GetCurrentProcessId()
#else
                                           0
#endif
                                               ),
                                       std::memory_order_release);

    reply.setProperty(message::name, plugin_->getName(), nullptr);
    reply.setProperty(message::acceptsMidi, plugin_->acceptsMidi(), nullptr);
    reply.setProperty(message::producesMidi, plugin_->producesMidi(), nullptr);
    reply.setProperty(message::midiEffect, plugin_->isMidiEffect(), nullptr);
    reply.setProperty(message::hasEditor, plugin_->hasEditor(), nullptr);
    reply.setProperty(message::tail, plugin_->getTailLengthSeconds(), nullptr);
    reply.setProperty(message::samples, plugin_->getLatencySamples(), nullptr);
    reply.appendChild(programs(), nullptr);
    latencySent_ = plugin_->getLatencySamples();
    latency_.store(latencySent_, std::memory_order_relaxed);

    startTimer(1000);
    return reply;
}

juce::ValueTree Host::programs()
{
    juce::ValueTree list{message::programs};
    const auto count = juce::jmin(plugin_->getNumPrograms(), 512);
    juce::Array<juce::var> names;
    for (int index = 0; index < count; ++index)
        names.add(plugin_->getProgramName(index));
    list.setProperty(message::current, plugin_->getCurrentProgram(), nullptr);
    list.setProperty(message::names, names, nullptr);
    return list;
}

void Host::prepare(double rate, int frames)
{
    audio_.reset();
    plugin_->prepareToPlay(rate, juce::jlimit(1, isolation::maxFrames, frames));
    midi_.ensureSize(static_cast<std::size_t>(isolation::maxMidi) * 16u);
    latencySent_ = plugin_->getLatencySamples();
    latency_.store(latencySent_, std::memory_order_relaxed);
    audio_ = std::make_unique<AudioThread>(*this, *shared_);
    audio_->startThread();
}

void Host::release()
{
    audio_.reset();
    plugin_->releaseResources();
}

void Host::process(isolation::Block& block)
{
    const juce::ScopedLock lock(plugin_->getCallbackLock());

    const auto& parameters = plugin_->getParameters();
    for (int index = 0; index < juce::jmin(block.changes, isolation::maxChanges); ++index)
    {
        const auto& change = block.changeList[index];
        if (!juce::isPositiveAndBelow(change.index, parameters.size()))
            continue;
        fromProof_[static_cast<std::size_t>(change.index)].store(change.value, std::memory_order_relaxed);
        parameters[change.index]->setValue(change.value);
    }

    const auto frames = juce::jlimit(0, isolation::maxFrames, block.frames);
    const auto channels = juce::jlimit(0, isolation::maxChannels, block.channels);
    float* pointers[isolation::maxChannels]{};
    for (int channel = 0; channel < channels; ++channel)
        pointers[channel] = block.audio[channel];
    juce::AudioBuffer<float> buffer(pointers, channels, frames); // the shared memory itself, no copy

    midi_.clear();
    for (int index = 0; index < juce::jmin(block.midiIn, isolation::maxMidi); ++index)
    {
        const auto& event = block.midiInEvents[index];
        if (event.size > 0 && event.size <= sizeof(event.bytes) && frames > 0)
            midi_.addEvent(
                event.bytes, event.size, juce::jlimit(0, frames - 1, static_cast<int>(event.sample)));
    }
    head_->set(block.head);

    if (frames > 0)
    {
        if (plugin_->isSuspended())
            buffer.clear();
        else if (block.bypassed != 0)
            plugin_->processBlockBypassed(buffer, midi_);
        else
            plugin_->processBlock(buffer, midi_);
    }

    int count = 0;
    for (const auto metadata : midi_)
    {
        if (count >= isolation::maxMidi)
            break;
        auto& event = block.midiOutEvents[count];
        if (metadata.numBytes <= 0 || metadata.numBytes > static_cast<int>(sizeof(event.bytes)))
            continue;
        event.sample = metadata.samplePosition;
        event.size = static_cast<std::uint16_t>(metadata.numBytes);
        std::memcpy(event.bytes, metadata.data, static_cast<std::size_t>(metadata.numBytes));
        ++count;
    }
    block.midiOut = count;
}

void Host::showEditor(const juce::ValueTree& request)
{
    if (editor_ != nullptr)
    {
        editor_->toFront(true);
        return;
    }
    if (!plugin_->hasEditor())
        return;
    editor_ =
        std::make_unique<EditorWindow>(*plugin_,
                                       static_cast<juce::int64>(request[message::owner]),
                                       static_cast<bool>(request[message::software]),
                                       request.getChildWithName(message::frame),
                                       [weak = juce::WeakReference<Host>(this)]
                                       {
                                           // Not from inside the window's own callback: it is the window
                                           // going.
                                           juce::MessageManager::callAsync(
                                               [weak]
                                               {
                                                   if (auto* host = weak.get())
                                                   {
                                                       host->closeEditor();
                                                       host->send(juce::ValueTree{message::editorClosed});
                                                   }
                                               });
                                       });
    // The switch in its bar asks Proof, which keeps the state and answers with « bypassed ».
    editor_->onBypass = [weak = juce::WeakReference<Host>(this)]
    {
        if (auto* host = weak.get())
            host->send(juce::ValueTree{message::bypass});
    };
}

void Host::closeEditor()
{
    editor_.reset();
}

bool Host::takeShortcut(unsigned message, std::uintptr_t virtualKey, std::intptr_t flags)
{
#if JUCE_WINDOWS
    const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
    const bool up = message == WM_KEYUP || message == WM_SYSKEYUP;
    if ((!down && !up) || virtualKey >= shortcutsDown_.size())
        return false;
    const auto key = static_cast<std::size_t>(virtualKey);

    // Its key coming up: taken with it, so the plugin never sees half a key.
    if (up)
        return std::exchange(shortcutsDown_[key], false);

    const bool ctrl = GetKeyState(VK_CONTROL) < 0;
    const bool shift = GetKeyState(VK_SHIFT) < 0;
    const bool alt = GetKeyState(VK_MENU) < 0;
    const bool shortcut = (key == VK_SPACE && !ctrl && !alt) || key == VK_ESCAPE ||
                          (key >= VK_F1 && key <= VK_F12 && !alt) ||
                          (ctrl && !alt && (key == 'Z' || key == 'Y' || key == 'S' || key == 'T'));
    if (!shortcut)
        return false;

    // The plugin waits for text (a search, a preset's name): Windows shows a
    // caret there, JUCE's text fields included. Everything stays its own.
    GUITHREADINFO thread{};
    thread.cbSize = sizeof(thread);
    if (GetGUIThreadInfo(GetCurrentThreadId(), &thread) && thread.hwndCaret != nullptr)
        return false;

    shortcutsDown_[key] = true;
    if ((flags & (1 << 30)) != 0)
        return true; // held down: Proof had the first one, the repeats are dropped

    juce::ValueTree shortcutKey{message::key};
    shortcutKey.setProperty(message::key, static_cast<int>(key), nullptr);
    shortcutKey.setProperty(message::ctrl, ctrl, nullptr);
    shortcutKey.setProperty(message::shift, shift, nullptr);
    shortcutKey.setProperty(message::alt, alt, nullptr);
    send(shortcutKey);
    return true;
#else
    juce::ignoreUnused(message, virtualKey, flags);
    return false;
#endif
}

void Host::audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails& details)
{
    if (details.latencyChanged && plugin_ != nullptr)
        latency_.store(plugin_->getLatencySamples(), std::memory_order_relaxed);
    if (details.programChanged)
        programsChanged_.store(true, std::memory_order_relaxed);
    if (details.nonParameterStateChanged || details.programChanged)
        stateChanged_.store(true, std::memory_order_relaxed);
    triggerAsyncUpdate();
}

void Host::parameterValueChanged(int index, float value)
{
    if (juce::isPositiveAndBelow(index, parameterCount_) &&
        std::abs(fromProof_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed) - value) <
            1.0e-6f)
        return; // what Proof sent, said back
    {
        const juce::SpinLock::ScopedLockType lock(movementsLock_);
        movements_.push_back({index, value, 0});
    }
    stateChanged_.store(true, std::memory_order_relaxed);
    triggerAsyncUpdate();
}

void Host::parameterGestureChanged(int index, bool starting)
{
    {
        const juce::SpinLock::ScopedLockType lock(movementsLock_);
        movements_.push_back({index, 0.0f, starting ? 1 : 2});
    }
    triggerAsyncUpdate();
}

void Host::handleAsyncUpdate()
{
    std::vector<Movement> taken;
    {
        const juce::SpinLock::ScopedLockType lock(movementsLock_);
        taken.assign(movements_.begin(), movements_.end());
        movements_.clear(); // keeps its capacity: no allocation on the plugin's thread
    }
    for (const auto& movement : taken)
    {
        if (movement.kind == 0)
        {
            juce::ValueTree changed{message::changed};
            changed.setProperty(message::index, movement.index, nullptr);
            changed.setProperty(message::value, movement.value, nullptr);
            send(changed);
        }
        else
        {
            juce::ValueTree gesture{message::gesture};
            gesture.setProperty(message::index, movement.index, nullptr);
            gesture.setProperty(message::begin, movement.kind == 1, nullptr);
            send(gesture);
        }
    }

    if (const auto latency = latency_.load(std::memory_order_relaxed);
        latency != latencySent_ && plugin_ != nullptr)
    {
        latencySent_ = latency;
        juce::ValueTree changed{message::latency};
        changed.setProperty(message::samples, latency, nullptr);
        send(changed);
    }
    if (programsChanged_.exchange(false) && plugin_ != nullptr)
        send(programs());
}

void Host::timerCallback()
{
    if (plugin_ == nullptr || !stateChanged_.exchange(false))
        return;
    juce::MemoryBlock data;
    plugin_->getStateInformation(data);
    juce::ValueTree copy{message::stateCopy};
    copy.setProperty(message::data, juce::var(data), nullptr);
    send(copy);
}

} // namespace daw::host
