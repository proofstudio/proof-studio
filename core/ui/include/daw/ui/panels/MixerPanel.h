// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"
#include "daw/ui/FrameTicker.h"
#include "daw/ui/Icons.h"
#include "daw/ui/MiddleDragScroll.h"
#include "daw/ui/PanelRegistry.h"
#include "daw/ui/model/TrackColours.h"
#include "daw/ui/panels/MixProposalView.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace daw::ui
{

// The mixer: one strip per channel, then one per bus, then the master, pinned
// on the right.
//
// A strip is what the domain calls a strip: a fader, a pan, a mute, a solo, its
// inserts, where it goes and what it sends. Every control goes through the bus,
// with a gesture around a drag, so a fader sweep is one Ctrl+Z; nothing here
// holds a value the project does not. The meters beside each fader read the
// engine's taps, thirty times a second.
//
// A fader or a pan with an automation line follows the line while the song
// plays, and the project stopped. The hand wins while it holds the slider;
// released, the slider goes back to the curve. Moving it still writes the
// project's value, which the line covers as long as it has points.
//
// « Mixer » runs the mix by the AI through MixHost: while it measures,
// decides and verifies, and while its proposal waits for the person, the
// proposal takes the place of the strips; the same button cancels a run, and
// keeping or refusing puts the strips back.
class InsertSlots;

class MixerPanel final : public juce::Component, private juce::ChangeListener
{
public:
    explicit MixerPanel(const PanelContext& context);
    ~MixerPanel() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

    // The proposal of the mix by the AI, as it is shown: for the verification.
    [[nodiscard]] const MixProposalView& proposal() const { return *proposal_; }
    [[nodiscard]] MixProposalView& proposal() { return *proposal_; }

    // The strips on screen, channels and buses then the master: for the
    // verification, which clicks their controls.
    [[nodiscard]] std::vector<juce::Component*> strips() const;

    // The effects of a strip as its slots show them, and their gestures:
    // for the verification. Null for a strip not on screen.
    [[nodiscard]] InsertSlots* insertsOf(domain::TrackId strip) const;
    // A strip itself, its name and its slots: for the
    // verification, which right-clicks the name and drops onto the strip.
    [[nodiscard]] juce::Component* stripOf(domain::TrackId strip) const;
    // Scrolls the row so that a strip is in view.
    void showStrip(domain::TrackId strip);

    // What a strip shows: its name, its fader's height, its rows of
    // sends and how many sends « + N envois » says. For the verification.
    struct StripFacts
    {
        juce::String label;
        int faderHeight{0};
        int sendRows{0};
        int moreSends{0};
    };
    [[nodiscard]] std::optional<StripFacts> factsOf(domain::TrackId strip) const;

    // Three views of the same routing: the flux,
    // shown first; the strips; the smart buses, asked for at once.
    enum class View
    {
        flux,
        strips,
        buses
    };
    void showView(View view);
    [[nodiscard]] View view() const noexcept { return view_; }
    [[nodiscard]] bool proposalShown() const noexcept { return proposalShown_; }
    [[nodiscard]] juce::Button& mixButton() noexcept { return mixButton_; }

private:
    class Strip;
    class Meter;
    class Content;

    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void frame();
    void reconcile();
    void readBuses();
    void refresh();

    const Tokens& tokens_;
    DawLookAndFeel& lookAndFeel_;
    domain::CommandBus& bus_;
    const domain::ProjectState& state_;
    ProjectObserver& project_;
    Selection& selection_;
    void dropSample(const juce::File& file, domain::TrackId strip);
    ProofDesk& proof_;
    const TransportClock& clock_;
    MixHost& mix_;
    PluginHost& plugins_;
    SampleHost& samples_;
    LevelSource& levels_;
    bool titled_{false};

    juce::TextButton addBus_;
    juce::TextButton mixButton_;
    juce::Label mixStatus_;
    // The row of strips, which says when it is scrolled: a strip makes its
    // rows of sends when it comes near the view.
    class StripsViewport final : public juce::Viewport
    {
    public:
        std::function<void()> onMoved;
        void visibleAreaChanged(const juce::Rectangle<int>& area) override
        {
            juce::ignoreUnused(area);
            if (onMoved)
                onMoved();
        }
    };
    StripsViewport viewport_;
    void showStripsInView();

    View view_{View::flux};
    // A view chosen while a mix proposal is open: shown, the proposal behind
    // it, back by « Proposition » (Flux and Tranches stayed empty under it).
    bool proposalBehind_{false};
    bool proposalShown_{false};
    MixHost::Stage laidStage_{MixHost::Stage::idle}; // the mix's stage at the last layout
    std::unique_ptr<juce::Component> flux_;
    std::unique_ptr<juce::Component> busPanel_;
    juce::TextButton fluxView_;
    // The flux's chains folded or not, in its view: an icon,
    // its text (« Replier », « Déplier ») the action, its tooltip what it does.
    IconButton foldFlux_{tokens_, Icon::fold, tr("Replier")};
    juce::TextButton stripsView_;
    // « Tranches » is an option of this machine: without it, no button.
    MixerStripsHost& stripsOption_;
    juce::TextButton proposeBuses_;
    BusHost& buses_;
    std::size_t fluxRequests_{0};
    std::size_t pageRequests_{0};
    MiddleDragScroll middleDrag_{viewport_};
    std::unique_ptr<Content> content_;
    std::vector<std::unique_ptr<Strip>> strips_;

    // The colour of each channel, the one of its blocks on the canvas.
    TrackColours colours_;
    std::unique_ptr<Strip> master_;
    std::unique_ptr<MixProposalView> proposal_;

    std::vector<domain::TrackId> shownIds_;
    // The inserts, ids and names, as last read for every strip, and how many
    // times they changed: a strip compares the number, not the list.
    std::vector<std::pair<domain::TrackId, std::string>> busesSeen_;
    std::uint64_t busesRead_{0};

    // Last, so the first to go: no image is asked of a panel being taken
    // apart. One call per image of the screen.
    FrameTicker frames_{*this, [this] { frame(); }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MixerPanel)
};

} // namespace daw::ui
