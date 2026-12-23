// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/Export.h"

#include "MediaFoundation.h"
#include "daw/domain/Tr.h"
#include "daw/engine/ExportJob.h"
#include "daw/engine/Isolation.h"
#include "daw/engine/Rendering.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace daw::engine
{
namespace
{

// The rates the Media Foundation encoders take. Anything else is resampled to
// the second one before encoding.
constexpr double cdRate = 44100.0;
constexpr double encoderRate = 48000.0;

// The quality FLAC compresses at: JUCE's default, the middle of its range.
constexpr int flacQuality = 5;

juce::AudioBuffer<float> resampled(const juce::AudioBuffer<float>& audio, double from, double to)
{
    const auto ratio = from / to;
    const auto frames = static_cast<int>(std::floor(audio.getNumSamples() / ratio));
    juce::AudioBuffer<float> out{audio.getNumChannels(), frames};

    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
    {
        juce::WindowedSincInterpolator interpolator;
        interpolator.process(ratio, audio.getReadPointer(channel), out.getWritePointer(channel), frames);
    }
    return out;
}

juce::String writeWithJuce(juce::AudioFormat& format,
                           const juce::AudioBuffer<float>& audio,
                           double sampleRate,
                           const juce::File& target,
                           int bitDepth,
                           bool floating,
                           int quality)
{
    // Beside the target, then put in its place: the file that was there used to be deleted
    // first, and an export refused or cut short (a full disk) left neither the old one nor a whole new one.
    juce::TemporaryFile beside{target};
    std::unique_ptr<juce::OutputStream> stream = beside.getFile().createOutputStream();
    if (stream == nullptr)
        return tr("impossible de créer le fichier {1}", target.getFileName());

    const auto options =
        juce::AudioFormatWriterOptions{}
            .withSampleRate(sampleRate)
            .withNumChannels(audio.getNumChannels())
            .withBitsPerSample(bitDepth)
            .withQualityOptionIndex(quality)
            .withSampleFormat(floating ? juce::AudioFormatWriterOptions::SampleFormat::floatingPoint
                                       : juce::AudioFormatWriterOptions::SampleFormat::integral);
    auto writer = format.createWriterFor(stream, options);
    if (writer == nullptr)
        return tr("{1} refuse ces réglages", format.getFormatName());

    if (!writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()))
        return tr("écriture interrompue : {1}", target.getFileName());
    // Closed before it is moved.
    writer.reset();
    if (!beside.overwriteTargetFileWithTemporary())
        return tr("impossible de remplacer le fichier {1}", target.getFileName());
    return {};
}

const juce::Identifier trackIdProperty{"dawDomainTrackId"};
const juce::Identifier roleProperty{"dawDomainRole"};

// A domain track's strip: the Edit track with its identifier and no role (ProjectProjector).
tracktion::AudioTrack* stripOf(tracktion::Edit& edit, const juce::String& id)
{
    for (auto* track : tracktion::getAudioTracks(edit))
        if (track->state.getProperty(trackIdProperty).toString() == id &&
            track->state.getProperty(roleProperty).toString().isEmpty())
            return track;
    return nullptr;
}

// One strip heard alone at the master, for the length of one render: sent there if it goes into another
// insert, every other strip that reaches the master sent into a track of its own made for the render, its
// fader at the bottom (-100 dB). Muting those strips, or that track, would silence the sends of the
// channels in them too (Tracktion's AuxSendNode, muting by destination), and the file of a reverb insert
// would be empty. Given back as it was after.
class HeardAlone
{
public:
    HeardAlone(tracktion::Edit& edit, tracktion::AudioTrack& kept)
        : edit_{edit}
        , kept_{kept}
        , into_{kept.getOutput().getDestinationTrack()}
    {
        if (into_ != nullptr)
            kept_.getOutput().setOutputToDefaultDevice(false);

        std::vector<tracktion::AudioTrack*> others;
        for (auto* track : tracktion::getAudioTracks(edit))
            if (track != &kept_ && track->state.getProperty(roleProperty).toString().isEmpty() &&
                track->getOutput().usesDefaultAudioOut())
                others.push_back(track);
        if (others.empty())
            return;

        // With its fader, not muted: Tracktion mutes a track's sends when where it goes is muted (muting by
        // destination), and the file of a reverb insert would be empty.
        sink_ = edit.insertNewAudioTrack(tracktion::TrackInsertPoint::getEndOfTracks(edit), nullptr, true);
        if (sink_ == nullptr)
            return;
        if (auto* fader = sink_->getVolumePlugin(); fader != nullptr)
            fader->setSliderPos(0.0f);
        for (auto* track : others)
        {
            track->getOutput().setOutputToTrack(sink_.get());
            sent_.push_back(track);
        }
    }

    ~HeardAlone()
    {
        for (auto* track : sent_)
            track->getOutput().setOutputToDefaultDevice(false);
        if (sink_ != nullptr)
            edit_.deleteTrack(sink_.get());
        if (into_ != nullptr)
            kept_.getOutput().setOutputToTrack(into_);
    }

    HeardAlone(const HeardAlone&) = delete;
    HeardAlone& operator=(const HeardAlone&) = delete;

private:
    tracktion::Edit& edit_;
    tracktion::AudioTrack& kept_;
    tracktion::AudioTrack* into_;
    tracktion::AudioTrack::Ptr sink_;
    std::vector<tracktion::AudioTrack*> sent_;
};

} // namespace

