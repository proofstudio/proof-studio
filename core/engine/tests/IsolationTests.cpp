// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

// The isolation of the plugins, proved
// on the repository's own CLAP plugin, which can be asked to crash or to sleep.

#include "TestSettings.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/command/CommandRegistry.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/CreateMidiClip.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/engine/ClapPluginFormat.h"
#include "daw/engine/ContentStore.h"
#include "daw/engine/EngineHost.h"
#include "daw/engine/Export.h"
#include "daw/engine/ExportJob.h"
#include "daw/engine/Isolation.h"
#include "daw/engine/MixRender.h"
#include "daw/engine/PluginCatalogue.h"
#include "daw/engine/ProjectProjector.h"

#include <tracktion_engine/utilities/tracktion_TestUtilities.h>

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <chrono>
#include <cmath>
#include <optional>
#include <thread>

#include <doctest/doctest.h>

using namespace daw::domain;
using daw::engine::ContentStore;
using daw::engine::PluginCatalogue;
namespace isolation = daw::engine::isolation;

namespace
{

juce::File clapFixture()
{
    return juce::File{juce::String{DAW_TEST_CLAP_FIXTURE}};
}

juce::File pluginHost()
{
    return juce::File{juce::String{DAW_PLUGIN_HOST}};
}

// A project with one track and the fixture on it, its plugins isolated or not.
struct Session
{
    explicit Session(bool isolated)
        : registry{CommandRegistry::withBuiltinCommands()}
        , bus{state, registry}
        , host{"daw_engine_tests", daw::testing::engineSettingsFolder()}
        , catalogue{host.engine(), folder.getChildFile("plugins.xml")}
        , store{folder.getChildFile("plugin-state")}
    {
        folder.createDirectory();
        if (isolated)
            host.isolatePlugins(pluginHost());
        projector = std::make_unique<daw::engine::ProjectProjector>(host.edit(), state, &catalogue, &store);
        bus.addObserver(*projector);

        Track track{};
        track.id = trackId;
        track.name = "Piste isolée";
        REQUIRE(state.addTrack(track).ok());
        projector->reconcile();

        // The fixture registered by a scan of its file, as the catalogue does.
        auto& manager = host.engine().getPluginManager();
        for (auto* format : manager.pluginFormatManager.getFormats())
        {
            if (format == nullptr || format->getName() != daw::engine::ClapPluginFormat::formatName)
                continue;
            juce::OwnedArray<juce::PluginDescription> found;
            format->findAllTypesForFile(found, clapFixture().getFullPathName());
            if (!found.isEmpty())
            {
                manager.knownPluginList.addType(*found.getFirst());
                description = *found.getFirst();
            }
        }
        REQUIRE(description.name.isNotEmpty());

        plugin.id = PluginId::generate();
        plugin.ref = PluginCatalogue::refFor(description);
        REQUIRE(bus.execute(std::make_unique<InsertPlugin>(trackId, plugin, 0)).ok());
    }

    ~Session()
    {
        projector.reset();
        folder.deleteRecursively();
    }

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    void playThreeNotes()
    {
        const auto clipId = ClipId::generate();
        REQUIRE(bus.execute(std::make_unique<CreateMidiClip>(trackId, clipId, 0.0, 2.0)).ok());
        double start = 0.0;
        for (const int pitch : {60, 64, 67})
        {
            Note note{};
            note.id = NoteId::generate();
            note.pitch = pitch;
            note.velocity = 110;
            note.startBeats = start;
            note.lengthBeats = 0.5;
            start += 0.5;
            REQUIRE(bus.execute(std::make_unique<AddNote>(clipId, note)).ok());
        }
    }

    [[nodiscard]] tracktion::ExternalPlugin* hosted()
    {
        for (auto* track : tracktion::getAudioTracks(host.edit()))
            for (auto* candidate : track->pluginList.getPlugins())
                if (auto* external = dynamic_cast<tracktion::ExternalPlugin*>(candidate); external != nullptr)
                    return external;
        return nullptr;
    }

