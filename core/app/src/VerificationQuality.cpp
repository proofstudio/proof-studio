// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "SongExporter.h"
#include "StallWatch.h"
#include "Verification.h"
#include "VerificationTiming.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/CreateMidiClip.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/engine/Isolation.h"
#include "daw/engine/MeterTap.h"
#include "daw/engine/MixRender.h"
#include "daw/engine/RenderCopy.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// --verify-qualite: what is timed inside the process for the
// quality board, on the project it is given: the
// demonstration.
//
// What it proves:
//   - the sentinel sees a stop of the message thread made on purpose, says how
//     long and during which step, and does not count an excused one;
//   - the first sound after Play: from the command to the first block of the
//     Master above -60 dBFS, twenty times;
//   - the card over thirty seconds of the song: its blocks, the late ones, the
//     blocks the plugin hosts lost.
// What it does not prove: what the person hears, which comes later by the
// card's own latency (written beside); an hour of play, which is the endurance
// run's. Nothing here is on the audio thread: the Master's tap is read from a
// thread of this run, every millisecond.

namespace daw::app
{
namespace
{

constexpr int plays = 20;
constexpr float heardPeak = 0.001f; // -60 dBFS
constexpr double firstSoundP95Ms = 100.0;
constexpr double firstSoundWorstMs = 250.0;
constexpr double cardSeconds = 30.0;

std::string fixed(double value, int decimals = 0)
{
    return juce::String(value, decimals).toStdString();
}

float peakOf(const engine::MeterTapPlugin& tap)
{
    const auto totals = tap.totals();
    return *std::max_element(totals.peak.begin(), totals.peak.end());
}

// Reads the Master's tap every millisecond until it hears something.
class FirstSound final : private juce::Thread
{
public:
    explicit FirstSound(engine::MeterTapPlugin& tap)
        : juce::Thread("DAW IA premier son")
        , tap_(tap)
    {
    }
    ~FirstSound() override { stopThread(2000); }

    void listen()
    {
        stopThread(2000);
        heardAtMs_.store(0.0);
        startThread(juce::Thread::Priority::high);
    }
    [[nodiscard]] double heardAtMs() const noexcept { return heardAtMs_.load(); }

private:
    void run() override
    {
        while (!threadShouldExit())
        {
            if (peakOf(tap_) > heardPeak)
            {
                heardAtMs_.store(juce::Time::getMillisecondCounterHiRes());
                return;
            }
            juce::Thread::sleep(1);
        }
    }

    engine::MeterTapPlugin& tap_;
    std::atomic<double> heardAtMs_{0.0};
};

struct QualityRun
{
    int stopsBefore{0};
    double sleptAtMs{0.0};
    double openedAtMs{0.0};
    std::unique_ptr<engine::CopyHosts> hosts;
    bool hostsReady{false};
    double given{0.0};

    tracktion::Plugin::Ptr tapHeld;
    engine::MeterTapPlugin* tap{nullptr};
    std::unique_ptr<FirstSound> first;
    int quiet{0};
    double playedAtMs{0.0};
    std::vector<double> firstMs;
    int silent{0};

    std::int64_t lostBefore{0};
    double cardFromMs{0.0};

    StallWatch::Counts exportStops;
    double exportFromMs{0.0};

