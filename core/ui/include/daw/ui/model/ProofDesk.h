// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/model/ProofActions.h"

#include <juce_events/juce_events.h>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace daw::ui
{

// What the Proof panel shares with the places it acts on:
// what was chosen last, the trial the canvas shows, and what was kept
// on this machine. Like Selection, a state of the screen: nothing here is in
// the project, nothing is undone.
//
// The canvas, the rack and the mixer say what is chosen; the panel reads it.
// A rework is tried where its notes are, in the canvas: the panel asks the
// canvas attached here, and the canvas says back what it shows.
class ProofDesk final : public juce::ChangeBroadcaster
{
public:
    // The canvas of the main window (the big roll window's does not attach).
    class Canvas
    {
    public:
        virtual ~Canvas() = default;
        // Shows the action in grey where it would write. Why not, in French;
        // empty when it is shown.
        virtual std::string tryOut(proof::Action action) = 0;
        virtual void shift(int delta) = 0;
        virtual void listen() = 0;
        virtual void keep() = 0;
        virtual void refuse() = 0;
        // « Avant » / « Après » of a trial written at once (« Humaniser »).
        virtual void beforeAfter(bool after) = 0;
        // « Ton premier beat », the card of an empty project: the canvas's departure.
        virtual void startFirstBeat() = 0;
    };

    // The trial the canvas shows, as the panel's card says it.
    struct Trial
    {
        bool open{false};
        proof::Action action{proof::Action::variation};
        std::string sentence;
        int rank{0};
        int drawn{0};
        bool listening{false};
        bool after{false}; // « Humaniser »: the notes as humanized are in the project

        friend bool operator==(const Trial& lhs, const Trial& rhs) = default;
    };

    // Every click or key that chooses counts, the same thing chosen again
    // too: the panel brings its buttons back on it.
    [[nodiscard]] const proof::Focus& focus() const noexcept { return focus_; }
    [[nodiscard]] std::size_t choices() const noexcept { return choices_; }
    void setFocus(const proof::Focus& focus)
    {
        focus_ = focus;
        ++choices_;
        sendChangeMessage();
    }

    [[nodiscard]] const Trial& trial() const noexcept { return trial_; }
    void setTrial(const Trial& trial)
    {
        if (trial == trial_)
            return;
        trial_ = trial;
        sendChangeMessage();
    }

    [[nodiscard]] Canvas* canvas() const noexcept { return canvas_; }
    void attach(Canvas* canvas) noexcept { canvas_ = canvas; }
    // The trial is shown by that canvas only: it goes with it, nothing written.
    void detach(const Canvas* canvas)
    {
        if (canvas_ != canvas)
            return;
        canvas_ = nullptr;
        setTrial({});
    }

    // A page the panel opens for an action with choices (« kit », « buses »:
    // the Mixer on its view of the buses). Counted, like the flux of
    // Selection, so that asking again brings the page back.
    void showPage(std::string page)
    {
        page_ = std::move(page);
        ++pageRequests_;
        sendChangeMessage();
    }
    [[nodiscard]] const std::string& page() const noexcept { return page_; }
    [[nodiscard]] std::size_t pageRequests() const noexcept { return pageRequests_; }

    // An action asked from elsewhere on what is chosen (« Remplacer ce son »
    // from the rack's right click): the panel takes it once, and its
    // page comes to the front.
    void ask(proof::Action action)
    {
        asked_ = action;
        showPage("copilot");
    }
    [[nodiscard]] std::optional<proof::Action> takeAsked() noexcept
    {
        return std::exchange(asked_, std::nullopt);
    }

    // F4: the panel's terminal in front, given the keys, its shell started. Counted, like the
    // pages asked.
    void askTerminal()
    {
        ++terminalRequests_;
        sendChangeMessage();
    }
    [[nodiscard]] std::size_t terminalRequests() const noexcept { return terminalRequests_; }

    // A phrase said aloud, or written in the window of Ctrl+G (« Demander à ton
    // IA »): the panel lays it once in the field of the person's AI, and its page comes to the front.
    void lay(std::string phrase)
    {
        phrase_ = std::move(phrase);
        showPage("copilot");
    }
    [[nodiscard]] std::string takePhrase() noexcept { return std::exchange(phrase_, {}); }

    // What was kept, by action: the order of the reworks. The
    // application loads it from this machine's settings and writes each count.
    [[nodiscard]] const proof::Kept& kept() const noexcept { return kept_; }
    void load(proof::Kept kept) { kept_ = std::move(kept); }
    void count(std::string_view key)
    {
        const auto times = ++kept_[std::string{key}];
        if (onCounted)
            onCounted(std::string{key}, times);
        sendChangeMessage();
    }
    std::function<void(const std::string& key, int times)> onCounted;

private:
    proof::Focus focus_;
    std::size_t choices_{0};
    Trial trial_;
    Canvas* canvas_{nullptr};
    proof::Kept kept_;
    std::string page_;
    std::size_t pageRequests_{0};
    std::optional<proof::Action> asked_;
    std::string phrase_;
    std::size_t terminalRequests_{0};
};

} // namespace daw::ui
