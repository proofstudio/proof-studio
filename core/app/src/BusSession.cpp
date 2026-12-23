// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "BusSession.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/rights/Rights.h"
#include "daw/ui/Tokens.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace daw::app
{
namespace
{

constexpr int progressPollMs = 100;
constexpr double probeSeconds = 2.0;

using domain::written;

juce::AudioBuffer<float> readAll(const juce::File& file)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader{formats.createReaderFor(file)};
    if (reader == nullptr || reader->lengthInSamples <= 0)
        return {};
    juce::AudioBuffer<float> buffer{static_cast<int>(reader->numChannels),
                                    static_cast<int>(reader->lengthInSamples)};
    reader->read(&buffer, 0, buffer.getNumSamples(), 0, true, true);
    return buffer;
}

double rmsDb(const juce::AudioBuffer<float>& buffer)
{
    double sum = 0.0;
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
    {
        const auto rms = buffer.getRMSLevel(channel, 0, buffer.getNumSamples());
        sum += static_cast<double>(rms) * rms;
    }
    const auto mean = sum / std::max(1, buffer.getNumChannels());
    return mean > 0.0 ? 10.0 * std::log10(mean) : -240.0;
}

// The after against the before, sample by sample, in dB under the before:
// -240 for the same samples.
double apartDb(const juce::AudioBuffer<float>& after, const juce::AudioBuffer<float>& before)
{
    const auto samples = std::min(after.getNumSamples(), before.getNumSamples());
    const auto channels = std::min(after.getNumChannels(), before.getNumChannels());
    if (samples <= 0 || channels <= 0)
        return 0.0;
    juce::AudioBuffer<float> difference{channels, samples};
    for (int channel = 0; channel < channels; ++channel)
    {
        difference.copyFrom(channel, 0, after, channel, 0, samples);
        difference.addFrom(channel, 0, before, channel, 0, samples, -1.0f);
    }
    return rmsDb(difference) - rmsDb(before);
}

// The part of `reference` in `heard`, at zero delay: <heard, reference> over
// <reference, reference>, in dB.
std::optional<double> shareDb(const juce::AudioBuffer<float>& heard,
                              const juce::AudioBuffer<float>& reference)
{
    const auto samples = std::min(heard.getNumSamples(), reference.getNumSamples());
    double cross = 0.0;
    double energy = 0.0;
    for (int channel = 0; channel < std::min(heard.getNumChannels(), reference.getNumChannels()); ++channel)
        for (int index = 0; index < samples; ++index)
        {
            cross +=
                static_cast<double>(heard.getSample(channel, index)) * reference.getSample(channel, index);
            energy += static_cast<double>(reference.getSample(channel, index)) *
                      reference.getSample(channel, index);
        }
    if (energy <= 0.0)
        return std::nullopt;
    const auto gain = std::abs(cross / energy);
    return gain > 0.0 ? 20.0 * std::log10(gain) : -240.0;
}

// A known noise, as a sample of the project's store.
std::optional<domain::SampleRef> probeNoise(engine::ContentStore& store)
{
    constexpr double rate = 48000.0;
    juce::AudioBuffer<float> buffer{1, static_cast<int>(probeSeconds * rate)};
    juce::Random random{2024};
    for (int index = 0; index < buffer.getNumSamples(); ++index)
        buffer.setSample(0, index, 0.25f * (2.0f * random.nextFloat() - 1.0f));
    juce::MemoryBlock bytes;
    {
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream>(bytes, false);
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor(
            stream,
            juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(1).withBitsPerSample(24));
        if (writer == nullptr || !writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()))
            return std::nullopt;
    }
    const auto blob = store.put(bytes.getData(), bytes.getSize());
    if (!blob.ok())
        return std::nullopt;
    domain::SampleRef sample;
    sample.blob = blob.value();
    sample.name = "sonde.wav";
    sample.format = "wav";
    sample.seconds = probeSeconds;
    return sample;
}

} // namespace

BusSession::BusSession(Wiring wiring)
    : wiring_{std::move(wiring)}
{
    if (wiring_.device != nullptr)
    {
        comparison_ =
            std::make_unique<MixComparison>(*wiring_.device, &wiring_.bus, wiring_.clock, &wiring_.state);
        comparison_->onStoppedBySong = [this] { sendChangeMessage(); };
    }
}

BusSession::~BusSession()
{
    alive_->store(false);
    cancelled_.store(true);
    if (worker_ != nullptr)
        worker_->stop(); // as ~MixSession: no message is delivered any more
    stopTimer();
    clearTry();
}

