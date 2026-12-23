// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "EngineTestSupport.h"
#include "TestSettings.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/engine/ContentStore.h"
#include "daw/engine/Export.h"
#include "daw/engine/ExportJob.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::domain;

// « La boucle » at the export: the stretch alone, its tail
// folded onto its start, and the song after it kept out. Proved in the file
// written, at the places each sound must or must not be.

namespace
{

constexpr double sourceRate = 44100.0;

// A tone of the given length, 0.5 at its peak, mono: about -12 dB RMS once
// through a centred track.
juce::MemoryBlock tone(double seconds, double hertz)
{
    juce::AudioBuffer<float> buffer{1, static_cast<int>(seconds * sourceRate)};
    for (int index = 0; index < buffer.getNumSamples(); ++index)
        buffer.setSample(
            0, index, 0.5f * static_cast<float>(std::sin(2.0 * 3.14159265 * hertz * index / sourceRate)));

    juce::MemoryBlock bytes;
    {
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::MemoryOutputStream>(bytes, false);
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor(stream,
                                          juce::AudioFormatWriterOptions{}
                                              .withSampleRate(sourceRate)
                                              .withNumChannels(1)
                                              .withBitsPerSample(24));
        REQUIRE(writer != nullptr);
        REQUIRE(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
    }
    return bytes;
}

struct LoopHarness
{
    LoopHarness()
        : registry{CommandRegistry::withBuiltinCommands()}
        , bus{state, registry}
        , host{"daw_engine_tests", daw::testing::engineSettingsFolder()}
        , folder{juce::File::createTempFile("loop-export")}
        , store{folder.getChildFile("blobs")}
        , projector{host.edit(), state, nullptr, &store}
    {
        bus.addObserver(projector);
        Track track{};
        track.id = trackId;
        track.name = "Source";
        REQUIRE(state.addTrack(track).ok());
        projector.reconcile();
    }

    ~LoopHarness() { static_cast<void>(folder.deleteRecursively()); }

    // A tone of `seconds`, laid at `beats` (120 BPM: two beats a second).
    void lay(double beats, double seconds, double hertz = 330.0) { layOn(trackId, beats, seconds, hertz); }

    void layOn(TrackId on, double beats, double seconds, double hertz, LaneId lane = {})
    {
        const auto bytes = tone(seconds, hertz);
        auto blob = store.put(bytes.getData(), bytes.getSize());
        REQUIRE(blob.ok());
        SampleRef sample;
        sample.blob = blob.value();
        sample.name = "tone.wav";
        sample.format = "wav";
        sample.seconds = seconds;
        REQUIRE(
            bus.execute(std::make_unique<PlaceAudio>(AudioClipId::generate(), on, sample, beats, lane)).ok());
    }

    // The export as the person makes it: a render copy of the project as it is now, then the
    // job on its thread, the message loop turning until it ends. `edit`, when given, runs on the message
    // thread while the job works.
    juce::String exportNow(const juce::File& song,
                           std::vector<daw::engine::StemTrack> strips,
                           const daw::engine::ExportSettings& settings,
                           std::vector<juce::File>& written,
                           const std::function<void(daw::engine::ExportJob&)>& edit = {})
    {
        auto copy = daw::engine::RenderCopy::make(host.edit(), state, nullptr, &store);
        REQUIRE(copy != nullptr);
        std::optional<juce::String> said;
        auto job = daw::engine::ExportJob::start(
            std::move(copy),
            song,
            std::move(strips),
            settings,
            [&said, &written](const juce::String& error, const auto& files, const auto&)
            {
                said = error;
                written = files;
            });
        if (edit)
            edit(*job);
        const auto until = juce::Time::getMillisecondCounter() + 120000;
        while (!said.has_value() && juce::Time::getMillisecondCounter() < until)
            juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
        REQUIRE(said.has_value());
        return *said;
    }

    ProjectState state;
    CommandRegistry registry;
    CommandBus bus;
    daw::engine::EngineHost host;
    juce::File folder;
    daw::engine::ContentStore store;
    daw::engine::ProjectProjector projector;
    TrackId trackId{TrackId::generate()};
};

double levelDb(const juce::AudioBuffer<float>& audio, double rate, double from, double to)
{
    const auto start = static_cast<int>(from * rate);
    const auto count = static_cast<int>((to - from) * rate);
    const auto rms = audio.getRMSLevel(0, start, count);
    return rms > 0.0f ? 20.0 * std::log10(static_cast<double>(rms)) : -200.0;
}

} // namespace

TEST_CASE("export: the loop alone is its exact length, its tail folded onto its start, the song after it out")
{
    LoopHarness harness;

    // The loop: four beats, two seconds.
    harness.lay(3.5, 1.0);  // starts 0.25 s before the end and plays on: its rest goes round to 0..0.75 s
    harness.lay(2.0, 0.25); // inside: 1.0..1.25 s
    // The song after the loop, never heard in it; another pitch, so that
    // folded onto the crossing tone it cannot cancel it.
    harness.lay(4.0, 1.0, 550.0);

    daw::engine::ExportSettings settings;
    settings.bitDepth = 32;
    settings.loop = daw::engine::BeatSpan{0.0, 4.0};

    const auto file = harness.folder.getChildFile("boucle.wav");
    std::vector<juce::File> written;
    const auto error = harness.exportNow(file, {}, settings, written);
    INFO(error.toStdString());
    REQUIRE(error.isEmpty());

    juce::AudioBuffer<float> audio;
    double rate = 0.0;
    REQUIRE(daw::engine::readExport(file, audio, rate));
    REQUIRE(rate > 0.0);

    // Exactly the loop: what plays on past it is folded, not appended.
    CHECK(std::abs(audio.getNumSamples() - static_cast<int>(2.0 * rate)) <= 2);

    // The tone that crosses the end is heard at the start, where nothing starts.
    CHECK(levelDb(audio, rate, 0.05, 0.7) > -20.0);
    // The song after the loop would land at 0..1 s once folded: silence here.
    CHECK(levelDb(audio, rate, 0.8, 0.95) < -80.0);
    // What lies inside the loop is where it is.
    CHECK(levelDb(audio, rate, 1.05, 1.2) > -20.0);
    CHECK(levelDb(audio, rate, 1.3, 1.7) < -80.0);
}

TEST_CASE("export: an audio clip on a silenced line is not in the file, the other lines are")
{
    LoopHarness harness;
    const auto kept = LaneId::generate();
    const auto silenced = LaneId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<CreateLane>(kept, "Gardee", 0)).ok());
    REQUIRE(harness.bus.execute(std::make_unique<CreateLane>(silenced, "Coupee", 1)).ok());
    harness.layOn(harness.trackId, 0.0, 1.0, 330.0, kept);     // 0..1 s
    harness.layOn(harness.trackId, 4.0, 1.0, 550.0, silenced); // 2..3 s
    REQUIRE(harness.bus.execute(std::make_unique<SetLaneMuted>(silenced, true)).ok());

    daw::engine::ExportSettings settings;
    settings.bitDepth = 32;
    const auto file = harness.folder.getChildFile("ligne-coupee.wav");
    std::vector<juce::File> written;
    const auto error = harness.exportNow(file, {}, settings, written);
    INFO(error.toStdString());
    REQUIRE(error.isEmpty());

    juce::AudioBuffer<float> audio;
    double rate = 0.0;
    REQUIRE(daw::engine::readExport(file, audio, rate));
    REQUIRE(rate > 0.0);
    CHECK(levelDb(audio, rate, 0.1, 0.9) > -20.0);
    // The file may end before the silenced clip: silence either way.
    if (audio.getNumSamples() >= static_cast<int>(2.9 * rate))
        CHECK(levelDb(audio, rate, 2.1, 2.9) < -80.0);
}

