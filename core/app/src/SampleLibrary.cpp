// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "SampleLibrary.h"

#include "daw/engine/SampleIndex.h"
#include "daw/engine/SampleRender.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <memory>
#include <utility>

namespace daw::app
{
namespace
{

constexpr const char* foldersKey = "samples.folders";

// Past this many samples the listing stops: a whole disk given as a folder
// must not fill the memory with names.
constexpr std::size_t mostIndexed = 200000;

// The shapes of machine files kept in memory: a four-minute song is 192 kilobytes
// of them, and the browser only ever draws the one chosen.
constexpr std::size_t mostFileWaveforms = 64;

const char* const favouritesKey = "samples.favourites";

// Bucket by bucket, straight from the reader: the whole sample is never held decoded.
void readPeaks(juce::AudioFormatReader& reader, ui::WaveformPeaks& peaks, const std::atomic<bool>& alive)
{
    if (reader.sampleRate <= 0.0 || reader.lengthInSamples <= 0)
        return;

    const auto length = reader.lengthInSamples;
    peaks.seconds = static_cast<double>(length) / reader.sampleRate;
    const auto buckets =
        std::max<juce::int64>(1,
                              static_cast<juce::int64>(std::ceil(
                                  peaks.seconds * static_cast<double>(ui::WaveformPeaks::bucketsPerSecond))));
    peaks.minimum.assign(static_cast<std::size_t>(buckets), 0.0f);
    peaks.maximum.assign(static_cast<std::size_t>(buckets), 0.0f);

    const auto channels = static_cast<int>(std::min<unsigned int>(reader.numChannels, 2U));
    const auto perBucket = static_cast<double>(length) / static_cast<double>(buckets);
    for (juce::int64 bucket = 0; bucket < buckets && alive.load(); ++bucket)
    {
        const auto from = static_cast<juce::int64>(static_cast<double>(bucket) * perBucket);
        const auto to = static_cast<juce::int64>(static_cast<double>(bucket + 1) * perBucket);
        juce::Range<float> levels[2];
        reader.readMaxLevels(from, std::max<juce::int64>(1, to - from), levels, channels);

        auto low = levels[0].getStart();
        auto high = levels[0].getEnd();
        if (channels > 1)
        {
            low = std::min(low, levels[1].getStart());
            high = std::max(high, levels[1].getEnd());
        }
        peaks.minimum[static_cast<std::size_t>(bucket)] = low;
        peaks.maximum[static_cast<std::size_t>(bucket)] = high;
    }
}

} // namespace

SampleLibrary::SampleLibrary(std::function<engine::ContentStore*()> store, juce::PropertySet* settings)
    : store_(std::move(store))
    , settings_(settings)
{
    formats_.registerBasicFormats();
    indexSamples();
}

SampleLibrary::~SampleLibrary()
{
    alive_->store(false);
    indexPool_.removeAllJobs(true, 10000);
    pool_.removeAllJobs(true, 10000);
}

void SampleLibrary::audition(const juce::File& file)
{
    audition(file, Hearing{});
}

void SampleLibrary::audition(const juce::File& file, const Hearing& hearing)
{
    if (preview_ != nullptr && isSampleFile(file))
        preview_->play(file, hearing.speed, hearing.cents, hearing.afterSeconds);
}

double SampleLibrary::auditionFraction() const
{
    return preview_ != nullptr ? preview_->fraction() : -1.0;
}

void SampleLibrary::editOnImport(const juce::File& file, const domain::sample::SampleEdit& edit)
{
    importEdit_.reset();
    if (!edit.isNeutral())
        importEdit_.emplace(file.getFullPathName().toStdString(), edit);
}

std::set<std::string> SampleLibrary::favourites() const
{
    std::set<std::string> paths;
    if (settings_ == nullptr)
        return paths;
    juce::StringArray stored;
    stored.addLines(settings_->getValue(favouritesKey));
    for (const auto& path : stored)
        if (path.isNotEmpty())
            paths.insert(path.toStdString());
    return paths;
}

void SampleLibrary::setFavourite(const juce::File& file, bool favourite)
{
    if (settings_ == nullptr)
        return;
    auto paths = favourites();
    if (favourite)
        paths.insert(file.getFullPathName().toStdString());
    else
        paths.erase(file.getFullPathName().toStdString());
    juce::StringArray stored;
    for (const auto& path : paths)
        stored.add(juce::String::fromUTF8(path.c_str()));
    settings_->setValue(favouritesKey, stored.joinIntoString("\n"));
    sendChangeMessage();
}

void SampleLibrary::setIndexStore(juce::File store)
{
    indexStore_ = std::move(store);
    indexSamples();
}

void SampleLibrary::setProofSounds(juce::File folder)
{
    proofSounds_ = std::move(folder);
    indexSamples();
}

std::shared_ptr<const ui::WaveformPeaks> SampleLibrary::waveformOf(const juce::File& file)
{
    const auto path = file.getFullPathName().toStdString();
    if (const auto found = fileWaveforms_.find(path); found != fileWaveforms_.end())
        return found->second;
    if (!measuringFiles_.insert(path).second)
        return nullptr;

    const auto asked = ++fileShapeAsked_;
    pool_.addJob(
        [this, file, path, asked, alive = alive_]
        {
            const auto wanted = asked == fileShapeAsked_.load();
            auto peaks = std::make_shared<ui::WaveformPeaks>();
            if (wanted)
                if (std::unique_ptr<juce::AudioFormatReader> reader{formats_.createReaderFor(file)};
                    reader != nullptr)
                    readPeaks(*reader, *peaks, *alive);
            juce::MessageManager::callAsync(
                [this, alive, path, peaks, wanted]
                {
                    if (!alive->load())
                        return;
                    measuringFiles_.erase(path);
                    if (!wanted)
                        return;
                    // A browser asks for hundreds in an evening: the last ones are enough.
                    if (fileWaveforms_.size() >= mostFileWaveforms)
                        fileWaveforms_.clear();
                    fileWaveforms_[path] = peaks;
                    sendChangeMessage();
                });
        });
    return nullptr;
}

void SampleLibrary::stopAudition()
{
    if (preview_ != nullptr)
        preview_->stop();
}

juce::File SampleLibrary::auditioned() const
{
    return preview_ != nullptr ? preview_->current() : juce::File{};
}

float SampleLibrary::auditionPeakDb() const
{
    return preview_ != nullptr ? preview_->peakDb() : -100.0f;
}

void SampleLibrary::indexSamples()
{
    const auto asked = ++indexAsked_;

    auto roots = folders();
    if (proofSounds_.isDirectory())
        roots.push_back(proofSounds_);

    indexPool_.addJob(
        [this, asked, alive = alive_, roots = std::move(roots), store = indexStore_, proof = proofSounds_]
        {
            if (asked != indexAsked_.load())
                return;

            auto entries = std::make_shared<std::vector<ui::SearchEntry>>();
            auto counts = std::make_shared<std::map<std::string, int>>();

            // What is already measured, by path; a file changed since is not known.
            // Read once per version of the file: every search that starts lists again.
            if (const auto stamp = store.getLastModificationTime();
                store != juce::File{} && stamp != knownStamp_)
            {
                known_.clear();
                for (auto& measured : engine::SampleIndex{store}.read())
                    known_.emplace(measured.path, std::move(measured));
                knownStamp_ = stamp;
            }
            const auto& known = known_;

            std::vector<ui::SearchEntry> proofEntries;
            for (const auto& rootFolder : roots)
            {
                auto& into = rootFolder == proof ? proofEntries : *entries;

                // The words of the folders count from the one the user gave,
                // its own name included: "Club Pack/Kicks/01.wav".
                const auto base = rootFolder.getParentDirectory();
                for (const auto& found : juce::RangedDirectoryIterator(
                         rootFolder, true, "*", juce::File::findFiles | juce::File::ignoreHiddenFiles))
                {
                    if (!alive->load() || entries->size() >= mostIndexed)
                        break;

                    const auto& file = found.getFile();
                    if (!isSampleFile(file))
                        continue;

                    ui::SearchEntry entry;
                    entry.path = file.getFullPathName().toStdString();
                    entry.nameWords = ui::searchWords(file.getFileNameWithoutExtension().toStdString());
                    entry.folderWords =
                        ui::searchWords(file.getParentDirectory().getRelativePathFrom(base).toStdString());

                    const auto keep = [&entry](const engine::SampleIndex::Entry& measured)
                    {
                        ui::SoundFacts facts;
                        facts.role = measured.role;
                        facts.features = measured.features;
                        facts.seconds = measured.seconds;
                        facts.loop = measured.loop;
                        facts.shape = measured.shape;
                        entry.facts = std::move(facts);
                    };
                    if (const auto measured = known.find(entry.path);
                        measured != known.end() && measured->second.bytes == found.getFileSize() &&
                        measured->second.modifiedMs == found.getModificationTime().toMilliseconds())
                        keep(measured->second);
                    else if (rootFolder == proof)
                        if (const auto own = engine::SampleIndex::measureFile(file); own.has_value())
                            keep(*own);
                    into.push_back(std::move(entry));

                    for (auto folder = file.getParentDirectory();; folder = folder.getParentDirectory())
                    {
                        ++(*counts)[folder.getFullPathName().toStdString()];
                        if (folder == rootFolder || folder.getParentDirectory() == folder)
                            break;
                    }
                }
            }
            // Ranked among the person's alone: Proof's sounds move no one's third.
            ui::rankFacts(*entries);
            entries->insert(entries->end(),
                            std::make_move_iterator(proofEntries.begin()),
                            std::make_move_iterator(proofEntries.end()));

            juce::MessageManager::callAsync(
                [this, alive, asked, entries, counts]
                {
                    if (!alive->load() || asked != indexAsked_)
                        return;

                    index_ = entries;
                    folderCounts_ = counts;
                    sendChangeMessage();
                });
        });
}

std::shared_ptr<const ui::WaveformPeaks> SampleLibrary::waveform(const domain::SampleRef& sample)
{
    const auto& digest = sample.blob.digest;
    if (const auto found = waveforms_.find(digest); found != waveforms_.end())
        return found->second;

    if (measuring_.count(digest) != 0)
        return nullptr;

    auto* store = store_ ? store_() : nullptr;
    auto* format = formats_.findFormatForFileExtension(juce::String::fromUTF8(sample.format.c_str()));
    if (store == nullptr || format == nullptr)
        return nullptr;

    measuring_.insert(digest);

    // Off the message thread: a sample of several minutes takes seconds to
    // read and decode, and the playlist must go on answering meanwhile. The
    // block is drawn empty and fills in when this comes back.
    pool_.addJob(
        [this, store, format, blob = sample.blob, alive = alive_]
        {
            auto peaks = std::make_shared<ui::WaveformPeaks>();

            if (auto bytes = store->get(blob); bytes)
            {
                // The stream owns its copy of the bytes, and the reader owns
                // the stream.
                juce::MemoryBlock block = std::move(bytes).value();
                std::unique_ptr<juce::AudioFormatReader> reader{
                    format->createReaderFor(new juce::MemoryInputStream(std::move(block)), true)};

                if (reader != nullptr)
                    readPeaks(*reader, *peaks, *alive);
            }

            juce::MessageManager::callAsync(
                [this, alive, digest = blob.digest, peaks]
                {
                    if (!alive->load())
                        return;

                    waveforms_[digest] = peaks;
                    measuring_.erase(digest);
                    ++measured_;
                    sendChangeMessage();
                });
        });

    return nullptr;
}

domain::Result<domain::SampleRef> SampleLibrary::import(const juce::File& file)
{
    auto* store = store_ ? store_() : nullptr;
    if (store == nullptr)
        return domain::fail(domain::ErrorCode::storageError, "no project is open to hold the sample");
    auto imported = importInto(*store, file);
    if (imported && file.getParentDirectory() == proofSounds_)
        imported.value().name = (titleOf(file) + file.getFileExtension()).toStdString();
    if (imported && importEdit_.has_value() && importEdit_->first == file.getFullPathName().toStdString())
        imported.value().edit = importEdit_->second;
    return imported;
}

std::vector<juce::File> SampleLibrary::projects() const
{
    if (!projectsFolder.isDirectory())
        return {};
    // shortcut: read here, on the message thread, on the one click that shows them;
    // a folder of projects on a slow disk would stop the screen a moment.
    auto found = projectsFolder.findChildFiles(
        juce::File::findDirectories | juce::File::ignoreHiddenFiles, false, "*.dawproj");
    std::sort(found.begin(),
              found.end(),
              [](const juce::File& lhs, const juce::File& rhs)
              { return lhs.getLastModificationTime() > rhs.getLastModificationTime(); });
    return {found.begin(), found.end()};
}

void SampleLibrary::openProject(const juce::File& project)
{
    if (onOpenProject)
        onOpenProject(project);
}

juce::File SampleLibrary::fileOf(const domain::SampleRef& sample)
{
    // Under the temporary folder, by digest: a reference keeps only numbers,
    // and the next reading of the same sample finds it written.
    const auto file =
        juce::File::getSpecialLocation(juce::File::tempDirectory)
            .getChildFile("DAW IA")
            .getChildFile("clips")
            .getChildFile(juce::String::fromUTF8(sample.blob.digest.c_str()) + "." +
                          (sample.format.empty() ? juce::String{"wav"}
                                                 : juce::String::fromUTF8(sample.format.c_str())));
    if (file.existsAsFile())
        return file;
    auto* store = store_ ? store_() : nullptr;
    if (store == nullptr)
        return {};
    const auto bytes = store->get(sample.blob);
    if (!bytes || !file.getParentDirectory().createDirectory() ||
        !file.replaceWithData(bytes.value().getData(), bytes.value().getSize()))
        return {};
    return file;
}

juce::File SampleLibrary::engineRenderOf(const domain::SampleRef& sample, double bpm) const
{
    // ProjectProjector::sampleFile, the same name.
    if (auto* store = store_ ? store_() : nullptr; store != nullptr && sample.edit.has_value())
        if (const auto made = store->root().getSiblingFile("samples").getChildFile(
                juce::String::fromUTF8(
                    (sample.blob.digest + "-" + engine::sampleEditKey(*sample.edit, bpm)).c_str()) +
                ".wav");
            made.existsAsFile())
            return made;
    return {};
}

juce::File SampleLibrary::playedFileOf(const domain::SampleRef& sample, double bpm)
{
    if (!sample.edit.has_value())
        return fileOf(sample);
    // The engine's render, when it has made it: not rendered twice.
    if (const auto made = engineRenderOf(sample, bpm); made != juce::File{})
        return made;
    const auto file = fileOf(sample);
    if (file == juce::File{})
        return file;
    return engine::renderedSampleFile(formats_, file, *sample.edit, bpm);
}

std::optional<double> SampleLibrary::secondsOf(const juce::File& file)
{
    std::unique_ptr<juce::AudioFormatReader> reader{formats_.createReaderFor(file)};
    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
        return std::nullopt;
    return static_cast<double>(reader->lengthInSamples) / reader->sampleRate;
}

std::optional<SampleLibrary::Measure> SampleLibrary::measureKept(const domain::SampleRef& sample)
{
    const auto edit = sample.editOrNeutral();
    const auto key =
        sample.blob.digest + "|" + std::to_string(edit.startSeconds) + "|" + std::to_string(edit.endSeconds);
    if (const auto found = kept_.find(key); found != kept_.end())
        return found->second;

    auto& measure = kept_[key];
    std::unique_ptr<juce::AudioFormatReader> reader{formats_.createReaderFor(fileOf(sample))};
    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
        return measure;
    // A pitch is a matter of the first seconds: a loop of minutes is not read whole.
    constexpr double longestSeconds = 10.0;
    const auto rate = reader->sampleRate;
    const auto first = std::clamp<juce::int64>(
        static_cast<juce::int64>(std::lround(edit.startSeconds * rate)), 0, reader->lengthInSamples - 1);
    const auto end =
        edit.endSeconds > 0.0
            ? std::clamp<juce::int64>(static_cast<juce::int64>(std::lround(edit.endSeconds * rate)),
                                      first + 1,
                                      reader->lengthInSamples)
            : reader->lengthInSamples;
    const auto count =
        static_cast<int>(std::min<juce::int64>(end - first, static_cast<juce::int64>(longestSeconds * rate)));
    juce::AudioBuffer<float> buffer{static_cast<int>(std::max(1U, std::min(2U, reader->numChannels))), count};
    if (!reader->read(&buffer, 0, count, first, true, buffer.getNumChannels() > 1))
        return measure;
    const auto* left = buffer.getReadPointer(0);
    const auto* right = buffer.getNumChannels() > 1 ? buffer.getReadPointer(1) : left;
    measure = Measure{rate,
                      static_cast<int>(reader->numChannels),
                      domain::kit::measure(left, right, static_cast<std::size_t>(count), rate)};
    return measure;
}

std::optional<domain::kit::Features> SampleLibrary::measurePlayed(const domain::SampleRef& sample, double bpm)
{
    const auto entry = engine::SampleIndex::measureFile(playedFileOf(sample, bpm));
    return entry.has_value() ? std::optional{entry->features} : std::nullopt;
}

domain::Result<domain::SampleRef> SampleLibrary::importInto(engine::ContentStore& store,
                                                            const juce::File& file)
{
    using domain::ErrorCode;
    using domain::fail;

    if (!file.existsAsFile() || !isSampleFile(file))
        return fail(ErrorCode::invalidArgument, "not a sample: " + file.getFileName().toStdString());

    // Measured before anything is stored: a file JUCE cannot read is refused
    // here, and never reaches the project as bytes nothing can play. Formats
    // of its own: this runs off the message thread for the stems.
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader{formats.createReaderFor(file)};
    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
        return fail(ErrorCode::invalidArgument, "unreadable audio: " + file.getFileName().toStdString());

    const auto seconds = static_cast<double>(reader->lengthInSamples) / reader->sampleRate;
    reader.reset();

    juce::MemoryBlock bytes;
    if (!file.loadFileAsData(bytes))
        return fail(ErrorCode::storageError, "cannot read " + file.getFileName().toStdString());

    auto blob = store.put(bytes.getData(), bytes.getSize());
    if (!blob)
        return blob.error();

    domain::SampleRef sample{};
    sample.blob = blob.value();
    sample.name = file.getFileName().toStdString();
    sample.format = file.getFileExtension().trimCharactersAtStart(".").toLowerCase().toStdString();
    sample.seconds = seconds;

    if (auto valid = sample.validate(); !valid)
        return valid.error();

    return sample;
}

std::vector<juce::File> SampleLibrary::folders() const
{
    std::vector<juce::File> found;
    if (settings_ == nullptr)
        return found;

    const auto paths = juce::StringArray::fromLines(settings_->getValue(foldersKey));
    for (const auto& path : paths)
    {
        if (path.isNotEmpty())
            found.emplace_back(path);
    }
    return found;
}

void SampleLibrary::addFolder(const juce::File& folder)
{
    auto current = folders();
    if (!folder.isDirectory() || std::find(current.begin(), current.end(), folder) != current.end())
        return;

    current.push_back(folder);
    writeFolders(current);
    indexSamples();
    if (onFoldersChanged)
        onFoldersChanged();
}

void SampleLibrary::removeFolder(const juce::File& folder)
{
    auto current = folders();
    current.erase(std::remove(current.begin(), current.end(), folder), current.end());
    writeFolders(current);
    indexSamples();
}

void SampleLibrary::writeFolders(const std::vector<juce::File>& folders)
{
    if (settings_ == nullptr)
        return;

    juce::StringArray paths;
    for (const auto& folder : folders)
        paths.add(folder.getFullPathName());

    settings_->setValue(foldersKey, paths.joinIntoString("\n"));
}

} // namespace daw::app
