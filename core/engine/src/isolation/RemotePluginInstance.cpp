// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "RemotePluginInstance.h"

#include "Registry.h"
#include "daw/domain/Tr.h"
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

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>

namespace daw::engine::isolation
{

namespace message = daw::isolation::message;
using daw::isolation::Block;

// The host's process and the pipe to it: JUCE's ChildProcessCoordinator,
// with requests that wait for their answer, and notices that do not.
class Link final : public juce::ChildProcessCoordinator
{
public:
    // Launches the host, loads the plugin in it. Nothing and `error` when
    // either refuses; `loaded` is the host's answer.
    [[nodiscard]] static std::unique_ptr<Link> start(const juce::File& executable,
                                                     const juce::PluginDescription& description,
                                                     juce::ValueTree& loaded,
                                                     juce::String& error);

    ~Link() override
    {
        {
            const std::lock_guard<std::mutex> lock(handlersLock_);
            onNotice_ = nullptr;
            onLost_ = nullptr;
        }
#if JUCE_WINDOWS
        // The host quits when the pipe goes; one that does not, a plugin
        // stuck in its own loop, is ended a moment later, without holding
        // up whoever removed the plugin. Armed before the pipe is ended:
        // JUCE's end of it can wait seconds on its ping
        // thread, and a host outlived its plugin by more than 10 s.
        if (process_ != nullptr)
            std::thread(
                [process = process_, id = processId_]
                {
                    if (WaitForSingleObject(process, 3000) != WAIT_OBJECT_0)
                    {
                        TerminateProcess(process, 1);
                        juce::Logger::writeToLog(
                            juce::String::fromUTF8("isolement : l'hôte ") + juce::String(id) +
                            juce::String::fromUTF8(" arrêté de force, 3 s après son plugin"));
                    }
                    CloseHandle(process);
                })
                .detach();
#endif
        const auto from = juce::Time::getMillisecondCounterHiRes();
        killWorkerProcess();
        // Said each time: a host that outlives its plugin is then either never let go, or slow to end.
        juce::Logger::writeToLog(juce::String::fromUTF8("isolement : l'hôte ") + juce::String(processId_) +
                                 juce::String::fromUTF8(" laissé, son tube fermé en ") +
                                 juce::String(juce::Time::getMillisecondCounterHiRes() - from, 0) + " ms");
        registry::removeHost(processId_);
    }

    // Waits for the host's answer, `timeoutMs` at most; an invalid tree when
    // none came.
    [[nodiscard]] juce::ValueTree request(juce::ValueTree message, int timeoutMs)
    {
        const auto id = nextId_.fetch_add(1);
        auto pending = std::make_shared<Pending>();
        {
            const std::lock_guard<std::mutex> lock(pendingLock_);
            pending_[id] = pending;
        }
        message.setProperty(message::id, id, nullptr);
        const bool sent = !lost_.load() && sendMessageToWorker(message::encode(message));
        const bool answered = sent && pending->done.wait(timeoutMs);
        {
            const std::lock_guard<std::mutex> lock(pendingLock_);
            pending_.erase(id);
        }
        return answered ? pending->reply : juce::ValueTree{};
    }

    void post(juce::ValueTree message)
    {
        message.setProperty(message::id, 0, nullptr);
        if (!lost_.load())
            static_cast<void>(sendMessageToWorker(message::encode(message)));
    }

    void setHandlers(std::function<void(const juce::ValueTree&)> notice, std::function<void()> lost)
    {
        const std::lock_guard<std::mutex> lock(handlersLock_);
        onNotice_ = std::move(notice);
        onLost_ = std::move(lost);
    }

    void handleMessageFromWorker(const juce::MemoryBlock& bytes) override
    {
        const auto message = message::decode(bytes);
        if (!message.isValid())
            return;
        if (message.getType() == message::reply)
        {
            const std::lock_guard<std::mutex> lock(pendingLock_);
            if (const auto found = pending_.find(static_cast<int>(message[message::id]));
                found != pending_.end())
            {
                found->second->reply = message;
                found->second->done.signal();
            }
            return;
        }
        std::function<void(const juce::ValueTree&)> notice;
        {
            const std::lock_guard<std::mutex> lock(handlersLock_);
            notice = onNotice_;
        }
        if (notice)
            notice(message);
    }

    void handleConnectionLost() override
    {
        lost_.store(true);
        {
            const std::lock_guard<std::mutex> lock(pendingLock_);
            for (auto& [id, pending] : pending_)
                pending->done.signal();
        }
        std::function<void()> lost;
        {
            const std::lock_guard<std::mutex> lock(handlersLock_);
            lost = onLost_;
        }
        if (lost)
            lost();
    }

    [[nodiscard]] daw::isolation::SharedBlock& shared() noexcept { return *shared_; }
    [[nodiscard]] void* process() const noexcept { return process_; }
    [[nodiscard]] std::uint32_t processId() const noexcept { return processId_; }
    [[nodiscard]] bool lost() const noexcept { return lost_.load(); }

private:
    Link() = default;

    struct Pending
    {
        juce::WaitableEvent done;
        juce::ValueTree reply;
    };