    [[nodiscard]] tracktion::ExternalPlugin* hosted(const PluginId& id)
    {
        for (auto* track : tracktion::getAudioTracks(host.edit()))
            for (auto* candidate : track->pluginList.getPlugins())
                if (candidate != nullptr && candidate->state.getProperty("dawDomainPluginId").toString() ==
                                                juce::String(id.toString()))
                    return dynamic_cast<tracktion::ExternalPlugin*>(candidate);
        return nullptr;
    }

    // The fixture on a channel of its own, added as the rack adds a plugin.
    [[nodiscard]] PluginId addAlone()
    {
        const auto track = TrackId::generate();
        REQUIRE(bus.execute(std::make_unique<AddTrack>(track, "Piste seule")).ok());
        PluginInstance instance{};
        instance.id = PluginId::generate();
        instance.ref = plugin.ref;
        REQUIRE(bus.execute(std::make_unique<InsertPlugin>(track, instance, 0)).ok());
        return instance.id;
    }

    juce::File folder{juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getChildFile("daw_engine_tests")
                          .getChildFile(juce::Uuid{}.toDashedString())};
    ProjectState state;
    CommandRegistry registry;
    CommandBus bus;
    daw::engine::EngineHost host;
    PluginCatalogue catalogue;
    ContentStore store;
    std::unique_ptr<daw::engine::ProjectProjector> projector;
    TrackId trackId{TrackId::generate()};
    juce::PluginDescription description;
    PluginInstance plugin{};
};

juce::AudioBuffer<float> render(tracktion::Edit& edit)
{
    return tracktion::test_utilities::renderToAudioBuffer(edit).buffer;
}

double rms(const juce::AudioBuffer<float>& buffer)
{
    double sum = 0.0;
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
            sum += static_cast<double>(buffer.getSample(channel, sample)) * buffer.getSample(channel, sample);
    const auto count = static_cast<double>(buffer.getNumSamples()) * juce::jmax(1, buffer.getNumChannels());
    return count > 0.0 ? std::sqrt(sum / count) : 0.0;
}

// One block played by hand into the plugin's instance: a note, or a controller.
double play(juce::AudioPluginInstance& instance, juce::MidiMessage message, int frames = 512)
{
    juce::AudioBuffer<float> buffer{juce::jmax(2, instance.getTotalNumOutputChannels()), frames};
    buffer.clear();
    juce::MidiBuffer midi;
    midi.addEvent(message, 0);
    instance.processBlock(buffer, midi);
    return rms(buffer);
}

} // namespace

TEST_CASE("An isolated plugin runs in its host, and renders the very samples it renders in Proof")
{
    juce::AudioBuffer<float> inProcess;
    {
        Session session{false};
        session.playThreeNotes();
        REQUIRE(session.hosted() != nullptr);
        CHECK_FALSE(isolation::isIsolated(*session.hosted()));
        inProcess = render(session.host.edit());
    }

    Session session{true};
    session.playThreeNotes();
    auto* hosted = session.hosted();
    REQUIRE(hosted != nullptr);
    REQUIRE(isolation::isIsolated(*hosted));
    CHECK(isolation::statusOf(*hosted).health == isolation::Health::running);
    const auto isolated = render(session.host.edit());

    REQUIRE(rms(inProcess) > 0.01);
    REQUIRE(isolated.getNumSamples() == inProcess.getNumSamples());
    REQUIRE(isolated.getNumChannels() == inProcess.getNumChannels());
    int different = 0;
    for (int channel = 0; channel < isolated.getNumChannels(); ++channel)
        for (int sample = 0; sample < isolated.getNumSamples(); ++sample)
            if (isolated.getSample(channel, sample) != inProcess.getSample(channel, sample))
                ++different;
    CHECK(different == 0);
}

