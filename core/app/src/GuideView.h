// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Result.h"
#include "daw/domain/Value.h"
#include "daw/domain/command/BusObserver.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/ui/model/Guide.h"
#include "daw/ui/model/Motion.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace daw::ui
{
class FrameTicker;
class MixHost;
class SuiteHost;
class TitleBarView;
class Tokens;
class Typography;
class VoiceHost;
class WorkspaceView;
} // namespace daw::ui

namespace daw::app
{

// « Montre-moi » on the screen.
//
// A ring around the real control and a card beside it, over the whole window,
// taking no click and no key but Échap. It waits for the step's effect, as the
// application already sees it: a command of the person's through the bus, a page
// in front, a state of the screen. Nothing here writes into the project, opens a
// page or moves a view: the person does it, Proof shows and sees.
//
// A layout host (hygiene rule 2): it reads where the target is on the screen and
// places the card; the panels only say where a target is inside themselves.
class GuideView final : public juce::Component,
                        private domain::BusObserver,
                        private juce::Timer,
                        private juce::FocusChangeListener,
                        private juce::KeyListener
{
public:
    struct Wiring
    {
        const ui::Tokens& tokens;
        const ui::Typography& type;
        domain::CommandBus& bus;
        const domain::ProjectState& state;
        ui::WorkspaceView& workspace;
        ui::TitleBarView& titleBar;
        ui::MixHost& mix;
        ui::VoiceHost& voice;
        // A line of the DAW's own in the Proof panel's conversation.
        std::function<void(std::string)> say;
        // The steps, as pastilles under a lead, and the one reached (the count once all are
        // done).
        std::function<void(std::string, std::vector<std::string>)> steps;
        std::function<void(std::size_t)> reached;
        // What comes after a plan done to its end, on a card that stays; none: a guide starts, it leaves.
        std::function<void(ui::guide::Offer)> offer;
        ui::SuiteHost& suite;
    };

    explicit GuideView(Wiring wiring);
    ~GuideView() override;

    GuideView(const GuideView&) = delete;
    GuideView& operator=(const GuideView&) = delete;
    GuideView(GuideView&&) = delete;
    GuideView& operator=(GuideView&&) = delete;

    // From the copilot (guide.show): {"steps": [{"target", "subject", "phrase"}], "plan"}. Each step
    // is checked against the table and the project; a step that does not hold is said, in French,
    // for the copilot to correct, and nothing starts.
    [[nodiscard]] domain::Result<domain::Value> show(const domain::Value& arguments);

    // Without a model: a route written by hand, else F1's nearest line and three others said in
    // the conversation. False, and nothing shown, when nothing is near.
    bool showFromWords(const std::string& request);

    // A plan written by hand, from its first step.
    void start(ui::guide::Plan plan, bool tell = true);

    // « reprends »: the guide Échap stopped, from its first step not yet done. False: none.
    bool resume();

    // Stops the guide; `why` goes to the conversation. Nothing when none runs.
    void stop(const std::string& why);

    // The targets as the copilot reads them, to choose among: id, what it is, its F1 gesture.
    [[nodiscard]] static domain::Value catalogue();

    // --- for the checks
    [[nodiscard]] bool running() const noexcept { return plan_.has_value(); }
    // How long the ring takes to be traced: none when the animations are reduced.
    [[nodiscard]] double ringTraceMs() const noexcept { return traced_.durationMs; }
    [[nodiscard]] bool resumable() const noexcept { return paused_.has_value(); }
    [[nodiscard]] std::size_t stepIndex() const noexcept { return index_; }
    [[nodiscard]] std::size_t stepCount() const noexcept { return plan_ ? plan_->steps.size() : 0; }
    // In this view; empty when not shown.
    [[nodiscard]] juce::Rectangle<int> ringArea() const noexcept { return ring_; }
    [[nodiscard]] juce::Rectangle<int> cardArea() const noexcept { return card_; }
    [[nodiscard]] const std::string& cardTitle() const noexcept { return title_; }
    [[nodiscard]] const std::string& cardLine() const noexcept { return line_; }
    [[nodiscard]] const std::string& cardGesture() const noexcept { return gesture_; }

    void paint(juce::Graphics& g) override;
    void resized() override;
    using juce::Component::keyPressed; // the listener's is the one this view answers

private:
    enum class Mode
    {
        step,     // the target lit, the step said
        page,     // its page is closed: « Fenêtres » lit
        hidden,   // its page is open, the target out of sight
        other,    // the person did something else
        gone,     // its subject was removed
        done,     // the step seen done, the next one coming
        finished, // the last one done
    };

    // --- domain::BusObserver
    void onExecuted(const domain::Receipt& receipt) override;
    void onUndone(const domain::Receipt& receipt) override;

    // --- juce::Timer: the states, the target's place, the pointer over the card
    void timerCallback() override;

    // --- Échap, wherever the keys are
    void globalFocusChanged(juce::Component* focused) override;
    bool keyPressed(const juce::KeyPress& key, juce::Component* origin) override;
    void listen(juce::Component* component);
    void unlisten();

    void enter(std::size_t index);
    void refresh();
    void done();
    void say(std::string text) const;
    void setCard(Mode mode, std::string title, std::string line, std::string gesture);
    void setRing(std::optional<juce::Rectangle<int>> area);

    [[nodiscard]] const ui::guide::Target& target() const;
    [[nodiscard]] juce::String subject() const;
    // Whether a command of the step's type touches the step's subject.
    [[nodiscard]] bool onSubject(const ui::guide::Target& step, const domain::Receipt& receipt) const;
    [[nodiscard]] juce::Component* panel(std::string_view place) const;
    [[nodiscard]] bool shown(std::string_view place) const;
    // Whether, at this point of this view, another page lies over the page that holds `holder`.
    [[nodiscard]] bool under(juce::Component& holder, juce::Point<int> at) const;
    [[nodiscard]] std::optional<juce::Rectangle<int>>
    spotOf(const ui::guide::Target& target, const juce::String& subject, bool& inMore) const;
    [[nodiscard]] bool stateOf(const ui::guide::Target& target, const juce::String& subject) const;
    [[nodiscard]] std::string defaultSubject(const ui::guide::Target& target) const;
    [[nodiscard]] bool exists(ui::guide::Subject kind, const std::string& name) const;
    [[nodiscard]] juce::Rectangle<int> cardFor(juce::Rectangle<int> ring) const;

    Wiring wiring_;
    domain::ObserverToken observer_{};

    std::optional<ui::guide::Plan> plan_;
    std::optional<ui::guide::Plan> paused_;
    std::size_t index_{0};
    std::size_t pausedAt_{0};
    Mode mode_{Mode::step};
    double doneAtMs_{0.0};
    std::string added_;             // the channel the person added during the guide, for « $nouveau »
    std::vector<std::string> seen_; // the subjects this guide has seen: one never there is not « plus là »

    std::string meta_;
    std::string title_;
    std::string line_;
    std::string gesture_;
    juce::Rectangle<int> ring_;
    juce::Rectangle<int> card_;
    juce::Rectangle<int> pointerAt_; // the card's arrow, towards the ring
    bool faded_{false};

    ui::Glide traced_{1.0, 1.0, 0.0, 0.0};
    std::unique_ptr<ui::FrameTicker> ticker_;

    juce::WeakReference<juce::Component> listened_;
    juce::WeakReference<juce::Component> top_;
};

} // namespace daw::app