void BusSession::join()
{
    if (worker_ != nullptr)
        worker_->join();
}

void BusSession::setStage(Stage stage, std::string status)
{
    stage_ = stage;
    status_ = std::move(status);
    sendChangeMessage();
}

void BusSession::timerCallback()
{
    sendChangeMessage();
}

juce::File BusSession::answersFile() const
{
    return wiring_.settings.getChildFile("types-plugins.json");
}

std::string BusSession::answerKey(const domain::PluginRef& ref)
{
    return ref.format + ":" + ref.identifier;
}

std::optional<domain::buses::Kind> BusSession::answerFor(const domain::PluginRef& ref) const
{
    if (wiring_.settings == juce::File{})
        return std::nullopt;
    const auto kept =
        juce::JSON::parse(answersFile()).getProperty(juce::String::fromUTF8(answerKey(ref).c_str()), {});
    return domain::buses::kindFromString(kept.toString().toStdString());
}

domain::buses::Recognition BusSession::recognitionOf(const domain::PluginRef& ref) const
{
    juce::String category;
    bool instrument = false;
    if (wiring_.catalogue != nullptr)
        if (const auto found = wiring_.catalogue->find(ref); found)
        {
            category = found->category;
            instrument = found->isInstrument;
        }
    return domain::buses::recognise(ref.name, category.toStdString(), instrument, answerFor(ref));
}

void BusSession::propose()
{
    if (stage_ == Stage::trying)
        return; // its thread reads the renders a new search would take away
    if (!domain::rights::allows(domain::rights::Feature::buses))
    {
        setStage(Stage::failed, domain::rights::refusal(domain::rights::Feature::buses));
        return;
    }
    clearTry();
    proposals_ = domain::buses::propose(wiring_.state,
                                        [this](const domain::PluginRef& ref) { return recognitionOf(ref); });
    const auto asked = static_cast<std::size_t>(std::count_if(
        proposals_.begin(), proposals_.end(), [](const auto& shared) { return shared.toAsk(); }));
    setStage(Stage::idle,
             proposals_.empty() ? tr("Aucun effet partagé à proposer.")
                                : tr("{1} proposition{1<2||s} d'insert{2}",
                                     proposals_.size(),
                                     (asked == 0 ? std::string{"."} : tr(", dont {1} à dire.", asked))));
}

void BusSession::answer(std::size_t proposal, domain::buses::Kind kind)
{
    if (stage_ == Stage::trying || proposal >= proposals_.size() ||
        proposals_[proposal].way != domain::buses::Way::send || wiring_.settings == juce::File{})
        return;
    const auto& ref = proposals_[proposal].plugin.ref;

    // Kept on this machine, never in the project: what a plugin is does not
    // change from one song to the next.
    auto kept = juce::JSON::parse(answersFile());
    auto* object = kept.getDynamicObject();
    if (object == nullptr)
    {
        kept = juce::var{new juce::DynamicObject()};
        object = kept.getDynamicObject();
    }
    object->setProperty(juce::String::fromUTF8(answerKey(ref).c_str()),
                        juce::String{domain::buses::toString(kind)});
    static_cast<void>(wiring_.settings.createDirectory());
    static_cast<void>(answersFile().replaceWithText(juce::JSON::toString(kept)));
    juce::Logger::writeToLog(juce::String::fromUTF8(
        ("bus: « " + ref.name + " » dit « " + domain::buses::toString(kind) + " »").c_str()));
    propose();
}

void BusSession::clearTry()
{
    // A trial still waiting for its hosts is dropped with them: its callback finds another token.
    hosts_.clear();
    ++trying_;
    if (comparison_ != nullptr)
        comparison_->unload();
    tried_.reset();
    result_.reset();
    proposedState_.reset();
    proposedFlux_.clear();
    before_.reset();
    after_.reset();
    probeWith_.reset();
    probeWithout_.reset();
    static_cast<void>(beforeFile_.deleteFile());
    static_cast<void>(afterFile_.deleteFile());
    beforeFile_ = afterFile_ = juce::File{};
}