TEST_CASE("export: a loop with nothing in it is refused, not the whole song")
{
    LoopHarness harness;
    harness.lay(8.0, 0.5);

    daw::engine::ExportSettings settings;
    settings.loop = daw::engine::BeatSpan{0.0, 4.0};
    const auto file = harness.folder.getChildFile("vide.wav");
    std::vector<juce::File> written;
    CHECK(harness.exportNow(file, {}, settings, written).isNotEmpty());
    CHECK(written.empty());
    CHECK_FALSE(file.existsAsFile());
}

// The stems: one file per
// insert, as FL splits its mixer tracks. Each channel plays one second of its own,
// so a file is told from another by where it is loud.
TEST_CASE("export: one stem per insert, the channels it gets and nothing else")
{
    LoopHarness harness;
    auto& state = harness.state;

    const auto channel = [&state](const char* name)
    {
        Track track{};
        track.id = TrackId::generate();
        track.name = name;
        REQUIRE(state.addTrack(track).ok());
        return track.id;
    };
    std::vector<daw::engine::StemTrack> stems;
    const auto insert = [&state, &stems](const char* name)
    {
        Track bus{};
        bus.id = TrackId::generate();
        bus.name = name;
        REQUIRE(state.insertBus(bus, state.buses().size()).ok());
        stems.push_back({juce::String{bus.id.toString()}, juce::String{name}});
        return bus.id;
    };

    // Two channels that share an insert share its file.
    const auto drums = insert("Batterie");
    const auto kick = harness.trackId;
    const auto snare = channel("Snare");
    REQUIRE(state.setTrackOutput(kick, drums).ok());
    REQUIRE(state.setTrackOutput(snare, drums).ok());
    // An insert that goes into another: its file is what leaves it, the other's what reaches it.
    const auto bass = insert("Basse");
    const auto group = insert("Groupe");
    const auto sub = channel("Sub");
    REQUIRE(state.setTrackOutput(sub, bass).ok());
    REQUIRE(state.setTrackOutput(bass, group).ok());
    // A muted channel: its insert is silence.
    const auto quiet = insert("Muet");
    const auto muted = channel("Muet");
    REQUIRE(state.setTrackOutput(muted, quiet).ok());
    REQUIRE(state.setTrackMuted(muted, true).ok());
    // A send: in the file of the insert it goes to as well as its own.
    const auto lead = insert("Lead");
    const auto space = insert("Espace");
    const auto synth = channel("Synth");
    REQUIRE(state.setTrackOutput(synth, lead).ok());
    REQUIRE(state.setTrackSend(synth, space, 0.0).ok());
    harness.projector.reconcile();

    // One second each, at 120 BPM: kick 0..1 s, snare 1..2, sub 2..3, the muted one 3..4, synth 4..5.
    const std::vector<TrackId> played{kick, snare, sub, muted, synth};
    for (std::size_t second = 0; second < played.size(); ++second)
        harness.layOn(played[second],
                      2.0 * static_cast<double>(second),
                      1.0,
                      330.0 + 110.0 * static_cast<double>(second));

    daw::engine::ExportSettings settings;
    settings.bitDepth = 32;
    std::vector<juce::File> written;
    const auto error =
        harness.exportNow(harness.folder.getChildFile("morceau.wav"), stems, settings, written);
    INFO(error.toStdString());
    REQUIRE(error.isEmpty());
    REQUIRE(written.size() == 1 + stems.size());

    // The seconds where each file is loud, the song first, then the inserts in the order they were made.
    const std::vector<std::vector<std::size_t>> loud{{0, 1, 2, 4}, {0, 1}, {2}, {2}, {}, {4}, {4}};
    REQUIRE(loud.size() == written.size());
    for (std::size_t index = 0; index < written.size(); ++index)
    {
        juce::AudioBuffer<float> audio;
        double rate = 0.0;
        REQUIRE(daw::engine::readExport(written[index], audio, rate));
        for (std::size_t second = 0; second < played.size(); ++second)
        {
            const auto from = static_cast<double>(second);
            const auto level = levelDb(audio, rate, from + 0.1, from + 0.9);
            INFO(written[index].getFileName().toStdString()
                 << ", second " << second << ": " << level << " dB");
            if (std::find(loud[index].begin(), loud[index].end(), second) != loud[index].end())
                CHECK(level > -20.0);
            else
                CHECK(level < -80.0);
        }
    }
}