    std::unique_ptr<daw::isolation::SharedBlock> shared_;
    void* process_{nullptr};
    std::uint32_t processId_{0};
    std::atomic<bool> lost_{false};
    std::atomic<int> nextId_{1};
    std::mutex pendingLock_;
    std::map<int, std::shared_ptr<Pending>> pending_;
    std::mutex handlersLock_;
    std::function<void(const juce::ValueTree&)> onNotice_;
    std::function<void()> onLost_;
};

std::unique_ptr<Link> Link::start(const juce::File& executable,
                                  const juce::PluginDescription& description,
                                  juce::ValueTree& loaded,
                                  juce::String& error)
{
    static std::atomic<int> serial{0};
    std::unique_ptr<Link> link(new Link());

    const auto name = "ProofStudio-" +
                      juce::String(static_cast<juce::int64>(
#if JUCE_WINDOWS
                          GetCurrentProcessId()
#else
                          0
#endif
                              )) +
                      "-" + juce::String(serial.fetch_add(1) + 1);
    link->shared_ = daw::isolation::SharedBlock::create(name);
    if (link->shared_ == nullptr)
    {
        error = tr("la mémoire partagée avec l'hôte est refusée");
        return nullptr;
    }
    if (!executable.existsAsFile())
    {
        error = tr("l'hôte des plugins est introuvable : {1}", executable.getFullPathName());
        return nullptr;
    }
    // No pipes for its output: nobody reads them, and a full one would stop it.
    const auto started = juce::Time::getMillisecondCounterHiRes();
    if (!link->launchWorkerProcess(executable, message::commandLineId, message::pingTimeoutMs, 0))
    {
        error = tr("l'hôte des plugins ne démarre pas");
        return nullptr;
    }
    const auto launched = juce::Time::getMillisecondCounterHiRes();

    juce::ValueTree load{message::load};
    if (const auto xml = description.createXml(); xml != nullptr)
        load.setProperty(message::description, xml->toString(), nullptr);
    load.setProperty(message::block, name, nullptr);
    // A large instrument reads its library before it answers.
    loaded = link->request(load, 120000);
    // What a host costs, for who measures it.
    juce::Logger::writeToLog(
        juce::String::fromUTF8("isolement: hôte de ") + description.name +
        juce::String::fromUTF8(" : lancé en ") + juce::String(launched - started, 0) +
        juce::String::fromUTF8(" ms, chargé en ") +
        juce::String(juce::Time::getMillisecondCounterHiRes() - launched, 0) + " ms" +
        (juce::MessageManager::existsAndIsCurrentThread() ? "" : ", hors du fil des messages"));
    if (!loaded.isValid())
    {
        error = link->lost() ? tr("l'hôte s'est arrêté en chargeant le plugin") : tr("l'hôte ne répond pas");
        return nullptr;
    }
    if (!static_cast<bool>(loaded[message::ok]))
    {
        error = loaded[message::error].toString(); // the host speaks Proof's language, a plugin its own
        return nullptr;
    }

    link->processId_ = link->shared_->block().hostProcess.load(std::memory_order_acquire);
#if JUCE_WINDOWS
    link->process_ =
        OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, static_cast<DWORD>(link->processId_));
#endif
    registry::addHost(link->processId_);
    return link;
}

// A link let go off the message thread: ending the pipe to a host that died
// waits on JUCE's ping thread, seconds in which the screen would stop.
void retire(std::unique_ptr<Link> link)
{
    if (link != nullptr)
        std::thread([old = std::move(link)]() mutable { old.reset(); }).detach();
}

// --- hosts started ahead ------------------------------------------------
//
// A project of twenty plugins started twenty hosts one after the other, the
// window waiting for each: a host and its plugin take one to six seconds.
// Started here, a few at a time, they load side by side; the creation of each
// plugin takes the first host started for it. A few: each load reads its
// plugin from the disk and fills a processor, more at once only queue.

namespace
{

struct Started
{
    std::unique_ptr<Link> link;
    juce::ValueTree loaded;
    juce::String error;
    bool done{false};
    bool dropped{false};
};

struct Ahead
{
    std::mutex mutex;
    std::condition_variable ready;
    std::multimap<juce::String, std::shared_ptr<Started>> started;
    // Hosts started alone, by the token of their plugin: its key among
    // `started`, where the slot goes once it answered, and the slot.
    std::map<juce::String, std::pair<juce::String, std::shared_ptr<Started>>> alone;
    std::atomic<int> taken{0};
};

Ahead& ahead()
{
    static Ahead store;
    return store;
}

juce::ThreadPool& starters()
{
    static juce::ThreadPool pool{
        juce::ThreadPoolOptions{}
            .withThreadName("Proof - hotes des plugins")
            .withNumberOfThreads(std::clamp(juce::SystemStats::getNumCpus() / 2, 2, 4))};
    return pool;
}

juce::String aheadKey(const juce::PluginDescription& description)
{
    return description.pluginFormatName + "|" + description.fileOrIdentifier + "|" +
           juce::String(description.uniqueId);
}

std::shared_ptr<Started> takeAhead(const juce::PluginDescription& description)
{
    auto& store = ahead();
    std::unique_lock lock{store.mutex};
    const auto found = store.started.find(aheadKey(description));
    if (found == store.started.end())
        return nullptr;
    auto slot = found->second;
    store.started.erase(found);
    store.ready.wait(lock, [&slot] { return slot->done; });
    ++store.taken;
    return slot;
}

// The host of `description` started into `slot`; `told`: changes() hears when
// it answered (a host started alone).
void startInto(const std::shared_ptr<Started>& slot,
               const juce::File& hostExecutable,
               const juce::PluginDescription& description,
               bool told)
{
    auto job = [hostExecutable, description, slot, told]
    {
        auto& store = ahead();
        bool dropped = false;
        {
            const std::lock_guard lock{store.mutex};
            dropped = slot->dropped;
        }
        // Dropped before its turn (Ctrl+Z, then Ctrl+Y): its host is not started for nothing.
        std::unique_ptr<Link> link;
        juce::ValueTree loaded;
        juce::String error;
        if (!dropped)
            link = Link::start(hostExecutable, description, loaded, error);
        {
            const std::lock_guard lock{store.mutex};
            if (!slot->dropped)
            {
                slot->link = std::move(link);
                slot->loaded = loaded;
                slot->error = error;
            }
            slot->done = true;
        }
        store.ready.notify_all();
        retire(std::move(link)); // nobody wants it any more: dropped while it started
        if (told)
            registry::healthChanged(); // sendChangeMessage: from any thread
    };
    // A host started alone on a thread of its own, as « Relancer »: one that hangs while it
    // loads (an activation window, up to 2 min) never holds the pool a render copy waits on.
    if (told)
        std::thread(std::move(job)).detach();
    else
        starters().addJob(std::move(job));
}

} // namespace