TEST_CASE("A parameter command reaches the isolated plugin, and is heard")
{
    Session session{true};
    session.playThreeNotes();
    const auto atDefault = rms(render(session.host.edit()));
    REQUIRE(atDefault > 0.01);

    REQUIRE(session.bus.execute(std::make_unique<SetPluginParameter>(session.plugin.id, "0", 0.0)).ok());
    CHECK(rms(render(session.host.edit())) < atDefault / 10.0);
    REQUIRE(session.bus.execute(std::make_unique<SetPluginParameter>(session.plugin.id, "0", 1.0)).ok());
    CHECK(rms(render(session.host.edit())) > atDefault * 1.5);
}

TEST_CASE("An isolated plugin that crashes stops alone, and 'Relancer' gives it back with its sound")
{
    Session session{true};
    auto* hosted = session.hosted();
    REQUIRE(hosted != nullptr);
    auto* instance = hosted->getAudioPluginInstance();
    REQUIRE(instance != nullptr);
    // Blocks of 4096 (daw::isolation::maxFrames): played outside a card, a block's deadline is half its own
    // length, 46 ms here. At 512 (5.8 ms), a host on a loaded machine missed it at each block, and a late
    // block is silence by design: the test fell 10 times out of 10 (the corpus on ten
    // threads), and 5 out of 5 under eight busy threads.
    constexpr int frames = 4096;
    instance->prepareToPlay(44100.0, frames);

    REQUIRE(session.bus.execute(std::make_unique<SetPluginParameter>(session.plugin.id, "0", 0.25)).ok());
    const auto before =
        play(*instance, juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(100)), frames);
    REQUIRE(before > 0.01);
    const auto hostBefore = isolation::statusOf(*hosted);
    REQUIRE(hostBefore.health == isolation::Health::running);

    // Controller 2: the fixture writes through a null pointer, in its host. Sent until the host stops: a
    // block given while the host is still on the one before is not sent, its messages with it. And the
    // messages run: a host that dies after its block's deadline is seen gone by its pipe, on the message
    // thread, as in Proof (a loaded machine, 5 out of 5 with the controller sent once and
    // the thread asleep).
    for (int tries = 0; tries < 100 && isolation::statusOf(*hosted).health == isolation::Health::running;
         ++tries)
    {
        static_cast<void>(play(*instance, juce::MidiMessage::controllerEvent(1, 2, 127), frames));
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    }
    CHECK(isolation::statusOf(*hosted).health == isolation::Health::stopped);
    // Bypassed: an instrument is silent, and this process is still here to say so.
    CHECK(play(*instance, juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(100)), frames) == 0.0);

    // « Relancer » returns at once: the plugin starts, bypassed, then plays.
    const auto asked = juce::Time::getMillisecondCounterHiRes();
    isolation::relaunch(*hosted);
    CHECK(juce::Time::getMillisecondCounterHiRes() - asked < 200.0);
    CHECK(isolation::statusOf(*hosted).health == isolation::Health::starting);
    CHECK(play(*instance, juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(100)), frames) == 0.0);
    for (int tries = 0; tries < 300 && isolation::statusOf(*hosted).health == isolation::Health::starting;
         ++tries)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
    CHECK(isolation::statusOf(*hosted).health == isolation::Health::running);
    const auto after =
        play(*instance, juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(100)), frames);
    CHECK(after == doctest::Approx(before).epsilon(0.05));
}

TEST_CASE("The messages of a block an isolated plugin was too late for go with the next block")
{
    Session session{true};
    auto* hosted = session.hosted();
    REQUIRE(hosted != nullptr);
    auto* instance = hosted->getAudioPluginInstance();
    REQUIRE(instance != nullptr);
    instance->prepareToPlay(44100.0, 512);

    // Controller 3: the fixture sleeps that many milliseconds in each block. The block that carries it
    // is still being played in the host when the next one comes: that one is lost, a note-on in it.
    static_cast<void>(play(*instance, juce::MidiMessage::controllerEvent(1, 3, 100)));
    CHECK(play(*instance, juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(100))) == 0.0);

    // The host is through its slow block; no more sleeping, and the note that was kept goes with it.
    juce::Thread::sleep(300);
    static_cast<void>(play(*instance, juce::MidiMessage::controllerEvent(1, 3, 0)));
    juce::Thread::sleep(100);
    double heard = 0.0;
    for (int block = 0; block < 5; ++block)
    {
        heard = std::max(heard, play(*instance, juce::MidiMessage::controllerEvent(1, 3, 0)));
        juce::Thread::sleep(20);
    }
    CHECK(heard > 0.01);
}