juce::String extensionFor(ExportFormat format)
{
    switch (format)
    {
    case ExportFormat::wav:
        return ".wav";
    case ExportFormat::flac:
        return ".flac";
    case ExportFormat::mp3:
        return ".mp3";
    case ExportFormat::aac:
        return ".m4a";
    }
    return ".wav";
}

std::vector<int> bitRatesFor(ExportFormat format)
{
    switch (format)
    {
    case ExportFormat::mp3:
        return {128, 192, 256, 320};
    case ExportFormat::aac:
        return {96, 128, 160, 192};
    case ExportFormat::wav:
    case ExportFormat::flac:
        break;
    }
    return {};
}

juce::String writeExport(const juce::AudioBuffer<float>& audio,
                         double sampleRate,
                         const juce::File& target,
                         const ExportSettings& settings)
{
    if (audio.getNumSamples() == 0 || audio.getNumChannels() == 0)
        return tr("rien à exporter : le rendu est vide");

    switch (settings.format)
    {
    case ExportFormat::wav:
    {
        juce::WavAudioFormat wav;
        const auto bits = settings.bitDepth == 16 || settings.bitDepth == 24 ? settings.bitDepth : 32;
        return writeWithJuce(wav, audio, sampleRate, target, bits, bits == 32, 0);
    }
    case ExportFormat::flac:
    {
        juce::FlacAudioFormat flac;
        return writeWithJuce(
            flac, audio, sampleRate, target, settings.bitDepth == 16 ? 16 : 24, false, flacQuality);
    }
    case ExportFormat::mp3:
    case ExportFormat::aac:
    {
        const auto takesRate = sampleRate == cdRate || sampleRate == encoderRate;
        const auto rate = takesRate ? sampleRate : encoderRate;
        const auto source = takesRate ? audio : resampled(audio, sampleRate, encoderRate);
        return mediaFoundation::encode(
            source, rate, target, settings.format == ExportFormat::aac, settings.kilobitsPerSecond);
    }
    }
    return tr("format inconnu");
}

// A piece being rendered: its strip heard alone, its render task. Made and let go on the message thread.
struct ExportJob::Piece
{
    std::unique_ptr<HeardAlone> alone;
    std::unique_ptr<tracktion::Renderer::RenderTask> task;
};

class ExportJob::Worker final : public juce::Thread
{
public:
    explicit Worker(ExportJob& job)
        : juce::Thread{"Proof export"}
        , job_{job}
    {
    }

    void run() override { job_.run(); }

private:
    ExportJob& job_;
};

juce::String ExportJob::cancelledError()
{
    return tr("export annulé : aucun fichier écrit");
}

std::unique_ptr<ExportJob> ExportJob::start(std::unique_ptr<RenderCopy> copy,
                                            const juce::File& song,
                                            std::vector<StemTrack> strips,
                                            const ExportSettings& settings,
                                            Finished finished)
{
    std::unique_ptr<ExportJob> job{new ExportJob};
    job->copy_ = std::move(copy);
    job->song_ = song;
    job->strips_ = std::move(strips);
    job->settings_ = settings;
    job->finished_ = std::move(finished);
    job->worker_ = std::make_unique<Worker>(*job);
    // Under the normal priority: the sound and the screen come first.
    job->worker_->startThread(juce::Thread::Priority::low);
    return job;
}