int RemotePluginInstance::takenAhead() noexcept
{
    return ahead().taken.load();
}

void RemotePluginInstance::startAhead(const juce::File& hostExecutable,
                                      const std::vector<juce::PluginDescription>& descriptions)
{
    auto& store = ahead();
    for (const auto& description : descriptions)
    {
        auto slot = std::make_shared<Started>();
        {
            const std::lock_guard lock{store.mutex};
            store.started.emplace(aheadKey(description), slot);
        }
        startInto(slot, hostExecutable, description, false);
    }
}

void RemotePluginInstance::dropAhead()
{
    auto& store = ahead();
    std::multimap<juce::String, std::shared_ptr<Started>> left;
    {
        const std::lock_guard lock{store.mutex};
        left.swap(store.started);
        for (auto& [key, slot] : left)
            slot->dropped = true;
    }
    for (auto& [key, slot] : left)
        retire(std::move(slot->link));
}

bool RemotePluginInstance::startAlone(const juce::String& token,
                                      const juce::File& hostExecutable,
                                      const juce::PluginDescription& description)
{
    auto& store = ahead();
    std::shared_ptr<Started> slot;
    {
        const std::lock_guard lock{store.mutex};
        if (const auto found = store.alone.find(token); found != store.alone.end())
        {
            if (!found->second.second->done)
                return true;
            // Answered: among the hosts started ahead, for the creation that
            // follows to take it without waiting.
            store.started.emplace(found->second.first, found->second.second);
            store.alone.erase(found);
            return false;
        }
        slot = std::make_shared<Started>();
        store.alone.emplace(token, std::make_pair(aheadKey(description), slot));
    }
    startInto(slot, hostExecutable, description, true);
    return true;
}

void RemotePluginInstance::dropAlone(const juce::String& token)
{
    auto& store = ahead();
    std::shared_ptr<Started> slot;
    {
        const std::lock_guard lock{store.mutex};
        const auto found = store.alone.find(token);
        if (found == store.alone.end())
            return;
        slot = found->second.second;
        slot->dropped = true;
        store.alone.erase(found);
    }
    retire(std::move(slot->link));
}

bool RemotePluginInstance::startingAlone(const juce::String& token)
{
    auto& store = ahead();
    const std::lock_guard lock{store.mutex};
    return store.alone.count(token) > 0;
}

// --- RemoteParameter --------------------------------------------------------

RemoteParameter::RemoteParameter(RemotePluginInstance& owner, int index, const juce::ValueTree& info)
    : owner_(owner)
    , index_(index)
    , id_(info[message::paramId].toString())
    , name_(info[message::name].toString())
    , label_(info[message::label].toString())
    , default_(static_cast<float>(info[message::defaultValue]))
    , steps_(static_cast<int>(info[message::steps]))
    , discrete_(static_cast<bool>(info[message::discrete]))
    , boolean_(static_cast<bool>(info[message::boolean]))
    , automatable_(static_cast<bool>(info[message::automatable]))
    , value_(static_cast<float>(info[message::value]))
{
}

void RemoteParameter::setValue(float newValue)
{
    value_.store(newValue, std::memory_order_relaxed);
    owner_.markChanged(index_);
}

juce::String RemoteParameter::getName(int maximumStringLength) const
{
    return name_.substring(0, maximumStringLength);
}

juce::String RemoteParameter::getText(float normalisedValue, int maximumStringLength) const
{
    return owner_.textFor(index_, normalisedValue).substring(0, maximumStringLength);
}

float RemoteParameter::getValueForText(const juce::String& text) const
{
    return juce::jlimit(0.0f, 1.0f, text.getFloatValue());
}

void RemoteParameter::storeFromHost(float value)
{
    value_.store(value, std::memory_order_relaxed);
    sendValueChangedMessageToListeners(value);
}

// --- RemotePluginInstance ---------------------------------------------------

juce::AudioProcessor::BusesProperties RemotePluginInstance::busesOf(const juce::ValueTree& loaded)
{
    BusesProperties buses;
    for (const auto& child : loaded)
    {
        if (!child.hasType(message::bus))
            continue;
        const auto channels = static_cast<int>(child[message::channels]);
        const auto set = channels == 1   ? juce::AudioChannelSet::mono()
                         : channels == 2 ? juce::AudioChannelSet::stereo()
                                         : juce::AudioChannelSet::discreteChannels(channels);
        buses.addBus(static_cast<bool>(child[message::input]), child[message::name].toString(), set, true);
    }
    return buses;
}