TEST_CASE("The plugins one projection or one render's copy creates start side by side, each in its own host")
{
    Session session{true};
    const auto takenBefore = isolation::takenAhead();

    // Three more channels with the fixture, written straight into the state:
    // one pass of the projection creates them, as at a project's opening.
    std::vector<PluginId> added;
    for (int index = 0; index < 3; ++index)
    {
        Track track{};
        track.id = TrackId::generate();
        track.name = "Piste " + std::to_string(index);
        REQUIRE(session.state.addTrack(track).ok());
        PluginInstance instance{};
        instance.id = PluginId::generate();
        instance.ref = session.plugin.ref;
        REQUIRE(session.state.insertPlugin(track.id, instance, 0).ok());
        added.push_back(instance.id);
    }
    session.projector->reconcile();

    CHECK(isolation::takenAhead() == takenBefore + 3);
    int running = 0;
    for (auto* track : tracktion::getAudioTracks(session.host.edit()))
        for (auto* candidate : track->pluginList.getPlugins())
            if (auto* external = dynamic_cast<tracktion::ExternalPlugin*>(candidate);
                external != nullptr && isolation::statusOf(*external).health == isolation::Health::running)
                ++running;
    CHECK(running == 4);

    // A render's copy: Tracktion creates its four plugins as it loads it,
    // each in a host started for it.
    const auto takenByProjection = isolation::takenAhead();
    const auto render = daw::engine::MixRender::prepare(
        session.host.edit(), session.state, nullptr, &session.catalogue, &session.store);
    REQUIRE(render != nullptr);
    CHECK(isolation::takenAhead() == takenByProjection + 4);
}

TEST_CASE(
    "A plugin added while hosts start alone is in the project at once, in the Edit once its host answers")
{
    Session session{true};
    session.projector->startHostsAlone();
    const auto takenBefore = isolation::takenAhead();

    const auto added = session.addAlone();
    const auto token = juce::String(added.toString());
    CHECK(session.state.findPlugin(added) != nullptr);
    CHECK(session.hosted(added) == nullptr);
    CHECK(isolation::startingAlone(token));

    for (int tries = 0; tries < 300 && session.hosted(added) == nullptr; ++tries)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
    auto* hosted = session.hosted(added);
    REQUIRE(hosted != nullptr);
    CHECK(isolation::isIsolated(*hosted));
    CHECK(isolation::statusOf(*hosted).health == isolation::Health::running);
    CHECK_FALSE(isolation::startingAlone(token));
    CHECK(isolation::takenAhead() == takenBefore + 1);
}

TEST_CASE("A plugin undone while its host starts alone never enters the Edit, and its host is let go")
{
    Session session{true};
    session.projector->startHostsAlone();
    const auto takenBefore = isolation::takenAhead();

    const auto added = session.addAlone();
    const auto token = juce::String(added.toString());
    REQUIRE(isolation::startingAlone(token));
    REQUIRE(session.bus.undo().ok());
    CHECK(session.state.findPlugin(added) == nullptr);
    CHECK_FALSE(isolation::startingAlone(token));

    // Longer than the fixture's host takes to answer: nothing is created.
    juce::MessageManager::getInstance()->runDispatchLoopUntil(3000);
    CHECK(session.hosted(added) == nullptr);
    CHECK(isolation::takenAhead() == takenBefore);
}

