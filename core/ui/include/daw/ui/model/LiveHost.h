// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/live/Take.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace daw::ui
{

// Playing live, as a panel is allowed to see it: the mode of the
// computer's keyboard, its octave and velocity, and which track the keys
// play. The router, the input threads and the engine stop at the
// application. A screen setting, never the project's: none of it is
// journalled, undone or saved with the song.
class LiveHost
{
public:
    LiveHost() = default;
    virtual ~LiveHost() = default;
    LiveHost(const LiveHost&) = delete;
    LiveHost& operator=(const LiveHost&) = delete;
    LiveHost(LiveHost&&) = delete;
    LiveHost& operator=(LiveHost&&) = delete;

    // The computer's keyboard plays notes (the transport's button, Ctrl+T).
    [[nodiscard]] virtual bool keyboardPlaying() const = 0;
    virtual void setKeyboardPlaying(bool playing) = 0;

    // Whether this machine can read the keys by their place (Raw Input, on
    // Windows). Without it the mode cannot be turned on, and the button says
    // why.
    [[nodiscard]] virtual bool keyboardAvailable() const = 0;

    // The octave of the bottom row (4: it starts on do3, MIDI 60) and the
    // fixed velocity of the keys, 1 to 127.
    [[nodiscard]] virtual int octave() const = 0;

    // A key of the piano roll held by the mouse: it plays the chosen track's
    // instrument, as a key of a keyboard would, and writes nothing.
    virtual void playKey(int pitch, bool down)
    {
        static_cast<void>(pitch);
        static_cast<void>(down);
    }
    [[nodiscard]] virtual int velocity() const = 0;
    virtual void setVelocity(int velocity) = 0;

    // The name of the track the keys play, empty when none is chosen.
    [[nodiscard]] virtual std::string targetName() const = 0;

    // The MIDI keyboards listened to, by name; all of them play.
    [[nodiscard]] virtual std::vector<std::string> midiInputs() const = 0;

    // --- the take

    enum class Recording
    {
        idle,
        counting, // the bar of count-in: heard, not written
        recording
    };

    [[nodiscard]] virtual Recording recording() const = 0;

    // ● and Ctrl+R: starts a take, or ends it and writes it, one Ctrl+Z.
    virtual void toggleRecording() = 0;

    // The notes of the take so far, not in the project yet: the canvas draws
    // them where they will be written — in the beats of takePattern() in
    // pattern mode, of the song in song mode.
    [[nodiscard]] virtual std::vector<domain::live::TakeNote> takeNotes() const = 0;
    [[nodiscard]] virtual bool takeInSong() const = 0;
    [[nodiscard]] virtual domain::PatternId takePattern() const = 0;

    // What the last take did, or why it did nothing, in French.
    [[nodiscard]] virtual std::string recordingSaid() const = 0;

    // The notes the last take played on the keys wrote, by row, and the group that wrote them:
    // what « Caler sur la grille » sets on the grid while that group is the last of the history.
    struct WrittenTake
    {
        domain::GroupId group;
        std::vector<std::pair<domain::ClipId, std::vector<domain::NoteId>>> rows;
    };
    [[nodiscard]] virtual std::optional<WrittenTake> writtenTake() const { return std::nullopt; }
    // Its group alone, cheap: what the canvas asks at each image.
    [[nodiscard]] virtual std::optional<domain::GroupId> writtenTakeGroup() const
    {
        const auto take = writtenTake();
        return take.has_value() ? std::optional<domain::GroupId>{take->group} : std::nullopt;
    }

    // The line that says what the keys play, when the transport has no room for it: the
    // bar says it where the project's name is. Empty: the name again.
    virtual void sayElsewhere(const std::string& line) { static_cast<void>(line); }

    // --- the audio take

    // The track ● records the microphone on, nil when none: armed by
    // « + Audio » in the rack, or by its menu. A screen setting, like the rest.
    [[nodiscard]] virtual domain::TrackId armedTrack() const = 0;
    virtual void setArmedTrack(domain::TrackId track) = 0;

    // « Retour »: the microphone heard through DAW IA during a take. Off by
    // default: a card's own direct monitoring
    // has no delay.
    [[nodiscard]] virtual bool monitoring() const = 0;
    virtual void setMonitoring(bool on) = 0;

    // Whether the take going on is the microphone's.
    [[nodiscard]] virtual bool recordingAudio() const = 0;

    [[nodiscard]] virtual bool metronome() const = 0;
    virtual void setMetronome(bool on) = 0;
    [[nodiscard]] virtual bool countIn() const = 0;
    virtual void setCountIn(bool on) = 0;
};

} // namespace daw::ui
