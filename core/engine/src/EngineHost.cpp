// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/EngineHost.h"

#include "daw/engine/ClapPluginFormat.h"
#include "daw/engine/EchoPlugin.h"
#include "daw/engine/FluxTap.h"
#include "daw/engine/Isolation.h"
#include "daw/engine/LimiterPlugin.h"
#include "daw/engine/LiveInput.h"
#include "daw/engine/MeterTap.h"
#include "daw/engine/MixTap.h"
#include "daw/engine/ReverbPlugin.h"
#include "daw/engine/SampledInstrument.h"

#if JUCE_WINDOWS
namespace juce
{
// Counted by docs/correctifs/juce-wasapi-questions.patch.
extern std::atomic<int> wasapiServiceQuestions;
} // namespace juce
#endif

namespace daw::engine
{

bool EngineHost::runAsPluginScannerIfAsked(const juce::String& commandLine)
{
    // Tracktion's own child-process scanner. When this returns true the process
    // is a scanner: it talks to its parent over a pipe and nothing else.
    return tracktion::PluginManager::startChildProcessPluginScan(commandLine);
}

namespace
{

// Tracktion's settings, kept in a folder given rather than in %APPDATA%.
//
// No input: the engine opens the card's output alone. A setup kept
// before, with the input Tracktion opened then, is read without it, and the
// next one written has none.
//
// Without a card: Windows' audio service did not answer before the engine
// was built, and Tracktion would open the card the settings name, on the
// message thread. It is handed the same setup with no output and no input, so
// it opens nothing, and the person's is held back for the keeper to open once
// the service answers. A setup with no card at all is never written: what
// Tracktion writes back meanwhile is not kept, and the next session opens the
// person's card.
class FolderPropertyStorage final : public tracktion::PropertyStorage
{
public:
    FolderPropertyStorage(const juce::String& applicationName, juce::File folder)
        : tracktion::PropertyStorage{applicationName}
        , folder_{std::move(folder)}
    {
    }

    juce::File getAppPrefsFolder() override
    {
        if (!folder_.isDirectory())
            folder_.createDirectory();
        return folder_;
    }

    std::unique_ptr<juce::XmlElement> getXmlProperty(tracktion::SettingID setting) override
    {
        auto xml = tracktion::PropertyStorage::getXmlProperty(setting);
        if (setting != tracktion::SettingID::audio_device_setup)
            return xml;
        if (xml != nullptr)
            withoutInput(*xml);
        if (!std::exchange(withoutCard_, false))
            return xml;
        if (xml == nullptr)
            xml = std::make_unique<juce::XmlElement>("DEVICESETUP");
        else
            held_ = std::make_unique<juce::XmlElement>(*xml);
        xml->removeAttribute("audioDeviceName");
        xml->setAttribute("audioOutputDeviceName", juce::String{});
        xml->setAttribute("audioInputDeviceName", juce::String{});
        return xml;
    }

    // Proof sends nothing to a MIDI output, and Tracktion opens every one it finds. On
    // Windows the default one, « Microsoft GS Wavetable Synth », renders through a WASAPI stream
    // of wdmaud.drv inside our process: when a Bluetooth headset arrived, its thread wrote into a
    // null render buffer (the crash, memcpy under wdmaud.drv+0x20a1a, over
    // AudioSes.dll). Opening it also held the message thread 125 to 330 ms at each launch.
    std::unique_ptr<juce::XmlElement> getXmlPropertyItem(tracktion::SettingID setting,
                                                         juce::StringRef item) override
    {
        auto xml = tracktion::PropertyStorage::getXmlPropertyItem(setting, item);
        if (setting != tracktion::SettingID::midiout)
            return xml;
        if (xml == nullptr)
            xml = std::make_unique<juce::XmlElement>("SETTINGS");
        xml->setAttribute("enabled", false);
        return xml;
    }

