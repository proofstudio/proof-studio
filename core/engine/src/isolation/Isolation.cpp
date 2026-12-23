// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/Isolation.h"

#include "Registry.h"
#include "RemotePluginInstance.h"
#include "daw/engine/ClapPluginFormat.h"

#include <array>
#include <map>

namespace daw::engine::isolation
{
namespace
{

std::atomic<bool> isInstalled{false};
juce::File installedHost; // message thread
std::array<std::atomic<std::uint32_t>, 256> hostProcesses{};
std::atomic<std::int64_t> lost{0};
std::atomic<std::int64_t> wakes{0};
std::function<void(int, bool, bool, bool)> shortcutHandler;
std::function<void(std::uint32_t)> bypassHandler; // message thread

struct Changes final : juce::ChangeBroadcaster
{
};

Changes& broadcaster()
{
    static Changes changes;
    return changes;
}

// « Relancer » on a plugin whose host never started: its host starts alone, as an added
// plugin's, and the creation takes it once it answered, the screen never held. By the plugin's
// domain identifier; weakly: a plugin removed meanwhile is let go.
const juce::Identifier domainPluginIdProperty{"dawDomainPluginId"};

struct Relaunching final : juce::ChangeListener
{
    std::map<juce::String, tracktion::Selectable::WeakRef> plugins;
    bool listening{false};

    void changeListenerCallback(juce::ChangeBroadcaster*) override
    {
        for (auto at = plugins.begin(); at != plugins.end();)
        {
            auto* external = dynamic_cast<tracktion::ExternalPlugin*>(at->second.get());
            if (external == nullptr)
            {
                dropAlone(at->first);
                at = plugins.erase(at);
                continue;
            }
            // Still starting: startAlone says so again. Answered: it hands the host to the creation.
            if (startAlone(at->first, external->desc))
            {
                ++at;
                continue;
            }
            if (external->getAudioPluginInstance() == nullptr)
                external->forceFullReinitialise();
            at = plugins.erase(at);
            registry::healthChanged();
        }
    }
};

Relaunching& relaunching()
{
    static Relaunching store;
    return store;
}

// Notes when each of the card's blocks begins, then hands the block to
// Tracktion: the deadline of an isolated plugin is counted from there, so
// that the plugins of one path (channel, insert, Master) share half the
// period between them instead of taking half each.
class BlockClock final : public juce::AudioIODeviceCallback
{
public:
    void setNext(juce::AudioIODeviceCallback* next) noexcept { next_ = next; }

    [[nodiscard]] double started() const noexcept { return started_.load(std::memory_order_acquire); }
    [[nodiscard]] double period() const noexcept { return period_.load(std::memory_order_relaxed); }
    [[nodiscard]] bool inBlock() const noexcept { return inBlock_.load(std::memory_order_acquire); }

    void audioDeviceIOCallbackWithContext(const float* const* inputs,
                                          int numInputs,
                                          float* const* outputs,
                                          int numOutputs,
                                          int frames,
                                          const juce::AudioIODeviceCallbackContext& context) override
    {
        started_.store(registry::now(), std::memory_order_release);
        inBlock_.store(true, std::memory_order_release);
        next_->audioDeviceIOCallbackWithContext(inputs, numInputs, outputs, numOutputs, frames, context);
        inBlock_.store(false, std::memory_order_release);
    }

    void audioDeviceAboutToStart(juce::AudioIODevice* device) override
    {
        const auto rate = device->getCurrentSampleRate();
        period_.store(rate > 0.0 ? 1.0e6 * device->getCurrentBufferSizeSamples() / rate : 0.0,
                      std::memory_order_relaxed);
        next_->audioDeviceAboutToStart(device);
    }

    void audioDeviceStopped() override
    {
        period_.store(0.0, std::memory_order_relaxed);
        next_->audioDeviceStopped();
    }

