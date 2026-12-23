// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "DirectionSession.h"

#include "daw/domain/Tr.h"
#include "daw/domain/commands/DirectionCommands.h"
#include "daw/domain/direction/Arrangement.h"
#include "daw/domain/rights/Rights.h"
#include "daw/engine/ContentStore.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>

#include <algorithm>
#include <map>
#include <thread>
#include <utility>

namespace daw::app
{

namespace
{

// How often the panel is told a reading moved: a progress bar.
constexpr int pollHz = 10;

juce::String toJuce(const std::string& text)
{
    return juce::String::fromUTF8(text.c_str());
}

// A stem, read whole: a reference is minutes, read once.
std::optional<domain::direction::Stereo> readStem(const juce::File& file, double& rate)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader{formats.createReaderFor(file)};
    if (reader == nullptr || reader->lengthInSamples <= 0)
        return std::nullopt;
    rate = reader->sampleRate;
    const auto frames = static_cast<int>(reader->lengthInSamples);
    juce::AudioBuffer<float> buffer{2, frames};
    static_cast<void>(reader->read(&buffer, 0, frames, 0, true, true));
    domain::direction::Stereo stereo;
    stereo.left.assign(buffer.getReadPointer(0), buffer.getReadPointer(0) + frames);
    stereo.right.assign(buffer.getReadPointer(1), buffer.getReadPointer(1) + frames);
    return stereo;
}

} // namespace

struct DirectionSession::Poll final : juce::Timer
{
    explicit Poll(DirectionSession& owner)
        : session{owner}
    {
    }

    void timerCallback() override
    {
        session.sendChangeMessage();
        if (session.stage_ != Stage::reading)
            stopTimer();
    }

    DirectionSession& session;
};

DirectionSession::DirectionSession(Wiring wiring)
    : wiring_{std::move(wiring)}
    , alive_{std::make_shared<std::atomic<bool>>(true)}
    , poll_{std::make_unique<Poll>(*this)}
{
    separation_ = wiring_.fake.empty()
                      ? std::make_unique<StemSeparation>(wiring_.services, wiring_.cache)
                      : std::make_unique<StemSeparation>(wiring_.services, wiring_.cache, wiring_.fake);
    token_ = wiring_.bus.addObserver(*this);
}

DirectionSession::~DirectionSession()
{
    wiring_.bus.removeObserver(token_);
    alive_->store(false);
    poll_->stopTimer();
}

DirectionSession::Stage DirectionSession::stage() const
{
    return stage_;
}

double DirectionSession::progress() const
{
    // The separation is most of the time; the reading, the rest. Before the
    // model counts, a bar that moves without a number (JUCE draws one for a
    // value below zero): A bar held at 0 % read as stuck.
    if (stage_ != Stage::reading)
        return 0.0;
    if (separation_->running() && !separation_->measured())
        return -1.0;
    return 0.9 * separation_->progress();
}

std::string DirectionSession::status() const
{
    if (stage_ == Stage::reading && separation_->running())
        return tr(onlyRead_ ? "Morceau : {1}" : "Référence : {1}", separation_->status());
    return status_;
}

void DirectionSession::setFailure(std::string message)
{
    stage_ = Stage::failed;
    status_ = std::move(message);
    juce::Logger::writeToLog(toJuce("direction: " + status_));
    sendChangeMessage();
    if (auto done = std::exchange(onlyRead_, {}); done)
        done(domain::fail(domain::ErrorCode::notFound, status_));
}

void DirectionSession::readOnly(const std::string& path, ReadDone done)
{
    if (stage_ == Stage::reading)
    {
        done(domain::fail(domain::ErrorCode::conflict, tr("Une référence est déjà en lecture.")));
        return;
    }
    onlyRead_ = std::move(done);
    addReference(path);
}