std::unique_ptr<RemotePluginInstance> RemotePluginInstance::create(const juce::PluginDescription& description,
                                                                   const juce::File& hostExecutable,
                                                                   juce::String& error)
{
    juce::ValueTree loaded;
    std::unique_ptr<Link> link;
    if (const auto started = takeAhead(description); started != nullptr)
    {
        link = std::move(started->link);
        loaded = started->loaded;
        error = started->error;
    }
    else
    {
        link = Link::start(hostExecutable, description, loaded, error);
    }
    if (link == nullptr)
        return nullptr;
    std::unique_ptr<RemotePluginInstance> instance(
        new RemotePluginInstance(description, hostExecutable, std::move(link), loaded));
    // A first copy of the state, for « Relancer » before the plugin ever changed.
    juce::MemoryBlock state;
    instance->getStateInformation(state);
    return instance;
}

RemotePluginInstance::RemotePluginInstance(const juce::PluginDescription& description,
                                           const juce::File& hostExecutable,
                                           std::unique_ptr<Link> link,
                                           const juce::ValueTree& loaded)
    : juce::AudioPluginInstance(busesOf(loaded))
    , description_(description)
    , hostExecutable_(hostExecutable)
    , link_(std::move(link))
    , alive_(std::make_shared<std::atomic<RemotePluginInstance*>>(this))
{
    name_ = loaded[message::name].toString();
    if (name_.isEmpty())
        name_ = description.name;
    acceptsMidi_ = static_cast<bool>(loaded[message::acceptsMidi]);
    producesMidi_ = static_cast<bool>(loaded[message::producesMidi]);
    midiEffect_ = static_cast<bool>(loaded[message::midiEffect]);
    hasEditor_ = static_cast<bool>(loaded[message::hasEditor]);
    tail_ = static_cast<double>(loaded[message::tail]);
    inputChannels_ = getTotalNumInputChannels();
    instrument_ = description.isInstrument || inputChannels_ == 0;
    setLatencySamples(static_cast<int>(loaded[message::samples]));

    int count = 0;
    for (const auto& child : loaded)
    {
        if (!child.hasType(message::param))
            continue;
        auto parameter = std::make_unique<RemoteParameter>(*this, count++, child);
        remoteParameters_.add(parameter.get());
        addHostedParameter(std::move(parameter));
    }
    changed_ = std::make_unique<std::atomic<bool>[]>(static_cast<std::size_t>(juce::jmax(1, count)));
    for (int index = 0; index < count; ++index)
        changed_[static_cast<std::size_t>(index)].store(false, std::memory_order_relaxed);

    adopt(loaded);
}

void RemotePluginInstance::adopt(const juce::ValueTree& loaded)
{
    {
        const juce::ScopedLock lock(programsLock_);
        const auto programs = loaded.getChildWithName(message::programs);
        programNames_.clear();
        if (const auto* names = programs[message::names].getArray(); names != nullptr)
            for (const auto& name : *names)
                programNames_.add(name.toString());
        currentProgram_ = static_cast<int>(programs[message::current]);
    }

    auto alive = alive_;
    link_->setHandlers(
        [alive](const juce::ValueTree& notice)
        {
            juce::MessageManager::callAsync(
                [alive, notice]
                {
                    if (auto* self = alive->load())
                        self->notice(notice);
                });
        },
        [alive]
        {
            if (auto* self = alive->load())
                self->stopped(tr("son hôte s'est arrêté"));
        });
}

RemotePluginInstance::~RemotePluginInstance()
{
    alive_->store(nullptr);
    cancelPendingUpdate();
    std::unique_ptr<Link> link;
    {
        const juce::SpinLock::ScopedLockType lock(linkLock_);
        link = std::move(link_);
    }
    retire(std::move(link));
}

void RemotePluginInstance::fillInPluginDescription(juce::PluginDescription& description) const
{
    description = description_;
}

juce::String RemotePluginInstance::why() const
{
    const juce::ScopedLock lock(whyLock_);
    return why_;
}

std::uint32_t RemotePluginInstance::hostProcess() const noexcept
{
    return link_ != nullptr ? link_->processId() : 0u;
}

void RemotePluginInstance::stopped(const juce::String& why) noexcept
{
    auto expected = Health::running;
    if (!health_.compare_exchange_strong(expected, Health::stopped))
        return;
    {
        const juce::ScopedLock lock(whyLock_);
        why_ = why;
    }
    healthChanged_.store(true);
    triggerAsyncUpdate();
}

void RemotePluginInstance::handleAsyncUpdate()
{
    if (healthChanged_.exchange(false))
    {
        juce::Logger::writeToLog("isolement: " + name_ + " " +
                                 (health() == Health::running ? juce::String::fromUTF8("relancé")
                                                              : juce::String::fromUTF8("arrêté : ") + why()));
        if (health() != Health::running)
            editorOpen_.store(false);
        registry::healthChanged();
    }
}

