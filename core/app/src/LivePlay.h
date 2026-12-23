// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "MidiKeyboards.h"
#include "TakeRecorder.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/live/Router.h"
#include "daw/domain/live/TypingKeyboard.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/ui/model/LiveHost.h"
#include "daw/ui/model/ProjectObserver.h"
#include "daw/ui/model/Selection.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace daw::app
{

class RawKeyboard;

// Playing live, on the application's side.
//
// Which track the keys play: the one chosen in the rack, the selection's
// track. None chosen, or the chosen one removed: none, and a key plays
// nothing — the screen says so.
//
// The computer's keyboard: read by the place of each key, on a thread of its
// own (RawKeyboard, Raw Input on Windows), so that a key never waits for the
// message thread, nor for a repaint of the canvas. The message thread only
// says what the keyboard may do: whether the mode is on, whether a text field
// has the focus (then the keys type), whether the window is in front (when
// it goes behind, what the keys hold is released).
class LivePlay final : public ui::LiveHost,
                       private juce::ChangeListener,
                       private juce::FocusChangeListener,
                       private juce::Timer
{
public:
    LivePlay(domain::live::Router& router,
             domain::CommandBus& bus,
             const domain::ProjectState& state,
             ui::Selection& selection,
             ui::ProjectObserver& project,
             tracktion::Edit& edit,
             std::function<double()> outputLatency,
             std::function<std::optional<domain::SampleRef>(const juce::File&)> importSample = {},
             std::function<juce::String()> outputName = {},
             juce::File takesFolder = {});
    ~LivePlay() override;

    LivePlay(const LivePlay&) = delete;
    LivePlay& operator=(const LivePlay&) = delete;
    LivePlay(LivePlay&&) = delete;
    LivePlay& operator=(LivePlay&&) = delete;

    // The track the keys play now, empty when none.
    [[nodiscard]] std::string target() const { return router_.target(); }

    // Reads the selection and the project again. Called on every change of
    // either; a test calls it to act at once.
    void follow();

    // The computer's keyboard, for a verification that presses keys by their
    // scan code without a keyboard: the same entry the keyboard thread uses.
    [[nodiscard]] domain::live::TypingKeyboard& keys() noexcept { return keys_; }

    // The keyboard's reader, which the push-to-talk listens to as well.
    [[nodiscard]] RawKeyboard* rawKeyboard() noexcept { return raw_.get(); }

    // The take, for a verification that reads it as it goes.
    [[nodiscard]] TakeRecorder& recorder() noexcept { return recorder_; }

    // --- ui::LiveHost
    [[nodiscard]] bool keyboardPlaying() const override { return keys_.playing(); }
    void setKeyboardPlaying(bool playing) override;
    [[nodiscard]] bool keyboardAvailable() const override;
    [[nodiscard]] int octave() const override { return keys_.octave(); }
    void playKey(int pitch, bool down) override;
    // The keys of the screen played, in order, for the checks: (pitch, down).
    [[nodiscard]] const std::vector<std::pair<int, bool>>& keysPlayed() const noexcept { return keysPlayed_; }
    [[nodiscard]] int velocity() const override { return keys_.velocity(); }
    void setVelocity(int velocity) override { keys_.setVelocity(velocity); }
    [[nodiscard]] std::string targetName() const override;
    [[nodiscard]] std::vector<std::string> midiInputs() const override { return midi_.names(); }
    [[nodiscard]] Recording recording() const override;
    void toggleRecording() override { recorder_.toggle(); }
    [[nodiscard]] std::vector<domain::live::TakeNote> takeNotes() const override { return recorder_.notes(); }
    [[nodiscard]] bool takeInSong() const override { return recorder_.mode() == domain::PlayMode::song; }
    [[nodiscard]] domain::PatternId takePattern() const override { return recorder_.pattern(); }
    [[nodiscard]] std::string recordingSaid() const override { return recorder_.said(); }
    [[nodiscard]] std::optional<WrittenTake> writtenTake() const override { return recorder_.writtenTake(); }
    [[nodiscard]] std::optional<domain::GroupId> writtenTakeGroup() const override
    {
        return recorder_.writtenTakeGroup();
    }
    void sayElsewhere(const std::string& line) override
    {
        if (onSaidElsewhere)
            onSaidElsewhere(line);
    }
    // Set by the application: the bar's place for the line.
    std::function<void(const std::string&)> onSaidElsewhere;
    [[nodiscard]] domain::TrackId armedTrack() const override { return armed_; }
    void setArmedTrack(domain::TrackId track) override;
    [[nodiscard]] bool monitoring() const override { return monitoring_; }
    void setMonitoring(bool on) override { monitoring_ = on; }
    [[nodiscard]] bool recordingAudio() const override { return recorder_.audio(); }
    // The take's input, for a verification that plays a file into it.
    [[nodiscard]] AudioTake& audioTake() noexcept { return audioTake_; }

    [[nodiscard]] bool metronome() const override { return recorder_.metronome(); }
    void setMetronome(bool on) override { recorder_.setMetronome(on); }
    [[nodiscard]] bool countIn() const override { return recorder_.countIn(); }
    void setCountIn(bool on) override { recorder_.setCountIn(on); }

private:
    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void globalFocusChanged(juce::Component* focused) override;
    void timerCallback() override;

    domain::live::Router& router_;
    const domain::ProjectState& state_;
    std::vector<std::pair<int, bool>> keysPlayed_;
    ui::Selection& selection_;
    ui::ProjectObserver& project_;
    domain::live::TypingKeyboard keys_;
    std::unique_ptr<RawKeyboard> raw_;
    domain::TrackId armed_{};
    bool monitoring_{false};
    std::function<juce::String()> outputName_;
    AudioTake audioTake_;
    TakeRecorder recorder_;
    MidiKeyboards midi_;
};

} // namespace daw::app