void DirectionSession::addReference(const std::string& path, const std::string& named)
{
    if (stage_ == Stage::reading)
        return;
    if (!domain::rights::allows(domain::rights::Feature::direction))
    {
        setFailure(domain::rights::refusal(domain::rights::Feature::direction));
        return;
    }
    const juce::File file{toJuce(path)};
    if (!file.existsAsFile())
    {
        setFailure(tr("Cette référence n'est plus là : {1}. Choisis-en une autre.", path));
        return;
    }

    const auto name = named.empty() ? file.getFileName().toStdString() : named;
    stage_ = Stage::reading;
    status_ = tr(onlyRead_ ? "Je lis « {1} »…" : "Je lis la référence « {1} »…", name);
    const auto generation = ++generation_;
    poll_->startTimerHz(pollHz);
    sendChangeMessage();

    // The digest off the message thread: a song is tens of megabytes.
    std::thread{
        [alive = alive_, generation, file, name, this]
        {
            juce::MemoryBlock bytes;
            const auto loaded = file.loadFileAsData(bytes);
            const auto digest =
                loaded ? engine::ContentStore::digestOf(bytes.getData(), bytes.getSize()) : std::string{};
            juce::MessageManager::callAsync(
                [alive, generation, file, name, digest, this]
                {
                    if (!alive->load() || generation != generation_)
                        return;
                    if (digest.empty())
                    {
                        setFailure(tr("Cette référence ne se lit pas : {1}. Essaie un autre fichier.", name));
                        return;
                    }
                    auto started = separation_->start(
                        file,
                        digest,
                        StemSeparation::Model::fast,
                        [this, name, digest](domain::Result<StemSeparation::Separated> result)
                        { separated(name, digest, std::move(result)); });
                    if (!started)
                        setFailure(started.error().message);
                });
        }}
        .detach();
}

void DirectionSession::separated(const std::string& name,
                                 const std::string& digest,
                                 domain::Result<StemSeparation::Separated> result)
{
    if (!result)
    {
        setFailure(tr("La référence n'a pas pu être séparée : {1}", result.error().message));
        return;
    }
    status_ = tr("Je mesure la référence « {1} »…", name);
    sendChangeMessage();

    // Read off the message thread: FFTs over minutes of four stems.
    const auto generation = generation_;
    std::thread{[alive = alive_, generation, name, digest, stems = std::move(result).value().stems, this]
                {
                    std::map<std::string, domain::direction::Stereo> audio;
                    double rate = 44100.0;
                    for (const auto& [stem, file] : stems)
                        if (auto read = readStem(file, rate); read.has_value())
                            audio.emplace(stem, std::move(read).value());

                    domain::Result<domain::direction::Reading> reading =
                        audio.empty() ? domain::Result<domain::direction::Reading>{domain::fail(
                                            domain::ErrorCode::notFound, "no stem could be read")}
                                      : domain::Result<domain::direction::Reading>{
                                            domain::direction::read(audio, rate, name, digest)};
                    juce::MessageManager::callAsync(
                        [alive, generation, reading = std::move(reading), this]() mutable
                        {
                            if (!alive->load() || generation != generation_)
                                return;
                            read(std::move(reading));
                        });
                }}
        .detach();
}

void DirectionSession::read(domain::Result<domain::direction::Reading> reading)
{
    if (!reading)
    {
        setFailure(tr("La référence n'a pas pu être mesurée : {1}", reading.error().message));
        return;
    }
    if (auto done = std::exchange(onlyRead_, {}); done)
    {
        stage_ = Stage::idle;
        status_ = tr("Morceau « {1} » lu.", reading.value().name);
        sendChangeMessage();
        done(std::move(reading));
        return;
    }

    auto direction = wiring_.state.direction();
    // The same file twice is one reference: its reading is replaced.
    direction.references.erase(std::remove_if(direction.references.begin(),
                                              direction.references.end(),
                                              [&reading](const domain::direction::Reference& reference)
                                              { return reference.reading.digest == reading.value().digest; }),
                               direction.references.end());
    domain::direction::Reference reference;
    reference.reading = std::move(reading).value();
    const auto name = reference.reading.name;
    direction.references.push_back(std::move(reference));

    stage_ = Stage::idle;
    status_ = tr("Référence « {1} » lue.", name);
    referenceRead_ = write(std::move(direction), tr("référence : {1}", name));
}

void DirectionSession::cancel()
{
    ++generation_;
    separation_->cancel();
    if (stage_ == Stage::reading)
    {
        stage_ = Stage::idle;
        status_ = tr("Lecture de la référence annulée.");
    }
    sendChangeMessage();
    if (auto done = std::exchange(onlyRead_, {}); done)
        done(domain::fail(domain::ErrorCode::conflict, tr("Lecture annulée.")));
}