void RemotePluginInstance::notice(const juce::ValueTree& notice)
{
    const auto type = notice.getType();
    if (type == message::changed || type == message::gesture)
    {
        const auto index = static_cast<int>(notice[message::index]);
        if (!juce::isPositiveAndBelow(index, remoteParameters_.size()))
            return;
        auto* parameter = remoteParameters_[index];
        if (type == message::changed)
            parameter->storeFromHost(static_cast<float>(notice[message::value]));
        else if (static_cast<bool>(notice[message::begin]))
            parameter->beginChangeGesture();
        else
            parameter->endChangeGesture();
    }
    else if (type == message::latency)
    {
        setLatencySamples(static_cast<int>(notice[message::samples]));
        updateHostDisplay(ChangeDetails().withLatencyChanged(true));
    }
    else if (type == message::programs)
    {
        {
            const juce::ScopedLock lock(programsLock_);
            programNames_.clear();
            if (const auto* names = notice[message::names].getArray(); names != nullptr)
                for (const auto& name : *names)
                    programNames_.add(name.toString());
            currentProgram_ = static_cast<int>(notice[message::current]);
        }
        updateHostDisplay(ChangeDetails().withProgramChanged(true));
    }
    else if (type == message::stateCopy)
    {
        if (const auto* data = notice[message::data].getBinaryData(); data != nullptr)
        {
            const juce::ScopedLock lock(shadowLock_);
            shadow_ = *data;
        }
    }
    else if (type == message::key)
    {
        registry::shortcut(static_cast<int>(notice[message::key]),
                           static_cast<bool>(notice[message::ctrl]),
                           static_cast<bool>(notice[message::shift]),
                           static_cast<bool>(notice[message::alt]));
    }
    else if (type == message::editorClosed)
    {
        editorOpen_.store(false);
        registry::healthChanged();
    }
    else if (type == message::bypass)
    {
        registry::bypassAsked(link_ != nullptr ? link_->processId() : 0u);
    }
}

void RemotePluginInstance::setEditorBypassed(bool bypassed)
{
    if (link_ == nullptr || health() != Health::running)
        return;
    juce::ValueTree notice{message::bypassed};
    notice.setProperty(message::on, bypassed, nullptr);
    link_->post(notice);
}

void RemotePluginInstance::markChanged(int index) noexcept
{
    if (!juce::isPositiveAndBelow(index, remoteParameters_.size()))
        return;
    changed_[static_cast<std::size_t>(index)].store(true, std::memory_order_relaxed);
    anyChanged_.store(true, std::memory_order_release);
}

juce::String RemotePluginInstance::textFor(int index, float value)
{
    if (health() == Health::running && link_ != nullptr)
    {
        juce::ValueTree request{message::text};
        request.setProperty(message::index, index, nullptr);
        request.setProperty(message::value, value, nullptr);
        if (const auto reply = link_->request(request, 300);
            reply.isValid() && reply.hasProperty(message::text))
            return reply[message::text].toString();
    }
    return juce::String(value, 2);
}

// --- audio --------------------------------------------------------------------

void RemotePluginInstance::prepareToPlay(double sampleRate, int maximumExpectedSamplesPerBlock)
{
    rate_ = sampleRate;
    frames_ = maximumExpectedSamplesPerBlock;
    midiOut_.ensureSize(static_cast<std::size_t>(daw::isolation::maxMidi) * 16u);
    carriedCount_ = 0;
    if (health() != Health::running || link_ == nullptr)
        return;

    juce::ValueTree request{message::prepare};
    request.setProperty(message::rate, sampleRate, nullptr);
    request.setProperty(
        message::frames, juce::jmin(maximumExpectedSamplesPerBlock, daw::isolation::maxFrames), nullptr);
    const auto reply = link_->request(request, 15000);
    if (!reply.isValid() || !static_cast<bool>(reply[message::ok]))
    {
        stopped(tr("son hôte n'a pas répondu à la préparation"));
        return;
    }
    setLatencySamples(static_cast<int>(reply[message::samples]));
    if (reply.hasProperty(message::tail))
        tail_ = static_cast<double>(reply[message::tail]);
    // Why a plugin at rest still wakes its host: the tail it announces.
    if (tail_ > sleepAfterSeconds)
        juce::Logger::writeToLog("isolement: " + name_ + juce::String::fromUTF8(" : s'endort après ") +
                                 (std::isinf(tail_) ? juce::String::fromUTF8("jamais (queue infinie)")
                                                    : juce::String(tail_, 1) + " s de silence"));
    quietSamples_ = 0;
    prepared_ = true;
}

void RemotePluginInstance::releaseResources()
{
    prepared_ = false;
    if (health() == Health::running && link_ != nullptr)
        link_->post(juce::ValueTree{message::release});
}

void RemotePluginInstance::setNonRealtime(bool isNonRealtime) noexcept
{
    juce::AudioPluginInstance::setNonRealtime(isNonRealtime);
    nonRealtime_.store(isNonRealtime);
    if (health() == Health::running && link_ != nullptr)
    {
        juce::ValueTree request{message::realtime};
        request.setProperty(message::on, !isNonRealtime, nullptr);
        static_cast<void>(link_->request(request, 5000));
    }
}

bool RemotePluginInstance::isBusesLayoutSupported(const BusesLayout& layout) const
{
    // The plugin's own layout, as its host enabled it: the one Tracktion gets
    // from a plugin in its own process too.
    return layout == getBusesLayout();
}

void RemotePluginInstance::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    process(buffer, midi, false);
}

void RemotePluginInstance::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    process(buffer, midi, true);
}

void RemotePluginInstance::bypass(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) const
{
    if (instrument_)
    {
        buffer.clear();
        midi.clear();
        return;
    }
    for (int channel = inputChannels_; channel < buffer.getNumChannels(); ++channel)
        buffer.clear(channel, 0, buffer.getNumSamples());
}

