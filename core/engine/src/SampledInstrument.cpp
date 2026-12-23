// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/SampledInstrument.h"

#include "daw/engine/Isolation.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_cryptography/juce_cryptography.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace daw::engine
{
namespace
{

const juce::Identifier folderProperty{"dawInstrumentFolder"};

float fromDb(float db) noexcept
{
    return std::pow(10.0f, db / 20.0f);
}

// 60 dB down over `seconds`: the factor of one frame.
float fallOver(double seconds, double rate) noexcept
{
    return static_cast<float>(std::pow(10.0, -3.0 / std::max(1.0, seconds * rate)));
}

constexpr float silent = 0.001f; // 60 dB under the note: the voice is free

} // namespace

// ---------------------------------------------------------------------------
// SampleBank
// ---------------------------------------------------------------------------

const SampleZone* SampleBank::zoneFor(int key, int velocity) const noexcept
{
    for (const auto& zone : zones)
    {
        if (key >= zone.lowKey && key <= zone.highKey && velocity >= zone.lowVelocity &&
            velocity <= zone.highVelocity)
            return &zone;
    }
    return nullptr;
}

std::unique_ptr<SampleBank>
SampleBank::load(const juce::File& folder, juce::String& error, const std::atomic<bool>* cancel)
{
    const auto fail = [&error](const juce::String& why)
    {
        error = why;
        return std::unique_ptr<SampleBank>{};
    };

    const auto manifest = juce::JSON::parse(folder.getChildFile("instrument.json"));
    const auto* samples = manifest["samples"].getArray();
    if (samples == nullptr || samples->isEmpty())
        return fail("no instrument.json with samples in " + folder.getFullPathName());

    auto bank = std::make_unique<SampleBank>();
    bank->rate = static_cast<double>(manifest["rate"]);
    if (!(bank->rate >= 8000.0 && bank->rate <= 192000.0))
        return fail("instrument.json: no rate");

    std::size_t total = 0;
    for (const auto& sample : *samples)
        total +=
            static_cast<std::size_t>(std::max<juce::int64>(0, static_cast<juce::int64>(sample["frames"]))) +
            3;
    bank->pcm.reserve(total * 2);
    bank->zones.reserve(static_cast<std::size_t>(samples->size()));

    juce::FlacAudioFormat flac;
    for (const auto& sample : *samples)
    {
        if (cancel != nullptr && cancel->load())
            return fail("cancelled");

        const auto file = folder.getChildFile(sample["file"].toString());
        juce::MemoryBlock bytes;
        if (!file.loadFileAsData(bytes))
            return fail("missing: " + file.getFileName());
        if (juce::SHA256{bytes.getData(), bytes.getSize()}.toHexString() != sample["sha256"].toString())
            return fail("not the file of the manifest: " + file.getFileName());

        const std::unique_ptr<juce::AudioFormatReader> reader{
            flac.createReaderFor(new juce::MemoryInputStream{bytes, false}, true)};
        if (reader == nullptr || reader->numChannels != 2 || reader->lengthInSamples <= 0 ||
            reader->lengthInSamples != static_cast<juce::int64>(sample["frames"]) ||
            reader->sampleRate != bank->rate)
            return fail("not a stereo FLAC of the manifest's length and rate: " + file.getFileName());

        const auto frames = static_cast<std::size_t>(reader->lengthInSamples);
        std::vector<int> left(frames);
        std::vector<int> right(frames);
        int* channels[] = {left.data(), right.data()};
        if (!reader->read(channels, 2, 0, static_cast<int>(frames), false))
            return fail("unreadable: " + file.getFileName());

        SampleZone zone;
        zone.root = static_cast<int>(sample["root"]);
        zone.lowKey = static_cast<int>(sample["lokey"]);
        zone.highKey = static_cast<int>(sample["hikey"]);
        zone.lowVelocity = static_cast<int>(sample["lovel"]);
        zone.highVelocity = static_cast<int>(sample["hivel"]);
        zone.gainLowDb = static_cast<float>(static_cast<double>(sample["gain_lo_db"]));
        zone.gainHighDb = static_cast<float>(static_cast<double>(sample["gain_hi_db"]));
        zone.releaseSeconds = static_cast<float>(std::max(0.005, static_cast<double>(sample["release"])));
        zone.first = bank->pcm.size() / 2;
        zone.frames = frames;

        // A reader gives 32 bits, the sample in the high ones.
        const auto push = [&bank](int l, int r)
        {
            bank->pcm.push_back(static_cast<std::int16_t>(l >> 16));
            bank->pcm.push_back(static_cast<std::int16_t>(r >> 16));
        };
        push(left[0], right[0]);
        for (std::size_t frame = 0; frame < frames; ++frame)
            push(left[frame], right[frame]);
        push(0, 0);
        push(0, 0);
        bank->zones.push_back(zone);
    }
    return bank;
}

// ---------------------------------------------------------------------------
// SampledVoices
// ---------------------------------------------------------------------------

void SampledVoices::prepare(double outputRate) noexcept
{
    outputRate_ = outputRate > 0.0 ? outputRate : 48000.0;
    for (auto& voice : voices_)
        voice.zone = nullptr;
}

void SampledVoices::release(Voice& voice, int offset) noexcept
{
    if (voice.zone != nullptr && !voice.released && (voice.releaseIn < 0 || offset < voice.releaseIn))
        voice.releaseIn = std::max(offset, voice.startIn);
}

void SampledVoices::noteOn(const SampleBank& bank, int key, int velocity, int offset) noexcept
{
    velocity = std::clamp(velocity, 1, 127);
    const auto* zone = bank.zoneFor(key, velocity);
    if (zone == nullptr || zone->frames == 0)
        return;

    // A key struck again: what it was playing falls, as when the damper comes back before the hammer.
    noteOff(key, offset);

    // A free voice; else the oldest released one; else the oldest.
    Voice* chosen = nullptr;
    for (auto& voice : voices_)
    {
        if (voice.zone == nullptr)
        {
            chosen = &voice;
            break;
        }
        const bool better = chosen == nullptr || (voice.released && !chosen->released) ||
                            (voice.released == chosen->released && voice.age < chosen->age);
        if (better)
            chosen = &voice;
    }

    const auto span = static_cast<float>(std::max(1, zone->highVelocity - zone->lowVelocity));
    const auto along = static_cast<float>(velocity - zone->lowVelocity) / span;
    *chosen = Voice{};
    chosen->zone = zone;
    chosen->key = key;
    chosen->step = std::pow(2.0, (key - zone->root) / 12.0) * bank.rate / outputRate_;
    chosen->gain = fromDb(zone->gainLowDb + (zone->gainHighDb - zone->gainLowDb) * along) / 32768.0f;
    chosen->fall = fallOver(zone->releaseSeconds, outputRate_);
    chosen->startIn = std::max(0, offset);
    chosen->age = ++clock_;
}

void SampledVoices::noteOff(int key, int offset) noexcept
{
    for (auto& voice : voices_)
    {
        if (voice.key == key)
            release(voice, std::max(0, offset));
    }
}

void SampledVoices::allOff() noexcept
{
    for (auto& voice : voices_)
    {
        if (voice.zone == nullptr)
            continue;
        voice.released = true;
        voice.releaseIn = -1;
        voice.fall = fallOver(0.010, outputRate_);
    }
}

int SampledVoices::playing() const noexcept
{
    return static_cast<int>(std::count_if(
        voices_.begin(), voices_.end(), [](const Voice& voice) { return voice.zone != nullptr; }));
}

void SampledVoices::render(const SampleBank& bank, float* left, float* right, int frames) noexcept
{
    for (auto& voice : voices_)
    {
        if (voice.zone == nullptr)
            continue;

        const auto* base = bank.pcm.data() + voice.zone->first * 2;
        const auto end = static_cast<double>(voice.zone->frames);
        auto frame = std::min(voice.startIn, frames);
        voice.startIn -= frame;
        if (voice.releaseIn >= 0)
            voice.releaseIn -= frame; // counted from the start of the block, like the start

        for (; frame < frames; ++frame)
        {
            if (voice.releaseIn == 0)
                voice.released = true;
            if (voice.releaseIn >= 0)
                --voice.releaseIn;
            if (voice.position >= end || voice.envelope < silent)
            {
                voice.zone = nullptr;
                break;
            }

            const auto index = static_cast<std::size_t>(voice.position);
            const auto t = static_cast<float>(voice.position - static_cast<double>(index));
            const auto* p = base + index * 2; // p[0..1] is the frame before `index`
            const auto level = voice.gain * voice.envelope;
            for (int channel = 0; channel < 2; ++channel)
            {
                const auto y0 = static_cast<float>(p[channel]);
                const auto y1 = static_cast<float>(p[2 + channel]);
                const auto y2 = static_cast<float>(p[4 + channel]);
                const auto y3 = static_cast<float>(p[6 + channel]);
                const auto c1 = 0.5f * (y2 - y0);
                const auto c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
                const auto c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
                (channel == 0 ? left : right)[frame] += (((c3 * t + c2) * t + c1) * t + y1) * level;
            }
            voice.position += voice.step;
            if (voice.released)
                voice.envelope *= voice.fall;
        }
    }
}

// ---------------------------------------------------------------------------
// instruments
// ---------------------------------------------------------------------------

namespace instruments
{
namespace
{

struct Loaded
{
    Slot slot;
    std::unique_ptr<SampleBank> bank;
    juce::String failure;
    std::thread thread;
};

struct Library
{
    std::mutex mutex;
    juce::File root;
    std::map<juce::String, std::unique_ptr<Loaded>> loaded; // by full path
    std::atomic<bool> cancel{false};

    ~Library()
    {
        cancel = true;
        for (auto& entry : loaded)
        {
            if (entry.second->thread.joinable())
                entry.second->thread.join();
        }
    }
};

Library& library()
{
    static Library instance;
    return instance;
}

Loaded* find(const juce::String& folder)
{
    auto& all = library();
    const std::scoped_lock lock{all.mutex};
    const auto found = all.loaded.find(all.root.getChildFile(folder).getFullPathName());
    return found == all.loaded.end() ? nullptr : found->second.get();
}

} // namespace

void setRoot(const juce::File& root)
{
    auto& all = library();
    const std::scoped_lock lock{all.mutex};
    all.root = root;
}

juce::File root()
{
    auto& all = library();
    const std::scoped_lock lock{all.mutex};
    return all.root;
}

Slot& slot(const juce::String& folder)
{
    auto& all = library();
    const std::scoped_lock lock{all.mutex};
    const auto path = all.root.getChildFile(folder);
    auto& entry = all.loaded[path.getFullPathName()];
    if (entry == nullptr)
    {
        entry = std::make_unique<Loaded>();
        entry->slot.state = State::loading;
        auto* loading = entry.get();
        entry->thread = std::thread{
            [loading, path, &all]
            {
                juce::Thread::setCurrentThreadName("Proof instrument");
                const auto started = juce::Time::getMillisecondCounterHiRes();
                loading->bank = SampleBank::load(path, loading->failure, &all.cancel);
                loading->slot.bank = loading->bank.get();
                loading->slot.state = loading->bank != nullptr ? State::ready : State::failed;
                if (all.cancel)
                    return;
                const auto took =
                    juce::String{(juce::Time::getMillisecondCounterHiRes() - started) / 1000.0, 2};
                juce::Logger::writeToLog(
                    loading->bank != nullptr
                        ? "instrument: " + path.getFileName() + " loaded in " + took + " s, " +
                              juce::String{static_cast<int>(loading->bank->zones.size())} + " samples, " +
                              juce::String{static_cast<int>(loading->bank->pcm.size() / 500000)} + " MB"
                        : "instrument: " + path.getFileName() + " does not load: " + loading->failure);
                // The screen follows what a plugin becomes through this one voice.
                isolation::changes().sendChangeMessage();
            }};
    }
    return entry->slot;
}

State state(const juce::String& folder)
{
    const auto* loaded = find(folder);
    return loaded != nullptr ? loaded->slot.state.load() : State::absent;
}

bool anyLoading()
{
    auto& all = library();
    const std::scoped_lock lock{all.mutex};
    return std::any_of(all.loaded.begin(),
                       all.loaded.end(),
                       [](const auto& entry) { return entry.second->slot.state == State::loading; });
}

} // namespace instruments

// ---------------------------------------------------------------------------
// SampledInstrumentPlugin
// ---------------------------------------------------------------------------

const char* SampledInstrumentPlugin::xmlTypeName = "dawSampledInstrument";

SampledInstrumentPlugin::SampledInstrumentPlugin(tracktion::PluginCreationInfo info)
    : tracktion::Plugin(info)
{
    // A copy of the Edit (a render) is built from the tree: it plays the same folder, already loaded.
    if (const auto folder = state.getProperty(folderProperty).toString(); folder.isNotEmpty())
        slot_ = &instruments::slot(folder);
}

SampledInstrumentPlugin::~SampledInstrumentPlugin()
{
    notifyListenersOfDeletion();
}

void SampledInstrumentPlugin::setInstrument(const juce::String& folder)
{
    if (folder == instrument())
        return;
    state.setProperty(folderProperty, folder, nullptr);
    slot_ = folder.isNotEmpty() ? &instruments::slot(folder) : nullptr;
    reset_ = true;
}

juce::String SampledInstrumentPlugin::instrument() const
{
    return state.getProperty(folderProperty).toString();
}

void SampledInstrumentPlugin::initialise(const tracktion::PluginInitialisationInfo& info)
{
    voices_.prepare(info.sampleRate);
}

void SampledInstrumentPlugin::reset()
{
    reset_ = true;
}

void SampledInstrumentPlugin::applyToBuffer(const tracktion::PluginRenderContext& context)
{
    const juce::ScopedNoDenormals noDenormals;
    if (context.destBuffer == nullptr || context.bufferNumSamples <= 0)
        return;
    tracktion::clearChannels(*context.destBuffer, 2, -1, context.bufferStartSample, context.bufferNumSamples);

    // Until its samples are there, a channel is silent: its case says « charge… ».
    auto* slot = slot_.load();
    const auto* bank = slot != nullptr ? slot->bank.load() : nullptr;
    if (bank == nullptr || context.destBuffer->getNumChannels() < 2)
        return;

    if (reset_.exchange(false))
        voices_.allOff();

    if (context.bufferForMidiMessages != nullptr)
    {
        if (context.bufferForMidiMessages->isAllNotesOff)
            voices_.allOff();
        for (const auto& message : *context.bufferForMidiMessages)
        {
            const auto offset = std::clamp(
                juce::roundToInt(message.getTimeStamp() * sampleRate), 0, context.bufferNumSamples - 1);
            if (message.isNoteOn())
                voices_.noteOn(*bank, message.getNoteNumber(), message.getVelocity(), offset);
            else if (message.isNoteOff())
                voices_.noteOff(message.getNoteNumber(), offset);
            else if (message.isAllNotesOff() || message.isAllSoundOff())
                voices_.allOff();
        }
    }

    voices_.render(*bank,
                   context.destBuffer->getWritePointer(0, context.bufferStartSample),
                   context.destBuffer->getWritePointer(1, context.bufferStartSample),
                   context.bufferNumSamples);
}

} // namespace daw::engine
