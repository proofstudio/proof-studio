// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/transcription/Laying.h"

#include <juce_events/juce_events.h>

#include <string>

namespace daw::ui
{

// What a panel is allowed to know of the stem separator.
//
// A separation runs in another process for minutes; installing the models
// the first time, the cache, laying the stems: none of that belongs in a
// panel. The panel asks to separate an audio clip, shows a stage and a
// progress, and can cancel — cancel() returns at once. The same shape as
// MixHost, for the same reason.
class StemHost : public juce::ChangeBroadcaster
{
public:
    enum class Stage
    {
        idle,
        installing, // the models' environment, the first time only
        separating, // progress() moves
        failed      // why in status()
    };

    // best: the best model this build knows, HTDemucs, a song's length and a
    // half on a laptop; fast: Spleeter, a sixth of it, the readings' model.
    enum class Quality
    {
        best,
        fast
    };

    StemHost() = default;
    ~StemHost() override = default;
    StemHost(const StemHost&) = delete;
    StemHost& operator=(const StemHost&) = delete;
    StemHost(StemHost&&) = delete;
    StemHost& operator=(StemHost&&) = delete;

    [[nodiscard]] virtual Stage stage() const = 0;
    [[nodiscard]] virtual double progress() const = 0;    // 0..1
    [[nodiscard]] virtual std::string status() const = 0; // French, one line

    // Separates an audio clip of the project: its stems take its place, on
    // tracks of their own, in one group of the history. Returns at once.
    virtual void separate(domain::AudioClipId clip, Quality quality) = 0;

    // Ends the separation in flight. Returns at once; nothing is written.
    virtual void cancel() = 0;

    // The stems of the last separation, written when it ended, still to keep
    // or refuse (the Proof panel's card): refusing undoes their group
    // when it is still the last thing done, else says why it stays.
    [[nodiscard]] virtual bool laid() const { return false; }
    // The channels laid and not kept yet: the key of the song leaves them out.
    [[nodiscard]] virtual std::vector<domain::TrackId> unkeptTracks() const { return {}; }
    // A row of notes and its lyrics, sung (the door « Chanter »): a clip of audio on a track of
    // its own, at `startBeats`, in one group of the history, kept or refused as the stems are. Returns at
    // once; cancel() ends it.
    virtual void sing(domain::ClipId /*row*/, double /*startBeats*/) {}
    // Whether the door is there at all: a setting of the machine, off by default.
    [[nodiscard]] virtual bool sings() const { return false; }
    // The song of the last phrase sung, laid and still to keep or refuse.
    [[nodiscard]] virtual bool laidSong() const { return false; }
    // The group of what was laid and is still to keep or refuse, as text; empty when none (a door that adopts
    // it).
    [[nodiscard]] virtual std::string laidGroup() const { return {}; }
    // Where the next phrase is sung: with the remote model when Proof holds the RunPod key and the
    // singer's folder names its endpoint, else a draft on this machine. And where the laid one was.
    [[nodiscard]] virtual bool singsRemotely() const { return false; }
    [[nodiscard]] virtual bool laidRemotely() const { return false; }
    virtual void keep() {}
    [[nodiscard]] virtual std::string refuse() { return {}; }

    // « En faire des notes »: the clip separated (its stems kept in the cache, never laid) and
    // its stems of `role` transcribed — a stem Proof laid is transcribed as it is —, the notes written on a
    // new channel in one group, then kept or refused as the stems are. Returns at once.
    virtual void transcribe(domain::AudioClipId /*clip*/, domain::transcription::Role /*role*/) {}
    // Whether what laid() waits on is notes, not stems.
    [[nodiscard]] virtual bool laidNotes() const { return false; }
};

} // namespace daw::ui