ExportJob::~ExportJob()
{
    cancelled_ = true;
    *alive_ = false;
    if (worker_ != nullptr)
        worker_->stopThread(-1);
    // Here, on the message thread, what the worker could not let go of itself.
    piece_.reset();
    copy_.reset();
}

ExportJob::Progress ExportJob::progress() const
{
    Progress said;
    said.done = done_.load();
    said.total = 1 + static_cast<int>(strips_.size());
    said.part = static_cast<double>(part_.load());
    const std::scoped_lock hold{nowLock_};
    said.now = now_;
    return said;
}

bool ExportJob::onMessageThread(const std::function<void()>& work)
{
    auto done = std::make_shared<juce::WaitableEvent>();
    const auto alive = alive_;
    juce::MessageManager::callAsync(
        [alive, done, work]
        {
            if (*alive)
                work();
            done->signal();
        });
    // The job may be destroyed meanwhile, on the message thread: it says so through `alive`.
    while (!done->wait(50))
        if (!*alive)
            return false;
    return *alive;
}

juce::String ExportJob::renderPiece(int index, const juce::File& into)
{
    const auto name = index == 0 ? juce::String{} : strips_[static_cast<std::size_t>(index - 1)].name;
    const auto failed = index == 0 ? tr("le rendu a échoué") : tr("le rendu de « {1} » a échoué", name);
    juce::String error;
    const auto made = onMessageThread(
        [this, index, &into, &name, &error]
        {
            auto& edit = copy_->edit();
            if (edit.getLength() <= tracktion::TimeDuration{})
            {
                error = tr("rien à exporter : la playlist est vide");
                return;
            }
            piece_ = std::make_unique<Piece>();
            if (index > 0)
            {
                auto* strip = stripOf(edit, strips_[static_cast<std::size_t>(index - 1)].trackId);
                if (strip == nullptr)
                {
                    error = tr("« {1} » n'est plus dans le projet", name);
                    return;
                }
                piece_->alone = std::make_unique<HeardAlone>(edit, *strip);
            }
            // The song with the master chain, a strip without it; at the rate of the card.
            const auto parameters = renderParameters(edit, into, {}, index == 0, settings_.loop, 0.0);
            if (!parameters.has_value())
            {
                error = tr("la boucle est vide");
                return;
            }
            piece_->task = tracktion::render_utils::createRenderTask(*parameters, "export", &part_, nullptr);
        });
    if (!made)
        return cancelledError();

    if (error.isEmpty() && piece_ != nullptr && piece_->task != nullptr)
    {
        while (piece_->task->runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain)
        {
            if (cancelled_)
            {
                error = cancelledError();
                break;
            }
        }
    }
    else if (error.isEmpty())
        error = failed;

    if (!onMessageThread(
            [this]
            {
                piece_.reset();
                for (auto* plugin : tracktion::getAllPlugins(copy_->edit(), false))
                {
                    const auto health = isolation::statusOf(*plugin).health;
                    if (health == isolation::Health::stopped || health == isolation::Health::failed)
                        silent_.addIfNotAlreadyThere(plugin->getName());
                }
            }))
        return cancelledError();
    if (error.isEmpty() && !(into.existsAsFile() && into.getSize() > 0))
        error = failed;
    return error;
}