    std::optional<domain::SampleRef> loop;
    double loopPlaceMs{-1.0};
    double loopFromMs{0.0};
};

} // namespace

void Verification::buildQuality()
{
    auto run = std::make_shared<QualityRun>();

    // --- the sentinel, broken once by the run itself: a stop it must see.
    add(
        "la sentinelle voit un arrêt de 120 ms du fil des messages",
        [run]
        {
            run->stopsBefore = StallWatch::counts().over50;
            juce::Thread::sleep(120);
        },
        [run] { return StallWatch::counts().over50 > run->stopsBefore; },
        3000.0);
    add("la sentinelle dit sa durée et l'étape",
        [this, run]
        {
            const auto stops = StallWatch::counts();
            check(stops.lastMs >= 100.0 && stops.lastMs <= 250.0,
                  "arrêt vu : " + fixed(stops.lastMs) + " ms pour 120 dormis");
            check(stops.lastContext.starts_with("étape 1 "), "pendant « " + stops.lastContext + " »");
        });
    add(
        "un arrêt excusé (une capture de la passe) n'est pas compté",
        [run]
        {
            run->stopsBefore = StallWatch::counts().over50;
            StallWatch::excuse(true);
            juce::Thread::sleep(120);
            StallWatch::excuse(false);
            run->sleptAtMs = juce::Time::getMillisecondCounterHiRes();
        },
        [run] { return juce::Time::getMillisecondCounterHiRes() - run->sleptAtMs > 400.0; },
        3000.0);
    add("le compte n'a pas bougé",
        [this, run]
        { check(StallWatch::counts().over50 == run->stopsBefore, "aucun arrêt de plus après 400 ms"); });

    // --- the opening did not wait for the plugins' hosts: the message thread was never
    // held 2 s, and every plugin of the project reaches the Edit afterwards, its host started alone. On the
    // big project (64 channels, 30 plugins) the opening held the thread 7.4 s; a project without plugins
    // passes at once.
    const auto pluginsOf = [this]
    {
        std::size_t wanted = 0;
        const auto count = [&wanted](const domain::Track& strip)
        {
            for (const auto& plugin : strip.plugins)
                wanted += plugin.ref.format == domain::PluginRef::internalFormat ? 0 : 1;
        };
        for (const auto& track : state_.tracks())
            count(track);
        for (const auto& bus : state_.buses())
            count(bus);
        count(state_.master());
        std::size_t there = 0;
        for (auto* plugin : tracktion::getAllPlugins(edit_, false))
            there += dynamic_cast<tracktion::ExternalPlugin*>(plugin) != nullptr ? 1 : 0;
        return std::pair{wanted, there};
    };
    add("l'ouverture n'a pas tenu le fil des messages pour les hôtes des plugins",
        [this, run, pluginsOf]
        {
            const auto [wanted, there] = pluginsOf();
            run->openedAtMs = juce::Time::getMillisecondCounterHiRes();
            const auto worst = StallWatch::counts();
            note(std::to_string(wanted) + " plugins de la personne dans le projet, " + std::to_string(there) +
                 " déjà dans le moteur");
            check(worst.worstMs < 2000.0,
                  "le pire arrêt depuis le lancement : " + fixed(worst.worstMs) + " ms (« " +
                      worst.worstContext + " »), sous 2 000");
        });
    add(
        "chaque plugin du projet arrive dans le moteur, son hôte démarré seul",
        [] {},
        [pluginsOf]
        {
            const auto [wanted, there] = pluginsOf();
            return there >= wanted;
        },
        180000.0);
    add("ils sont tous là",
        [this, run, pluginsOf]
        {
            const auto [wanted, there] = pluginsOf();
            check(there >= wanted,
                  std::to_string(there) + " sur " + std::to_string(wanted) + " en " +
                      fixed((juce::Time::getMillisecondCounterHiRes() - run->openedAtMs) / 1000.0) + " s");
        });

    // The walk of a stack runs while the message thread is suspended; one that waited for a lock this
    // thread holds would freeze Proof for good. A walk held 1.5 s inside the suspension, as that one would
    // be: the guard gives the thread back after 100 ms.
    add(
        "une lecture de pile bloquée ne gèle pas Proof : le garde rend le fil en 100 ms",
        [this]
        {
            StallWatch::holdWalkForTest(1500);
            const auto from = juce::Time::getMillisecondCounterHiRes();
            juce::Thread::sleep(120);
            const auto held = juce::Time::getMillisecondCounterHiRes() - from;
            StallWatch::holdWalkForTest(0);
            check(held < 500.0, "le fil des messages rendu après " + fixed(held) + " ms pour 120 dormis");
        },
        // The watcher itself is still in its held walk: the next step waits for it.
        [this] { return juce::Time::getMillisecondCounterHiRes() - startedAtMs_ > 2500.0; },
        6000.0);

    // --- the first sound after Play.
    add("le projet donné joue : le Master a sa prise",
        [this, run]
        {
            for (auto* plugin : edit_.getMasterPluginList().getPlugins())
                if (auto* tap = dynamic_cast<engine::MeterTapPlugin*>(plugin);
                    tap != nullptr && tap->strip() == engine::MeterTapPlugin::masterStrip)
                {
                    run->tapHeld = plugin;
                    run->tap = tap;
                }
            check(run->tap != nullptr, "la prise du Master trouvée");
            check(!state_.tracks().empty(),
                  std::to_string(state_.tracks().size()) + " canaux dans le projet");
            if (run->tap != nullptr)
                run->first = std::make_unique<FirstSound>(*run->tap);
        });

    for (int play = 0; play < plays; ++play)
    {
        const auto name = "lecture " + std::to_string(play + 1);
        add(
            name + " : arrêt, le Master muet",
            [this, run]
            {
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetPosition>(0.0)));
                run->quiet = 0;
            },
            [run]
            {
                if (run->tap == nullptr)
                    return true;
                // A tail still sounding would be taken for the first sound: four readings in a row muet.
                const auto peak = peakOf(*run->tap);
                run->tap->resetTotals();
                run->quiet = peak <= heardPeak ? run->quiet + 1 : 0;
                return run->quiet >= 4;
            },
            10000.0);
        add(
            name + " : Lecture, jusqu'au premier son du Master",
            [this, run]
            {
                if (run->first == nullptr)
                    return;
                run->first->listen();
                run->playedAtMs = juce::Time::getMillisecondCounterHiRes();
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
            },
            [run] { return run->first == nullptr || run->first->heardAtMs() > 0.0; },
            3000.0);
        add(name + " : relevé",
            [this, run]
            {
                if (run->first == nullptr)
                    return;
                if (const auto heard = run->first->heardAtMs(); heard > 0.0)
                {
                    run->firstMs.push_back(heard - run->playedAtMs);
                    note("premier son " + fixed(run->firstMs.back(), 1) + " ms après la commande");
                }
                else
                {
                    ++run->silent;
                    note("LECTURE MUETTE : rien sur le Master en 3 s. " +
                         (probe_ != nullptr ? probe_->describeAudio() : std::string{"pas de sonde"}));
                }
            });
    }

    add("le premier son après Lecture",
        [this, run]
        {
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            const auto timing = timing::of(run->firstMs);
            const auto latencyMs = audio_ != nullptr ? audio_->outputLatencySeconds() * 1000.0 : 0.0;
            report_.add("| Mesure | médiane | 95e centile | pire | lectures | muettes |");
            report_.add("|---|---|---|---|---|---|");
            report_.add(juce::String::fromUTF8("| premier son après Lecture (ms) | ") +
                        juce::String(timing.median, 1) + " | " + juce::String(timing.p95, 1) + " | " +
                        juce::String(timing.worst, 1) + " | " + juce::String(timing.count) + " | " +
                        juce::String(run->silent) + " |");
            note("la carte ajoute sa latence de sortie : " + fixed(latencyMs, 1) +
                 " ms ; la lecture du Master, 1 ms et un bloc au plus");
            check(run->silent == 0,
                  std::to_string(run->silent) + " lecture muette sur " + std::to_string(plays));
            check(timing.count > 0 && timing.p95 <= firstSoundP95Ms,
                  "95e centile " + fixed(timing.p95, 1) + " ms pour " + fixed(firstSoundP95Ms) + " au plus");
            check(timing.count > 0 && timing.worst <= firstSoundWorstMs,
                  "le pire " + fixed(timing.worst, 1) + " ms pour " + fixed(firstSoundWorstMs) + " au plus");
        });

    // --- two thousand notes written in one group, as a generation or a paste does: the bus, the
    // journal and the projection, on the message thread. Then one Ctrl+Z, one Ctrl+Y.
    add("2 000 notes en un groupe, puis Ctrl+Z et Ctrl+Y",
        [this]
        {
            const auto track = domain::TrackId::generate();
            const auto clip = domain::ClipId::generate();
            check(bus_.execute(std::make_unique<domain::AddTrack>(track, "Essai de la qualité")).ok() &&
                      bus_.execute(std::make_unique<domain::CreateMidiClip>(track, clip, 0.0, 64.0)).ok(),
                  "un canal et un pattern de 16 mesures pour l'essai");
            std::vector<std::unique_ptr<domain::Command>> notes;
            for (int index = 0; index < 2000; ++index)
            {
                domain::Note note{};
                note.id = domain::NoteId::generate();
                note.pitch = 36 + index % 48;
                note.velocity = 100;
                note.startBeats = 64.0 * index / 2000.0;
                note.lengthBeats = 0.125;
                notes.push_back(std::make_unique<domain::AddNote>(clip, note));
            }
            const auto timed = [](const auto& work)
            {
                const auto from = juce::Time::getMillisecondCounterHiRes();
                const auto worked = work();
                return std::pair{worked, juce::Time::getMillisecondCounterHiRes() - from};
            };
            domain::GroupOptions options{};
            options.label = "2 000 notes";
            const auto [written, writeMs] =
                timed([&] { return bus_.executeGroup(std::move(notes), std::move(options)).ok(); });
            const auto [undone, undoMs] = timed([&] { return bus_.undo().ok(); });
            const auto [redone, redoMs] = timed([&] { return bus_.redo().ok(); });
            report_.add("| 2 000 notes en un groupe (ms) | écrire | Ctrl+Z | Ctrl+Y |");
            report_.add("|---|---|---|---|");
            report_.add(juce::String::fromUTF8("| le fil des messages tenu | ") + juce::String(writeMs, 0) +
                        " | " + juce::String(undoMs, 0) + " | " + juce::String(redoMs, 0) + " |");
            check(written && undone && redone, "écrites, défaites, refaites");
            for (const auto ms : {writeMs, undoMs, redoMs})
                check(ms <= 250.0, fixed(ms) + " ms pour 250 au plus");
            // The project as it was: the group, the pattern, the channel.
            for (int back = 0; back < 3; ++back)
                static_cast<void>(bus_.undo());
        });

    // --- the copy « Mixer » takes on the message thread (engine::MixRender::prepare): on
    // the project given, then with sixteen channels more, each its pattern. Its plugins' hosts started first,
    // off the message thread, as MixSession does: thirty of them held the copy 11.3 s.
    const auto startCopyHosts = [this, run]
    {
        run->hostsReady = false;
        run->hosts = std::make_unique<engine::CopyHosts>(edit_, [run] { run->hostsReady = true; });
    };
    const auto copyMs = [this, run]
    {
        const auto render = engine::MixRender::prepare(edit_, state_, nullptr, nullptr, store_, false, true);
        run->hosts.reset();
        return render != nullptr ? render->prepareMs() : -1.0;
    };
    add(
        "la copie de la mesure du mixage : ses hôtes démarrent d'abord, hors du fil des messages",
        startCopyHosts,
        [run] { return run->hostsReady; },
        180000.0);
    add(
        "la copie de la mesure du mixage : ce projet, puis 16 canaux de plus",
        [this, run, copyMs, startCopyHosts]
        {
            run->given = copyMs();
            std::vector<std::unique_ptr<domain::Command>> more;
            for (int index = 0; index < 16; ++index)
            {
                const auto track = domain::TrackId::generate();
                const auto clip = domain::ClipId::generate();
                more.push_back(
                    std::make_unique<domain::AddTrack>(track, "Copie " + std::to_string(index + 1)));
                more.push_back(std::make_unique<domain::CreateMidiClip>(track, clip, 0.0, 16.0));
                for (int step = 0; step < 16; ++step)
                {
                    domain::Note note{};
                    note.id = domain::NoteId::generate();
                    note.pitch = 48 + (index + step) % 24;
                    note.velocity = 100;
                    note.startBeats = static_cast<double>(step);
                    note.lengthBeats = 0.5;
                    more.push_back(std::make_unique<domain::AddNote>(clip, note));
                }
            }
            domain::GroupOptions options{};
            options.label = "16 canaux pour la copie";
            check(bus_.executeGroup(std::move(more), std::move(options)).ok(),
                  "16 canaux de plus, en un groupe");
            startCopyHosts();
        },
        [run] { return run->hostsReady; },
        180000.0);
    add("la copie de « Mixer » : ses deux temps sur le fil des messages",
        [this, run, copyMs]
        {
            const auto given = run->given;
            const auto sixteen = copyMs();
            static_cast<void>(bus_.undo());
            report_.add(
                juce::String::fromUTF8("| La copie de « Mixer » (ms) | ce projet | 16 canaux de plus |"));
            report_.add("|---|---|---|");
            report_.add(juce::String::fromUTF8("| sur le fil des messages | ") + juce::String(given, 0) +
                        " | " + juce::String(sixteen, 0) + " |");
            check(given >= 0.0 && sixteen >= 0.0, "les deux copies faites");
            note("copie " + fixed(given) + " ms, puis " + fixed(sixteen) +
                 " ms avec 16 canaux de plus (250 visés)");
        });

    // --- a long loop laid stretched:
    // the message thread lays it at once, the engine renders it elsewhere.
    add(
        "une boucle de 30 s en stéréo posée étirée (×1,25) : le fil des messages, puis son rendu ailleurs",
        [this, run]
        {
            const auto file = juce::File::createTempFile(".wav");
            writeSong(file, 30.0);
            auto imported = samples_.import(file);
            static_cast<void>(file.deleteFile());
            if (!imported.ok())
                return check(false, "la boucle importée");
            auto loop = imported.value();
            domain::sample::SampleEdit stretched;
            stretched.stretch = domain::sample::SampleEdit::Stretch::ratio;
            stretched.ratio = 1.25;
            loop.edit = stretched;
            run->loop = loop;
            const auto track = domain::TrackId::generate();
            std::vector<std::unique_ptr<domain::Command>> laid;
            laid.push_back(std::make_unique<domain::AddTrack>(track, "Boucle étirée"));
            laid.push_back(
                std::make_unique<domain::PlaceAudio>(domain::AudioClipId::generate(), track, loop, 0.0));
            domain::GroupOptions options{};
            options.label = "la boucle étirée";
            const auto from = juce::Time::getMillisecondCounterHiRes();
            check(bus_.executeGroup(std::move(laid), std::move(options)).ok(), "posée en un groupe");
            run->loopPlaceMs = juce::Time::getMillisecondCounterHiRes() - from;
            run->loopFromMs = juce::Time::getMillisecondCounterHiRes();
        },
        [this, run]
        {
            return !run->loop.has_value() ||
                   samples_.engineRenderOf(*run->loop, state_.tempoAt(0.0)) != juce::File{};
        },
        60000.0);
    add("la boucle étirée : posée sans tenir le fil des messages, rendue par le moteur",
        [this, run]
        {
            const auto renderedMs = juce::Time::getMillisecondCounterHiRes() - run->loopFromMs;
            report_.add(
                juce::String::fromUTF8("| La boucle étirée de 30 s (ms) | posée | rendue, ailleurs |"));
            report_.add("|---|---|---|");
            report_.add(juce::String::fromUTF8("| le fil des messages | ") +
                        juce::String(run->loopPlaceMs, 0) + " | " + juce::String(renderedMs, 0) + " |");
            check(run->loopPlaceMs >= 0.0 && run->loopPlaceMs <= 250.0,
                  "posée en " + fixed(run->loopPlaceMs) + " ms pour 250 au plus");
            note("rendue par le moteur en " + fixed(renderedMs) + " ms, hors du fil des messages");
            static_cast<void>(bus_.undo());
        });

    // --- the card at rest, then while the song plays: what is late with nothing to play is the
    // card's own gait (Windows' shared mode), not Proof's load.
    add(
        "la carte au repos, 10 s",
        [this, run]
        {
            if (audio_ == nullptr)
                return;
            audio_->resetTiming();
            run->cardFromMs = juce::Time::getMillisecondCounterHiRes();
        },
        [run] { return juce::Time::getMillisecondCounterHiRes() - run->cardFromMs >= 10000.0; },
        15000.0);
    add("les blocs de la carte au repos",
        [this]
        {
            if (audio_ == nullptr)
                return;
            const auto timing = audio_->timing();
            report_.add("| Carte au repos | tampon | Hz | blocs | en retard | le pire écart (ms) |");
            report_.add("|---|---|---|---|---|---|");
            report_.add("| au repos, " + audio_->current().type + " | " + juce::String(timing.lastSize) +
                        " | " + juce::String(audio_->sampleRate(), 0) + " | " + juce::String(timing.blocks) +
                        " | " + juce::String(timing.late) + " | " +
                        juce::String(timing.worstSeconds * 1000.0, 2) + " |");
        });
    add(
        "la carte pendant " + fixed(cardSeconds) + " s de lecture",
        [this, run]
        {
            if (audio_ == nullptr)
                return;
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetLoop>(true, 0.0, 16.0)));
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetPosition>(0.0)));
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
            audio_->resetTiming();
            run->lostBefore = engine::isolation::lostBlocks();
            run->cardFromMs = juce::Time::getMillisecondCounterHiRes();
        },
        [run] { return juce::Time::getMillisecondCounterHiRes() - run->cardFromMs >= cardSeconds * 1000.0; },
        cardSeconds * 1000.0 + 5000.0);
    add("les blocs de la carte",
        [this, run]
        {
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetLoop>(false, 0.0, 16.0)));
            if (audio_ == nullptr)
            {
                check(false, "les réglages de la carte sont branchés");
                return;
            }
            const auto timing = audio_->timing();
            const auto lost = engine::isolation::lostBlocks() - run->lostBefore;
            const auto choice = audio_->current();
            report_.add("| Carte | tampon | Hz | blocs | en retard | le pire écart (ms) | blocs perdus par "
                        "les hôtes |");
            report_.add("|---|---|---|---|---|---|---|");
            report_.add("| en lecture, " + choice.type + " | " + juce::String(timing.lastSize) + " | " +
                        juce::String(audio_->sampleRate(), 0) + " | " + juce::String(timing.blocks) + " | " +
                        juce::String(timing.late) + " | " + juce::String(timing.worstSeconds * 1000.0, 2) +
                        " | " + juce::String(lost) + " |");
            check(timing.blocks > 0, "la carte a joué " + std::to_string(timing.blocks) + " blocs");
            check(timing.late == 0, std::to_string(timing.late) + " coupure en " + fixed(cardSeconds) + " s");
            check(lost == 0, std::to_string(lost) + " bloc perdu par un hôte de plugin");
        });

    // --- The export off the message thread. The song and every strip exported while the
    // song plays: the message thread never stops past 250 ms, and the card plays on without a gap.
    add(
        "un export de toutes les pistes pendant la lecture : la boîte",
        [this, run]
        {
            run->exportStops = StallWatch::counts();
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetLoop>(true, 0.0, 16.0)));
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetPosition>(0.0)));
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
            if (audio_ != nullptr)
                audio_->resetTiming();
            run->lostBefore = engine::isolation::lostBlocks();
            openExportDialog();
        },
        [] {
            return dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent()) != nullptr;
        },
        3000.0);
    add(
        "« Le morceau et chaque piste », Exporter, jusqu'au dernier fichier",
        [this, run]
        {
            auto* dialog = dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
            auto* tracks =
                dialog != nullptr ? dialog->getComboBoxComponent(SongExporter::tracksField) : nullptr;
            check(tracks != nullptr, "la boîte d'export propose « Pistes »");
            if (dialog == nullptr || tracks == nullptr)
                return;
            tracks->setSelectedId(SongExporter::withStemsId, juce::sendNotificationSync);
            run->exportFromMs = juce::Time::getMillisecondCounterHiRes();
            dialog->exitModalState(SongExporter::exportButton);
        },
        [this] {
            return exporter_ == nullptr || exporter_->lastFiles().size() > 1 ||
                   exporter_->lastError().isNotEmpty();
        },
        1200000.0);
    add("l'export pendant la lecture : le fil des messages et la carte",
        [this, run]
        {
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetLoop>(false, 0.0, 16.0)));
            if (exporter_ == nullptr)
            {
                check(false, "l'export est branché");
                return;
            }
            check(exporter_->lastError().isEmpty(), "aucune erreur " + exporter_->lastError().toStdString());
            const auto seconds = (juce::Time::getMillisecondCounterHiRes() - run->exportFromMs) / 1000.0;
            const auto after = StallWatch::counts();
            const auto over50 = after.over50 - run->exportStops.over50;
            const auto over250 = after.over250 - run->exportStops.over250;
            const auto late = audio_ != nullptr ? audio_->timing().late : 0;
            const auto lost = engine::isolation::lostBlocks() - run->lostBefore;
            // The worst stop of the export alone is not counted (only the session's): each one is named
            // below.
            report_.add(juce::String::fromUTF8(
                "| Export pendant la lecture | fichiers | durée (s) | arrêts > 50 ms | "
                "> 250 ms | coupures | blocs perdus |"));
            report_.add("|---|---|---|---|---|---|---|");
            report_.add("| le morceau et chaque piste | " +
                        juce::String(static_cast<int>(exporter_->lastFiles().size())) + " | " +
                        juce::String(seconds, 1) + " | " + juce::String(over50) + " | " +
                        juce::String(over250) + " | " + juce::String(late) + " | " + juce::String(lost) +
                        " |");
            check(over250 == 0,
                  std::to_string(over250) +
                      " arrêt du fil des messages de plus de 250 ms pendant l'export (" + fixed(seconds, 1) +
                      " s)");
            check(late == 0, std::to_string(late) + " coupure du son pendant l'export");
        });
}

} // namespace daw::app