TEST_CASE("A plugin whose host fails to start alone stays in the project, in the Edit said not started")
{
    Session session{true};
    session.projector->startHostsAlone();

    // The fixture's description, its file gone: the host answers that it cannot load it.
    auto absent = session.description;
    absent.name = "Absent";
    absent.fileOrIdentifier =
        session.folder.getChildFile("absent.clap").getFullPathName() + "|daw.test.absent";
    session.host.engine().getPluginManager().knownPluginList.addType(absent);

    const auto track = TrackId::generate();
    REQUIRE(session.bus.execute(std::make_unique<AddTrack>(track, "Piste seule")).ok());
    PluginInstance instance{};
    instance.id = PluginId::generate();
    instance.ref = PluginCatalogue::refFor(absent);
    REQUIRE(session.bus.execute(std::make_unique<InsertPlugin>(track, instance, 0)).ok());
    const auto token = juce::String(instance.id.toString());
    CHECK(isolation::startingAlone(token));

    for (int tries = 0; tries < 300 && session.hosted(instance.id) == nullptr; ++tries)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
    auto* hosted = session.hosted(instance.id);
    REQUIRE(hosted != nullptr);
    CHECK(session.state.findPlugin(instance.id) != nullptr);
    const auto status = isolation::statusOf(*hosted);
    CHECK(status.health == isolation::Health::failed);
    CHECK(status.why.isNotEmpty());
    CHECK_FALSE(isolation::startingAlone(token));
}

TEST_CASE("Relancer on a plugin whose host never started returns at once, and the plugin starts alone")
{
    Session session{true};
    session.projector->startHostsAlone();

    // The fixture under another file, absent when the plugin is added: its host cannot load it.
    const auto file = session.folder.getChildFile("plus-tard.clap");
    auto later = session.description;
    later.fileOrIdentifier = file.getFullPathName() + "|" +
                             session.description.fileOrIdentifier.fromFirstOccurrenceOf("|", false, false);
    session.host.engine().getPluginManager().knownPluginList.addType(later);

    const auto track = TrackId::generate();
    REQUIRE(session.bus.execute(std::make_unique<AddTrack>(track, "Piste seule")).ok());
    PluginInstance instance{};
    instance.id = PluginId::generate();
    instance.ref = PluginCatalogue::refFor(later);
    REQUIRE(session.bus.execute(std::make_unique<InsertPlugin>(track, instance, 0)).ok());
    for (int tries = 0; tries < 300 && session.hosted(instance.id) == nullptr; ++tries)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
    auto* hosted = session.hosted(instance.id);
    REQUIRE(hosted != nullptr);
    REQUIRE(isolation::statusOf(*hosted).health == isolation::Health::failed);

    // The file is there now: « Relancer » starts its host alone, the screen never held.
    REQUIRE(clapFixture().copyFileTo(file));
    const auto asked = juce::Time::getMillisecondCounterHiRes();
    isolation::relaunch(*hosted);
    CHECK(juce::Time::getMillisecondCounterHiRes() - asked < 200.0);
    CHECK(isolation::statusOf(*hosted).health == isolation::Health::starting);
    for (int tries = 0; tries < 300 && isolation::statusOf(*hosted).health == isolation::Health::starting;
         ++tries)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
    CHECK(isolation::statusOf(*hosted).health == isolation::Health::running);
    CHECK(hosted->getAudioPluginInstance() != nullptr);
}

TEST_CASE("A plugin that sleeps 50 ms in its block is silence, counted, while another plays")
{
    Session session{true};
    auto* first = session.hosted()->getAudioPluginInstance();
    REQUIRE(first != nullptr);

    // A second instance of the fixture, in a host of its own.
    juce::String error;
    auto second = session.host.engine().getPluginManager().createPluginInstance(
        session.description, 44100.0, 512, error);
    REQUIRE(second != nullptr);

    first->prepareToPlay(44100.0, 512);
    second->prepareToPlay(44100.0, 512);
    REQUIRE(play(*first, juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(100))) > 0.01);
    REQUIRE(play(*second, juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(100))) > 0.01);

    static_cast<void>(play(*first, juce::MidiMessage::controllerEvent(1, 3, 50)));
    const auto lostBefore = isolation::lostBlocks();

    const auto started = std::chrono::steady_clock::now();
    const auto late = play(*first, juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(100)));
    const auto waited =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();

    CHECK(late == 0.0);
    CHECK(isolation::lostBlocks() > lostBefore);
    // Half of a 512-sample block at 44.1 kHz is 5.8 ms: never the 50 ms slept.
    CHECK(waited < 20.0);
    CHECK(play(*second, juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(100))) > 0.01);
    CHECK(isolation::statusOf(*session.hosted()).health == isolation::Health::running);
}

