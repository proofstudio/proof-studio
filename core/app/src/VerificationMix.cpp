// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "MixSession.h"
#include "Verification.h"
#include "VerificationTiming.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/SetTrackVolume.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/panels/DirectionPanel.h"
#include "daw/ui/panels/HistoryPanel.h"
#include "daw/ui/panels/MixerPanel.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>

// --verify-mix: the mix by the AI, run on signals whose measures are
// known in advance, by the rules only — no key, no API, the same in CI as on
// this machine. Measuring is checked against numbers a calculator gives;
// deciding against the guards; the result against what was rendered, never
// against what the state says.

namespace daw::app
{
namespace
{

using Stage = ui::MixHost::Stage;

constexpr double signalRate = 44100.0;
constexpr double signalSeconds = 20.0;
constexpr double beatSeconds = 0.5; // 120 BPM, the tempo of a new project
constexpr double mixTimeoutMs = 180000.0;

// Stereo, 24 bits, the same signal on both sides.
void writeSignal(const juce::File& file, const std::function<double(double)>& at)
{
    juce::AudioBuffer<float> buffer{2, static_cast<int>(signalSeconds * signalRate)};
    for (int index = 0; index < buffer.getNumSamples(); ++index)
    {
        const auto value = static_cast<float>(at(static_cast<double>(index) / signalRate));
        buffer.setSample(0, index, value);
        buffer.setSample(1, index, value);
    }
    static_cast<void>(file.deleteFile());
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(
        stream,
        juce::AudioFormatWriterOptions{}.withSampleRate(signalRate).withNumChannels(2).withBitsPerSample(24));
    if (writer != nullptr)
        static_cast<void>(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
}

double sine(double frequency, double seconds)
{
    return std::sin(2.0 * std::numbers::pi * frequency * seconds);
}

std::string fixed(double value, int decimals = 2)
{
    return juce::String(value, decimals).toStdString();
}

// How bright a master is: the octaves of its chords and its lead (500 Hz and 1 kHz) against its bottom
// three (31.5 to 125 Hz), in dB. Not its top four: no signal of the step lives above 1 kHz, they
// held the noise floor of its tones (-84 dB), then what a bass that ducks 1 ms after a kick leaves there
// (-58 dB), and a master with a heavier low end no longer read as darker.
double brightness(const domain::mix::StreamMeasure& master)
{
    const auto top = (master.bandsDb[4] + master.bandsDb[5]) / 2.0;
    const auto bottom = (master.bandsDb[0] + master.bandsDb[1] + master.bandsDb[2]) / 3.0;
    return top - bottom;
}

bool settled(const MixSession& mix)
{
    return mix.stage() == Stage::ready || mix.stage() == Stage::failed || mix.stage() == Stage::idle;
}

// What the run carries from one step to the next.
struct MixRun
{
    domain::TrackId kick;
    domain::TrackId bass;
    domain::TrackId chords;
    domain::TrackId lead;
    std::string projectBefore;
    std::size_t depthBefore{0};
    double afterMasterLufs{0.0};
    double masterGapDb{0.0}; // after minus before, as measured
    double trimDb{0.0};
    std::map<std::string, double> afterTracks;
    double cancelMs{0.0};
    double brightWithout{0.0};
    std::string kickBefore;
};

} // namespace

void Verification::buildMix()
{
    auto run = std::make_shared<MixRun>();
    if (mix_ == nullptr)
    {
        add("le mixage est là", [this] { check(false, "une session de mixage dans ce processus"); });
        return;
    }
    mix_->setUseModel(false);
    // The bass is carved on the insert it gets: the margin is heard there, after its effects.
    mix_->setMeasureInserts(true);

    add("le projet de mesure : quatre signaux connus, deux rôles dits",
        [this, run]
        {
            const auto folder = folder_.getChildFile("signaux");
            static_cast<void>(folder.createDirectory());

            // A kick on every beat, 60 Hz falling 36 dB in half a second; a
            // bass holding 60 Hz under it: the two share the 63 Hz octave.
            // Chords at 250 and 500 Hz. A lead, 1 kHz at -20 dBFS: -20 LUFS
            // and -20 dBTP, by the definition of both.
            writeSignal(folder.getChildFile("Kick.wav"),
                        [](double t)
                        {
                            const auto since = std::fmod(t, beatSeconds);
                            return 0.9 * std::exp(-since / 0.12) * sine(60.0, since);
                        });
            writeSignal(folder.getChildFile("Basse.wav"), [](double t) { return 0.5 * sine(60.0, t); });
            writeSignal(folder.getChildFile("Accords.wav"),
                        [](double t) { return 0.2 * sine(250.0, t) + 0.2 * sine(500.0, t); });
            writeSignal(folder.getChildFile("Lead.wav"), [](double t) { return 0.1 * sine(1000.0, t); });

            const auto place = [this, &folder](const std::string& name) -> domain::TrackId
            {
                const auto id = domain::TrackId::generate();
                if (!bus_.execute(std::make_unique<domain::AddTrack>(id, name, 0.0)).ok())
                    return id;
                const auto sample = samples_.import(folder.getChildFile(name + ".wav"));
                if (sample)
                    static_cast<void>(bus_.execute(std::make_unique<domain::PlaceAudio>(
                        domain::AudioClipId::generate(), id, sample.value(), 0.0)));
                return id;
            };
            run->kick = place("Kick");
            run->bass = place("Basse");
            run->chords = place("Accords");
            run->lead = place("Lead");
            static_cast<void>(
                bus_.execute(std::make_unique<domain::SetTrackRole>(run->kick, domain::MixRole::kick)));
            static_cast<void>(
                bus_.execute(std::make_unique<domain::SetTrackRole>(run->bass, domain::MixRole::bass)));

            check(state_.tracks().size() >= 4, "quatre pistes");
            check(state_.audioClips().size() == 4, "quatre clips audio");
        });

    add(
        "Mixer : la mesure, la décision par les règles, l'essai à blanc",
        [this, run]
        {
            run->projectBefore = domain::json::write(state_.toValue());
            run->depthBefore = depth();
            mix_->start();
            check(mix_->stage() == Stage::measuring, "la mesure commence");
            // Playing during the measure; the measure is on a copy of the Edit.
            check(bus_.execute(std::make_unique<domain::TransportPlay>()).ok(), "Espace pendant la mesure");
        },
        [this] { return settled(*mix_); },
        mixTimeoutMs);
    add("la lecture a tenu pendant la mesure, qui a fini",
        [this]
        {
            check(clock_.isPlaying(), "la lecture joue encore");
            check(mix_->stage() == Stage::ready, "la mesure a fini");
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            settle();
        });

    add("les mesures des signaux connus donnent les nombres attendus",
        [this, run]
        {
            note("état : " + mix_->status());
            check(mix_->stage() == Stage::ready, "une proposition est prête");
            const auto* before = mix_->before();
            if (before == nullptr)
            {
                check(false, "la mesure est là");
                return;
            }
            note("mesure en " + fixed(mix_->measureSeconds(), 1) + " s, copie de l'Edit " +
                 fixed(mix_->prepareMs(), 0) + " ms sur le fil des messages");

            const auto& master = before->master;
            check(std::abs(master.seconds - signalSeconds) < 0.01,
                  "le master dure 20 s (" + fixed(master.seconds, 3) + ")");

            const auto lead = before->tracks.find(run->lead.toString());
            if (lead == before->tracks.end())
            {
                check(false, "le lead est mesuré");
                return;
            }
            const auto& tone = lead->second;
            check(std::abs(tone.integratedLufs + 20.0) < 0.2,
                  "lead 1 kHz à -20 dBFS : -20 LUFS (" + fixed(tone.integratedLufs) + ")");
            check(std::abs(tone.truePeakDb + 20.0) < 0.2, "et -20 dBTP (" + fixed(tone.truePeakDb) + ")");
            check(std::abs(tone.bandsDb[5] + 23.01) < 0.5,
                  "l'octave 1 kHz à -23 dB, une sinusoïde d'amplitude 0,1 (" + fixed(tone.bandsDb[5]) + ")");
            check(tone.bandsDb[5] > tone.bandsDb[3] + 30.0, "rien dans l'octave 250 Hz");
            check(tone.activeShare > 0.95, "le lead joue tout le morceau");

            const auto bass = before->tracks.find(run->bass.toString());
            if (bass != before->tracks.end())
                check(std::abs(bass->second.bandsDb[1] + 9.03) < 0.5,
                      "basse 60 Hz d'amplitude 0,5 : -9 dB dans l'octave 63 Hz (" +
                          fixed(bass->second.bandsDb[1]) + ")");
            check(master.truePeakDb > 0.0,
                  "le master avant mixage dépasse 0 dBTP (" + fixed(master.truePeakDb) + ")");
        });

    add("la proposition passe les garde-fous, chaque réglage cite une vraie mesure",
        [this, run]
        {
            const auto* proposal = mix_->proposal();
            const auto* brief = mix_->brief();
            if (proposal == nullptr || brief == nullptr)
            {
                check(false, "une proposition et son brief");
                return;
            }
            check(proposal->decidedBy == "règles",
                  "décidée par les règles, sans clé (" + proposal->decidedBy + ")");
            check(!proposal->changes.empty(),
                  std::to_string(proposal->changes.size()) + " réglages proposés");
            check(mix_->refused().empty(), "rien de refusé par les garde-fous");
            check(domain::mix::check(*brief, *proposal).empty(),
                  "les garde-fous relus sur ce qui est montré : rien ne les franchit");
            for (const auto& change : proposal->changes)
                note("« " + change.sentence + " »");

            // What a model would read and write, in characters: the cost of a
            // mix by the model is estimated from them (about 3,5 characters a
            // token for this JSON), never measured here, where no API is called.
            const auto read = domain::json::write(brief->toValue()).size();
            const auto written = domain::json::write(proposal->toValue()).size();
            note("brief : " + std::to_string(read) + " caractères pour " +
                 std::to_string(brief->strips.size()) + " pistes ; proposition : " + std::to_string(written) +
                 " caractères");

            const auto* kick = brief->find(run->kick);
            const auto* bass = brief->find(run->bass);
            check(kick != nullptr && kick->role.chosen && kick->role.role == domain::MixRole::kick,
                  "le kick est le kick que la personne a dit");
            check(bass != nullptr && bass->role.chosen && bass->role.role == domain::MixRole::bass,
                  "la basse aussi");

            // The bass ducks under the kick (a sidechain that listens to it) instead of being
            // carved; its sentence cites the kick's margin on its hits, never an overlap of the two.
            bool citesMargin = false;
            bool citesOverlap = false;
            bool carved = false;
            for (const auto& change : proposal->changes)
            {
                if (change.track != run->bass)
                    continue;
                carved = carved || change.kind == domain::mix::Change::Kind::equaliser;
                if (change.kind != domain::mix::Change::Kind::sidechain || change.source != run->kick)
                    continue;
                for (const auto& cited : change.evidence)
                {
                    citesMargin = citesMargin || cited.measure == "margin.1." + run->kick.toString();
                    citesOverlap = citesOverlap || cited.measure.starts_with("overlap.");
                }
            }
            if (!brief->margins.empty())
                note(
                    "marge du kick sur ses coups, dans le brief : " + fixed(brief->margins.front().marginDb) +
                    " dB à " + domain::mix::bandName(brief->margins.front().band));
            check(citesMargin && !citesOverlap && !carved,
                  "la basse baisse sous le kick (un sidechain qui l'écoute), sur sa marge citée, sans "
                  "creusement");
            const auto* lead = brief->find(run->lead);
            if (lead != nullptr)
                note("le lead deviné : " + domain::mix::roleLabel(lead->role.role) + ", " +
                     lead->role.because);
        });

    add("l'essai rendu : le master sous -1 dBTP, le kick et la basse se masquent moins",
        [this, run]
        {
            const auto* before = mix_->before();
            const auto* after = mix_->after();
            if (before == nullptr || after == nullptr)
            {
                check(false, "l'avant et l'après sont rendus");
                return;
            }
            const auto trim = mix_->masterTrimDb();
            run->trimDb = trim.has_value() ? *trim - state_.master().volumeDb : 0.0;
            const auto peak = after->master.truePeakDb + run->trimDb;
            note("master : " + fixed(before->master.integratedLufs) + " LUFS avant, " +
                 fixed(after->master.integratedLufs) + " LUFS après l'essai ; crête vraie " +
                 fixed(after->master.truePeakDb) + " dBTP, correction du master " + fixed(run->trimDb) +
                 " dB");
            if (!mix_->masterSentence().empty())
                note("« " + mix_->masterSentence() + " »");
            check(peak <= -1.0 + 1e-6, "le master gardé reste sous -1 dBTP (" + fixed(peak) + ")");

            // As heard: each track through its fader, before and after.
            const auto* proposal = mix_->proposal();
            const auto fader = [this, proposal](const domain::TrackId& track, bool after)
            {
                auto volume = state_.findTrack(track) != nullptr ? state_.findTrack(track)->volumeDb : 0.0;
                if (after && proposal != nullptr)
                {
                    for (const auto* change : proposal->of(track))
                    {
                        if (change->kind == domain::mix::Change::Kind::volume)
                            volume = change->value;
                    }
                }
                return volume;
            };
            const auto pair = [&fader](const engine::MixRender::Measured& measured,
                                       const domain::TrackId& first,
                                       const domain::TrackId& second,
                                       bool after)
            {
                std::vector<domain::mix::StreamMeasure> streams{
                    domain::mix::gained(measured.tracks.at(first.toString()), fader(first, after)),
                    domain::mix::gained(measured.tracks.at(second.toString()), fader(second, after))};
                double worst = 0.0;
                for (const auto& overlap : domain::mix::overlaps(streams))
                    worst = std::max(worst, overlap.share);
                return worst;
            };
            const auto overlapBefore = pair(*before, run->kick, run->bass, false);
            const auto overlapAfter = pair(*after, run->kick, run->bass, true);
            note("recouvrement kick/basse, à travers les faders : " + fixed(overlapBefore * 100.0, 0) +
                 " % avant, " + fixed(overlapAfter * 100.0, 0) +
                 " % après (le critère à 6 dB ne voit pas le niveau d'un kick qui décroît : chaque coup "
                 "traverse la basse, quel que soit son niveau)");

            // The criterion, the one the rules read and the sentence
            // cites: the kick passes over the bass where it hits. Its 63 Hz
            // octave against the bass's, through the faders, on the fifth of
            // the hops where the kick is loudest (domain::mix::hitMarginDb).
            // Each heard as it reaches the master: through the insert the mix gave it, if any.
            const auto heard = [this, &fader](const engine::MixRender::Measured& measured,
                                              const domain::TrackId& track,
                                              bool after)
            {
                const auto* proposed = mix_->proposedState();
                const auto* channel =
                    after && proposed != nullptr ? proposed->findTrack(track) : state_.findTrack(track);
                const auto* insert = channel != nullptr && after && proposed != nullptr
                                         ? proposed->findStrip(channel->output)
                                         : nullptr;
                if (insert != nullptr && measured.tracks.count(insert->id.toString()) != 0)
                    return domain::mix::gained(measured.tracks.at(insert->id.toString()), insert->volumeDb);
                return domain::mix::gained(measured.tracks.at(track.toString()), fader(track, after));
            };
            const auto margin = [&heard](const engine::MixRender::Measured& measured,
                                         const domain::TrackId& kick,
                                         const domain::TrackId& bass,
                                         bool after)
            {
                return domain::mix::hitMarginDb(heard(measured, kick, after), heard(measured, bass, after), 1)
                    .value_or(0.0);
            };
            const auto marginBefore = margin(*before, run->kick, run->bass, false);
            const auto marginAfter = margin(*after, run->kick, run->bass, true);
            note("sur ses coups, le kick passe la basse à 63 Hz de " + fixed(marginBefore) + " dB avant, " +
                 fixed(marginAfter) + " dB après");
            // The bass ducks on the kick's hits (a 3 dB carve at 63 Hz before); the kick's fader
            // stays (within 6 dB of its place, the rules leave it), so the margin grows by the
            // duck.
            check(marginAfter >= marginBefore + 2.5,
                  "le kick passe au-dessus de la basse d'au moins 2,5 dB de plus, la basse baissée sur ses "
                  "coups");

            run->afterMasterLufs = after->master.integratedLufs;
            for (const auto& [key, measure] : after->tracks)
                run->afterTracks[key] = measure.integratedLufs;

            run->masterGapDb = after->master.integratedLufs - before->master.integratedLufs;
            check(depth() == run->depthBefore, "rien n'est écrit tant que la personne n'a pas gardé");
            check(domain::json::write(state_.toValue()) == run->projectBefore, "le projet n'a pas bougé");
        });

    add(
        "l'avant et l'après alignés, lus sur leurs fichiers",
        [] {},
        [this] { return mix_->comparison() == nullptr || mix_->comparison()->loaded(); },
        20000.0);
    add("…à niveau égal : le plus fort baissé de l'écart mesuré",
        [this, run]
        {
            auto* comparison = mix_->comparison();
            if (comparison == nullptr)
                return;
            note("écoute à niveau égal : avant " + fixed(comparison->beforeGainDb()) + " dB, après " +
                 fixed(comparison->afterGainDb()) + " dB, l'après décalé de " +
                 std::to_string(comparison->afterLag()) + " échantillons");
            check(std::abs(comparison->beforeGainDb() + comparison->afterGainDb() +
                           std::abs(run->masterGapDb)) < 0.1 &&
                      (comparison->beforeGainDb() == 0.0 || comparison->afterGainDb() == 0.0),
                  "le plus fort des deux est baissé de l'écart mesuré, l'autre ne bouge pas");
        });

    add(
        "écouter l'avant",
        [this]
        {
            if (mix_->comparison() != nullptr)
                mix_->comparison()->stop();
            mix_->listen(false);
            check(!mix_->listeningAfter(), "l'avant joue");
        },
        [this] { return mix_->comparison() == nullptr || mix_->comparison()->heardRmsDb(false) > -60.0; },
        6000.0);

    add(
        "basculer sur l'après, à la même position",
        [this] { mix_->listen(true); },
        [this]
        {
            return mix_->comparison() == nullptr || (mix_->comparison()->heardRmsDb(true) > -60.0 &&
                                                     mix_->comparison()->heardRmsDb(false) > -60.0);
        },
        6000.0);

    add("l'avant et l'après s'entendent au même niveau",
        [this]
        {
            auto* comparison = mix_->comparison();
            if (comparison == nullptr)
            {
                note("pas de carte son : l'écoute n'est pas vérifiée");
                return;
            }
            check(mix_->listeningAfter(), "l'après joue");
            const auto heardBefore = comparison->heardRmsDb(false);
            const auto heardAfter = comparison->heardRmsDb(true);
            note("entendu : avant " + fixed(heardBefore) + " dB RMS, après " + fixed(heardAfter) + " dB RMS");
            check(std::abs(heardBefore - heardAfter) < 1.5, "à 1,5 dB près");
            // « Garder » stops the listening first: 2.5 s of a held message thread in a real session, the
            // device callback no longer reading the sources once stopped.
            const auto from = juce::Time::getMillisecondCounterHiRes();
            comparison->stop();
            const auto heldMs = juce::Time::getMillisecondCounterHiRes() - from;
            check(heldMs < 250.0, "l'écoute arrêtée en " + fixed(heldMs) + " ms, 250 au plus");
        });

    add("garder : une seule entrée d'historique, au nom du générateur : les règles ont décidé",
        [this, run]
        {
            mix_->accept();
            note("état : " + mix_->status());
            check(depth() == run->depthBefore + 1, "une seule entrée d'historique");
            const auto& entries = history_.entries();
            const auto* last = history_.cursor() > 0 ? &entries[history_.cursor() - 1] : nullptr;
            check(last != nullptr && last->actor == domain::Actor::generator, "marquée générateur");
            check(last != nullptr && std::string{last->label()}.starts_with("Mixage par Proof"),
                  "nommée « Mixage par Proof » (" + (last != nullptr ? std::string{last->label()} : "") +
                      ")");
            check(domain::json::write(state_.toValue()) != run->projectBefore, "le projet a changé");
        });

    add(
        "le mixage écrit sonne comme l'essai : mesuré de nouveau, rendu à l'appui",
        [this] { mix_->start(); },
        [this] { return settled(*mix_); },
        mixTimeoutMs);

    add("les mesures du projet mixé sont celles de l'essai",
        [this, run]
        {
            const auto* now = mix_->before();
            check(!mix_->measureReused(), "le projet a changé : il est mesuré de nouveau");
            if (now == nullptr)
            {
                check(false, "la mesure est là");
                return;
            }
            const auto expected = run->afterMasterLufs + run->trimDb;
            check(std::abs(now->master.integratedLufs - expected) < 0.1,
                  "le master : " + fixed(now->master.integratedLufs) +
                      " LUFS, l'essai et la correction disaient " + fixed(expected));
            double worst = 0.0;
            for (const auto& [key, lufs] : run->afterTracks)
            {
                if (const auto found = now->tracks.find(key); found != now->tracks.end())
                    worst = std::max(worst, std::abs(found->second.integratedLufs - lufs));
            }
            check(worst < 0.1, "chaque piste comme à l'essai, à " + fixed(worst, 3) + " LU près");
            mix_->reject();
        });

    add("Ctrl+Z défait le mixage, à l'octet près",
        [this, run]
        {
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(depth() == run->depthBefore, "l'entrée est défaite");
            check(domain::json::write(state_.toValue()) == run->projectBefore,
                  "le projet est celui d'avant, octet pour octet");
        });

    add(
        "refuser une piste : relancer",
        [this] { mix_->start(); },
        [this] { return settled(*mix_); },
        mixTimeoutMs);

    add("la piste refusée n'est pas touchée, les autres le sont",
        [this, run]
        {
            if (mix_->proposal() == nullptr)
            {
                check(false, "une proposition");
                return;
            }
            const auto kickBefore = domain::json::write(state_.findTrack(run->kick)->toValue());
            const auto touchesKick = !mix_->proposal()->of(run->kick).empty();
            note(std::string{"la proposition touche le kick : "} + (touchesKick ? "oui" : "non"));
            mix_->refuseTrack(run->kick, true);
            check(mix_->isRefused(run->kick), "le kick est refusé");
            mix_->accept();
            check(depth() == run->depthBefore + 1, "une entrée");
            check(domain::json::write(state_.findTrack(run->kick)->toValue()) == kickBefore,
                  "le kick n'a pas bougé");
            check(domain::json::write(state_.toValue()) != run->projectBefore, "le reste a bougé");
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(domain::json::write(state_.toValue()) == run->projectBefore, "Ctrl+Z, à l'octet près");
        });

    add(
        "refuser tout : rien n'est écrit, la mesure resservie",
        [this] { mix_->start(); },
        [this] { return settled(*mix_); },
        mixTimeoutMs);

    add("refusé",
        [this, run]
        {
            check(mix_->measureReused(), "rien n'a changé depuis : la mesure est reprise, pas refaite");
            mix_->reject();
            check(mix_->stage() == Stage::idle, "plus de proposition");
            check(depth() == run->depthBefore, "aucune entrée");
            check(domain::json::write(state_.toValue()) == run->projectBefore, "le projet n'a pas bougé");
        });

    add("annuler pendant la mesure : vite, et rien d'écrit",
        [this, run]
        {
            // Something that sounds changes: the measure must be made again.
            static_cast<void>(bus_.execute(std::make_unique<domain::SetTrackVolume>(run->lead, -3.0)));
            mix_->start();
            check(mix_->stage() == Stage::measuring, "la mesure commence");
            const auto started = juce::Time::getMillisecondCounterHiRes();
            mix_->cancel();
            run->cancelMs = juce::Time::getMillisecondCounterHiRes() - started;
            note("annulation en " + fixed(run->cancelMs, 0) + " ms");
            check(run->cancelMs < 1000.0, "en moins d'une seconde");
            check(mix_->stage() == Stage::idle, "plus rien en cours");
            check(depth() == run->depthBefore + 1, "seul le volume du lead est dans l'historique");
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(domain::json::write(state_.toValue()) == run->projectBefore, "et il est défait");
        });

    add(
        "une référence : un morceau mesuré comme le master",
        [this]
        {
            const auto reference = folder_.getChildFile("signaux").getChildFile("Référence.wav");
            writeSignal(reference,
                        [](double t)
                        { return 0.3 * sine(60.0, t) + 0.3 * sine(4000.0, t) + 0.1 * sine(1000.0, t); });
            mix_->setReference(reference.getFullPathName().toStdString());
        },
        [this] { return mix_->stage() == Stage::idle && !mix_->reference().empty(); },
        30000.0);

    add(
        "Mixer vers la référence",
        [this]
        {
            note("état : " + mix_->status());
            mix_->start();
        },
        [this] { return settled(*mix_); },
        mixTimeoutMs);

    add("la cible est la référence, la proposition passe les garde-fous",
        [this]
        {
            const auto* brief = mix_->brief();
            check(mix_->stage() == Stage::ready, "une proposition");
            // The reference is read into the project's direction,
            // and the mix aims at the direction.
            check(brief != nullptr && brief->target.source == "direction : Référence.wav",
                  "la cible vient de la direction, qui tient la référence (" +
                      (brief != nullptr ? brief->target.source : "") + ")");
            check(brief != nullptr && brief->target.tilt.has_value(), "avec sa pente spectrale");
            check(mix_->refused().empty(), "rien de refusé");
            mix_->reject();
            mix_->clearReference();
        });

    // The direction at its effect: the same song mixed without one, then
    // towards a dark reference, all the way; the second master is measured
    // darker. The rules decide both: no key.
    add(
        "sans direction : Mixer, et mesurer la brillance du master à l'essai",
        [this] { mix_->start(); },
        [this] { return settled(*mix_); },
        mixTimeoutMs);

    add(
        "une référence sombre, la direction à fond",
        [this, run]
        {
            check(mix_->stage() == Stage::ready && mix_->after() != nullptr,
                  "une proposition sans direction");
            if (mix_->after() != nullptr)
                run->brightWithout = brightness(mix_->after()->master);
            note("brillance sans direction : " + fixed(run->brightWithout, 1) + " dB");
            // The rules also aim at the reference's stems, which the CI's separator reads by
            // bands (drums above 3.4 kHz): a plainly dark reference reads as one without drums, and the kick
            // cut towards it takes the low end down with it. So the dark reference has about this mix's
            // balance, a tone per stem in the separator's bands, and only its low end heavier: 125 Hz in its
            // bass. About: the loudness weighting hears 4 kHz some 4 dB louder than 60 Hz, the step's note
            // says where each stem lands.
            std::map<std::string, double> shares;
            if (mix_->brief() != nullptr)
                shares = mix_->brief()->balance();
            check(shares.count("bass") != 0, "le mix a une basse, sur laquelle la référence se règle");
            constexpr double bassPower = (0.25 * 0.25 + 0.15 * 0.15) / 2.0; // its two tones below
            const auto whole =
                bassPower / std::pow(10.0, shares.count("bass") != 0 ? shares["bass"] / 10.0 : 0.0);
            const auto amplitude = [&shares, whole](const std::string& stem)
            {
                const auto found = shares.find(stem);
                return found == shares.end() ? 0.0
                                             : std::sqrt(2.0 * whole * std::pow(10.0, found->second / 10.0));
            };
            // Scaled together under full scale: the balance is in the ratios.
            const auto scale =
                std::min(1.0, 0.9 / (0.4 + amplitude("drums") + amplitude("vocals") + amplitude("other")));
            const auto drums = scale * amplitude("drums");
            const auto vocals = scale * amplitude("vocals");
            const auto other = scale * amplitude("other");
            mix_->reject();

            const auto dark = folder_.getChildFile("signaux").getChildFile("Sombre.wav");
            writeSignal(dark,
                        [=](double t)
                        {
                            return scale * (0.25 * sine(60.0, t) + 0.15 * sine(125.0, t)) +
                                   drums * sine(4000.0, t) + vocals * sine(1000.0, t) +
                                   other * sine(220.0, t);
                        });
            mix_->setReference(dark.getFullPathName().toStdString());
        },
        [this] { return mix_->reference().find("Sombre.wav") != std::string::npos; },
        60000.0);

    add(
        "Mixer vers elle",
        [this]
        {
            mix_->setReferenceAmount(1.0);
            mix_->start();
        },
        [this] { return settled(*mix_); },
        mixTimeoutMs);

    add("le master à l'essai est plus sombre que sans direction",
        [this, run]
        {
            check(mix_->stage() == Stage::ready && mix_->after() != nullptr,
                  "une proposition vers la référence");
            if (mix_->after() == nullptr)
                return;
            const auto with = brightness(mix_->after()->master);
            note("brillance vers la référence sombre : " + fixed(with, 1) +
                 " dB, sans : " + fixed(run->brightWithout, 1) + " dB");
            if (const auto* brief = mix_->brief(); brief != nullptr)
                for (const auto& [stem, level] : brief->balance())
                {
                    const auto aimed = brief->target.balanceDb.find(stem);
                    note("balance " + stem + " : " + fixed(level, 1) + " dB, la référence " +
                         (aimed != brief->target.balanceDb.end() ? fixed(aimed->second, 1) + " dB" : "sans"));
                }
            check(with < run->brightWithout - 0.5, "plus sombre d'au moins 0,5 dB");
            mix_->reject();
        });

    // The panel of the direction: what was understood, corrected by
    // hand through its own controls, each correction one Ctrl+Z.
    add(
        "le panneau de direction : la référence, et un tempo tapé à la main",
        [this]
        {
            static_cast<void>(view_.showPage("direction", true));
            auto* direction = dynamic_cast<ui::DirectionPanel*>(panel("direction"));
            check(direction != nullptr, "le panneau de direction est ouvert");
            if (direction != nullptr)
                direction->typeTempo("118");
        },
        [this]
        {
            const auto* direction = dynamic_cast<ui::DirectionPanel*>(panel("direction"));
            return direction != nullptr && direction->tempoLine().contains("118 BPM, à la main");
        },
        5000.0);

    add(
        "le tempo à la main est dans le projet ; une tonalité choisie à la main",
        [this]
        {
            auto* direction = dynamic_cast<ui::DirectionPanel*>(panel("direction"));
            if (direction == nullptr)
                return;
            check(direction->referenceRows() == 1, "une ligne, la référence sombre");
            const auto& corrections = state_.direction().corrections;
            check(corrections.bpm.has_value() && *corrections.bpm == 118.0, "le projet tient 118 BPM");
            direction->chooseKey(10); // mi majeur
        },
        [this]
        {
            const auto* direction = dynamic_cast<ui::DirectionPanel*>(panel("direction"));
            return direction != nullptr && direction->keyLine().contains("à la main");
        },
        5000.0);

    add(
        "deux Ctrl+Z : la tonalité puis le tempo rendus aux références",
        [this]
        {
            const auto key = state_.direction().corrections.key;
            check(key.has_value() && key->tonic == 4 && key->mode == domain::generation::Mode::major,
                  "le projet tient mi majeur");
            this->key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            this->key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
        },
        [this]
        {
            const auto* direction = dynamic_cast<ui::DirectionPanel*>(panel("direction"));
            return direction != nullptr && !direction->tempoLine().contains("à la main") &&
                   !direction->keyLine().contains("à la main");
        },
        5000.0);

    add("le projet n'a plus de correction ; « Sans direction » la retire",
        [this]
        {
            const auto& corrections = state_.direction().corrections;
            check(!corrections.bpm.has_value() && !corrections.key.has_value(), "plus aucune correction");
            check(state_.direction().references.size() == 1, "la référence reste");
            if (auto* direction = dynamic_cast<ui::DirectionPanel*>(panel("direction")))
            {
                // Three lines said in words.
                note(direction->tempoLine().toStdString() + " / " + direction->keyLine().toStdString());
                check(direction->tempoLine().contains(juce::String::fromUTF8("« Sombre.wav »")),
                      "le tempo dit de quelle référence il vient");
                check(direction->amountLine().startsWith(juce::String::fromUTF8("Intensité : ")),
                      "l'intensité dite en mots : " + direction->amountLine().toStdString());

                // The page redone: three switches
                // and three steps, by the hand.
                // No tempo is read in « Sombre.wav »: its switch waits; a
                // tempo typed by hand lights it off, a click gives the
                // reference back.
                using Switch = ui::DirectionPanel::Switch;
                auto& tempo = direction->toggle(Switch::tempo);
                check(!tempo.isEnabled(), "« Tempo » éteint : la référence n'en dit pas");
                direction->typeTempo("118");
                settle();
                check(tempo.isEnabled() && !tempo.getToggleState() &&
                          state_.direction().corrections.bpm.has_value(),
                      "un tempo tapé à la main : « Tempo » ne suit plus la référence");
                click(tempo, tempo.getLocalBounds().getCentre());
                settle();
                check(!state_.direction().corrections.bpm.has_value(), "un clic : la correction retirée");
                auto& strong = direction->level(2);
                click(strong, strong.getLocalBounds().getCentre());
                settle();
                check(std::abs(state_.direction().amount - 0.85) < 1e-6 &&
                          direction->amountLine().contains("forte"),
                      "« Forte » : " + direction->amountLine().toStdString());
                auto& sound = direction->toggle(Switch::sound);
                click(sound, sound.getLocalBounds().getCentre());
                settle();
                check(state_.direction().amount == 0.0 && !sound.getToggleState() && !strong.isEnabled(),
                      "« Son » décoché : l'intensité à zéro, ses trois pas éteints");
                snapshot("reference-page");
            }
            static_cast<void>(view_.showPage("direction", false));
            mix_->clearReference();
            check(state_.direction().empty(), "la direction est retirée");
        });

    // The drop on the page: played at last, with the reference already read.
    add(
        "la page Référence : un fichier qui n'est pas un son n'est pas pris ; un son déposé devient une "
        "référence",
        [this]
        {
            static_cast<void>(view_.showPage("direction", true));
            auto* direction = dynamic_cast<ui::DirectionPanel*>(panel("direction"));
            if (direction == nullptr)
                return check(false, "le panneau de direction est ouvert");
            const auto text = folder_.getChildFile("pas-un-son.txt");
            static_cast<void>(text.replaceWithText("texte"));
            check(!direction->isInterestedInFileDrag({text.getFullPathName()}), "un texte n'est pas pris");
            const auto song = folder_.getChildFile("signaux").getChildFile("Sombre.wav");
            check(direction->isInterestedInFileDrag({song.getFullPathName()}), "un son est pris");
            ringsBefore_ = direction->ringsShown();
            direction->fileDragEnter({song.getFullPathName()}, 10, 10);
            direction->filesDropped({song.getFullPathName()}, 10, 10);
        },
        // The ring is counted at its first paint: waited for with the reference.
        [this]
        {
            const auto* direction = dynamic_cast<ui::DirectionPanel*>(panel("direction"));
            return state_.direction().references.size() == 1 && direction != nullptr &&
                   direction->ringsShown() > ringsBefore_;
        },
        mixTimeoutMs);

    add("le son déposé est la référence, son anneau peint pendant la lecture ; retiré, rien ne reste",
        [this]
        {
            check(state_.direction().references.size() == 1, "une référence");
            // The ring of the reading, never looked at in earlier versions.
            const auto* direction = dynamic_cast<ui::DirectionPanel*>(panel("direction"));
            check(direction != nullptr && direction->ringsShown() > ringsBefore_,
                  "l'anneau de la lecture a été peint");
            mix_->clearReference();
            check(state_.direction().empty(), "la direction est retirée");
            static_cast<void>(view_.showPage("direction", false));
        });

    add(
        "le copilote lance le mixage avec un axe",
        [this, run]
        {
            // What is in the history before: the references of the direction
            // were written on purpose; the copilot's mix writes nothing.
            run->depthBefore = depth();
            const auto said = mix_->startFromCopilot(domain::Value::object({{"punch", domain::Value{0.5}}}));
            const auto started = said.boolAt("started");
            check(started && started.value(), "lancé");
        },
        [this] { return settled(*mix_); },
        mixTimeoutMs);

    add("l'axe est dans le brief, rien n'est écrit",
        [this, run]
        {
            const auto* brief = mix_->brief();
            check(brief != nullptr && std::abs(brief->axes.punch - 0.5) < 1e-9, "punch à 0,5");
            check(mix_->stage() == Stage::ready, "une proposition attend la personne");
            check(depth() == run->depthBefore, "rien n'est écrit");
            mix_->reject();
            mix_->setAxes(domain::mix::Axes{});
        });

    //: « Refuser » while the proposal is tried on a copy. Unreachable on the
    // screen (the button is grey then), reached by a check: the trial ended on the proposal it had lost.
    auto refusedAt = std::make_shared<double>(0.0);
    add(
        "un mixage lancé, refusé pendant son essai à blanc",
        [this, run]
        {
            run->projectBefore = domain::json::write(state_.toValue());
            run->depthBefore = depth();
            mix_->start();
        },
        [this] { return mix_->stage() == Stage::verifying || settled(*mix_); },
        mixTimeoutMs);
    add(
        "refusé pendant l'essai : arrêté, rien n'est écrit, et l'essai fini ne plante pas",
        [this, refusedAt]
        {
            check(mix_->stage() == Stage::verifying, "refusé pendant l'essai à blanc");
            mix_->reject();
            *refusedAt = juce::Time::getMillisecondCounterHiRes();
        },
        // Long enough for the trial's render to end and answer.
        [refusedAt] { return juce::Time::getMillisecondCounterHiRes() - *refusedAt > 5000.0; },
        8000.0);
    add("après l'essai : rien n'attend, le projet à l'octet",
        [this, run]
        {
            check(mix_->stage() == Stage::idle, "rien n'attend la personne");
            check(domain::json::write(state_.toValue()) == run->projectBefore && depth() == run->depthBefore,
                  "le projet à l'octet");
        });

    // --- the same, by the mixer, as a person does it --------------------------

    add("F10 : le mixer", [this] { key(juce::KeyPress{juce::KeyPress::F10Key}); });

    add("la page Mixer est ouverte",
        [this]
        {
            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            check(mixer != nullptr && mixer->isShowing(), "la page Mixer est à l'écran");
            // The Mixer opens on its flux: « Tranches », as a person does,
            // once the machine offers it (an option).
            if (auto* strips = mixer != nullptr ? button(*mixer, "Tranches") : nullptr;
                strips != nullptr && !strips->isVisible())
            {
                titleBar_.runMenuItem(ui::TitleBarView::mixerStripsItem);
                settle();
            }
            if (auto* strips = mixer != nullptr ? button(*mixer, "Tranches") : nullptr; strips != nullptr)
                click(*strips, strips->getLocalBounds().getCentre());
            check(mixer != nullptr && mixer->view() == ui::MixerPanel::View::strips,
                  "les tranches à l'écran");
        });

    add(
        "« Mixer » dans le mixer : la proposition prend la place des tranches",
        [this, run]
        {
            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            auto* ask = mixer != nullptr ? button(*mixer, "Mixer le morceau") : nullptr;
            if (ask == nullptr)
            {
                check(false, "le bouton « Mixer »");
                return;
            }
            run->depthBefore = depth();
            run->projectBefore = domain::json::write(state_.toValue());
            // Punch and the voice in front, as a person might ask: every strip gets a setting (the
            // rules leave a fader within 6 dB of its place, the axes move it whatever).
            domain::mix::Axes asked;
            asked.punch = 1.0;
            asked.focus = -1.0;
            mix_->setAxes(asked);
            click(*ask, ask->getLocalBounds().getCentre());
        },
        [this] { return settled(*mix_); },
        mixTimeoutMs);

    add("une ligne par tranche, sa phrase ; le repeint du mixer avec la proposition",
        [this, run]
        {
            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            if (mixer == nullptr)
                return;
            auto& shown = mixer->proposal();
            check(shown.isVisible() && !mixer->strips().back()->isVisible(),
                  "la proposition est à l'écran, à la place des tranches");
            // The card is short: three lines at most from the settings, the sentences
            // behind « Le détail ».
            const auto summary = shown.shownSummary();
            note("la carte :\n\n```\n" + summary.toStdString() + "\n```");
            check(summary.contains("Niveaux : ") && juce::StringArray::fromLines(summary).size() <= 3,
                  "trois lignes au plus, dont les niveaux");
            for (const auto* word : {"other", "drums", "bass ", "vocals", "amount"})
                check(!summary.contains(word), std::string{"la carte ne dit pas « "} + word + " »");
            check(shown.shownSentences().isEmpty(), "le détail est fermé d'abord");
            auto& detail = shown.detailButton();
            check(detail.isVisible() &&
                      detail.getButtonText().startsWith(juce::String::fromUTF8("Le détail (")),
                  "« Le détail (N phrases) » est là");
            click(detail, detail.getLocalBounds().getCentre());
            check(shown.stripCount() >= 4, std::to_string(shown.stripCount()) + " tranches dans le détail");
            check(shown.rowCount() <= shown.stripCount(),
                  std::to_string(shown.rowCount()) + " rangées, une par groupe");
            check(shown.rowToggle(run->kick) != nullptr && shown.rowToggle(run->kick)->getToggleState(),
                  "le kick est coché : gardé par défaut");
            check(shown.shownSentences().contains("LUFS"), "les phrases sont à l'écran, le détail ouvert");
            const auto timed = timing::measure(*mixer, juce::NativeImageType{}, 5, 30);
            note("repeint du mixer avec la proposition (Direct2D) : " + timing::describe(timed));
            check(timed.p95 < 16.0, "sous 16 ms au 95e centile");
        });

    add("décocher le kick, « Garder » : une entrée, le kick intact",
        [this, run]
        {
            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            if (mixer == nullptr)
                return;
            auto& shown = mixer->proposal();
            run->kickBefore = domain::json::write(state_.findTrack(run->kick)->toValue());
            // The coche of a group refuses all its strips (the drawing kept):
            // each strip of the kick's row goes with it, the others stay. The row read before the click.
            auto* toggle = shown.rowToggle(run->kick);
            std::vector<domain::TrackId> row;
            for (const auto* strips : {&state_.tracks(), &state_.buses()})
                for (const auto& strip : *strips)
                    if (toggle != nullptr && shown.rowToggle(strip.id) == toggle)
                        row.push_back(strip.id);
            if (toggle != nullptr)
                click(*toggle, toggle->getLocalBounds().getCentre());
            check(mix_->isRefused(run->kick), "le kick est refusé d'un clic");
            const auto mates = static_cast<int>(row.size()) - 1;
            auto followed = true;
            for (const auto* strips : {&state_.tracks(), &state_.buses()})
                for (const auto& strip : *strips)
                    followed = followed && (mix_->isRefused(strip.id) ==
                                            (std::find(row.begin(), row.end(), strip.id) != row.end()));
            note(std::to_string(mates) + " autres tranches dans le groupe du kick");
            check(followed, "tout le groupe du kick refusé avec lui, aucune autre tranche");
            if (auto* keep = button(shown, "Garder"); keep != nullptr)
                click(*keep, keep->getLocalBounds().getCentre());
            check(depth() == run->depthBefore + 1, "une entrée");
            check(domain::json::write(state_.findTrack(run->kick)->toValue()) == run->kickBefore,
                  "le kick n'a pas bougé");
        });

    add("les tranches reviennent ; Ctrl+Z à l'octet",
        [this, run]
        {
            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            if (mixer == nullptr)
                return;
            check(!mixer->proposal().isVisible() && !mixer->strips().empty() &&
                      mixer->strips().back()->isVisible(),
                  "les tranches sont revenues");

            // The history line says what was done, sentence by sentence.
            auto* history = dynamic_cast<ui::HistoryPanel*>(panel("history"));
            const auto said = history != nullptr ? history->sentencesAtRow(0) : juce::String{};
            note("survol de la ligne d'historique :\n\n```\n" + said.toStdString() + "\n```");
            check(said.contains("LUFS") && !said.contains("Kick joue"),
                  "l'historique redit les phrases gardées, sans celles du kick laissé de côté");
            mix_->setAxes(domain::mix::Axes{});
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(domain::json::write(state_.toValue()) == run->projectBefore,
                  "le projet d'avant, à l'octet près");
        });
}

} // namespace daw::app
