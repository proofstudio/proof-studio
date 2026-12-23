// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/project/ProjectState.h"
#include "daw/ui/DawLookAndFeel.h"
#include "daw/ui/ProgressRing.h"
#include "daw/ui/Skeleton.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/model/MixHost.h"
#include "daw/ui/model/MixSummary.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <vector>

namespace daw::ui
{

// The mix by the AI, in the mixer: what it is doing, then what it
// proposes. In three lines
// at most written from the settings (the levels, the colour, the master), and
// the detail behind a click: one row per group of strips, each with its
// sentences, the words of the brief translated (model/MixSummary.h).
//
// It takes the place of the strips while a mix is running or proposed, the
// way the readiness report did. Nothing here is written to the project: the
// person listens before and after, at equal loudness, unticks the strips
// whose changes they do not want, moves an axis (which decides again without
// measuring again), and keeps or refuses. All of it goes through MixHost.
class MixProposalView final : public juce::Component, private juce::ChangeListener
{
public:
    MixProposalView(MixHost& mix,
                    const domain::ProjectState& state,
                    const Tokens& tokens,
                    DawLookAndFeel& lookAndFeel);
    ~MixProposalView() override;

    MixProposalView(const MixProposalView&) = delete;
    MixProposalView& operator=(const MixProposalView&) = delete;
    MixProposalView(MixProposalView&&) = delete;
    MixProposalView& operator=(MixProposalView&&) = delete;

    void paint(juce::Graphics& g) override;
    void resized() override;

    // For the verification, which clicks what a person clicks.
    [[nodiscard]] int rowCount() const;   // the groups of the detail
    [[nodiscard]] int stripCount() const; // the strips they hold, the master included
    [[nodiscard]] juce::Button* rowToggle(domain::TrackId track) const;
    // The sentences of the detail; nothing while it is closed.
    [[nodiscard]] juce::String shownSentences() const;
    [[nodiscard]] juce::String shownSummary() const; // the three lines, one per line
    [[nodiscard]] juce::Button& detailButton() { return detail_; }

private:
    class Rows;

    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void refresh();
    void rebuildRows();
    // Lays the three lines out at `width`, from `top`, and says how tall they are.
    [[nodiscard]] int placeSummary(int left, int top, int width);
    void chooseReference();
    [[nodiscard]] domain::mix::Axes axesShown() const;

    MixHost& mix_;
    const domain::ProjectState& state_;
    const Tokens& tokens_;
    Skeleton skeleton_{*this, tokens_}; // what a wait will put here
    DawLookAndFeel& lookAndFeel_;

    juce::Label status_;
    double progress_{0.0};
    // Beside the status while it works: measuring and trying fill it, deciding turns it.
    ProgressRing ring_{*this, tokens_};
    juce::Rectangle<int> ringArea_;

    juce::TextButton before_;
    juce::TextButton after_;
    juce::TextButton keep_;
    juce::TextButton reject_;

    juce::Label punchLabel_;
    juce::Slider punch_;
    juce::Label focusLabel_;
    juce::Slider focus_;
    juce::Label widthLabel_;
    juce::Slider width_;

    juce::TextButton reference_;
    juce::Label referenceName_;
    juce::Slider referenceAmount_;
    std::unique_ptr<juce::FileChooser> chooser_;

    // The three lines, painted: a title and its sentence, wrapped.
    struct Line
    {
        juce::String title;
        juce::String said;
        juce::TextLayout layout;
        juce::Rectangle<int> area;
    };
    mixsummary::Summary summary_;
    std::vector<Line> lines_;
    juce::TextButton detail_;
    bool detailOpen_{false};

    juce::Viewport viewport_;
    std::unique_ptr<Rows> rows_;
    const domain::mix::Proposal* shownProposal_{nullptr};
    std::size_t shownChanges_{0};
};

} // namespace daw::ui