    void audioDeviceError(const juce::String& message) override { next_->audioDeviceError(message); }

private:
    juce::AudioIODeviceCallback* next_{nullptr};
    std::atomic<double> started_{0.0};
    std::atomic<double> period_{0.0};
    std::atomic<bool> inBlock_{false};
};

BlockClock& blockClock()
{
    static BlockClock clock;
    return clock;
}

// Tracktion's DeviceManager is the card's callback through a private base; the
// conversion to that base is the one cast the language allows across access
// ([expr.cast]/4), and the one way to put the clock in front of it.
juce::AudioIODeviceCallback* tracktionCallback(tracktion::Engine& engine)
{
    return (juce::AudioIODeviceCallback*)&engine.getDeviceManager(); // NOLINT
}

// The formats whose plugins run in a host.
bool isHosted(const juce::PluginDescription& description)
{
    return description.pluginFormatName == "VST3" ||
           description.pluginFormatName == ClapPluginFormat::formatName;
}

RemotePluginInstance* remoteOf(tracktion::Plugin& plugin)
{
    auto* external = dynamic_cast<tracktion::ExternalPlugin*>(&plugin);
    return external != nullptr ? dynamic_cast<RemotePluginInstance*>(external->getAudioPluginInstance())
                               : nullptr;
}

} // namespace

namespace registry
{

double now() noexcept
{
    static const auto ticksPerMicrosecond =
        static_cast<double>(juce::Time::getHighResolutionTicksPerSecond()) / 1.0e6;
    return static_cast<double>(juce::Time::getHighResolutionTicks()) / ticksPerMicrosecond;
}

double deadline(double callStart, int frames, double sampleRate) noexcept
{
    // Asked while a card's block is being made: the plugins of that block
    // share half of its period. Otherwise (a test, a call outside the card)
    // the block's own length counts.
    const auto& clock = blockClock();
    const auto period = clock.period();
    const auto started = clock.started();
    if (clock.inBlock() && period > 0.0 && callStart >= started && callStart - started < period)
        return started + period / 2.0;
    const auto own = sampleRate > 0.0 ? 1.0e6 * frames / sampleRate : 0.0;
    return callStart + own / 2.0;
}

void addHost(std::uint32_t processId) noexcept
{
    if (processId == 0)
        return;
    for (auto& slot : hostProcesses)
    {
        auto empty = 0u;
        if (slot.compare_exchange_strong(empty, processId))
            return;
    }
}

void removeHost(std::uint32_t processId) noexcept
{
    if (processId == 0)
        return;
    for (auto& slot : hostProcesses)
    {
        auto wanted = processId;
        if (slot.compare_exchange_strong(wanted, 0u))
            return;
    }
}

void countLost() noexcept
{
    lost.fetch_add(1, std::memory_order_relaxed);
}

void countWake() noexcept
{
    wakes.fetch_add(1, std::memory_order_relaxed);
}

void healthChanged()
{
    broadcaster().sendChangeMessage();
}

void shortcut(int virtualKey, bool ctrl, bool shift, bool alt)
{
    if (shortcutHandler)
        shortcutHandler(virtualKey, ctrl, shift, alt);
}

void bypassAsked(std::uint32_t processId)
{
    // On the message thread, where the bus is.
    juce::MessageManager::callAsync(
        [processId]
        {
            if (bypassHandler)
                bypassHandler(processId);
        });
}

} // namespace registry

void install(tracktion::Engine& engine, const juce::File& hostExecutable)
{
    if (isInstalled.exchange(true))
        return;
    installedHost = hostExecutable;

    auto& plugins = engine.getPluginManager();
    plugins.createPluginInstance = [fallback = plugins.createPluginInstance, hostExecutable](
                                       const juce::PluginDescription& description,
                                       double rate,
                                       int blockSize,
                                       juce::String& error) -> std::unique_ptr<juce::AudioPluginInstance>
    {
        if (isHosted(description))
            return RemotePluginInstance::create(description, hostExecutable, error);
        return fallback(description, rate, blockSize, error);
    };

    auto& card = engine.getDeviceManager().deviceManager;
    auto* tracktion = tracktionCallback(engine);
    card.removeAudioCallback(tracktion);
    blockClock().setNext(tracktion);
    card.addAudioCallback(&blockClock());
    juce::Logger::writeToLog(juce::String::fromUTF8("isolement: chaque plugin dans son hôte, ") +
                             hostExecutable.getFullPathName());
}

void uninstall(tracktion::Engine& engine)
{
    if (!isInstalled.exchange(false))
        return;
    auto& card = engine.getDeviceManager().deviceManager;
    card.removeAudioCallback(&blockClock());
    card.addAudioCallback(tracktionCallback(engine));
}

bool installed() noexcept
{
    return isInstalled.load();
}

void startAhead(const std::vector<juce::PluginDescription>& descriptions)
{
    std::vector<juce::PluginDescription> hosted;
    for (const auto& description : descriptions)
        if (isHosted(description))
            hosted.push_back(description);
    if (installed() && !hosted.empty())
        RemotePluginInstance::startAhead(installedHost, hosted);
}

void dropAhead()
{
    RemotePluginInstance::dropAhead();
}

int takenAhead() noexcept
{
    return RemotePluginInstance::takenAhead();
}

bool startAlone(const juce::String& token, const juce::PluginDescription& description)
{
    return installed() && isHosted(description) &&
           RemotePluginInstance::startAlone(token, installedHost, description);
}

void dropAlone(const juce::String& token)
{
    RemotePluginInstance::dropAlone(token);
}

bool startingAlone(const juce::String& token)
{
    return RemotePluginInstance::startingAlone(token);
}

Status statusOf(tracktion::Plugin& plugin)
{
    Status status;
    auto* external = dynamic_cast<tracktion::ExternalPlugin*>(&plugin);
    if (external == nullptr || !installed())
        return status;
    status.name = external->getName();
    if (auto* remote = remoteOf(plugin); remote != nullptr)
    {
        status.health = remote->health();
        status.why = remote->why();
        return status;
    }
    // No instance at all: its host never started, or the plugin refused to
    // load in it. A plugin that is not installed is the projection's to say.
    if (external->getAudioPluginInstance() == nullptr &&
        relaunching().plugins.contains(plugin.state.getProperty(domainPluginIdProperty).toString()))
    {
        status.health = Health::starting;
        return status;
    }
    if (external->getAudioPluginInstance() == nullptr && external->getLoadError().isNotEmpty())
    {
        status.health = Health::failed;
        status.why = external->getLoadError();
    }
    return status;
}

void relaunch(tracktion::Plugin& plugin)
{
    if (auto* remote = remoteOf(plugin); remote != nullptr)
    {
        remote->relaunch();
        return;
    }
    if (auto* external = dynamic_cast<tracktion::ExternalPlugin*>(&plugin);
        external != nullptr && external->getAudioPluginInstance() == nullptr)
    {
        const auto token = plugin.state.getProperty(domainPluginIdProperty).toString();
        if (token.isNotEmpty() && startAlone(token, external->desc))
        {
            auto& store = relaunching();
            store.plugins[token] = tracktion::Selectable::WeakRef{&plugin};
            if (!store.listening)
                changes().addChangeListener(&store);
            store.listening = true;
            registry::healthChanged();
            return;
        }
        external->forceFullReinitialise();
        registry::healthChanged();
    }
}

void setShortcutHandler(std::function<void(int virtualKey, bool ctrl, bool shift, bool alt)> handler)
{
    shortcutHandler = std::move(handler);
}

juce::ChangeBroadcaster& changes()
{
    return broadcaster();
}

std::int64_t lostBlocks() noexcept
{
    return lost.load(std::memory_order_relaxed);
}

std::int64_t hostWakes() noexcept
{
    return wakes.load(std::memory_order_relaxed);
}

bool isHostProcess(std::uint32_t processId) noexcept
{
    if (processId == 0)
        return false;
    for (const auto& slot : hostProcesses)
        if (slot.load(std::memory_order_relaxed) == processId)
            return true;
    return false;
}

std::uint32_t hostProcessOf(tracktion::Plugin& plugin)
{
    auto* remote = remoteOf(plugin);
    return remote != nullptr ? remote->hostProcess() : 0u;
}

bool isIsolated(tracktion::Plugin& plugin)
{
    return remoteOf(plugin) != nullptr;
}

bool hasEditor(tracktion::Plugin& plugin)
{
    auto* remote = remoteOf(plugin);
    return remote != nullptr && remote->pluginHasEditor();
}

void showEditor(tracktion::Plugin& plugin, void* owner, bool software, const juce::ValueTree& frame)
{
    if (auto* remote = remoteOf(plugin); remote != nullptr)
        remote->showEditor(owner, software, frame);
}

void setBypassHandler(std::function<void(std::uint32_t processId)> handler)
{
    bypassHandler = std::move(handler);
}

void setEditorBypassed(tracktion::Plugin& plugin, bool bypassed)
{
    if (auto* remote = remoteOf(plugin); remote != nullptr)
        remote->setEditorBypassed(bypassed);
}

void closeEditor(tracktion::Plugin& plugin)
{
    if (auto* remote = remoteOf(plugin); remote != nullptr)
        remote->closeEditor();
}

bool editorIsOpen(tracktion::Plugin& plugin)
{
    auto* remote = remoteOf(plugin);
    return remote != nullptr && remote->editorIsOpen();
}

} // namespace daw::engine::isolation