void RemotePluginInstance::process(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi, bool bypassed)
{
    const auto callStart = registry::now();
    // Never waits: while « Relancer » swaps the host, this block is bypassed.
    const juce::SpinLock::ScopedTryLockType guard(linkLock_);
    if (!guard.isLocked() || link_ == nullptr || health() != Health::running || !prepared_)
    {
        bypass(buffer, midi);
        return;
    }

    const auto total = buffer.getNumSamples();
    const auto quietIn = midi.isEmpty() && !anyChanged_.load(std::memory_order_acquire) && !mustStayAwake() &&
                         silent(buffer, inputChannels_);
    if (quietIn && static_cast<double>(quietSamples_) >= juce::jmax(sleepAfterSeconds, tail_) * rate_)
    {
        buffer.clear();
        midi.clear();
        return;
    }

    auto& shared = link_->shared();
    auto& block = shared.block();
    const auto channels = juce::jmin(buffer.getNumChannels(), daw::isolation::maxChannels);
    midiOut_.clear();

    for (int start = 0; start < total;)
    {
        const auto frames = juce::jmin(daw::isolation::maxFrames, total - start);

        // Still on a block it was given before: this one is silence.
        if (block.done.load(std::memory_order_acquire) != block.request.load(std::memory_order_relaxed))
        {
            registry::countLost();
            for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
                buffer.clear(channel, start, frames);
            // Its messages are kept for the next block that goes: late
            // by a block, not lost. A note-off dropped here left a note held for ever. No allocation:
            // the room is the instance's own, and what does not fit is dropped as before.
            for (const auto metadata : midi)
            {
                if (metadata.samplePosition < start || metadata.samplePosition >= start + frames ||
                    carriedCount_ >= static_cast<int>(carried_.size()))
                    continue;
                auto& event = carried_[static_cast<std::size_t>(carriedCount_)];
                if (metadata.numBytes <= 0 || metadata.numBytes > static_cast<int>(sizeof(event.bytes)))
                    continue;
                event.sample = 0;
                event.size = static_cast<std::uint16_t>(metadata.numBytes);
                std::memcpy(event.bytes, metadata.data, static_cast<std::size_t>(metadata.numBytes));
                ++carriedCount_;
            }
            start += frames;
            continue;
        }

        for (int channel = 0; channel < channels; ++channel)
            std::memcpy(block.audio[channel],
                        buffer.getReadPointer(channel, start),
                        static_cast<std::size_t>(frames) * sizeof(float));
        block.frames = frames;
        block.channels = channels;
        block.bypassed = bypassed ? 1 : 0;

        // What the blocks lost before this one carried, first and at its start: a note-off before the
        // notes of this block.
        int count = 0;
        for (; count < carriedCount_; ++count)
            block.midiInEvents[count] = carried_[static_cast<std::size_t>(count)];
        carriedCount_ = 0;
        for (const auto metadata : midi)
        {
            if (metadata.samplePosition < start || metadata.samplePosition >= start + frames ||
                count >= daw::isolation::maxMidi)
                continue;
            auto& event = block.midiInEvents[count];
            if (metadata.numBytes <= 0 || metadata.numBytes > static_cast<int>(sizeof(event.bytes)))
                continue;
            event.sample = metadata.samplePosition - start;
            event.size = static_cast<std::uint16_t>(metadata.numBytes);
            std::memcpy(event.bytes, metadata.data, static_cast<std::size_t>(metadata.numBytes));
            ++count;
        }
        block.midiIn = count;
        block.changes = collectChanges(block);
        writeHead(block.head, start);

        if (++sequence_ == daw::isolation::stopRequest)
            sequence_ = 1;
        block.request.store(sequence_, std::memory_order_release);
        shared.wakeHost();
        registry::countWake();

        if (waitFor(sequence_, callStart, frames))
        {
            for (int channel = 0; channel < channels; ++channel)
                std::memcpy(buffer.getWritePointer(channel, start),
                            block.audio[channel],
                            static_cast<std::size_t>(frames) * sizeof(float));
            for (int index = 0; index < juce::jmin(block.midiOut, daw::isolation::maxMidi); ++index)
            {
                const auto& event = block.midiOutEvents[index];
                midiOut_.addEvent(event.bytes, event.size, start + juce::jlimit(0, frames - 1, event.sample));
            }
        }
        else
        {
            if (health() == Health::running)
                registry::countLost();
            for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
                buffer.clear(channel, start, frames);
        }
        start += frames;
    }
    midi.swapWith(midiOut_);

    if (quietIn && midi.isEmpty() && silent(buffer, buffer.getNumChannels()))
        quietSamples_ += total;
    else
        quietSamples_ = 0;
}

bool RemotePluginInstance::mustStayAwake()
{
    // A render plays every block; a window open can play notes of its own; a
    // transport running can start a plugin synced to it without a note.
    if (nonRealtime_.load(std::memory_order_relaxed) || editorOpen_.load(std::memory_order_relaxed))
        return true;
    if (auto* head = getPlayHead(); head != nullptr)
        if (const auto position = head->getPosition(); position.hasValue())
            return position->getIsPlaying() || position->getIsRecording();
    return false;
}

bool RemotePluginInstance::silent(const juce::AudioBuffer<float>& buffer, int channels)
{
    // Under the noise some plugins keep at rest (Valhalla's: -97 dBFS at its
    // peaks). The floor said: JUCE's own, -100 dB, would make this zero.
    const auto threshold = juce::Decibels::decibelsToGain(-90.0f, -200.0f);
    for (int channel = 0; channel < juce::jmin(channels, buffer.getNumChannels()); ++channel)
        if (buffer.getMagnitude(channel, 0, buffer.getNumSamples()) > threshold)
            return false;
    return true;
}

