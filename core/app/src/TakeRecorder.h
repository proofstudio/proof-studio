// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "AudioTake.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/live/Router.h"
#include "daw/domain/live/Take.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/ui/model/LiveHost.h"

#include <juce_events/juce_events.h>
#include <tracktion_engine/tracktion_engine.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace daw::app
{

// Recording what is played, on the message thread.
//
// ● (or Ctrl+R) starts a take: a bar of count-in with the click, then what
// the keys play is kept, and the notes are seen coming into the canvas
// without being in the project yet. ● again, or Space, ends it: the take is
// written in one group (domain::live::takeCommands), one Ctrl+Z.
//
// Where: in pattern mode, the auditioned pattern, which loops — each pass
// adds to the last; in song mode, a pattern of its own laid at the bar where
// the take began. When: where each note was heard — the card's output
// latency taken back. The count-in starts the song a bar before (in pattern
// mode, on the pattern's last bar); at the very start of a song there is no
// bar before, and the count-in is skipped: the domain refuses a playhead
// before zero.
//
// An audio take: with a track armed, ● records the
// microphone instead of the keys (AudioTake). Always on the song — an audio
// clip lives on the timeline, not in a pattern: in pattern mode ● goes to
// song mode first. The count-in and the click are the same. On stop the file
// is lined up with the beat that was heard when its first sample reached the
// microphone, trimmed of the count-in, imported into the project and laid as
// a clip of the armed track at the bar where the take began: one group, one
// Ctrl+Z, no verb of its own (audio.place).
//
// The metronome is Tracktion's click: a property of the Edit that does not
// come from the project — it is a setting of
// the screen, like the mode of the keyboard.
class TakeRecorder final : private juce::Timer
{
public:
    enum class Stage
    {
        idle,
        counting, // the bar before: heard, not written
        recording
    };

    struct Wiring
    {
        domain::live::Router& router;
        domain::CommandBus& bus;
        const domain::ProjectState& state;
        tracktion::Edit& edit;
        // The output latency of the card, in seconds, its buffer included;
        // the engine's in the application, a known one in a verification.
        std::function<double()> latency;

        // The audio take: the track armed (nil: none), the take's input, the
        // output « Retour » is heard on (empty: off), what imports a file into
        // the project, and where takes are written before.
        std::function<domain::TrackId()> armed{};
        AudioTake* audio{nullptr};
        std::function<juce::String()> monitorOutput{};
        std::function<std::optional<domain::SampleRef>(const juce::File&)> importSample{};
        juce::File takesFolder{};
    };

    explicit TakeRecorder(Wiring wiring);
    ~TakeRecorder() override;

    TakeRecorder(const TakeRecorder&) = delete;
    TakeRecorder& operator=(const TakeRecorder&) = delete;
    TakeRecorder(TakeRecorder&&) = delete;
    TakeRecorder& operator=(TakeRecorder&&) = delete;

    // Starts a take, or ends the one going on.
    void toggle();
    void start();
    void stop();

    [[nodiscard]] Stage stage() const noexcept { return stage_; }
    // Whether the take going on is the microphone's.
    [[nodiscard]] bool audio() const noexcept { return audio_; }

    // The notes of the take so far, for the canvas: by track, in the beats of
    // the pattern written into (pattern mode) or of the song (song mode).
    [[nodiscard]] std::vector<domain::live::TakeNote> notes() const;
    [[nodiscard]] domain::PlayMode mode() const noexcept { return mode_; }
    [[nodiscard]] domain::PatternId pattern() const noexcept { return pattern_; }

    // What the last take wrote, or why it wrote nothing, in French. A written
    // take is said while its group is the last one done: undone, or followed by
    // another gesture, it is no longer said.
    [[nodiscard]] std::string said() const;

    // How many notes the last take wrote.
    [[nodiscard]] int written() const noexcept { return written_; }

    // The notes of the last take played on the keys, while its group is the last done.
    [[nodiscard]] std::optional<ui::LiveHost::WrittenTake> writtenTake() const;
    [[nodiscard]] std::optional<domain::GroupId> writtenTakeGroup() const;

    // The click, during takes and their count-in, or always.
    void setMetronome(bool on);
    [[nodiscard]] bool metronome() const noexcept { return metronome_; }

    // A bar of count-in before a take, or none.
    void setCountIn(bool on) noexcept { countIn_ = on; }
    [[nodiscard]] bool countIn() const noexcept { return countIn_; }

    // Told when the stage changes, or a take is written.
    std::function<void()> onChanged;

    // True from the moment a take starts the transport until it ends: the
    // song must not come back to its start under a take.
    std::function<void(bool)> onTaking;

    // Reads the router now rather than at the next tick.
    void poll();

private:
    void timerCallback() override;
    void finish();
    bool startAudio();
    void finishAudio();
    void applyClick();
    void changed();
    [[nodiscard]] double secondsOf(double beats) const;
    [[nodiscard]] double beatsOf(double seconds) const;

    Wiring wiring_;
    Stage stage_{Stage::idle};
    domain::PlayMode mode_{domain::PlayMode::pattern};
    domain::PatternId pattern_{};
    std::unique_ptr<domain::live::TakeBuilder> take_;

    // The take begins when what is heard reaches this beat (the end of the
    // count-in); the input clock's instant of it, once known.
    double startBeats_{0.0};
    double prerollBeats_{0.0};
    std::optional<double> startClock_;
    bool startedTransport_{false};

    // The audio take going on, its track, and whether the person agreed to a
    // Bluetooth headset's microphone (the second ●).
    bool audio_{false};
    domain::TrackId audioTrack_{};
    bool bluetoothAgreed_{false};
    // « Ta carte a son propre retour… »: said with the take's sentence while its monitoring is on such a
    // card.
    std::string monitorAdvice_;

    bool metronome_{false};
    bool countIn_{true};
    std::string said_;
    // The sentence of the last written take and its group: said_ while it is
    // still that sentence, whatever path set said_ since.
    struct WrittenSaid
    {
        domain::GroupId group;
        std::string said;
    };
    std::optional<WrittenSaid> writtenSaid_;
    std::optional<ui::LiveHost::WrittenTake> writtenTake_;
    int written_{0};
};

} // namespace daw::app