// « Annuler »: an export cancelled writes nothing new, and the file that was there stays,
// even once the song is rendered and written beside it, while a strip renders.
TEST_CASE("export: a cancelled export leaves no file and the old one as it was")
{
    LoopHarness harness;
    harness.lay(0.0, 30.0);
    const auto song = harness.folder.getChildFile("morceau.wav");
    REQUIRE(song.replaceWithText("l'ancien"));

    daw::engine::ExportSettings settings;
    std::vector<juce::File> written;
    auto doneWhenCancelled = 0;
    const auto error =
        harness.exportNow(song,
                          {{juce::String{harness.trackId.toString()}, "Source"}},
                          settings,
                          written,
                          [&doneWhenCancelled](auto& job)
                          {
                              for (int tries = 0; tries < 60000 && job.progress().done < 1; ++tries)
                                  juce::MessageManager::getInstance()->runDispatchLoopUntil(1);
                              doneWhenCancelled = job.progress().done;
                              job.cancel();
                          });
    CHECK(doneWhenCancelled == 1); // the song written beside its target, the strip under way
    CHECK(error == daw::engine::ExportJob::cancelledError());
    CHECK(written.empty());
    CHECK(song.loadFileAsString() == "l'ancien");
    // Nothing left beside it, half written or whole.
    CHECK(harness.folder.findChildFiles(juce::File::findFiles, false, "*.wav").size() == 1);
}