bool RemotePluginInstance::waitFor(std::uint32_t number, double callStart, int frames)
{
    auto& block = link_->shared().block();
#if JUCE_WINDOWS
    HANDLE handles[2] = {static_cast<HANDLE>(link_->shared().answerEvent()),
                         static_cast<HANDLE>(link_->process())};
    const DWORD count = handles[1] != nullptr ? 2u : 1u;

    if (nonRealtime_.load(std::memory_order_relaxed))
    {
        // A render waits for the plugin: the same sound, however long it takes.
        for (int waited = 0; waited < 60000; waited += 100)
        {
            if (block.done.load(std::memory_order_acquire) == number)
                return true;
            if (WaitForMultipleObjects(count, handles, FALSE, 100) == WAIT_OBJECT_0 + 1)
                break;
        }
    }
    else
    {
        const auto deadline = registry::deadline(callStart, frames, rate_);
        for (;;)
        {
            if (block.done.load(std::memory_order_acquire) == number)
                return true;
            const auto left = deadline - registry::now();
            if (left <= 0.0)
                return false;
            if (WaitForMultipleObjects(count, handles, FALSE, static_cast<DWORD>(std::ceil(left / 1000.0))) ==
                WAIT_OBJECT_0 + 1)
                break;
        }
    }
    if (block.done.load(std::memory_order_acquire) == number)
        return true;
    if (handles[1] != nullptr && WaitForSingleObject(handles[1], 0) == WAIT_OBJECT_0)
        stopped(tr("son hôte s'est arrêté"));
    return false;
#else
    juce::ignoreUnused(number, callStart, frames, block);
    return false;
#endif
}

int RemotePluginInstance::collectChanges(Block& block) noexcept
{
    if (!anyChanged_.exchange(false, std::memory_order_acq_rel))
        return 0;
    int count = 0;
    for (int index = 0; index < remoteParameters_.size(); ++index)
    {
        auto& flag = changed_[static_cast<std::size_t>(index)];
        if (!flag.load(std::memory_order_relaxed))
            continue;
        if (count == daw::isolation::maxChanges)
        {
            anyChanged_.store(true, std::memory_order_release); // the rest at the next block
            break;
        }
        flag.store(false, std::memory_order_relaxed);
        block.changeList[count++] = {index, remoteParameters_.getUnchecked(index)->getValue()};
    }
    return count;
}

void RemotePluginInstance::writeHead(daw::isolation::PlayHead& head, int offset)
{
    using Flags = daw::isolation::PlayHead::Flags;
    head = {};
    auto* tracktionHead = getPlayHead();
    if (tracktionHead == nullptr)
        return;
    const auto position = tracktionHead->getPosition();
    if (!position.hasValue())
        return;

    std::uint32_t flags = Flags::valid;
    if (position->getIsPlaying())
        flags |= Flags::playing;
    if (position->getIsRecording())
        flags |= Flags::recording;
    if (position->getIsLooping())
        flags |= Flags::looping;

    const auto seconds = rate_ > 0.0 ? static_cast<double>(offset) / rate_ : 0.0;
    double bpm = 0.0;
    if (const auto tempo = position->getBpm(); tempo.hasValue())
    {
        bpm = *tempo;
        head.bpm = bpm;
        flags |= Flags::hasTempo;
    }
    if (const auto samples = position->getTimeInSamples(); samples.hasValue())
        head.samples = *samples + offset;
    if (const auto time = position->getTimeInSeconds(); time.hasValue())
        head.seconds = *time + seconds;
    if (const auto ppq = position->getPpqPosition(); ppq.hasValue())
        head.ppq = *ppq + seconds * bpm / 60.0;
    if (const auto bar = position->getPpqPositionOfLastBarStart(); bar.hasValue())
    {
        head.ppqOfLastBar = *bar;
        flags |= Flags::hasBars;
    }
    if (const auto signature = position->getTimeSignature(); signature.hasValue())
    {
        head.numerator = signature->numerator;
        head.denominator = signature->denominator;
        flags |= Flags::hasSignature;
    }
    if (const auto loop = position->getLoopPoints(); loop.hasValue())
    {
        head.loopStartPpq = loop->ppqStart;
        head.loopEndPpq = loop->ppqEnd;
    }
    head.flags = flags;
}

// --- programs, state, window ----------------------------------------------------

int RemotePluginInstance::getNumPrograms()
{
    const juce::ScopedLock lock(programsLock_);
    return programNames_.size();
}

int RemotePluginInstance::getCurrentProgram()
{
    const juce::ScopedLock lock(programsLock_);
    return currentProgram_;
}

void RemotePluginInstance::setCurrentProgram(int index)
{
    {
        const juce::ScopedLock lock(programsLock_);
        currentProgram_ = index;
    }
    if (health() == Health::running && link_ != nullptr)
    {
        juce::ValueTree request{message::program};
        request.setProperty(message::index, index, nullptr);
        static_cast<void>(link_->request(request, 15000));
    }
}

const juce::String RemotePluginInstance::getProgramName(int index)
{
    const juce::ScopedLock lock(programsLock_);
    return programNames_[index];
}

void RemotePluginInstance::getStateInformation(juce::MemoryBlock& destination)
{
    if (health() == Health::running && link_ != nullptr)
    {
        const auto reply = link_->request(juce::ValueTree{message::getState}, 30000);
        if (const auto* data = reply.isValid() ? reply[message::data].getBinaryData() : nullptr;
            data != nullptr)
        {
            destination = *data;
            const juce::ScopedLock lock(shadowLock_);
            shadow_ = *data;
            return;
        }
    }
    // Stopped: the last copy the host sent, for the project and for « Relancer ».
    const juce::ScopedLock lock(shadowLock_);
    destination = shadow_;
}