std::optional<std::string> DirectionSession::write(domain::direction::Direction direction,
                                                   const std::string& label)
{
    domain::GroupOptions group{};
    group.label = tr("direction : {1}", label);
    std::vector<std::unique_ptr<domain::Command>> commands;
    commands.push_back(std::make_unique<domain::SetDirection>(std::move(direction)));
    auto done = wiring_.bus.executeGroup(std::move(commands), group);
    if (!done)
    {
        setFailure(tr("La direction n'a pas pu s'écrire : {1}", done.error().message));
        return std::nullopt;
    }
    sendChangeMessage();
    if (onDirectionChanged)
        onDirectionChanged();
    if (done.value().empty() || !done.value().front().group.has_value())
        return std::nullopt;
    return done.value().front().group->id.toString();
}

void DirectionSession::onUndone(const domain::Receipt& receipt)
{
    if (!receipt.group)
        return;
    if (referenceRead_ && receipt.group->id.toString() == *referenceRead_)
        keepReference();
    if (arranged_ && receipt.group->id == *arranged_)
        keepArrangement();
}

void DirectionSession::keepReference()
{
    referenceRead_.reset();
    sendChangeMessage();
}

std::string DirectionSession::refuseReference()
{
    if (!referenceRead_)
        return {};
    const auto top = wiring_.bus.undoGroup();
    std::string said;
    if (top && top->toString() == *referenceRead_)
        static_cast<void>(wiring_.bus.undo());
    else
        said = tr("La référence reste : d'autres changements sont venus après elle (Ctrl+Z les défait dans "
                  "l'ordre).");
    keepReference();
    return said;
}

void DirectionSession::removeReference(const std::string& digest)
{
    auto direction = wiring_.state.direction();
    std::string name;
    direction.references.erase(std::remove_if(direction.references.begin(),
                                              direction.references.end(),
                                              [&digest, &name](const domain::direction::Reference& reference)
                                              {
                                                  if (reference.reading.digest != digest)
                                                      return false;
                                                  name = reference.reading.name;
                                                  return true;
                                              }),
                               direction.references.end());
    if (name.empty())
        return;
    write(std::move(direction), tr("retirer {1}", name));
}

void DirectionSession::setWeight(const std::string& digest, double weight)
{
    if (!(weight > 0.0))
        return;
    auto direction = wiring_.state.direction();
    for (auto& reference : direction.references)
        if (reference.reading.digest == digest)
            reference.weight = weight;
    write(std::move(direction), tr("poids"));
}

void DirectionSession::setAmount(double amount)
{
    auto direction = wiring_.state.direction();
    direction.amount = std::clamp(amount, 0.0, 1.0);
    write(std::move(direction), tr("part de direction"));
}

void DirectionSession::correctTempo(std::optional<double> bpm)
{
    auto direction = wiring_.state.direction();
    direction.corrections.bpm = bpm;
    write(std::move(direction), bpm ? tr("tempo corrigé") : tr("tempo rendu aux références"));
}

void DirectionSession::correctKey(std::optional<domain::generation::Key> key)
{
    auto direction = wiring_.state.direction();
    direction.corrections.key = key;
    write(std::move(direction), key ? tr("tonalité corrigée") : tr("tonalité rendue aux références"));
}

void DirectionSession::clear()
{
    write(domain::direction::Direction{}, tr("retirée"));
}

std::string DirectionSession::arrange()
{
    auto arrangement = domain::direction::arrangeLikeReference(
        wiring_.state, wiring_.unkept ? wiring_.unkept() : std::vector<domain::TrackId>{});
    if (!arrangement.refused.empty())
        return arrangement.refused;
    domain::GroupOptions group{};
    group.label = tr("arranger comme la référence");
    auto done = wiring_.bus.executeGroup(domain::direction::commandsOf(arrangement), group);
    if (!done)
        return tr("L'arrangement n'a pas pu s'écrire : {1}", done.error().message);
    if (!done.value().empty() && done.value().front().group.has_value())
        arranged_ = done.value().front().group->id;
    arrangedSaid_ = std::move(arrangement.said);
    sendChangeMessage();
    return {};
}

void DirectionSession::keepArrangement()
{
    arranged_.reset();
    arrangedSaid_.clear();
    sendChangeMessage();
}

std::string DirectionSession::refuseArrangement()
{
    if (!arranged_)
        return {};
    // Still the last thing done: a Ctrl+Z would take its group back.
    const auto top = wiring_.bus.undoGroup();
    const auto ours = top && *top == *arranged_;
    std::string said;
    if (ours)
        static_cast<void>(wiring_.bus.undo());
    else
        said = tr("L'arrangement reste : d'autres changements sont venus après lui (Ctrl+Z les défait dans "
                  "l'ordre).");
    keepArrangement();
    return said;
}

} // namespace daw::app