void BusSession::tryOut(std::size_t proposal)
{
    if (stage_ == Stage::trying || proposal >= proposals_.size() || proposals_[proposal].toAsk())
        return;
    join();
    clearTry();
    if (engine::pluginsStarting(wiring_.state))
    {
        // As the export: the copies would be rendered without a plugin that is not in the Edit yet.
        setStage(Stage::failed, tr("Des plugins du projet démarrent encore : essaie dans un instant."));
        return;
    }

    // The hosts of the two copies of the project (before, after) start first, each alone, off the message
    // thread: thirty plugins held the screen about 11 s per copy. The trial goes on once all
    // answered.
    setStage(Stage::trying, tr("Les plugins démarrent pour les copies du morceau…"));
    const auto token = ++trying_;
    hostsLeft_ = 2;
    hosts_.clear();
    for (int copy = 0; copy < 2; ++copy)
        hosts_.push_back(std::make_unique<engine::CopyHosts>(
            wiring_.edit,
            [this, alive = alive_, token, proposal]
            {
                juce::MessageManager::callAsync(
                    [this, alive, token, proposal]
                    {
                        if (!alive->load() || token != trying_ || --hostsLeft_ > 0)
                            return;
                        hosts_.clear();
                        tryCopies(proposal);
                    });
            }));
}

void BusSession::tryCopies(std::size_t proposal)
{
    if (proposal >= proposals_.size())
    {
        setStage(Stage::failed, tr("La proposition n'a pas pu être essayée."));
        return;
    }
    if (engine::pluginsStarting(wiring_.state))
    {
        // A plugin added while the hosts started: not among them, and not in the Edit yet.
        setStage(Stage::failed, tr("Des plugins du projet démarrent encore : essaie dans un instant."));
        return;
    }
    const auto& shared = proposals_[proposal];

    // The proposal on a copy of the project: the commands it would write.
    proposedBus_ = domain::TrackId::generate();
    proposedPlugin_ = domain::PluginId::generate();
    auto proposed = std::make_shared<domain::ProjectState>(wiring_.state);
    const auto name = shared.way == domain::buses::Way::send ? tr("Insert d'envoi") : tr("Insert de groupe");
    for (const auto& command : domain::buses::compile(shared, proposedBus_, name, proposedPlugin_))
        static_cast<void>(command->apply(*proposed));

    auto* store = wiring_.store ? wiring_.store() : nullptr;
    before_ = engine::MixRender::prepare(
        wiring_.edit, wiring_.state, nullptr, wiring_.catalogue, store, false, true);
    after_ = engine::MixRender::prepare(
        wiring_.edit, wiring_.state, proposed.get(), wiring_.catalogue, store, false, true);
    if (before_ == nullptr || after_ == nullptr)
    {
        clearTry();
        setStage(Stage::failed, tr("La proposition n'a pas pu être essayée."));
        return;
    }
    double from = 0.0;
    if (wiring_.clock != nullptr)
        from = wiring_.edit.tempoSequence
                   .toTime(tracktion::BeatPosition::fromBeats(wiring_.clock->positionBeats()))
                   .inSeconds();
    after_->captureFlux(from, ui::Tokens::builtIn().integer("metric.flux.waveMs") / 1000.0);

    // A send's effect, alone on a known noise, with and without it.
    if (shared.way == domain::buses::Way::send && store != nullptr)
        if (const auto noise = probeNoise(*store); noise)
        {
            domain::ProjectState without;
            domain::Track probe{};
            probe.id = domain::TrackId::generate();
            probe.name = "sonde";
            static_cast<void>(without.addTrack(probe));
            domain::AudioClip clip{};
            clip.id = domain::AudioClipId::generate();
            clip.trackId = probe.id;
            clip.sample = *noise;
            static_cast<void>(without.addAudioClip(clip));
            auto with = without;
            auto instance = shared.plugin;
            instance.id = domain::PluginId::generate();
            static_cast<void>(with.insertPlugin(probe.id, instance, 0));
            probeWithout_ =
                engine::MixRender::prepare(wiring_.edit, without, &without, wiring_.catalogue, store);
            probeWith_ = engine::MixRender::prepare(wiring_.edit, without, &with, wiring_.catalogue, store);
        }

    cancelled_.store(false);
    progress_.store(0.0);
    tried_ = proposal;
    setStage(Stage::trying, tr("J'essaie l'insert à blanc, sur des copies du morceau…"));
    startTimer(progressPollMs);

    auto measured = std::make_shared<std::array<std::unique_ptr<engine::MixRender::Measured>, 4>>();
    worker_ = std::make_unique<engine::RenderThread>(
        [this, alive = alive_, measured, proposed]
        {
            std::array<engine::MixRender*, 4> renders{
                before_.get(), after_.get(), probeWith_.get(), probeWithout_.get()};
            for (std::size_t index = 0; index < renders.size(); ++index)
            {
                if (renders[index] == nullptr)
                    continue;
                (*measured)[index] =
                    renders[index]->run(cancelled_,
                                        [this, index](double done)
                                        { progress_.store((static_cast<double>(index) + done) / 4.0); });
            }
            juce::MessageManager::callAsync(
                [this, alive, measured, proposed]
                {
                    if (!alive->load())
                        return;
                    stopTimer();
                    if ((*measured)[0] == nullptr || (*measured)[1] == nullptr)
                    {
                        clearTry();
                        setStage(Stage::failed, tr("L'essai de l'insert n'a pas abouti."));
                        return;
                    }
                    beforeFile_ = before_->releaseFile();
                    afterFile_ = after_->releaseFile();
                    proposedFlux_ = after_->fluxCaptured();
                    proposedState_ = proposed;

                    Tried result;
                    result.lufsBefore = (*measured)[0]->master.integratedLufs;
                    result.lufsAfter = (*measured)[1]->master.integratedLufs;
                    const auto beforeAudio = readAll(beforeFile_);
                    result.differenceDb = apartDb(readAll(afterFile_), beforeAudio);
                    result.said.push_back(proposals_[*tried_].sentence);
                    result.said.push_back(tr(
                        "Essai à blanc : {1} LUFS avant, {2} après ; l'après s'écarte de l'avant de {3} dB.",
                        written(result.lufsBefore),
                        written(result.lufsAfter),
                        written(result.differenceDb)));
                    if ((*measured)[2] != nullptr && (*measured)[3] != nullptr && probeWith_ && probeWithout_)
                    {
                        const auto with = readAll(probeWith_->releaseFile());
                        const auto without = readAll(probeWithout_->releaseFile());
                        result.dryDb = shareDb(with, without);
                        if (result.dryDb && *result.dryDb > -20.0)
                            result.said.push_back(tr("Ton effet laisse passer le son sec ({1} dB mesurés) : "
                                                     "sur le bus, mets-le à 100 % d'effet.",
                                                     written(*result.dryDb)));
                    }
                    before_.reset();
                    after_.reset();
                    probeWith_.reset();
                    probeWithout_.reset();
                    if (comparison_ != nullptr)
                        static_cast<void>(
                            comparison_->load(beforeFile_, result.lufsBefore, afterFile_, result.lufsAfter));
                    result_ = std::move(result);
                    setStage(Stage::tried, result_->said.back());
                });
        });
}

