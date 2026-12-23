// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "CopilotBridge.h"
#include "MixSession.h"
#include "daw/domain/Value.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/ui/model/SampleHost.h"

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include <functional>
#include <string>
#include <vector>

namespace daw::app
{

// --mix-file <entrée.json> --mix-sortie <sortie.jsonl>: the mix's
// bench, a list of songs mixed one after the
// other on the project the application opened. Each case is built by existing
// commands in one group — a channel per stem, each on an insert of its own as
// a new channel is, its audio placed at the start — or, on a project that is
// already a song, its faders and pans set; then « Mixer », by the model or the
// rules as the entry says, with the inserts measured too. For each case, a
// line: what was measured before and after the trial render, track by track
// and at the master, the proposal, what the guards refused at each round, the
// tokens, the time of each step, the strips before and after, the files the
// entry gives as the song's original mix measured the same way. The proposal
// is refused, the group undone: the next case starts from the same project.
//
// By the terminal's AI (« terminal » in the entry), Proof
// starts nothing: a file « <sortie>.attend » names the case that is ready, the
// bench asks the AI, which measures and proposes through the door, then
// writes « <sortie>.fini »; what the proposal made is recorded there.
//
// Not a verification, as --mix-once is not: it checks nothing, by the model
// it calls the API and costs money, and it never runs in CI.
class MixFile final : private juce::Timer
{
public:
    MixFile(MixSession& mix,
            CopilotBridge* copilot,
            domain::CommandBus& bus,
            const domain::ProjectState& state,
            ui::SampleHost& samples,
            juce::File entry,
            juce::File out,
            std::function<void()> done);
    ~MixFile() override;

    MixFile(const MixFile&) = delete;
    MixFile& operator=(const MixFile&) = delete;
    MixFile(MixFile&&) = delete;
    MixFile& operator=(MixFile&&) = delete;

private:
    struct Stem
    {
        std::string name;
        juce::File file;
        double volumeDb{0.0};
        double pan{0.0};
        std::string role; // empty: the mix guesses it, as it would for the person
    };
    struct Setting // on a project that is a song already: a strip by its name, moved from where it is
    {
        std::string strip;
        double gainDb{0.0};
        double panBy{0.0};
    };
    struct Case
    {
        std::string id;
        std::vector<Stem> stems;
        std::vector<Setting> settings;
        std::vector<juce::File> origins;
        juce::File reference; // « Mixer comme ce morceau »: read into the direction before the mix
        double part{0.5};     // how far towards it, the direction's amount
    };

    void timerCallback() override;
    void finish(const juce::String& why);
    [[nodiscard]] bool prepare();
    [[nodiscard]] bool build(const Case& song);
    void record(bool timedOut);
    [[nodiscard]] static domain::Value strips(const domain::ProjectState& state);

    MixSession& mix_;
    CopilotBridge* copilot_{nullptr};
    domain::CommandBus& bus_;
    const domain::ProjectState& state_;
    ui::SampleHost& samples_;
    std::function<void()> done_;
    juce::File entry_;
    juce::File out_;
    juce::File renders_;

    std::vector<Case> cases_;
    std::size_t next_{0};
    bool model_{false};
    bool terminal_{false};
    bool prepared_{false};

    // The case under way, by the stage it is at and when each began.
    enum class Step
    {
        idle,
        settling, // built: the projection reconciles, the reference is read, before the copy is taken
        mixing,
    };
    Step step_{Step::idle};
    bool referenceAsked_{false};
    double stepAtMs_{0.0};
    double startedAtMs_{0.0};
    ui::MixHost::Stage seen_{ui::MixHost::Stage::idle};
    std::map<std::string, double> stageAtMs_;
    domain::Value channels_; // the case's channels and their inserts, as built
};

} // namespace daw::app
