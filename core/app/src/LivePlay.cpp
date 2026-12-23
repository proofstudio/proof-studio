// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "LivePlay.h"

#include "RawKeyboard.h"
#include "daw/ui/Typing.h"

namespace daw::app
{
namespace
{

// How often the message thread looks whether the window is in front. The
// keyboard thread also looks at each key; this is for the keys already down
// when the window goes behind.
constexpr int foregroundLookMs = 100;

} // namespace

LivePlay::LivePlay(domain::live::Router& router,
                   domain::CommandBus& bus,
                   const domain::ProjectState& state,
                   ui::Selection& selection,
                   ui::ProjectObserver& project,
                   tracktion::Edit& edit,
                   std::function<double()> outputLatency,
                   std::function<std::optional<domain::SampleRef>(const juce::File&)> importSample,
                   std::function<juce::String()> outputName,
                   juce::File takesFolder)
    : router_(router)
    , state_(state)
    , selection_(selection)
    , project_(project)
    , keys_(router)
    , raw_(std::make_unique<RawKeyboard>(keys_))
    , outputName_(std::move(outputName))
    , recorder_(
          {router,
           bus,
           state,
           edit,
           std::move(outputLatency),
           [this] { return armed_; },
           &audioTake_,
           [this] { return monitoring_ && outputName_ ? outputName_() : juce::String{}; },
           std::move(importSample),
           takesFolder != juce::File{}
               ? takesFolder
               : juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("DAW IA prises")})
    , midi_(edit.engine, router)
{
    audioTake_.throughEngine(&edit.engine.getDeviceManager().deviceManager);
    selection_.addChangeListener(this);
    project_.addChangeListener(this);
    juce::Desktop::getInstance().addFocusChangeListener(this);
    follow();
    startTimer(foregroundLookMs);
}

LivePlay::~LivePlay()
{
    stopTimer();
    raw_.reset(); // the keyboard thread stops before the keyboard it writes to
    juce::Desktop::getInstance().removeFocusChangeListener(this);
    project_.removeChangeListener(this);
    selection_.removeChangeListener(this);
    static_cast<void>(router_.releaseAll(domain::live::now()));
}

void LivePlay::setArmedTrack(domain::TrackId track)
{
    // A take going on keeps the track it began on.
    if (recorder_.stage() != TakeRecorder::Stage::idle)
        return;
    armed_ = track;
    juce::Logger::writeToLog(juce::String::fromUTF8("jeu: piste armée pour l'audio : ") +
                             (track.isNil() ? juce::String("aucune") : juce::String(track.toString())));
}

void LivePlay::follow()
{
    // A track removed is no longer armed.
    if (!armed_.isNil() && state_.findTrack(armed_) == nullptr &&
        recorder_.stage() == TakeRecorder::Stage::idle)
        armed_ = {};

    const auto chosen = selection_.track();
    const bool exists = !chosen.isNil() && state_.findTrack(chosen) != nullptr;
    const auto wanted = exists ? chosen.toString() : std::string{};
    if (wanted != router_.target())
        router_.setTarget(wanted);
}

void LivePlay::playKey(int pitch, bool down)
{
    keysPlayed_.emplace_back(pitch, down);
    const auto at = domain::live::now();
    if (down)
        static_cast<void>(router_.noteOn(domain::live::Router::screenKeys, 1, pitch, keys_.velocity(), at));
    else
        static_cast<void>(router_.noteOff(domain::live::Router::screenKeys, 1, pitch, at));
}

void LivePlay::setKeyboardPlaying(bool playing)
{
    keys_.setPlaying(playing && keyboardAvailable());
    juce::Logger::writeToLog(
        juce::String("jeu: clavier de l'ordinateur ") +
        (keys_.playing() ? juce::String::fromUTF8("allumé") : juce::String::fromUTF8("éteint")));
}

bool LivePlay::keyboardAvailable() const
{
    return raw_ != nullptr && raw_->running();
}

std::string LivePlay::targetName() const
{
    const auto chosen = router_.target();
    for (const auto& track : state_.tracks())
    {
        if (track.id.toString() == chosen)
            return track.name;
    }
    return {};
}

ui::LiveHost::Recording LivePlay::recording() const
{
    switch (recorder_.stage())
    {
    case TakeRecorder::Stage::counting:
        return Recording::counting;
    case TakeRecorder::Stage::recording:
        return Recording::recording;
    case TakeRecorder::Stage::idle:
        break;
    }
    return Recording::idle;
}

void LivePlay::changeListenerCallback(juce::ChangeBroadcaster*)
{
    follow();
}

void LivePlay::globalFocusChanged(juce::Component* focused)
{
    // In a text field the keys type, always: the copilot, Ctrl+G, renaming, the terminal.
    keys_.setTyping(ui::typesText(focused));
}

void LivePlay::timerCallback()
{
    keys_.setForeground(RawKeyboard::proofInFront());
}

} // namespace daw::app