TEST_CASE(
    "A plugin silent for 10 s sleeps: its host is no longer woken, and a note wakes it at that very block")
{
    Session session{true};
    auto* instance = session.hosted()->getAudioPluginInstance();
    REQUIRE(instance != nullptr);
    instance->prepareToPlay(44100.0, 512);
    const auto quiet = [&instance](int blocks)
    {
        double loudest = 0.0;
        for (int index = 0; index < blocks; ++index)
        {
            juce::AudioBuffer<float> buffer{2, 512};
            buffer.clear();
            juce::MidiBuffer midi;
            instance->processBlock(buffer, midi);
            loudest = juce::jmax(loudest, rms(buffer));
        }
        return loudest;
    };
    constexpr int tenSeconds = 862; // 512-sample blocks at 44.1 kHz

    // A note held longer than that is heard all along: sound out keeps it awake.
    REQUIRE(play(*instance, juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(100))) > 0.01);
    static_cast<void>(quiet(tenSeconds + 50));
    CHECK(quiet(1) > 0.01);

    // Released, then ten seconds of silence: its host is no longer woken.
    static_cast<void>(play(*instance, juce::MidiMessage::noteOff(1, 69)));
    static_cast<void>(quiet(tenSeconds + 1));
    const auto wakes = isolation::hostWakes();
    CHECK(quiet(100) == 0.0);
    CHECK(isolation::hostWakes() == wakes);

    // A note: the block that carries it is sent and heard, on time.
    CHECK(play(*instance, juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(100))) > 0.01);
    CHECK(isolation::hostWakes() > wakes);

    // Asleep again, a parameter moved: sent at the next block.
    static_cast<void>(play(*instance, juce::MidiMessage::noteOff(1, 69)));
    static_cast<void>(quiet(tenSeconds + 1));
    const auto asleep = isolation::hostWakes();
    static_cast<void>(quiet(10));
    REQUIRE(isolation::hostWakes() == asleep);
    // On the instance, as Tracktion sets it at its block (this test calls the
    // instance without Tracktion).
    REQUIRE(!instance->getParameters().isEmpty());
    instance->getParameters()[0]->setValue(0.5f);
    static_cast<void>(quiet(1));
    CHECK(isolation::hostWakes() > asleep);
    CHECK(isolation::statusOf(*session.hosted()).health == isolation::Health::running);

    // Under -90 dBFS is silence, as the noise a reverb keeps at rest: a note
    // held that quiet lets it sleep, one at -80 dBFS keeps it awake.
    const auto sleepsHolding = [&](float decibels)
    {
        instance->getParameters()[0]->setValue(juce::Decibels::decibelsToGain(decibels, -200.0f));
        static_cast<void>(play(*instance, juce::MidiMessage::noteOn(1, 69, static_cast<juce::uint8>(100))));
        static_cast<void>(quiet(tenSeconds + 1));
        const auto before = isolation::hostWakes();
        static_cast<void>(quiet(10));
        const auto slept = isolation::hostWakes() == before;
        static_cast<void>(play(*instance, juce::MidiMessage::noteOff(1, 69)));
        return slept;
    };
    CHECK(sleepsHolding(-110.0f));
    CHECK_FALSE(sleepsHolding(-80.0f));
}