    void setXmlProperty(tracktion::SettingID setting, const juce::XmlElement& xml) override
    {
        if (setting == tracktion::SettingID::audio_device_setup &&
            xml.getStringAttribute("audioOutputDeviceName").isEmpty() &&
            xml.getStringAttribute("audioInputDeviceName").isEmpty() &&
            xml.getStringAttribute("audioDeviceName").isEmpty())
            return;
        tracktion::PropertyStorage::setXmlProperty(setting, xml);
    }

    // The person's setup, given back once; nothing when there was none (a
    // machine where Tracktion opens Windows' default and keeps no setup).
    [[nodiscard]] std::unique_ptr<juce::XmlElement> release() { return std::move(held_); }

    // The output the setup names, before the engine opens it; empty for
    // Windows' default.
    [[nodiscard]] juce::String outputName()
    {
        const auto xml = tracktion::PropertyStorage::getXmlProperty(tracktion::SettingID::audio_device_setup);
        if (xml == nullptr)
            return {};
        return xml->getStringAttribute("audioOutputDeviceName");
    }

    void startWithoutCard() { withoutCard_ = true; }

private:
    // JUCE opens the input a setup names whatever the channels asked for.
    static void withoutInput(juce::XmlElement& xml)
    {
        xml.setAttribute("audioInputDeviceName", juce::String{});
        xml.removeAttribute("audioDeviceInChans");
    }

    juce::File folder_;
    bool withoutCard_{false};
    std::unique_ptr<juce::XmlElement> held_;
};

// How long the start waits for Windows' audio service before building the
// engine without a card. Measured on the reference laptop: it answers in
// tens of milliseconds, and in up to 3.3 s on a slow day; past this the card
// opens a second later, from the keeper, instead of the window waiting.
constexpr int startAnswerMs = 2000;
// With the opening window, the start waits on past it, looking this
// often whether the service answered or the person opened without the sound.
constexpr int waitLookMs = 250;
// What a look of the keeper waits for it: a lost headset reopens in the same
// look, a service that does not answer costs the screen this much a second.
constexpr int keeperAnswerMs = 100;

// What Tracktion lets an Edit hold. Its defaults — four plugins on the
// master, sixteen on a track — were met in earlier versions already (the master's
// fader and meter left room for two effects), and the taps of the audio flux
// put one more after every effect. A chain is limited by what the
// machine plays in time, not by a count.
//
// No input: Tracktion opens the card's input with its
// output by default, and nothing reads it — the audio take and the voice open
// the microphone themselves, during the take or the press only. Opening it
// cost the start its questions to Windows' audio service, and kept the
// microphone open for the whole session.
class Behaviour final : public tracktion::EngineBehaviour
{
public:
    bool shouldOpenAudioInputByDefault() override { return false; }

    tracktion::EditLimits getEditLimits() override
    {
        tracktion::EditLimits limits;
        limits.maxPluginsOnTrack = 128;
        limits.maxNumMasterPlugins = 128;
        return limits;
    }
};

} // namespace

juce::File EngineHost::personalFolder(const juce::String& applicationName)
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile(applicationName);
}

EngineHost::EngineHost(const juce::String& applicationName)
    : EngineHost{applicationName, personalFolder(applicationName)}
{
}

EngineHost::EngineHost(const juce::String& applicationName, const juce::File& settingsFolder)
    : EngineHost{applicationName, settingsFolder, AudioService::ask}
{
}