void RemotePluginInstance::setStateInformation(const void* data, int sizeInBytes)
{
    {
        const juce::ScopedLock lock(shadowLock_);
        shadow_.replaceAll(data, static_cast<std::size_t>(juce::jmax(0, sizeInBytes)));
    }
    if (health() == Health::running && link_ != nullptr)
    {
        juce::ValueTree request{message::setState};
        request.setProperty(
            message::data, juce::var(data, static_cast<std::size_t>(juce::jmax(0, sizeInBytes))), nullptr);
        static_cast<void>(link_->request(request, 30000));
    }
}

void RemotePluginInstance::showEditor(void* owner, bool software, const juce::ValueTree& frame)
{
    if (health() != Health::running || link_ == nullptr || !hasEditor_)
        return;
#if JUCE_WINDOWS
    // A process in the background may not take the foreground by itself.
    AllowSetForegroundWindow(static_cast<DWORD>(link_->processId()));
#endif
    juce::ValueTree request{message::showEditor};
    request.setProperty(
        message::owner, static_cast<juce::int64>(reinterpret_cast<juce::pointer_sized_int>(owner)), nullptr);
    request.setProperty(message::software, software, nullptr);
    request.appendChild(frame.createCopy(), nullptr);
    link_->post(request);
    editorOpen_.store(true);
}

void RemotePluginInstance::closeEditor()
{
    if (link_ != nullptr && health() == Health::running)
        link_->post(juce::ValueTree{message::closeEditor});
    editorOpen_.store(false);
}

void RemotePluginInstance::relaunch()
{
    // On a thread of its own: launching the host and loading the plugin
    // took 2.8 s for the test plugin, 5.7 s for Vital, the screen stopped.
    // Meanwhile the plugin says « démarre… » and stays bypassed; a second
    // click waits for the first.
    if (health() == Health::running || health() == Health::starting)
        return;
    health_.store(Health::starting);
    healthChanged_.store(true);
    triggerAsyncUpdate();

    // What the new host is told, read here: the message thread is where
    // prepareToPlay and the state change.
    juce::MemoryBlock state;
    {
        const juce::ScopedLock lock(shadowLock_);
        state = shadow_;
    }
    std::thread(
        [alive = alive_,
         executable = hostExecutable_,
         description = description_,
         prepared = prepared_.load(),
         rate = rate_,
         frames = frames_,
         nonRealtime = nonRealtime_.load(),
         state = std::move(state)]
        {
            juce::ValueTree loaded;
            juce::String error;
            auto fresh = Link::start(executable, description, loaded, error);
            int latency = -1;
            if (fresh != nullptr)
            {
                // The same plugin, prepared as before, given its last state
                // back; the parameters as Proof holds them follow at the first
                // block.
                if (prepared)
                {
                    juce::ValueTree request{message::prepare};
                    request.setProperty(message::rate, rate, nullptr);
                    request.setProperty(
                        message::frames, juce::jmin(frames, daw::isolation::maxFrames), nullptr);
                    if (const auto reply = fresh->request(request, 15000); reply.isValid())
                        latency = static_cast<int>(reply[message::samples]);
                }
                if (nonRealtime)
                {
                    juce::ValueTree request{message::realtime};
                    request.setProperty(message::on, false, nullptr);
                    static_cast<void>(fresh->request(request, 5000));
                }
                if (state.getSize() > 0)
                {
                    juce::ValueTree request{message::setState};
                    request.setProperty(message::data, juce::var(state), nullptr);
                    static_cast<void>(fresh->request(request, 30000));
                }
            }
            auto handed = std::make_shared<std::unique_ptr<Link>>(std::move(fresh));
            juce::MessageManager::callAsync(
                [alive, handed, loaded, error, latency, prepared, rate, frames]
                {
                    if (auto* self = alive->load())
                        self->relaunched(std::move(*handed), loaded, error, latency, prepared, rate, frames);
                    else
                        retire(std::move(*handed));
                });
        })
        .detach();
}

void RemotePluginInstance::relaunched(std::unique_ptr<Link> fresh,
                                      const juce::ValueTree& loaded,
                                      const juce::String& error,
                                      int latency,
                                      bool prepared,
                                      double rate,
                                      int frames)
{
    // Prepared again while the host started: told now, before it plays.
    if (fresh != nullptr && prepared_ && (!prepared || rate != rate_ || frames != frames_))
    {
        juce::ValueTree request{message::prepare};
        request.setProperty(message::rate, rate_, nullptr);
        request.setProperty(message::frames, juce::jmin(frames_, daw::isolation::maxFrames), nullptr);
        if (const auto reply = fresh->request(request, 15000); reply.isValid())
            latency = static_cast<int>(reply[message::samples]);
    }
    if (fresh == nullptr)
    {
        {
            const juce::ScopedLock lock(whyLock_);
            why_ = error;
        }
        health_.store(Health::failed);
        healthChanged_.store(true);
        triggerAsyncUpdate();
        return;
    }
    if (latency >= 0)
        setLatencySamples(latency);

    {
        const juce::SpinLock::ScopedLockType lock(linkLock_);
        std::swap(link_, fresh);
        adopt(loaded);
        for (int index = 0; index < remoteParameters_.size(); ++index)
            changed_[static_cast<std::size_t>(index)].store(true, std::memory_order_relaxed);
        anyChanged_.store(true);
        health_.store(Health::running);
    }
    retire(std::move(fresh)); // the old host, gone outside the lock and off this thread
    {
        const juce::ScopedLock lock(whyLock_);
        why_ = {};
    }
    healthChanged_.store(true);
    triggerAsyncUpdate();
}

} // namespace daw::engine::isolation
