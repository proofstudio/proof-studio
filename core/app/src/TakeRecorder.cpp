// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TakeRecorder.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/ui/model/PatternFit.h"

#include <algorithm>
#include <cmath>

namespace daw::app
{
namespace
{

constexpr int pollMs = 15;

// A note played this much before the take begins is the take's: the first
// downbeat, played a hair early.
constexpr double anticipationBeats = 0.125;

// A card with a monitoring of its own, without delay (« Direct Monitor » on a
// Focusrite). shortcut: read in the input's name by brand, a card not listed is not told; a list of the
// drivers that say it would replace this, if Windows ever gave it.
bool monitorsItself(const juce::String& input)
{
    static const char* const brands[] = {"Focusrite",
                                         "Scarlett",
                                         "Clarett",
                                         "Audient",
                                         "Universal Audio",
                                         "Volt",
                                         "MOTU",
                                         "UMC",
                                         "Steinberg",
                                         "PreSonus",
                                         "AudioBox",
                                         "SSL",
                                         "MiniFuse",
                                         "M-Track",
                                         "Komplete Audio",
                                         "Babyface",
                                         "Apogee"};
    return std::any_of(std::begin(brands),
                       std::end(brands),
                       [&input](const char* brand) { return input.containsIgnoreCase(brand); });
}

} // namespace

TakeRecorder::TakeRecorder(Wiring wiring)
    : wiring_(std::move(wiring))
{
    if (!wiring_.latency)
        wiring_.latency = [] { return 0.0; };
}

TakeRecorder::~TakeRecorder()
{
    stopTimer();
    wiring_.router.setRecording(false);
}

double TakeRecorder::secondsOf(double beats) const
{
    return wiring_.edit.tempoSequence.toTime(tracktion::BeatPosition::fromBeats(beats)).inSeconds();
}

double TakeRecorder::beatsOf(double seconds) const
{
    return wiring_.edit.tempoSequence.toBeats(tracktion::TimePosition::fromSeconds(seconds)).inBeats();
}

void TakeRecorder::changed()
{
    if (onChanged)
        onChanged();
}

void TakeRecorder::toggle()
{
    if (stage_ == Stage::idle)
        start();
    else
        stop();
}

void TakeRecorder::start()
{
    if (stage_ != Stage::idle)
        return;

    // A track armed: the microphone's take.
    if (wiring_.armed && wiring_.audio != nullptr && !wiring_.armed().isNil() &&
        wiring_.state.findTrack(wiring_.armed()) != nullptr)
    {
        if (wiring_.state.transport().mode == domain::PlayMode::pattern)
            static_cast<void>(wiring_.bus.execute(
                std::make_unique<domain::TransportSetMode>(domain::PlayMode::song, domain::PatternId{})));
        if (!startAudio())
        {
            changed();
            return;
        }
    }
    else if (wiring_.router.target().empty())
    {
        said_ = tr("Aucune piste choisie : choisis un canal dans le rack.");
        changed();
        return;
    }

    const auto& transport = wiring_.state.transport();
    const auto bar = wiring_.state.beatsPerBar();
    mode_ = transport.mode;
    const bool playing = transport.playing;

    domain::live::TakeTiming timing;
    timing.latencySeconds = wiring_.latency();
    timing.beatsAt = [this](double seconds) { return beatsOf(seconds); };

    if (mode_ == domain::PlayMode::pattern)
    {
        pattern_ = transport.auditionedPattern;
        const auto* pattern = wiring_.state.findPattern(pattern_);
        if (pattern == nullptr)
        {
            said_ = tr("Aucun pattern en cours : rien à enregistrer.");
            changed();
            return;
        }
        const auto length = pattern->lengthBeats;
        timing.loopStartBeats = 0.0;
        timing.loopLengthBeats = length;
        // The count-in is the pattern's last bar; the take begins as the loop
        // comes round.
        prerollBeats_ = std::max(0.0, length - bar);
        startBeats_ = length;
    }
    else
    {
        pattern_ = {};
        const auto at = std::floor(std::max(0.0, transport.positionBeats) / bar) * bar;
        startBeats_ = at;
        prerollBeats_ = at >= bar ? at - bar : at;
    }

    const bool counting = countIn_ && !playing && prerollBeats_ < startBeats_;
    if (!counting)
        prerollBeats_ = mode_ == domain::PlayMode::pattern ? 0.0 : startBeats_;
    if (mode_ == domain::PlayMode::pattern && !counting)
        startBeats_ = 0.0;

    startClock_.reset();
    written_ = 0;
    if (!audio_)
    {
        take_ = std::make_unique<domain::live::TakeBuilder>(std::move(timing));

        // What a previous take left in the queue is not this one's.
        domain::live::Event stale;
        while (wiring_.router.popTake(stale))
        {
        }
        wiring_.router.setRecording(true);
    }

    if (onTaking)
        onTaking(true);
    startedTransport_ = !playing;
    if (playing)
    {
        // Recording over a song already playing: it starts now.
        startClock_ = domain::live::now();
    }
    else
    {
        static_cast<void>(wiring_.bus.execute(std::make_unique<domain::TransportSetPosition>(prerollBeats_)));
        static_cast<void>(wiring_.bus.execute(std::make_unique<domain::TransportPlay>()));
    }

    stage_ = counting ? Stage::counting : Stage::recording;
    said_ = tr(counting ? "Décompte…{1}" : "Enregistrement…{1}", monitorAdvice_);
    applyClick();
    startTimer(pollMs);
    juce::Logger::writeToLog(juce::String(audio_ ? juce::String::fromUTF8("jeu: prise audio commencée, ")
                                                 : juce::String::fromUTF8("jeu: prise commencée, ")) +
                             (mode_ == domain::PlayMode::pattern ? "PAT" : "SONG") +
                             (counting ? juce::String::fromUTF8(", une mesure de décompte")
                                       : juce::String::fromUTF8(", sans décompte")) +
                             ", latence de sortie " + juce::String(wiring_.latency() * 1000.0, 1) + " ms");
    changed();
}

void TakeRecorder::stop()
{
    if (stage_ == Stage::idle)
        return;
    poll();
    finish();
}

void TakeRecorder::poll()
{
    if (stage_ == Stage::idle || (take_ == nullptr && !audio_))
        return;

    domain::live::Position position;
    const bool known = wiring_.router.position(position);

    // When the take begins on the input clock: where the song renders the
    // end of the count-in, plus what the card adds before it is heard.
    if (!startClock_ && known && position.playing)
    {
        const auto preroll = secondsOf(prerollBeats_);
        const auto start = secondsOf(startBeats_);
        auto rendered = position.editSeconds;
        // In pattern mode the count-in's bar ends where the loop goes round:
        // a first reading taken after it is a pass further on.
        if (mode_ == domain::PlayMode::pattern && rendered < preroll - 0.05)
            rendered += start;
        if (rendered >= preroll - 0.05)
            startClock_ = position.clock + (start - rendered) + wiring_.latency();
    }

    domain::live::Event event;
    while (!audio_ && wiring_.router.popTake(event))
    {
        if (!startClock_)
            continue; // before the song even started: heard, not written
        const auto anticipation = secondsOf(startBeats_ + anticipationBeats) - secondsOf(startBeats_);
        if (event.seconds < *startClock_ - anticipation)
            continue; // the count-in's
        const auto track = domain::TrackId::parse(wiring_.router.trackOf(event.slot));
        if (!track)
            continue;
        take_->add(event, track.value(), position);
    }

    if (stage_ == Stage::counting && startClock_ && domain::live::now() >= *startClock_)
    {
        stage_ = Stage::recording;
        said_ = tr("Enregistrement…{1}", monitorAdvice_);
        changed();
    }
}

void TakeRecorder::timerCallback()
{
    poll();

    // The song stopped (Space, or the end of the material): the take ends.
    if (stage_ != Stage::idle && !wiring_.state.transport().playing)
        finish();
}

void TakeRecorder::finish()
{
    if (stage_ == Stage::idle)
        return;
    stopTimer();
    if (audio_)
    {
        finishAudio();
        return;
    }
    wiring_.router.setRecording(false);

    const auto at = domain::live::now();
    domain::live::Position position;
    static_cast<void>(wiring_.router.position(position));
    std::vector<domain::live::TakeNote> notes;
    if (take_ != nullptr)
    {
        take_->stop(at, position);
        notes = take_->notes(at, position);
    }
    take_.reset();
    stage_ = Stage::idle;
    if (onTaking)
        onTaking(false);

    domain::live::TakeDestination destination;
    destination.mode = mode_;
    if (mode_ == domain::PlayMode::pattern)
    {
        destination.pattern = pattern_;
    }
    else if (!notes.empty())
    {
        // A pattern of its own, from the bar of its first note to the bar
        // after its last.
        const auto bar = wiring_.state.beatsPerBar();
        double first = notes.front().startBeats;
        double last = first;
        for (const auto& note : notes)
        {
            first = std::min(first, note.startBeats);
            last = std::max(last, note.startBeats + note.lengthBeats);
        }
        destination.pattern = domain::PatternId::generate();
        destination.placement = domain::PlacementId::generate();
        destination.atBeats = std::floor(std::max(0.0, first) / bar) * bar;
        destination.lengthBeats = std::max(bar, std::ceil((last - destination.atBeats) / bar) * bar);
    }

    const domain::live::TakeIds ids{[] { return domain::NoteId::generate(); },
                                    [] { return domain::ClipId::generate(); }};
    auto commands = domain::live::takeCommands(wiring_.state, destination, notes, ids);
    // A take is played by hand: its pattern lasts to its last note, as a
    // written one does.
    ui::patternFit::fitLengths(wiring_.state, commands);
    written_ = static_cast<int>(std::count_if(commands.begin(),
                                              commands.end(),
                                              [](const std::unique_ptr<domain::Command>& command)
                                              { return command->type() == "note.add"; }));
    // The notes written, by row, read from the commands before they go: what « Caler sur la grille » sets.
    ui::LiveHost::WrittenTake take;
    for (const auto& command : commands)
    {
        if (command->type() != "note.add")
            continue;
        const auto payload = command->payload();
        const auto* clip = payload.find("clipId");
        const auto* note = payload.find("id");
        if (clip == nullptr || note == nullptr || !clip->asString() || !note->asString())
            continue;
        const auto row = domain::ClipId::parse(clip->asString().value());
        const auto id = domain::NoteId::parse(note->asString().value());
        if (!row || !id)
            continue;
        auto found = std::find_if(take.rows.begin(),
                                  take.rows.end(),
                                  [&row](const auto& each) { return each.first == row.value(); });
        if (found == take.rows.end())
            found = take.rows.insert(take.rows.end(), {row.value(), {}});
        found->second.push_back(id.value());
    }
    writtenTake_.reset();
    if (commands.empty())
    {
        said_ = tr("Rien de joué : la prise n'écrit rien.");
    }
    else
    {
        domain::GroupOptions group;
        group.label = tr("prise : {1}{1<2| note| notes}", written_);
        if (wiring_.bus.executeGroup(std::move(commands), group).ok())
        {
            said_ = tr("Prise écrite : {1}{1<2| note.| notes.}", written_);
            if (const auto written = wiring_.bus.undoGroup(); written.has_value())
            {
                writtenSaid_ = WrittenSaid{*written, said_};
                take.group = *written;
                writtenTake_ = std::move(take);
            }
        }
        else
        {
            said_ = tr("La prise n'a pas pu être écrite.");
            written_ = 0;
        }
    }
    juce::Logger::writeToLog("jeu: " + juce::String::fromUTF8(said_.c_str()));
    applyClick();
    changed();
}

bool TakeRecorder::startAudio()
{
    const auto inputs = wiring_.audio->inputs();
    auto input = Microphone::defaultFrom(inputs);
    if (input.isEmpty())
    {
        // Only a Bluetooth headset's microphone: said once, then used if the
        // person presses ● again.
        for (const auto& candidate : inputs)
        {
            if (candidate.bluetooth)
            {
                input = candidate.name;
                break;
            }
        }
        if (input.isNotEmpty() && !bluetoothAgreed_)
        {
            bluetoothAgreed_ = true;
            said_ = tr(
                "Le seul micro est celui du casque Bluetooth : pendant la prise, le casque passe en qualité "
                "« appel » et le morceau s'y entend mal. Branche un autre micro, ou appuie de nouveau sur ● "
                "pour enregistrer quand même.");
            return false;
        }
    }

    const auto track = wiring_.armed();
    static_cast<void>(wiring_.takesFolder.createDirectory());
    const auto file = wiring_.takesFolder.getNonexistentChildFile("prise", ".wav");
    juce::String error;
    juce::String notice;
    const auto monitor = wiring_.monitorOutput ? wiring_.monitorOutput() : juce::String{};
    if (!wiring_.audio->open(input, monitor, file, error, notice))
    {
        said_ = tr("La prise audio ne commence pas : {1}", error.toStdString());
        return false;
    }
    if (notice.isNotEmpty())
        juce::Logger::writeToLog("jeu: " + notice);
    audio_ = true;
    monitorAdvice_ =
        monitor.isNotEmpty() && monitorsItself(input)
            ? tr(" Ta carte a son propre retour, sans délai : coupe celui de Proof et active le sien.")
            : "";
    audioTrack_ = track;
    bluetoothAgreed_ = false;
    return true;
}

void TakeRecorder::finishAudio()
{
    auto recorded = wiring_.audio->close();
    audio_ = false;
    monitorAdvice_.clear();
    stage_ = Stage::idle;
    if (onTaking)
        onTaking(false);
    const auto track = std::exchange(audioTrack_, domain::TrackId{});

    const auto done = [this, &recorded](std::string said)
    {
        static_cast<void>(recorded.file.deleteFile());
        said_ = std::move(said);
        juce::Logger::writeToLog("jeu: " + juce::String::fromUTF8(said_.c_str()));
        applyClick();
        changed();
    };

    if (!startClock_ || !recorded.firstClock || recorded.samples <= 0 || recorded.rate <= 0.0)
    {
        done(tr("Rien d'entendu : la prise audio n'écrit rien."));
        return;
    }

    // Where the file's first sample falls in the song: the take began at
    // startBeats_ on the clock's startClock_. Before it, the count-in: cut.
    const auto offset = *recorded.firstClock - *startClock_;
    const auto skip = offset < 0.0 ? static_cast<std::int64_t>(std::llround(-offset * recorded.rate)) : 0;
    const auto atSeconds = secondsOf(startBeats_) + std::max(0.0, offset);
    if (skip >= recorded.samples)
    {
        done(tr("La prise s'est arrêtée avant la fin du décompte : rien à écrire."));
        return;
    }

    auto laid = recorded.file;
    if (skip > 0)
    {
        laid =
            recorded.file.getSiblingFile(tr("{1} coupée.wav", recorded.file.getFileNameWithoutExtension()));
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const std::unique_ptr<juce::AudioFormatReader> reader{formats.createReaderFor(recorded.file)};
        std::unique_ptr<juce::OutputStream> stream = laid.createOutputStream();
        if (reader == nullptr || stream == nullptr)
        {
            done(tr("La prise audio ne se relit pas."));
            return;
        }
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor(
            stream,
            juce::AudioFormatWriterOptions{}
                .withSampleRate(reader->sampleRate)
                .withNumChannels(static_cast<int>(reader->numChannels))
                .withBitsPerSample(32)
                .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
        if (writer == nullptr)
        {
            done(tr("La prise audio ne s'écrit pas."));
            return;
        }
        static_cast<void>(writer->writeFromAudioReader(
            *reader, skip, static_cast<std::int64_t>(reader->lengthInSamples) - skip));
    }

    const auto sample = wiring_.importSample ? wiring_.importSample(laid) : std::nullopt;
    if (laid != recorded.file)
        static_cast<void>(laid.deleteFile());
    if (!sample.has_value())
    {
        done(tr("La prise audio n'a pas pu entrer dans le projet."));
        return;
    }

    const auto* armed = wiring_.state.findTrack(track);
    if (armed == nullptr)
    {
        done(tr("La piste armée a été retirée : la prise n'est pas écrite."));
        return;
    }
    const auto name = armed->name;
    const auto seconds = static_cast<double>(recorded.samples - skip) / recorded.rate;
    std::vector<std::unique_ptr<domain::Command>> commands;
    commands.push_back(std::make_unique<domain::PlaceAudio>(
        domain::AudioClipId::generate(), track, *sample, beatsOf(atSeconds), domain::LaneId{}));
    domain::GroupOptions group;
    group.label = tr("prise audio : {1}", name);
    if (!wiring_.bus.executeGroup(std::move(commands), group).ok())
    {
        done(tr("La prise audio n'a pas pu être écrite."));
        return;
    }
    // A damaged take is said, never only logged.
    const auto ms = [&recorded](std::int64_t samples)
    { return std::to_string(std::llround(1000.0 * static_cast<double>(samples) / recorded.rate)); };
    std::string damage;
    if (recorded.lostSamples > 0)
        damage += tr(" Prise abîmée : {1} ms perdues (le disque était en retard), remplacées par du silence.",
                     ms(recorded.lostSamples));
    if (recorded.missingSamples > 0)
        damage += tr(" Prise abîmée : {1} ms manquent au fichier (le disque n'a pas tout écrit).",
                     ms(recorded.missingSamples));
    done(tr("Prise audio écrite : {1} s sur « {2} ».{3}", domain::written(seconds, 1), name, damage));
    if (const auto written = wiring_.bus.undoGroup(); written.has_value())
        writtenSaid_ = WrittenSaid{*written, said_};
}

std::optional<ui::LiveHost::WrittenTake> TakeRecorder::writtenTake() const
{
    if (!writtenTake_.has_value() || wiring_.bus.undoGroup() != writtenTake_->group)
        return std::nullopt;
    return writtenTake_;
}

std::optional<domain::GroupId> TakeRecorder::writtenTakeGroup() const
{
    if (!writtenTake_.has_value() || wiring_.bus.undoGroup() != writtenTake_->group)
        return std::nullopt;
    return writtenTake_->group;
}

std::string TakeRecorder::said() const
{
    if (writtenSaid_.has_value() && writtenSaid_->said == said_ &&
        wiring_.bus.undoGroup() != writtenSaid_->group)
        return {};
    return said_;
}

std::vector<domain::live::TakeNote> TakeRecorder::notes() const
{
    if (take_ == nullptr || stage_ != Stage::recording)
        return {};
    domain::live::Position position;
    static_cast<void>(wiring_.router.position(position));
    return take_->notes(domain::live::now(), position);
}

void TakeRecorder::setMetronome(bool on)
{
    metronome_ = on;
    applyClick();
    changed();
}

void TakeRecorder::applyClick()
{
    // The count-in always clicks; the take and the song when the metronome
    // is on.
    const bool wanted = metronome_ || stage_ == Stage::counting;
    if (wiring_.edit.clickTrackEnabled.get() != wanted)
        wiring_.edit.clickTrackEnabled = wanted;
}

} // namespace daw::app