TEST_CASE("A host is known for the keyboard while its plugin lives, and forgotten after")
{
    Session session{true};
    auto* hosted = session.hosted();
    REQUIRE(hosted != nullptr);
    const auto process = isolation::hostProcessOf(*hosted);
    REQUIRE(process != 0);
    CHECK(isolation::isHostProcess(process));

    // shortcut: the graph that keeps a removed plugin (ProjectProjector::releaseRemovedSoon) is not played
    // here, a play and a stop did not make it hold the plugin; --verify-endurance proves it, red then green.
    REQUIRE(session.bus.execute(std::make_unique<RemovePlugin>(session.plugin.id)).ok());
    CHECK(session.hosted() == nullptr);
    // Tracktion's plugin cache lets a removed plugin go at its next round,
    // once a second: its host goes with it.
    for (int tries = 0; tries < 60 && isolation::isHostProcess(process); ++tries)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
    CHECK_FALSE(isolation::isHostProcess(process));

#if JUCE_WINDOWS
    // Forgotten is not gone: the process itself ends, as --verify-endurance looks for it (10 s there).
    const auto gone = [process]
    {
        const auto handle = OpenProcess(SYNCHRONIZE, FALSE, process);
        if (handle == nullptr)
            return true;
        const bool exited = WaitForSingleObject(handle, 0) == WAIT_OBJECT_0;
        CloseHandle(handle);
        return exited;
    };
    const auto from = juce::Time::getMillisecondCounterHiRes();
    while (!gone() && juce::Time::getMillisecondCounterHiRes() - from < 10000.0)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
    MESSAGE("le processus hôte parti après " << juce::Time::getMillisecondCounterHiRes() - from << " ms");
    CHECK(gone());
#endif
}

// The export renders a copy whose plugins get hosts of their own: one stopped in the session
// plays in the file; one whose host does not start in the copy either is named, its sound not in the file.
TEST_CASE("An export plays a plugin stopped in the session, and names one that does not start in its copy")
{
    Session session{true};
    session.playThreeNotes();

    // The session's host stopped, as when the fixture crashes (controller 2).
    auto* hosted = session.hosted();
    REQUIRE(hosted != nullptr);
    auto* instance = hosted->getAudioPluginInstance();
    REQUIRE(instance != nullptr);
    constexpr int frames = 4096;
    instance->prepareToPlay(44100.0, frames);
    for (int tries = 0; tries < 100 && isolation::statusOf(*hosted).health == isolation::Health::running;
         ++tries)
    {
        static_cast<void>(play(*instance, juce::MidiMessage::controllerEvent(1, 2, 127), frames));
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    }
    REQUIRE(isolation::statusOf(*hosted).health == isolation::Health::stopped);

    // A plugin that cannot load anywhere: its file is gone.
    auto absent = session.description;
    absent.name = "Absent";
    absent.fileOrIdentifier =
        session.folder.getChildFile("absent.clap").getFullPathName() + "|daw.test.absent";
    session.host.engine().getPluginManager().knownPluginList.addType(absent);
    PluginInstance missing{};
    missing.id = PluginId::generate();
    missing.ref = PluginCatalogue::refFor(absent);
    REQUIRE(session.bus.execute(std::make_unique<InsertPlugin>(session.trackId, missing, 1)).ok());

    auto copy =
        daw::engine::RenderCopy::make(session.host.edit(), session.state, &session.catalogue, &session.store);
    REQUIRE(copy != nullptr);
    const auto song = session.folder.getChildFile("morceau.wav");
    std::optional<juce::String> said;
    juce::StringArray silent;
    daw::engine::ExportSettings settings;
    settings.bitDepth = 32;
    auto job = daw::engine::ExportJob::start(
        std::move(copy),
        song,
        {},
        settings,
        [&said, &silent](const juce::String& error, const auto&, const auto& off)
        {
            said = error;
            silent = off;
        });
    for (int tries = 0; tries < 2400 && !said.has_value(); ++tries)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
    REQUIRE(said.has_value());
    INFO(said->toStdString());
    CHECK(said->isEmpty());
    CHECK(silent.contains("Absent"));
    CHECK_FALSE(silent.contains(session.description.name));

    juce::AudioBuffer<float> audio;
    double rate = 0.0;
    REQUIRE(daw::engine::readExport(song, audio, rate));
    CHECK(rms(audio) > 0.001);
}
