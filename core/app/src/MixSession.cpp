// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "MixSession.h"

#include "NativeWindow.h"
#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/SetTrackVolume.h"
#include "daw/domain/mix/Limiter.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/domain/rights/Rights.h"
#include "daw/domain/serialization/Json.h"
#include "daw/engine/Isolation.h"
#include "daw/ui/Tokens.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace daw::app
{

using domain::Value;

namespace
{

constexpr int progressPollMs = 100; // how often the progress bar learns where the render is

using domain::written;

juce::String toJuce(const std::string& text)
{
    return juce::String::fromUTF8(text.data(), static_cast<int>(text.size()));
}

} // namespace

MixSession::MixSession(Wiring wiring)
    : wiring_(wiring)
{
    if (wiring_.device != nullptr)
    {
        comparison_ =
            std::make_unique<MixComparison>(*wiring_.device, &wiring_.bus, wiring_.clock, &wiring_.state);
        comparison_->onStoppedBySong = [this] { sendChangeMessage(); };
    }
}

MixSession::~MixSession()
{
    stopTimer();
    alive_->store(false);
    cancelled_.store(true);
    stopQuietMeasure();

    // No message is delivered here, the application is quitting: a render waiting for one is told to stop.
    for (auto& worker : workers_)
        worker.thread->stop();
    workers_.clear();
    comparison_.reset();
    render_.reset();
    static_cast<void>(beforeFile_.deleteFile());
    static_cast<void>(afterFile_.deleteFile());
}

// --- the background measure -------------------------------------

bool MixSession::measureQuietly(std::function<void()> measured)
{
    if (measuringQuietly())
        return false;
    // A mix under way reads before_: it is never replaced under it.
    if (stage_ != Stage::idle && stage_ != Stage::failed)
        return false;
    if (liveStarting())
        return false;
    const auto key = keyOf();
    if (before_ != nullptr && measuredKey_ == key)
    {
        measured();
        return true;
    }
    if (key == quietFailedKey_)
        return true; // not rendered once: tried again when the song changes
    // The person's plugins too: their hosts start first, each on a
    // thread of its own, as for « Mixer »; none to start, the copy is made on the next message.
    const auto generation = ++quietGeneration_;
    quietHosts_ = std::make_unique<engine::CopyHosts>(
        wiring_.edit,
        [this, alive = alive_, generation, key, measured = std::move(measured)]
        {
            juce::MessageManager::callAsync(
                [this, alive, generation, key, measured]
                {
                    if (!alive->load() || generation != quietGeneration_)
                        return;
                    quietHosts_.reset();
                    quietRender(key, measured);
                });
        });
    return true;
}

void MixSession::quietRender(const std::string& key, std::function<void()> measured)
{
    if (stage_ != Stage::idle && stage_ != Stage::failed)
        return;
    quiet_ = engine::MixRender::prepare(
        wiring_.edit, wiring_.state, nullptr, wiring_.catalogue, wiring_.store, measureInserts_, true, 0);
    if (quiet_ == nullptr)
    {
        quietFailedKey_ = key;
        juce::Logger::writeToLog(juce::String::fromUTF8("mesure de fond : le morceau n'a pas pu être rendu"));
        return;
    }
    const auto prepared = quiet_->prepareMs();
    quietStop_ = std::make_shared<std::atomic<bool>>(false);
    const auto generation = quietGeneration_;
    auto result = std::make_shared<std::unique_ptr<engine::MixRender::Measured>>();
    auto done = std::make_shared<std::atomic<bool>>(false);
    quietDone_ = done;
    Worker worker;
    worker.done = done;
    worker.thread = std::make_unique<engine::RenderThread>(
        [this,
         render = quiet_.get(),
         stop = quietStop_,
         result,
         done,
         alive = alive_,
         generation,
         key,
         prepared,
         measured = std::move(measured)]() mutable
        {
            native::lowerThisThread();
            *result = render->run(*stop, {});
            done->store(true);
            juce::MessageManager::callAsync(
                [this, result, alive, generation, key, prepared, stop, measured = std::move(measured)]
                {
                    if (!alive->load())
                        return;
                    reap();
                    if (generation != quietGeneration_ || stop->load())
                        return;
                    auto render = std::move(quiet_);
                    if (*result == nullptr || (stage_ != Stage::idle && stage_ != Stage::failed))
                        return;
                    juce::Logger::writeToLog("mesure de fond : copie " + juce::String(prepared, 0) +
                                             " ms, rendu " + juce::String((*result)->renderSeconds, 1) +
                                             " s");
                    static_cast<void>(beforeFile_.deleteFile());
                    beforeFile_ = render->releaseFile();
                    before_ = std::move(*result);
                    measuredKey_ = key;
                    measureSeconds_ = before_->renderSeconds;
                    prepareMs_ = prepared;
                    measured();
                });
        });
    workers_.push_back(std::move(worker));
}

void MixSession::stopQuietMeasure()
{
    if (quietHosts_ != nullptr)
    {
        quietHosts_.reset(); // the hosts not answered yet, let go
        ++quietGeneration_;
    }
    if (quiet_ == nullptr)
        return;
    quietStop_->store(true);
    ++quietGeneration_;
    // The render stops at its next block; its worker keeps it until then.
    for (auto& worker : workers_)
        if (worker.done == quietDone_)
            worker.retired = std::move(quiet_);
    quiet_.reset();
}

std::optional<domain::copilot::SongSound> MixSession::songSound() const
{
    if (before_ == nullptr || measuredKey_ != keyOf())
        return std::nullopt;
    return domain::copilot::SongSound{before_->tracks, before_->master};
}

void MixSession::setStage(Stage stage, std::string status)
{
    stage_ = stage;
    status_ = std::move(status);
    juce::Logger::writeToLog("mix: " + toJuce(status_));
    sendChangeMessage();
}

void MixSession::timerCallback()
{
    // The progress of a render, drawn by the panel; before it, the plugins' hosts it waits for.
    if (afterLive_ && !liveStarting())
        whenHostsAnswered(std::exchange(afterLive_, nullptr));
    if (hosts_ != nullptr && hosts_->total() > 0)
        status_ = tr("Les plugins démarrent pour la copie du morceau : {1} sur {2}…",
                     hosts_->answered(),
                     hosts_->total());
    if (stage_ == Stage::measuring || stage_ == Stage::verifying)
        sendChangeMessage();
}

std::string MixSession::keyOf() const
{
    // What sounds: the project without its transport. Playing, stopping,
    // moving the playhead or changing a view never measures again.
    auto value = wiring_.state.toValue();
    Value::Object kept;
    if (const auto* members = value.asObject(); members != nullptr)
    {
        for (const auto& [key, member] : *members)
        {
            if (key != "transport")
                kept.emplace_back(key, member);
        }
    }
    return domain::json::write(Value::object(std::move(kept)));
}

void MixSession::offThread(std::function<void()> work, std::function<void()> then)
{
    reap();
    const auto generation = ++generation_;
    auto done = std::make_shared<std::atomic<bool>>(false);
    Worker worker;
    worker.done = done;
    worker.thread = std::make_unique<engine::RenderThread>(
        [this, work = std::move(work), then = std::move(then), alive = alive_, generation, done]() mutable
        {
            work();
            done->store(true);
            juce::MessageManager::callAsync(
                [this, then = std::move(then), alive, generation]
                {
                    if (!alive->load())
                        return;
                    reap();
                    if (generation != generation_ || cancelled_.load())
                        return;
                    then();
                });
        });
    workers_.push_back(std::move(worker));
}

bool MixSession::liveStarting() const
{
    return engine::pluginsStarting(wiring_.state);
}

void MixSession::whenHostsAnswered(std::function<void()> then)
{
    if (liveStarting())
    {
        // Asked again by the timer once the project's own plugins are in the Edit.
        status_ = tr("Les plugins du projet démarrent…");
        afterLive_ = std::move(then);
        return;
    }
    // Thirty plugins held the screen 11.3 s while the copy waited for their hosts: they start
    // first, each on a thread of its own, and the copy is made on the message after the last one answered.
    const auto generation = ++generation_;
    hosts_ = std::make_unique<engine::CopyHosts>(
        wiring_.edit,
        [this, then = std::move(then), alive = alive_, generation]
        {
            juce::MessageManager::callAsync(
                [this, then, alive, generation]
                {
                    if (!alive->load() || generation != generation_ || cancelled_.load())
                        return;
                    hosts_.reset();
                    then();
                });
        });
}

void MixSession::reap()
{
    for (auto worker = workers_.begin(); worker != workers_.end();)
    {
        if (worker->done->load())
        {
            worker->thread->join();
            worker = workers_.erase(worker);
        }
        else
        {
            ++worker;
        }
    }
}

// --- start, cancel -------------------------------------------------------------

bool MixSession::remote() const
{
    return useModel_ && wiring_.copilot != nullptr && wiring_.copilot->canInterpret() &&
           domain::rights::allows(domain::rights::Feature::mixByModel);
}

void MixSession::start()
{
    doorMeasuring_ = false; // a measure under way for the door goes on to Proof's own decision
    if (busy())
        return;
    if (!domain::rights::allows(domain::rights::Feature::mix))
    {
        setStage(Stage::failed, domain::rights::refusal(domain::rights::Feature::mix));
        return;
    }
    stopQuietMeasure();
    cancelled_.store(false);
    clearProposal();

    if (before_ != nullptr && measuredKey_ == keyOf())
    {
        measureReused_ = true;
        decide();
        return;
    }
    measureReused_ = false;
    measure();
}

void MixSession::cancel()
{
    cancelled_.store(true);
    doorMeasuring_ = false;
    ++generation_;
    stopTimer();
    hosts_.reset(); // the hosts that had not answered yet, let go
    afterLive_ = nullptr;

    // The render stops at its next block; its worker keeps it until then.
    if (render_ != nullptr && !workers_.empty())
        workers_.back().retired = std::move(render_);
    render_.reset();
    clearProposal();
    setStage(Stage::idle, tr("Mixage annulé : rien n'est écrit."));
}

void MixSession::measure()
{
    setStage(Stage::measuring, tr("Je mesure le morceau, piste par piste…"));
    progress_.store(0.0);
    startTimer(progressPollMs);
    whenHostsAnswered([this] { measureCopy(); });
}

void MixSession::measureCopy()
{
    status_ = tr("Je mesure le morceau, piste par piste…");
    render_ = engine::MixRender::prepare(
        wiring_.edit, wiring_.state, nullptr, wiring_.catalogue, wiring_.store, measureInserts_, true);
    if (render_ == nullptr)
    {
        stopTimer();
        setStage(Stage::failed, tr("Le morceau n'a pas pu être rendu pour la mesure."));
        return;
    }
    prepareMs_ = render_->prepareMs();
    const auto key = keyOf();
    auto* render = render_.get();
    auto measured = std::make_shared<std::unique_ptr<engine::MixRender::Measured>>();
    offThread([this, render, measured]
              { *measured = render->run(cancelled_, [this](double done) { progress_.store(done); }); },
              [this, measured, key]
              {
                  stopTimer();
                  if (*measured == nullptr)
                  {
                      render_.reset();
                      setStage(Stage::failed, tr("La mesure n'a pas abouti."));
                      return;
                  }
                  static_cast<void>(beforeFile_.deleteFile());
                  beforeFile_ = render_->releaseFile();
                  render_.reset();
                  before_ = std::move(*measured);
                  measuredKey_ = key;
                  measureSeconds_ = before_->renderSeconds;
                  if (std::exchange(doorMeasuring_, false))
                      setStage(Stage::idle, tr("Morceau mesuré : ton IA prépare ses réglages."));
                  else
                      decide();
              });
}

// --- decide --------------------------------------------------------------------

domain::mix::Axes MixSession::effectiveAxes() const
{
    const auto aim = target();
    if (aim.tilt.has_value() && before_ != nullptr)
        return domain::mix::towards(aim, before_->master, axes_, wiring_.state.direction().amount);
    return axes_;
}

domain::mix::Target MixSession::target() const
{
    // The project's direction: what its references say together, as
    // a master's shape. One path: « Référence… » adds to it.
    const auto combined = domain::direction::combine(wiring_.state.direction());
    if (combined.tilt.has_value())
    {
        domain::mix::Target aim;
        aim.tilt = combined.tilt;
        aim.crestDb = combined.crestDb;
        aim.sideShare = combined.sideShare;
        aim.balanceDb = combined.balanceDb;
        aim.amount = wiring_.state.direction().amount;
        aim.source = "direction : " + reference();
        return aim;
    }
    domain::mix::Target fromAxes;
    fromAxes.source = "axes";
    return fromAxes;
}

void MixSession::decide()
{
    if (before_ == nullptr)
        return;
    setStage(Stage::deciding, tr("Je décide des réglages…"));
    brief_ = std::make_unique<domain::mix::Brief>(
        domain::mix::briefOf(wiring_.state, before_->tracks, before_->master, effectiveAxes(), target()));
    decisionNote_.clear();
    usage_ = {};
    firstRefusals_.clear();

    if (useModel_ && wiring_.copilot != nullptr && wiring_.copilot->canInterpret())
    {
        if (!domain::rights::allows(domain::rights::Feature::mixByModel))
            decisionNote_ = tr("{1} Mixage de base, par les règles.",
                               domain::rights::refusal(domain::rights::Feature::mixByModel));
        else if (brief_->strips.size() > domain::mix::modelStripLimit)
            decisionNote_ = tr("{1} tranches : au-delà de {2}, les règles mixent mieux que le modèle. Mixage "
                               "de base, par les règles.",
                               brief_->strips.size(),
                               domain::mix::modelStripLimit);
        else
        {
            decideWithModel(1, Value{}, Value{});
            return;
        }
    }
    decided(domain::mix::baseMix(*brief_));
}

void MixSession::decideWithModel(int round, Value previous, Value refusals)
{
    const auto generation = generation_;
    wiring_.copilot->decideMix(
        brief_->toValue(),
        previous,
        refusals,
        [this, alive = alive_, generation, round](domain::Result<Value> answer, Value usage)
        {
            if (!alive->load() || generation != generation_ || cancelled_.load() || brief_ == nullptr)
                return;
            // Two rounds cost two requests: the tokens add up.
            usage_ = usage_.plus(domain::copilot::Usage::fromValue(usage));
            if (!answer)
            {
                decisionNote_ = tr("Le modèle n'a pas proposé ({1}) : mixage de base, par les règles.",
                                   answer.error().message);
                decided(domain::mix::baseMix(*brief_));
                return;
            }
            auto proposal = domain::mix::Proposal::fromValue(answer.value());
            if (!proposal)
            {
                decisionNote_ =
                    tr("La proposition du modèle était illisible : mixage de base, par les règles.");
                decided(domain::mix::baseMix(*brief_));
                return;
            }
            const auto refused = domain::mix::check(*brief_, proposal.value());
            if (!refused.empty() && round == 1)
            {
                firstRefusals_ = refused;
                Value::Array said;
                for (const auto& refusal : refused)
                {
                    // Kept in daw.log: what the guards refused at the
                    // first round is shown to the model and never on screen.
                    juce::Logger::writeToLog(toJuce("mix: refusé au premier tour : " + refusal.why));
                    said.push_back(refusal.toValue());
                }
                decideWithModel(2, proposal.value().toValue(), Value::array(std::move(said)));
                return;
            }
            decided(std::move(proposal).value());
        });
}

void MixSession::decided(domain::mix::Proposal proposal)
{
    refusals_ = domain::mix::check(*brief_, proposal);
    for (const auto& refusal : refusals_)
        juce::Logger::writeToLog(toJuce("mix: refusé : " + refusal.why));
    proposal_ = std::make_unique<domain::mix::Proposal>(domain::mix::without(proposal, refusals_));
    ++decisions_;
    verify();
}

// --- verify --------------------------------------------------------------------

void MixSession::verify()
{
    setStage(Stage::verifying, tr("J'essaie la proposition à blanc, sur une copie du morceau…"));
    progress_.store(0.0);
    startTimer(progressPollMs);
    whenHostsAnswered([this] { verifyCopy(); });
}

void MixSession::verifyCopy()
{
    status_ = tr("J'essaie la proposition à blanc, sur une copie du morceau…");
    // The proposal applied to a copy of the project as it is now, once the hosts answered (an edit made while
    // they started is not undone in the copy): the commands it would write, each applied to that copy only.
    auto state = std::make_shared<domain::ProjectState>(wiring_.state);
    for (const auto& command : domain::mix::compile(
             wiring_.state,
             *proposal_,
             [] { return domain::PluginId::generate(); },
             [] { return domain::TrackId::generate(); }))
        static_cast<void>(command->apply(*state));
    render_ = engine::MixRender::prepare(
        wiring_.edit, wiring_.state, state.get(), wiring_.catalogue, wiring_.store, measureInserts_, true);
    if (render_ == nullptr)
    {
        stopTimer();
        setStage(Stage::failed, tr("La proposition n'a pas pu être essayée."));
        return;
    }
    // The flux of the proposal, from where the playhead stands, the length
    // of what the flux window draws.
    double from = 0.0;
    if (wiring_.clock != nullptr)
        from = wiring_.edit.tempoSequence
                   .toTime(tracktion::BeatPosition::fromBeats(wiring_.clock->positionBeats()))
                   .inSeconds();
    render_->captureFlux(from, ui::Tokens::builtIn().integer("metric.flux.waveMs") / 1000.0);

    auto* render = render_.get();
    auto measured = std::make_shared<std::unique_ptr<engine::MixRender::Measured>>();
    offThread([this, render, measured]
              { *measured = render->run(cancelled_, [this](double done) { progress_.store(done); }); },
              [this, measured, state]
              {
                  stopTimer();
                  if (*measured == nullptr)
                  {
                      render_.reset();
                      setStage(Stage::failed, tr("L'essai de la proposition n'a pas abouti."));
                      return;
                  }
                  static_cast<void>(afterFile_.deleteFile());
                  afterFile_ = render_->releaseFile();
                  proposedFlux_ = render_->fluxCaptured();
                  proposedState_ = state;
                  render_.reset();
                  after_ = std::move(*measured);
                  proposalMeasured(state);
              });
}

namespace
{

// The limiter of the master on a rendered file, in place: the same kernel the engine plays, its
// look-ahead taken back so the file stays in time. The master as it then measures; nothing on a file
// that cannot be read or written, which is left as it was.
std::optional<domain::mix::StreamMeasure> limitFile(const juce::File& file, double gainDb, double ceilingDb)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    juce::AudioBuffer<float> samples;
    double rate = 0.0;
    {
        std::unique_ptr<juce::AudioFormatReader> reader{formats.createReaderFor(file)};
        if (reader == nullptr || reader->numChannels < 2 || reader->lengthInSamples <= 0)
            return std::nullopt;
        rate = reader->sampleRate;
        samples = juce::AudioBuffer<float>{2, static_cast<int>(reader->lengthInSamples)};
        if (!reader->read(&samples, 0, samples.getNumSamples(), 0, true, true))
            return std::nullopt;
    }
    domain::mix::Limiter limiter;
    limiter.prepare(rate);
    limiter.set(gainDb, ceilingDb, 80.0);
    const auto count = static_cast<std::size_t>(samples.getNumSamples());
    const auto ahead = std::min(limiter.latency(), count);
    auto* left = samples.getWritePointer(0);
    auto* right = samples.getWritePointer(1);
    limiter.process(left, right, count);
    // What is still in its delay: the end of the song.
    std::vector<float> tailLeft(ahead, 0.0f);
    std::vector<float> tailRight(ahead, 0.0f);
    limiter.process(tailLeft.data(), tailRight.data(), ahead);
    std::copy(left + ahead, left + count, left);
    std::copy(right + ahead, right + count, right);
    std::copy(tailLeft.begin(), tailLeft.end(), left + (count - ahead));
    std::copy(tailRight.begin(), tailRight.end(), right + (count - ahead));

    domain::mix::StreamAnalyser analyser{rate};
    analyser.process(left, right, count);
    auto measure = analyser.finish();

    const auto written = file.getSiblingFile(file.getFileNameWithoutExtension() + "-limite.wav");
    static_cast<void>(written.deleteFile());
    {
        std::unique_ptr<juce::OutputStream> stream = written.createOutputStream();
        if (stream == nullptr)
            return std::nullopt;
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor(
            stream,
            juce::AudioFormatWriterOptions{}
                .withSampleRate(rate)
                .withNumChannels(2)
                .withBitsPerSample(32)
                .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        if (writer == nullptr || !writer->writeFromAudioSampleBuffer(samples, 0, samples.getNumSamples()))
            return std::nullopt;
    }
    if (!written.moveFileTo(file))
        return std::nullopt;
    return measure;
}

} // namespace

std::optional<double> MixSession::referenceLoudness() const
{
    double sum = 0.0;
    double weights = 0.0;
    for (const auto& reference : wiring_.state.direction().references)
    {
        if (reference.reading.loudnessLufs <= domain::mix::silenceDb + 1.0)
            continue;
        sum += reference.weight * reference.reading.loudnessLufs;
        weights += reference.weight;
    }
    return weights > 0.0 ? std::optional<double>{sum / weights} : std::nullopt;
}

void MixSession::proposalMeasured(std::shared_ptr<domain::ProjectState> state)
{
    mastering_.reset();
    const auto mixedLufs = after_->master.integratedLufs;
    const auto mastering = domain::mix::masteringOf(*state, after_->master, referenceLoudness());
    if (!mastering.has_value())
    {
        proposalReady(std::move(state), mixedLufs);
        return;
    }
    // The limiter is tried on the rendered file, off the message thread: what is listened to and
    // measured after is the master as it will leave.
    status_ = tr("J'amène le master à son intensité…");
    sendChangeMessage();
    auto limited = std::make_shared<std::optional<domain::mix::StreamMeasure>>();
    offThread(
        [file = afterFile_, gain = mastering->gainDb, limited]
        { *limited = limitFile(file, gain, domain::mix::Bounds::masterCeilingDb); },
        [this, state, mastering, limited, mixedLufs]
        {
            if (limited->has_value())
            {
                after_->master = **limited;
                mastering_ = mastering;
                // In the proposed state too: the flux shows it on the master.
                limiterId_ = domain::PluginId::generate();
                domain::PluginInstance limiter{};
                limiter.id = limiterId_;
                limiter.ref = domain::PluginRef{std::string{domain::PluginRef::internalFormat},
                                                std::string{domain::internal::limiter},
                                                tr("Limiteur")};
                limiter.params.push_back(domain::PluginParam{std::string{domain::internal::limiterCeiling},
                                                             domain::mix::Bounds::masterCeilingDb});
                limiter.params.push_back(
                    domain::PluginParam{std::string{domain::internal::limiterGain}, mastering->gainDb});
                static_cast<void>(
                    domain::InsertPlugin{domain::ProjectState::masterTrackId(), limiter, 0}.apply(*state));
            }
            proposalReady(state, mixedLufs);
        });
}

void MixSession::proposalReady(std::shared_ptr<domain::ProjectState> state, double mixedLufs)
{
    // The master brought to its loudness, then under -1 dBTP by its fader, and said.
    mixedLufs_ = mixedLufs;
    masterSentence_.clear();
    masterTrim_ = domain::mix::masterTrim(*state, after_->master.truePeakDb);
    const auto trimmed = masterTrim_.has_value() ? wiring_.state.master().volumeDb - *masterTrim_ : 0.0;
    if (mastering_.has_value())
    {
        // One sentence for the master: what it reaches counts the fader's trim, and the trim says why
        // (the limiter holds the samples, the bound is on what stands between them).
        masterSentence_ = domain::mix::masteringSentence(
            *mastering_, mixedLufs, after_->master.integratedLufs - trimmed, referenceLoudness().has_value());
        if (masterTrim_.has_value())
            masterSentence_ += tr(
                " Entre deux échantillons ses crêtes dépassaient encore : fader du master baissé de {1} dB.",
                written(trimmed));
    }
    else if (masterTrim_.has_value())
    {
        masterSentence_ = tr("Après le mixage, le master atteignait {1} dBTP : je l'ai baissé de {2} dB pour "
                             "rester sous -1 dBTP.",
                             written(after_->master.truePeakDb),
                             written(trimmed));
    }

    // The trim is not in the file, and needs not be: the comparison brings both to the same loudness anyway,
    // measured on the two files, and aligns them, off the message thread: it reads them
    // whole.
    if (comparison_ != nullptr)
    {
        auto aligned = std::make_shared<std::optional<MixComparison::Alignment>>();
        offThread([before = beforeFile_, after = afterFile_, aligned]
                  { *aligned = MixComparison::align(before, after); },
                  [this, aligned]
                  {
                      if (aligned->has_value() && comparison_ != nullptr && stage_ == Stage::ready)
                      {
                          static_cast<void>(comparison_->load(beforeFile_, afterFile_, **aligned));
                          juce::Logger::writeToLog(
                              juce::String::fromUTF8("mix: avant / après alignés, l'après décalé de ") +
                              juce::String((*aligned)->afterLag) + juce::String::fromUTF8(" échantillons"));
                          // « Avant » or « Après » pressed while they were aligned: heard now.
                          if (const auto wanted = std::exchange(wanted_, std::nullopt); wanted.has_value())
                              listen(*wanted);
                          sendChangeMessage();
                      }
                      else
                      {
                          wanted_.reset(); // unreadable: nothing to hear, nothing kept waiting
                      }
                  });
    }

    const auto count = proposal_->changes.size();
    // « par Proof », never the model's name: who decided stays in daw.log, below.
    std::string line = tr("Proposition prête : {1} réglage{1<2||s}, par {2}.",
                          count,
                          (doorWho_.empty() ? std::string{"Proof"} : doorWho_));
    if (!refusals_.empty())
        line += tr(" {1} refusé{1<2||s} par les garde-fous.", refusals_.size());
    if (!decisionNote_.empty())
        line += " " + decisionNote_;
    // What the person will be asked about later, kept in daw.log: the
    // master before and after, who decided, what it cost, each sentence.
    std::string record = "mix: master avant " + written(before_->master.integratedLufs) + " LUFS, " +
                         written(before_->master.truePeakDb) + " dBTP ; après l'essai " +
                         written(after_->master.integratedLufs) + " LUFS, " +
                         written(after_->master.truePeakDb) + " dBTP ; mesure " + written(measureSeconds_) +
                         " s ; décidé par " + proposal_->decidedBy;
    if (usage_ != domain::copilot::Usage{})
        record += " ; jetons " + std::to_string(usage_.inputTokens) + " en entrée, " +
                  std::to_string(usage_.outputTokens) + " en sortie";
    juce::Logger::writeToLog(toJuce(record));
    for (const auto& strip : brief_->strips)
        juce::Logger::writeToLog(toJuce(
            "mix:   " + strip.name + " (" + domain::mix::roleLabel(strip.role.role) + ") " +
            written(strip.measure.integratedLufs) + " LUFS, joue " +
            written(strip.measure.activeShare * 100.0, 0) + " %, fader " + written(strip.volumeDb) + " dB"));
    for (const auto& change : proposal_->changes)
        juce::Logger::writeToLog(toJuce("mix:   " + change.sentence));
    if (!masterSentence_.empty())
        juce::Logger::writeToLog(toJuce("mix:   " + masterSentence_));
    setStage(Stage::ready, line);
}

// --- the proposal --------------------------------------------------------------

const domain::mix::Proposal* MixSession::proposal() const
{
    return stage_ == Stage::ready ? proposal_.get() : nullptr;
}

const domain::mix::Brief* MixSession::brief() const
{
    return brief_.get();
}

void MixSession::refuseTrack(domain::TrackId track, bool refused)
{
    if (refused)
        refusedTracks_.insert(track.toString());
    else
        refusedTracks_.erase(track.toString());
    sendChangeMessage();
}

bool MixSession::isRefused(domain::TrackId track) const
{
    return refusedTracks_.contains(track.toString());
}

void MixSession::accept()
{
    if (stage_ != Stage::ready || proposal_ == nullptr)
        return;
    if (comparison_ != nullptr)
        comparison_->stop();
    wanted_.reset();

    domain::mix::Proposal kept;
    kept.decidedBy = proposal_->decidedBy;
    for (const auto& change : proposal_->changes)
    {
        if (!isRefused(change.track))
            kept.changes.push_back(change);
    }
    auto commands = domain::mix::compile(
        wiring_.state,
        kept,
        [] { return domain::PluginId::generate(); },
        [] { return domain::TrackId::generate(); });
    // The limiter's gain was measured on the whole proposal: with a strip refused, the master would
    // reach it at another level than the one tried, so it is left out.
    if (mastering_.has_value() && refusedTracks_.empty())
    {
        domain::PluginInstance limiter{};
        limiter.id = limiterId_;
        limiter.ref = domain::PluginRef{std::string{domain::PluginRef::internalFormat},
                                        std::string{domain::internal::limiter},
                                        tr("Limiteur")};
        limiter.params.push_back(domain::PluginParam{std::string{domain::internal::limiterCeiling},
                                                     domain::mix::Bounds::masterCeilingDb});
        limiter.params.push_back(
            domain::PluginParam{std::string{domain::internal::limiterGain}, mastering_->gainDb});
        commands.push_back(
            std::make_unique<domain::InsertPlugin>(domain::ProjectState::masterTrackId(), limiter, 0));
    }
    if (masterTrim_.has_value() && !isRefused(domain::ProjectState::masterTrackId()))
        commands.push_back(
            std::make_unique<domain::SetTrackVolume>(domain::ProjectState::masterTrackId(), *masterTrim_));

    if (!commands.empty())
    {
        domain::GroupOptions group{};
        group.label = doorWho_.empty() ? tr("Mixage par Proof : {1} réglages", kept.changes.size())
                                       : tr("{1} : mixage, {2} réglages", doorWho_, kept.changes.size());
        group.origin.actor = domain::mix::authorOf(kept);

        // What the mix acted upon, by digest: the measures and the
        // sentences, kept with the project and never in a payload.
        if (wiring_.store != nullptr && brief_ != nullptr)
        {
            auto context = Value::object({{"brief", brief_->toValue()}, {"proposal", kept.toValue()}});
            if (!masterSentence_.empty())
                static_cast<void>(context.set("master", Value{masterSentence_}));
            const auto text = domain::json::write(context);
            if (auto blob = wiring_.store->put(text.data(), text.size()); blob)
                group.origin.context = blob.value();
        }
        if (auto done = wiring_.bus.executeGroup(std::move(commands), group); !done)
        {
            setStage(Stage::failed, tr("Le mixage n'a pas pu être écrit : {1}", done.error().message));
            return;
        }
    }
    clearProposal();
    setStage(Stage::idle, tr("Mixage gardé : une entrée d'historique, un Ctrl+Z le défait."));
}

std::vector<std::string> MixSession::sentencesOf(const domain::BlobRef& context) const
{
    std::vector<std::string> sentences;
    if (wiring_.store == nullptr)
        return sentences;
    const auto bytes = wiring_.store->get(context);
    if (!bytes)
        return sentences;
    const auto value = domain::json::read(
        std::string_view{static_cast<const char*>(bytes.value().getData()), bytes.value().getSize()});
    if (!value)
        return sentences;
    const auto* proposal = value.value().find("proposal");
    if (proposal == nullptr || proposal->find("changes") == nullptr)
        return sentences;
    auto kept = domain::mix::Proposal::fromValue(*proposal);
    if (!kept)
        return sentences;
    for (const auto& change : kept.value().changes)
        sentences.push_back(change.sentence);
    if (const auto master = value.value().stringAt("master"); master)
        sentences.push_back(master.value());
    return sentences;
}

void MixSession::reject()
{
    // Refused while it is still measured, decided or tried: the work under way stops, as « Annuler » stops
    // it. Cleared under it, the trial read the proposal it had just lost when it ended.
    if (stage_ == Stage::measuring || stage_ == Stage::deciding || stage_ == Stage::verifying)
    {
        cancel();
        return;
    }
    clearProposal();
    setStage(Stage::idle, tr("Mixage refusé : rien n'est écrit."));
}

void MixSession::clearProposal()
{
    if (comparison_ != nullptr)
        comparison_->unload();
    wanted_.reset();
    proposal_.reset();
    refusals_.clear();
    refusedTracks_.clear();
    masterTrim_.reset();
    masterSentence_.clear();
    doorWho_.clear();
    mastering_.reset();
    after_.reset();
    static_cast<void>(afterFile_.deleteFile());
    afterFile_ = juce::File{};
    proposedState_.reset();
    proposedFlux_.clear();
}

std::vector<float> MixSession::proposedSound(const ui::FluxHost::Place& place) const
{
    // A channel's track and its companion added, or one of them.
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

void MixSession::listen(bool after)
{
    if (comparison_ == nullptr || stage_ != Stage::ready)
        return;
    if (!comparison_->loaded())
    {
        wanted_ = after;
        return;
    }
    if (!comparison_->playing())
    {
        double seconds = 0.0;
        if (wiring_.clock != nullptr)
            seconds = wiring_.edit.tempoSequence
                          .toTime(tracktion::BeatPosition::fromBeats(wiring_.clock->positionBeats()))
                          .inSeconds();
        comparison_->play(seconds, after);
    }
    else
    {
        comparison_->select(after);
    }
    sendChangeMessage();
}

void MixSession::stopListening()
{
    if (comparison_ == nullptr || !comparison_->playing())
        return;
    comparison_->stop();
    sendChangeMessage();
}

bool MixSession::listeningAfter() const
{
    return comparison_ != nullptr && comparison_->playing() && comparison_->afterSelected();
}

void MixSession::setAxes(domain::mix::Axes axes)
{
    axes_ = axes;
    if (before_ != nullptr && (stage_ == Stage::ready || stage_ == Stage::failed))
    {
        clearProposal();
        decide();
    }
}

// --- the reference -------------------------------------------------------------

void MixSession::setReference(const std::string& path)
{
    // A reference is read into the project's direction: separated,
    // measured stem by stem, written by direction.set. The mix reads it from
    // there (target()), like the generation and the copilot.
    if (auto* direction = wiring_.direction ? wiring_.direction() : nullptr; direction != nullptr)
        direction->addReference(path);
}

void MixSession::clearReference()
{
    if (auto* direction = wiring_.direction ? wiring_.direction() : nullptr; direction != nullptr)
        direction->clear();
}

std::string MixSession::reference() const
{
    std::string names;
    for (const auto& reference : wiring_.state.direction().references)
        names += (names.empty() ? "" : ", ") + reference.reading.name;
    return names;
}

void MixSession::setReferenceAmount(double amount)
{
    if (auto* direction = wiring_.direction ? wiring_.direction() : nullptr; direction != nullptr)
        direction->setAmount(amount);
}

void MixSession::directionChanged()
{
    sendChangeMessage();
    if (before_ != nullptr && stage_ == Stage::ready)
    {
        clearProposal();
        decide();
    }
}

// --- the copilot -----------------------------------------------------------------

void MixSession::takeAxes(const Value& arguments)
{
    if (const auto punch = arguments.doubleAt("punch"); punch)
        axes_.punch = std::clamp(punch.value(), -1.0, 1.0);
    if (const auto focus = arguments.doubleAt("focus"); focus)
        axes_.focus = std::clamp(focus.value(), -1.0, 1.0);
    if (const auto width = arguments.doubleAt("width"); width)
        axes_.width = std::clamp(width.value(), -1.0, 1.0);
}

domain::Result<Value> MixSession::fromDoor(const std::string& method, const Value& arguments)
{
    if (method == "mix.measure")
        return measureForDoor(arguments);
    if (method == "mix.propose")
        return proposeFromDoor(arguments);
    Value::Object told{{"busy", Value{busy()}},
                       {"failed", Value{stage_ == Stage::failed || cancelled_.load()}},
                       {"ready", Value{stage_ == Stage::ready}},
                       {"status", Value{status_}}};
    if (stage_ == Stage::ready && !masterSentence_.empty())
        told.emplace_back("master", Value{masterSentence_});
    return Value::object(std::move(told));
}

domain::Result<Value> MixSession::measureForDoor(const Value& arguments)
{
    if (!domain::rights::allows(domain::rights::Feature::mix))
        return domain::fail(domain::ErrorCode::conflict,
                            domain::rights::refusal(domain::rights::Feature::mix));
    const auto pending = [this]
    { return Value::object({{"ready", Value{false}}, {"status", Value{status_}}}); };
    if (busy())
        return pending();
    if (const auto refused = othersProposal(); !refused.empty())
        return domain::fail(domain::ErrorCode::conflict, refused);
    clearProposal(); // the AI's own last one, made again
    takeAxes(arguments);
    stopQuietMeasure();
    cancelled_.store(false);
    if (before_ == nullptr || measuredKey_ != keyOf())
    {
        clearProposal();
        measureReused_ = false;
        doorMeasuring_ = true;
        measure();
        return pending();
    }
    auto brief = std::make_unique<domain::mix::Brief>(
        domain::mix::briefOf(wiring_.state, before_->tracks, before_->master, effectiveAxes(), target()));
    if (brief->strips.size() > domain::mix::modelStripLimit)
    {
        const auto count = brief->strips.size();
        measureReused_ = true;
        clearProposal();
        brief_ = std::move(brief);
        decisionNote_.clear();
        usage_ = {};
        firstRefusals_.clear();
        decided(domain::mix::baseMix(*brief_));
        return Value::object({{"ready", Value{true}},
                              {"byRules", Value{true}},
                              {"says",
                               Value{tr("{1} tranches : au-delà de {2}, les règles de Proof mixent mieux "
                                        "qu'un modèle. Elles s'en chargent.",
                                        count,
                                        domain::mix::modelStripLimit)}}});
    }
    brief_ = std::move(brief);
    doorCorrected_ = false;
    return Value::object({{"ready", Value{true}}, {"brief", brief_->toValue()}});
}

// A proposal of Proof's own that the person is listening to is not the AI's to take away.
std::string MixSession::othersProposal() const
{
    return stage_ == Stage::ready && doorWho_.empty() ? tr("une proposition de mixage attend dans le Mixer : "
                                                           "la personne la garde ou la refuse d'abord")
                                                      : std::string{};
}

domain::Result<Value> MixSession::proposeFromDoor(const Value& arguments)
{
    if (busy())
        return domain::fail(domain::ErrorCode::conflict, tr("un mixage est déjà en cours : {1}", status_));
    if (const auto refused = othersProposal(); !refused.empty())
        return domain::fail(domain::ErrorCode::conflict, refused);
    if (brief_ == nullptr || before_ == nullptr || measuredKey_ != keyOf())
        return domain::fail(domain::ErrorCode::conflict,
                            tr("le morceau a changé, ou n'est pas mesuré : mesure-le d'abord"));
    auto proposal = domain::mix::Proposal::fromValue(arguments);
    if (!proposal)
        return proposal.error();
    if (proposal.value().changes.empty())
        return domain::fail(domain::ErrorCode::invalidPayload, tr("changes : au moins un réglage"));
    const auto who = arguments.stringAt("who");
    const auto name = who && !who.value().empty() ? who.value() : tr("L'IA");
    proposal.value().decidedBy = name;

    // The guards, as for the model of the copilot: shown once, then what they still refuse is left out.
    const auto refused = domain::mix::check(*brief_, proposal.value());
    Value::Array said;
    for (const auto& refusal : refused)
        said.push_back(refusal.toValue());
    const bool shown = std::exchange(doorCorrected_, doorCorrected_ || !refused.empty());
    if ((!refused.empty() && !shown) || domain::mix::without(proposal.value(), refused).changes.empty())
        return Value::object({{"accepted", Value{false}}, {"refusals", Value::array(std::move(said))}});

    stopQuietMeasure();
    cancelled_.store(false);
    clearProposal();
    doorWho_ = name;
    decisionNote_.clear();
    usage_ = {};
    firstRefusals_.clear();
    decided(std::move(proposal).value());
    return Value::object({{"accepted", Value{true}}, {"refusals", Value::array(std::move(said))}});
}

Value MixSession::startFromCopilot(const Value& arguments)
{
    takeAxes(arguments);
    start();
    return Value::object(
        {{"started", Value{stage_ != Stage::failed}},
         {"status", Value{status_}},
         {"axes", axes_.toValue()},
         {"says",
          Value{tr("Le mixage se mesure puis s'essaie à blanc ; la proposition s'affiche dans "
                   "le mixer, réglage par réglage, avec sa phrase. La personne l'écoute avant "
                   "et après et la garde ou la refuse. Rien n'est écrit avant.")
                    .view()}}});
}

} // namespace daw::app