EngineHost::EngineHost(const juce::String& applicationName,
                       const juce::File& settingsFolder,
                       AudioService::Question question,
                       Opening opening)
    : service_{std::move(question)}
    , settingsFolder_{settingsFolder}
{
    // The instruments Proof ships are beside the executable, installed or built; a test
    // that plays one names its own folder first.
    if (instruments::root() == juce::File{})
        instruments::setRoot(juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                                 .getParentDirectory()
                                 .getChildFile("instruments"));

    auto storageOwned = std::make_unique<FolderPropertyStorage>(applicationName, settingsFolder);
    auto* storage = storageOwned.get();
    auto card = storage->outputName();
    if (opening.card)
        opening.card(card);

    // Windows' audio service asked before Tracktion opens the card.
    const auto asked = juce::Time::getMillisecondCounterHiRes();
    const auto waited = [asked] { return juce::Time::getMillisecondCounterHiRes() - asked; };
    auto answered = service_.answers(startAnswerMs);
    while (!answered && opening.keepWaiting && opening.keepWaiting(waited()))
        answered = service_.answers(waitLookMs);
    juce::Logger::writeToLog(
        answered ? juce::String::fromUTF8("audio: le service audio de Windows a répondu en ") +
                       juce::String(waited(), 1) + " ms"
                 : juce::String::fromUTF8("audio: le service audio de Windows ne répond pas en ") +
                       juce::String(waited(), 0) + " ms : le moteur part sans carte");
    if (!answered)
        storage->startWithoutCard();
    // Said again once the service answers: Windows' default output, which
    // it names, or the card again after a wait that was said in its place.
    if (answered && opening.card)
    {
        if (card.isEmpty())
            card = juce::String::fromUTF8(AudioService::defaultOutput().c_str());
        opening.card(card);
    }
    engine_ =
        std::make_unique<tracktion::Engine>(std::move(storageOwned), nullptr, std::make_unique<Behaviour>());

    // Tracktion opens the audio device while the Engine is being constructed,
    // but it builds its list of wave devices from an async update, so the list
    // is still empty when the constructor returns. An Edit created and played
    // before that update has run is bound to no output at all: the transport
    // reports that it is running, and not one sample leaves the machine.
    //
    // Flushing it here is what makes the constructor mean what it says: when
    // it returns, the engine is usable. The alternative — waiting for the
    // message loop — would make "is the engine ready" depend on who calls it
    // and when, which is exactly the kind of question a caller should not have
    // to ask.
    engine_->getDeviceManager().dispatchPendingUpdates();
    output_ = std::make_unique<AudioOutputKeeper>(engine_->getDeviceManager().deviceManager);
    output_->onLost = [this] { live_.silence(domain::live::now()); };
    audio_ = std::make_unique<AudioSettings>(
        engine_->getDeviceManager().deviceManager, *output_, settingsFolder.getChildFile("carte-audio.json"));
    audio_->beforeReopen = [this] { live_.silence(domain::live::now()); };
    output_->serviceAnswers = [this] { return service_.answers(keeperAnswerMs); };
    if (!answered)
        output_->openWhenAnswered(
            [this, storage]
            {
                // As Tracktion opens it (DeviceManager::loadSettings): what the
                // person's settings say, a card that is gone giving Windows'
                // default; with no settings, Windows' default output and input.
                auto& devices = engine_->getDeviceManager().deviceManager;
                const auto inputs = engine_->getEngineBehaviour().shouldOpenAudioInputByDefault()
                                        ? tracktion::DeviceManager::defaultNumChannelsToOpen
                                        : 0;
                const auto outputs = tracktion::DeviceManager::defaultNumChannelsToOpen;
                if (auto setup = storage->release(); setup != nullptr)
                    static_cast<void>(devices.initialise(inputs, outputs, setup.get(), true));
                else
                    static_cast<void>(devices.initialiseWithDefaultDevices(inputs, outputs));
            });

    auto& pluginManager = engine_->getPluginManager();

    // CLAP hosting is ours: neither JUCE nor Tracktion knows the format. Added
    // here, it becomes just another juce::AudioPluginFormat, so scanning,
    // instantiation and the projection treat VST3 and CLAP the same way.
    pluginManager.pluginFormatManager.addFormat(std::make_unique<ClapPluginFormat>());

    // The level taps the projector places at the end of every chain. A type
    // Tracktion has to know before an Edit can hold one.
    pluginManager.createBuiltInType<MeterTapPlugin>();

    // The notes played live, first in the chain of every track.
    pluginManager.createBuiltInType<LiveInputPlugin>();

    // The limiter of the DAW, the domain's kernel.
    pluginManager.createBuiltInType<LimiterPlugin>();
    // Its reverb and its echo, the domain's kernels too.
    pluginManager.createBuiltInType<ReverbPlugin>();
    pluginManager.createBuiltInType<EchoPlugin>();
    // The instruments Proof ships: the piano.
    pluginManager.createBuiltInType<SampledInstrumentPlugin>();

    // The ear of the mix measurement, only ever in a copy of the Edit.
    pluginManager.createBuiltInType<MixTap>();

    // The taps of the audio flux, at every state of every chain.
    pluginManager.createBuiltInType<FluxTapPlugin>();

    // A plugin that crashes must take a scanner process down, never the DAW.
    pluginManager.setUsesSeparateProcessForScanning(true);

    catalogue_ = std::make_unique<PluginCatalogue>(*engine_, settingsFolder.getChildFile("plugins.xml"));
    catalogue_->load();

    edit_ = std::make_unique<tracktion::Edit>(*engine_, tracktion::Edit::forEditing);

    // Tracktion has its own UndoManager. It stays unused: undo belongs to the
    // Command Bus, and two histories would drift apart the first time one of
    // them was asked to go back. Every mutation below passes nullptr where an
    // UndoManager is expected.
    edit_->getUndoManager().clearUndoHistory();

    juce::Logger::writeToLog("audio: carte : " + describeCard());
    juce::Logger::writeToLog(
        "audio: " + juce::String(serviceQuestions()) +
        juce::String::fromUTF8(" questions au service audio de Windows pour ouvrir la carte"));
}