std::vector<float> BusSession::proposedSound(const ui::FluxHost::Place& place) const
{
    std::vector<float> samples;
    for (const bool companion : {false, true})
    {
        if ((place.way == ui::FluxHost::Way::instrument && companion) ||
            (place.way == ui::FluxHost::Way::recordings && !companion))
            continue;
        const auto found = proposedFlux_.find({place.strip, place.slot, companion});
        if (found == proposedFlux_.end())
            continue;
        samples.resize(std::max(samples.size(), found->second.size()), 0.0f);
        for (std::size_t index = 0; index < found->second.size(); ++index)
            samples[index] += found->second[index];
    }
    return samples;
}

void BusSession::listen(bool after)
{
    if (comparison_ != nullptr && stage_ == Stage::tried)
        comparison_->play(0.0, after);
}

void BusSession::stopListening()
{
    if (comparison_ != nullptr && comparison_->playing())
        sendChangeMessage();
    if (comparison_ != nullptr)
        comparison_->stop();
}

bool BusSession::keep()
{
    if (stage_ != Stage::tried || !tried_ || *tried_ >= proposals_.size())
        return false;
    stopListening();
    const auto& shared = proposals_[*tried_];
    const auto name = shared.way == domain::buses::Way::send ? tr("Insert d'envoi") : tr("Insert de groupe");
    domain::GroupOptions group{};
    group.label = shared.way == domain::buses::Way::send ? tr("insert d'envoi") : tr("insert de groupe");
    const auto kept =
        wiring_.bus.executeGroup(domain::buses::compile(shared, proposedBus_, name, proposedPlugin_), group)
            .ok();
    clearTry();
    proposals_.clear();
    setStage(Stage::idle,
             kept ? tr("Insert gardé, en un seul pas d'historique.") : tr("L'insert n'a pas pu être écrit."));
    return kept;
}

void BusSession::refuse()
{
    clearTry();
    setStage(Stage::idle, tr("Insert refusé : rien n'est écrit."));
}

} // namespace daw::app