// All or nothing: a stem that cannot be put in place (here a folder of its
// name; a player that holds its file is the same), and the song that could be stays as it was too.
TEST_CASE("export: a file that cannot be replaced puts every old file back")
{
    LoopHarness harness;
    harness.lay(0.0, 1.0);
    const auto song = harness.folder.getChildFile("morceau.wav");
    const auto stem = harness.folder.getChildFile("morceau - Source.wav");
    REQUIRE(song.replaceWithText("l'ancien"));
    REQUIRE(stem.createDirectory());
    REQUIRE(stem.getChildFile("dedans").replaceWithText("x")); // a folder with something in it is not deleted

    daw::engine::ExportSettings settings;
    std::vector<juce::File> written;
    const auto error =
        harness.exportNow(song, {{juce::String{harness.trackId.toString()}, "Source"}}, settings, written);
    CHECK(error.isNotEmpty());
    CHECK(written.empty());
    CHECK(song.loadFileAsString() == "l'ancien");
    CHECK(stem.isDirectory());
    CHECK(harness.folder.findChildFiles(juce::File::findFiles, false, "*.ancien").isEmpty());
    CHECK(harness.folder.findChildFiles(juce::File::findFiles, false, "*.wav").size() == 1);
}

// The person keeps working while it exports: the export is the project at the click.
TEST_CASE("export: what changes during an export is not in it")
{
    LoopHarness harness;
    harness.lay(0.0, 1.0);

    daw::engine::ExportSettings settings;
    settings.bitDepth = 32;
    std::vector<juce::File> written;
    const auto song = harness.folder.getChildFile("morceau.wav");
    const auto error = harness.exportNow(song,
                                         {},
                                         settings,
                                         written,
                                         [&harness](auto&)
                                         {
                                             REQUIRE(harness.state.setTrackMuted(harness.trackId, true).ok());
                                             harness.projector.reconcile();
                                         });
    INFO(error.toStdString());
    REQUIRE(error.isEmpty());
    juce::AudioBuffer<float> audio;
    double rate = 0.0;
    REQUIRE(daw::engine::readExport(song, audio, rate));
    CHECK(levelDb(audio, rate, 0.1, 0.9) > -20.0);
}