int EngineHost::serviceQuestions()
{
#if JUCE_WINDOWS
    return juce::wasapiServiceQuestions.load(std::memory_order_relaxed);
#else
    return 0;
#endif
}

juce::String EngineHost::describeCard()
{
    auto& devices = engine_->getDeviceManager().deviceManager;
    auto* device = devices.getCurrentAudioDevice();
    if (device == nullptr)
        return "aucune";
    const auto setup = devices.getAudioDeviceSetup();
    juce::StringArray rates;
    for (const auto rate : device->getAvailableSampleRates())
        rates.add(juce::String(rate, 0));
    juce::StringArray buffers;
    for (const auto size : device->getAvailableBufferSizes())
        buffers.add(juce::String(size));
    const auto channels = [](const juce::BigInteger& active, const juce::StringArray& names)
    { return juce::String(active.countNumberOfSetBits()) + " voies sur " + juce::String(names.size()); };
    return devices.getCurrentAudioDeviceType() + juce::String::fromUTF8(" ; sortie « ") +
           setup.outputDeviceName + juce::String::fromUTF8(" », ") +
           channels(device->getActiveOutputChannels(), device->getOutputChannelNames()) +
           juce::String::fromUTF8(" ; entrée « ") + setup.inputDeviceName + juce::String::fromUTF8(" », ") +
           channels(device->getActiveInputChannels(), device->getInputChannelNames()) + " ; " +
           juce::String(device->getCurrentSampleRate(), 0) + " Hz, tampon " +
           juce::String(device->getCurrentBufferSizeSamples()) + ", latence de sortie " +
           juce::String(device->getOutputLatencyInSamples()) + " ; offerts : " + rates.joinIntoString(" ") +
           " Hz, tampons " + buffers.joinIntoString(" ");
}

void EngineHost::isolatePlugins(const juce::File& hostExecutable)
{
    isolation::install(*engine_, hostExecutable);
}

EngineHost::~EngineHost()
{
    // The plugins and their hosts go first, then the clock leaves the card.
    if (isolation::installed())
    {
        edit_.reset();
        isolation::uninstall(*engine_);
    }
}

} // namespace daw::engine