void ExportJob::run()
{
    // The targets first: two strips of the same name get two files, « Kick », « Kick 2 ».
    const auto extension = extensionFor(settings_.format);
    std::vector<juce::File> targets{song_};
    for (const auto& stem : strips_)
    {
        const auto base =
            juce::File::createLegalFileName(song_.getFileNameWithoutExtension() + " - " + stem.name);
        auto target = song_.getSiblingFile(base + extension);
        for (int rank = 2; std::find(targets.begin(), targets.end(), target) != targets.end(); ++rank)
            target = song_.getSiblingFile(base + " " + juce::String(rank) + extension);
        targets.push_back(target);
    }

    // A sample edit made just before the click renders elsewhere: the copy waits for its sound, and is
    // reconciled until no sound is asked any more; never written with the sample in place of its edit.
    juce::String error;
    for (int round = 0; !cancelled_; ++round)
    {
        while (copy_->samplesRendering() && !cancelled_)
            juce::Thread::sleep(20);
        if (!cancelled_ && !onMessageThread([this] { copy_->reconcile(); }))
            cancelled_ = true;
        if (cancelled_ || !copy_->samplesRendering())
            break;
        if (round == 4)
        {
            error = tr("un sample réglé ne se rend pas");
            break;
        }
    }

    // Each file beside its target until all of them are written.
    std::vector<std::unique_ptr<juce::TemporaryFile>> beside;
    for (std::size_t index = 0; index < targets.size() && error.isEmpty(); ++index)
    {
        if (cancelled_)
        {
            error = cancelledError();
            break;
        }
        {
            const std::scoped_lock hold{nowLock_};
            now_ = index == 0 ? juce::String{} : strips_[index - 1].name;
        }
        part_ = 0.0f;

        const juce::TemporaryFile rendered{".wav"};
        error = renderPiece(static_cast<int>(index), rendered.getFile());
        if (error.isNotEmpty())
            break;

        juce::AudioBuffer<float> audio;
        double sampleRate = 0.0;
        if (!readExport(rendered.getFile(), audio, sampleRate))
        {
            error = tr("le rendu est illisible");
            break;
        }
        beside.push_back(std::make_unique<juce::TemporaryFile>(targets[index]));
        error = writeExport(audio, sampleRate, beside.back()->getFile(), settings_);
        done_ = static_cast<int>(index) + 1;
    }

    std::vector<juce::File> written;
    if (error.isEmpty() && cancelled_)
        error = cancelledError();
    if (error.isEmpty())
    {
        // The old files aside first, all of them, then the new ones in: one that cannot move (open in a
        // player) puts every old one back, and nothing of the export stays.
        std::vector<std::pair<juce::File, juce::File>> aside;
        std::vector<juce::File> placed;
        const auto putBack = [&aside, &placed]
        {
            for (const auto& file : placed)
                static_cast<void>(file.deleteFile());
            for (const auto& [target, old] : aside)
                static_cast<void>(old.moveFileTo(target));
        };
        for (std::size_t index = 0; index < beside.size() && error.isEmpty(); ++index)
        {
            if (!targets[index].existsAsFile())
                continue;
            const auto old = targets[index].getSiblingFile(targets[index].getFileName() + ".ancien");
            static_cast<void>(old.deleteFile());
            if (targets[index].moveFileTo(old))
                aside.emplace_back(targets[index], old);
            else
                error = tr("impossible de remplacer le fichier {1}", targets[index].getFileName());
        }
        for (std::size_t index = 0; index < beside.size() && error.isEmpty(); ++index)
            if (beside[index]->getFile().moveFileTo(targets[index]))
                placed.push_back(targets[index]);
            else
                error = tr("impossible de remplacer le fichier {1}", targets[index].getFileName());
        if (error.isNotEmpty())
            putBack();
        else
        {
            for (const auto& entry : aside)
                static_cast<void>(entry.second.deleteFile());
            written = targets;
        }
    }
    beside.clear(); // what was not put in place goes

    const auto alive = alive_;
    juce::MessageManager::callAsync(
        [alive, finished = finished_, error, written, silent = silent_]
        {
            if (*alive && finished)
                finished(error, written, silent);
        });
}

bool readExport(const juce::File& file, juce::AudioBuffer<float>& audio, double& sampleRate)
{
    const auto extension = file.getFileExtension().toLowerCase();
    if (extension == ".mp3" || extension == ".m4a")
        return mediaFoundation::decode(file, audio, sampleRate);

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const std::unique_ptr<juce::AudioFormatReader> reader{formats.createReaderFor(file)};
    if (reader == nullptr)
        return false;

    audio.setSize(static_cast<int>(reader->numChannels), static_cast<int>(reader->lengthInSamples));
    if (!reader->read(&audio, 0, static_cast<int>(reader->lengthInSamples), 0, true, true))
        return false;
    sampleRate = reader->sampleRate;
    return true;
}

} // namespace daw::engine
