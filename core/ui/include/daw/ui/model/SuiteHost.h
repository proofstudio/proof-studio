// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/generation/Continuation.h"
#include "daw/ui/model/SuiteCount.h"

#include <juce_events/juce_events.h>

#include <functional>
#include <memory>
#include <string_view>
#include <utility>

namespace daw::ui
{

// The suite in grey, as the
// canvases share it: the switch (Alt+S), the generator asked, the count of
// suites shown, kept and refused, and the one canvas that shows a suite. A
// state of this machine and of the screen: nothing here is in the project.
// How the switch and the count are kept stops at the application.
class SuiteHost final : public juce::ChangeBroadcaster
{
public:
    [[nodiscard]] bool on() const noexcept { return on_; }
    void setOn(bool on)
    {
        if (on_ == on)
            return;
        on_ = on;
        if (onSwitched)
            onSwitched(on);
        sendChangeMessage(); // both canvases say it
    }

    // Kept back for a while by « Montre-moi », the switch untouched: none comes after a pause,
    // and one shown leaves. The Proof panel's door still opens.
    [[nodiscard]] bool held() const noexcept { return held_; }
    void hold(bool held)
    {
        if (held_ == held)
            return;
        held_ = held;
        sendChangeMessage();
    }

    // What the machine kept, at launch: no callback.
    void load(bool on, suite::Counts counts)
    {
        on_ = on;
        counts_ = std::move(counts);
    }

    void count(std::string_view source, domain::generation::Role role, suite::Outcome outcome)
    {
        suite::add(counts_, suite::keyOf(source, role), outcome);
        if (onCounted)
            onCounted();
    }
    [[nodiscard]] const suite::Counts& counts() const noexcept { return counts_; }

    // The generator a suite asks: the Markov chain on the style model the
    // canvas reads, until the service of notes sets another.
    [[nodiscard]] std::unique_ptr<domain::generation::NoteSource>
    source(std::shared_ptr<const domain::generation::StyleModel> model) const
    {
        if (makeSource)
            return makeSource(std::move(model));
        return std::make_unique<domain::generation::MarkovSource>(std::move(model));
    }
    std::function<std::unique_ptr<domain::generation::NoteSource>(
        std::shared_ptr<const domain::generation::StyleModel>)>
        makeSource;

    // Never two suites at once, in the page's canvas and the big window's.
    [[nodiscard]] bool claim(const void* canvas) noexcept
    {
        if (shower_ != nullptr && shower_ != canvas)
            return false;
        shower_ = canvas;
        return true;
    }
    void release(const void* canvas) noexcept
    {
        if (shower_ == canvas)
            shower_ = nullptr;
    }

    std::function<void(bool)> onSwitched;
    std::function<void()> onCounted;

private:
    bool on_{true};
    bool held_{false};
    suite::Counts counts_;
    const void* shower_{nullptr};
};

} // namespace daw::ui
