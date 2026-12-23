// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/MidiFiles.h"

#include "daw/domain/Tr.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

namespace daw::engine
{
namespace
{

[[nodiscard]] double ticksOf(double beats)
{
    return std::round(beats * midiTicksPerQuarter);
}

// A text event in UTF-8 when its bytes are, else Latin-1, as older sequencers write it:
// JUCE reads UTF-8 only, and « Mélodie » in Latin-1 came out « M?lodie ».
// shortcut: Windows-1252's 0x80-0x9F (€, curly quotes) read as control codes; upgrade if a file shows them.
[[nodiscard]] std::string textOf(const juce::MidiMessage& message)
{
    const auto* bytes = reinterpret_cast<const char*>(message.getMetaEventData());
    const auto length = static_cast<std::size_t>(message.getMetaEventLength());
    if (juce::CharPointer_UTF8::isValidString(bytes, static_cast<int>(length)))
        return message.getTextFromTextMetaEvent().toStdString();
    juce::String latin;
    for (std::size_t at = 0; at < length; ++at)
        latin +=
            juce::String::charToString(static_cast<juce::juce_wchar>(static_cast<unsigned char>(bytes[at])));
    return latin.toStdString();
}

} // namespace

bool writeMidiFile(const domain::midi::Song& song, const juce::File& file)
{
    juce::MidiFile out;
    out.setTicksPerQuarterNote(midiTicksPerQuarter);

    juce::MidiMessageSequence conductor;
    conductor.addEvent(
        juce::MidiMessage::timeSignatureMetaEvent(song.signature.numerator, song.signature.denominator), 0.0);
    for (const auto& point : song.tempo)
        conductor.addEvent(juce::MidiMessage::tempoMetaEvent(
                               static_cast<int>(std::round(60'000'000.0 / point.beatsPerMinute))),
                           ticksOf(point.startBeats));
    conductor.addEvent(juce::MidiMessage::endOfTrack(), conductor.getEndTime());
    out.addTrack(conductor);

    for (const auto& track : song.tracks)
    {
        juce::MidiMessageSequence sequence;
        sequence.addEvent(juce::MidiMessage::textMetaEvent(3, juce::String::fromUTF8(track.name.c_str())),
                          0.0);
        for (const auto& note : track.notes)
        {
            const auto on = ticksOf(note.startBeats);
            // A note lasts a tick at least: an "on" and an "off" at the same tick would be read as nothing.
            const auto off = std::max(on + 1.0, ticksOf(note.startBeats + note.lengthBeats));
            sequence.addEvent(
                juce::MidiMessage::noteOn(1, note.pitch, static_cast<juce::uint8>(note.velocity)), on);
            sequence.addEvent(juce::MidiMessage::noteOff(1, note.pitch), off);
        }
        sequence.updateMatchedPairs();
        sequence.addEvent(juce::MidiMessage::endOfTrack(), sequence.getEndTime());
        out.addTrack(sequence);
    }

    const auto written = file.getSiblingFile(file.getFileNameWithoutExtension() + ".part.mid");
    auto done = false;
    {
        juce::FileOutputStream stream{written};
        done =
            stream.openedOk() && stream.setPosition(0) && stream.truncate().wasOk() && out.writeTo(stream, 1);
    }
    if (!done)
    {
        static_cast<void>(written.deleteFile()); // closed first: nothing left beside the target
        return false;
    }
    // Written aside then moved: a write that fails halfway never leaves a broken file where the old one was.
    return written.moveFileTo(file);
}

std::optional<domain::midi::Song> readMidiFile(const juce::File& file)
{
    juce::FileInputStream stream{file};
    juce::MidiFile in;
    if (!stream.openedOk() || !in.readFrom(stream))
        return std::nullopt;
    const auto ticks = static_cast<double>(in.getTimeFormat());
    if (ticks <= 0.0)
        return std::nullopt; // SMPTE frames: no beat to read

    domain::midi::Song song;
    juce::MidiMessageSequence tempos;
    in.findAllTempoEvents(tempos);
    for (const auto* event : tempos)
    {
        const auto secondsPerQuarter = event->message.getTempoSecondsPerQuarterNote();
        if (secondsPerQuarter <= 0.0)
            continue;
        const auto beats = event->message.getTimeStamp() / ticks;
        // Within what a project takes: a tempo past it would refuse the whole drop.
        const auto bpm = std::clamp(
            60.0 / secondsPerQuarter, domain::ProjectState::minTempo, domain::ProjectState::maxTempo);
        if (!song.tempo.empty() && std::abs(song.tempo.back().startBeats - beats) < 1e-9)
            song.tempo.back().beatsPerMinute = bpm; // two at one beat: the last one counts
        else
            song.tempo.push_back(domain::TempoPoint{{}, beats, bpm});
    }
    if (song.tempo.empty() || song.tempo.front().startBeats > 0.0)
        song.tempo.insert(song.tempo.begin(), domain::TempoPoint{{}, 0.0, 120.0}); // MIDI's own default

    juce::MidiMessageSequence meters;
    in.findAllTimeSigEvents(meters);
    if (meters.getNumEvents() > 0)
    {
        int numerator = 4;
        int denominator = 4;
        meters.getEventPointer(0)->message.getTimeSignatureInfo(numerator, denominator);
        song.signature = domain::TimeSignature{numerator, denominator};
        if (!song.signature.validate().ok())
            song.signature = domain::TimeSignature{};
    }

    for (int index = 0; index < in.getNumTracks(); ++index)
    {
        juce::MidiMessageSequence sequence{*in.getTrack(index)};
        sequence.updateMatchedPairs();
        std::string name;
        // A track's notes by MIDI channel: a file of type 0 holds every part in one track, one channel each.
        std::map<int, std::vector<domain::Note>> byChannel;
        for (const auto* event : sequence)
        {
            const auto& message = event->message;
            if (message.isTrackNameEvent() && name.empty())
                name = textOf(message);
            if (!message.isNoteOn())
                continue;
            domain::Note note{};
            note.pitch = message.getNoteNumber();
            note.velocity = std::max(1, static_cast<int>(message.getVelocity()));
            note.startBeats = message.getTimeStamp() / ticks;
            const auto end = event->noteOffObject != nullptr ? event->noteOffObject->message.getTimeStamp()
                                                             : message.getTimeStamp() + ticks / 4.0;
            note.lengthBeats = std::max(1.0 / 64.0, (end - message.getTimeStamp()) / ticks);
            byChannel[message.getChannel()].push_back(note);
        }
        for (auto& [channel, notes] : byChannel)
        {
            const auto label = byChannel.size() == 1 ? name
                               : name.empty()        ? tr("Canal {1}", channel)
                                                     : name + " " + std::to_string(channel);
            song.tracks.push_back(domain::midi::Track{label, std::move(notes)});
        }
    }
    return song;
}

} // namespace daw::engine
