// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/flux/Graph.h"
#include "daw/ui/FrameTicker.h"
#include "daw/ui/PanelRegistry.h"
#include "daw/ui/model/FluxHost.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace daw::ui
{

// The audio flux: the way the sound goes through the whole song, drawn
// from the project — states of the sound joined by effects, the outputs and
// the sends to the buses and the master. Each state shows the sound there,
// live: its waveform over the last second or so, and its level. A click on
// an effect opens, under the graph, its before and its after: the two
// waveforms one over the other, and the two spectra.
//
// The graph is computed from ProjectState on every change (flux::graphOf);
// where it is drawn, the zoom and the view, are this window's and nobody
// else's. The navigation is the canvas's: Ctrl+wheel zooms around the
// mouse, the wheel scrolls, the middle button drags, F frames everything.
//
// Only the states on the screen are armed; a hidden window arms nothing.
//
// What a person does in it goes through the commands that exist:
//   - an effect dropped on a link of a chain: plugin.move in its own chain,
//     plugin.remove then plugin.insert, in one group, into another;
// - a right click on a link of a chain, or its « ＋ »,
//     shown on the link under the pointer and always at the end of each
//     chain: an effect inserted there, chosen in the effect picker; a plugin
//     dragged from the browser onto a link: inserted there;
//   - a line drawn from a strip's way out to a bus: track.set_send, -12 dB;
//   - the end of an output dragged onto a bus or the master: track.set_output;
//   - the dot of an effect: plugin.set_bypassed; Del: plugin.remove;
//   - a right click in the empty, or « ＋ Nouvel insert »: a new insert (bus.add);
//   - « Voir dans le flux » from a strip of the mixer: its chain framed.
//
// While the mix by the AI has a proposal ready, the window shows it:
// the graph of the project as the proposal would leave it, what it adds
// drawn dashed, what it changes outlined with its sentences, and the sound
// at each state as the taps of the proposal's copy heard it — measured, not
// simulated. Keeping or refusing stays the mixer's. A smart bus tried in its
// window (BusHost) is shown the same way.
//
// A click on a state listens to it alone, mono, in place of the mix; a
// second click, Escape, or the window hidden gives the song back. Nothing of
// it is written in the project.
class FluxPanel final : public juce::Component, public juce::DragAndDropTarget, private juce::ChangeListener
{
public:
    explicit FluxPanel(const PanelContext& context);
    ~FluxPanel() override;

    FluxPanel(const FluxPanel&) = delete;
    FluxPanel& operator=(const FluxPanel&) = delete;
    FluxPanel(FluxPanel&&) = delete;
    FluxPanel& operator=(FluxPanel&&) = delete;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void visibilityChanged() override;
    void parentHierarchyChanged() override;
    void mouseDown(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;
    void mouseUp(const juce::MouseEvent& event) override;
    void mouseDoubleClick(const juce::MouseEvent& event) override;
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;
    bool keyPressed(const juce::KeyPress& key) override;
    void mouseMove(const juce::MouseEvent& event) override;
    void mouseExit(const juce::MouseEvent& event) override;
    bool isInterestedInDragSource(const SourceDetails& details) override;
    void itemDropped(const SourceDetails& details) override;

    // --- what the window shows, for the verification

    [[nodiscard]] const domain::flux::Graph& graph() const noexcept { return graph_; }
    [[nodiscard]] const std::vector<FluxHost::Place>& armed() const noexcept { return armed_; }
    [[nodiscard]] const std::string& selected() const noexcept { return selected_; }
    [[nodiscard]] float zoom() const noexcept { return zoom_; }

    // Where a node is drawn, in this component; empty when it is not. An
    // effect's dot, inside it.
    [[nodiscard]] juce::Rectangle<float> boundsOf(const std::string& node) const;
    [[nodiscard]] juce::Rectangle<float> dotOf(const std::string& effect) const
    {
        return dotOf(boundsOf(effect));
    }

    // The place a state node reads, if it is a state.
    [[nodiscard]] std::optional<FluxHost::Place> placeOf(const domain::flux::Node& node) const;

    // The samples a state node shows now (the last read), and its level.
    [[nodiscard]] std::vector<float> shownAt(const std::string& node) const;
    [[nodiscard]] double levelAt(const std::string& node) const;

    // The before and the after of the selected effect, as the detail draws
    // them: the two spectra, in dB per band.
    [[nodiscard]] const std::vector<double>& spectrumBefore() const noexcept { return spectrumBefore_; }
    [[nodiscard]] const std::vector<double>& spectrumAfter() const noexcept { return spectrumAfter_; }

    void select(const std::string& node);

    // The wires: a send or an output under the
    // pointer, or chosen by a click, shows a « ✕ » near its arrival; a click
    // on it, Delete on the chosen wire, or « Retirer l'envoi » in its menu
    // takes a send away and brings an output back to the master. Where the
    // « ✕ » of a wire is, empty when not shown, for the verification.
    [[nodiscard]] juce::Rectangle<float> crossOf(const domain::flux::Link& link) const;
    [[nodiscard]] const std::optional<std::pair<std::string, std::string>>& chosenWire() const noexcept
    {
        return wire_;
    }
    // The point a send is pulled from, shown when the pointer is on its fader.
    [[nodiscard]] juce::Rectangle<float> exitOf(const std::string& afterFader) const;
    // A point of a link as it is drawn, a third of the way by default (its
    // middle is a send's knob), where the verification's hand aims.
    [[nodiscard]] juce::Point<int> middleOf(const domain::flux::Link& link, float along = 1.0f / 3.0f) const;

    // The proposal shown, what it adds and what it changes (node ids), and
    // the sentences that say why, for one node.
    [[nodiscard]] bool showingProposal() const noexcept { return proposal_; }
    [[nodiscard]] const std::vector<std::string>& added() const noexcept { return added_; }
    [[nodiscard]] const std::vector<std::string>& changed() const noexcept { return changed_; }
    [[nodiscard]] std::vector<std::string> sentencesAt(const std::string& node) const;

    // The state listened to alone, or none (empty).
    void listenAt(const std::string& node);
    [[nodiscard]] const std::string& listened() const noexcept { return listened_; }

    // The gestures, as the mouse ends them; each says whether a command ran.
    // A link is named by its two ends.
    bool insertOn(const std::string& from, const std::string& to, const domain::PluginRef& ref);
    bool dropEffect(const std::string& effect, const std::string& from, const std::string& to);
    bool sendTo(const std::string& wayOut, const std::string& sum);
    bool outputTo(const std::string& wayOut, const std::string& sum);
    bool toggleBypass(const std::string& effect);
    bool removeSelected();
    bool removeWire(const domain::flux::Link& link);
    [[nodiscard]] const domain::flux::Link* crossAt(juce::Point<float> at) const;
    [[nodiscard]] const domain::flux::Link* wireOf(const std::pair<std::string, std::string>& ends) const;
    void paintCrosses(juce::Graphics& g) const;
    bool addBus();

    // The « ＋ » of a link of a chain, where a click opens the effect picker:
    // drawn on the link under the pointer, and always on the last link of
    // each chain before its fader. Empty when the link has none on screen.
    [[nodiscard]] juce::Rectangle<float> plusOf(const domain::flux::Link& link) const;
    [[nodiscard]] std::vector<const domain::flux::Link*> chainEnds() const;

    // A strip in the flux is turned where it is:
    // its fader node holds its volume and its pan, glided up and down; each
    // send's cable a knob for its level. Empty when not on screen.
    [[nodiscard]] juce::Rectangle<float> volumeOf(const std::string& fader) const;
    [[nodiscard]] juce::Rectangle<float> panOf(const std::string& fader) const;
    [[nodiscard]] juce::Rectangle<float> knobOf(const domain::flux::Link& link) const;

    // Folded: the states between two effects hidden, the
    // chain read in a glance; the before and the after of an effect are still
    // listened to and drawn in its detail. Unfolded by default.
    void setCompact(bool compact);
    [[nodiscard]] bool compact() const noexcept { return compact_; }
    [[nodiscard]] juce::Button& newBusButton() noexcept { return newBus_; }
    // The chain of one strip, framed: « Voir dans le flux ».
    void focusStrip(domain::TrackId strip);

    void frameAll();
    void zoomAround(juce::Point<float> at, float factor);
    void frame(); // one image: what is armed, read, repainted

private:
    struct Shown
    {
        std::string node;
        std::vector<float> samples;
        double levelDb{-100.0};
    };

    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void rebuild();
    void markProposal();
    // The proposal shown, the mix's or a bus's: nothing when neither is.
    [[nodiscard]] const domain::ProjectState* proposedState() const;
    void armVisible();
    void disarm();
    [[nodiscard]] juce::Rectangle<int> graphArea() const;
    [[nodiscard]] juce::Rectangle<int> detailArea() const;
    [[nodiscard]] juce::Point<float> toScreen(juce::Point<float> graphPoint) const;
    [[nodiscard]] juce::Rectangle<float> rawBoundsOf(const domain::flux::Node& node) const;
    [[nodiscard]] const domain::flux::Node* nodeAt(juce::Point<float> at) const;
    [[nodiscard]] juce::Rectangle<float> contentBounds() const;
    [[nodiscard]] const Shown* shownFor(const std::string& node) const;
    [[nodiscard]] std::string neighbour(const std::string& effect, bool before) const;
    [[nodiscard]] juce::Path pathOf(const domain::flux::Link& link) const;
    [[nodiscard]] const domain::flux::Link* linkAt(juce::Point<float> at) const;
    [[nodiscard]] juce::Rectangle<float> dotOf(const juce::Rectangle<float>& bounds) const;
    [[nodiscard]] const domain::flux::Node* stripNode(const std::string& id) const;
    void showLinkMenu(const domain::flux::Link& link);
    void pickFor(const domain::flux::Link& link);
    [[nodiscard]] const domain::flux::Link* plusAt(juce::Point<float> at) const;
    [[nodiscard]] bool showsPlus(const domain::flux::Link& link) const;
    // A link where an effect can go: in the chain of an insert or the master,
    // before its fader. A channel has no effects of its own.
    [[nodiscard]] bool takesEffects(const domain::flux::Link& link) const;
    void paintPluses(juce::Graphics& g) const;
    void showEmptyMenu();

    [[nodiscard]] juce::Font scaled(juce::Font font) const;
    void paintLinks(juce::Graphics& g) const;
    void paintNode(juce::Graphics& g, const domain::flux::Node& node) const;
    void paintWave(juce::Graphics& g,
                   juce::Rectangle<float> area,
                   const std::vector<float>& samples,
                   juce::Colour colour) const;
    void paintDetail(juce::Graphics& g) const;
    void paintSpectrum(juce::Graphics& g,
                       juce::Rectangle<float> area,
                       const std::vector<double>& levels,
                       juce::Colour colour) const;

    const Tokens& tokens_;
    DawLookAndFeel& lookAndFeel_;
    domain::CommandBus& bus_;
    const domain::ProjectState& state_;
    ProjectObserver& project_;
    MixHost& mix_;
    BusHost& buses_;
    PluginHost& plugins_;
    FluxHost& flux_;
    Selection& selection_;
    bool titled_{false};
    std::size_t fluxRequests_{0};
    // The project's revision last read: notes alone change nothing here.
    std::uint64_t projectRead_{0};
    juce::TextButton newBus_;
    std::optional<std::pair<std::string, std::string>> hovered_;     // the link under the pointer
    std::optional<std::pair<std::string, std::string>> wireHovered_; // a send or an output under it
    std::optional<std::pair<std::string, std::string>> wire_;        // the wire chosen by a click
    std::string exitHovered_;                                        // the after-fader state shown

    domain::flux::Graph full_;  // every state, the one the sound is read from
    domain::flux::Graph graph_; // the one drawn: full_, or full_ folded
    bool compact_{false};
    std::vector<FluxHost::Place> armed_;
    std::vector<Shown> shown_;
    std::string selected_;
    std::string listened_;

    bool proposal_{false};
    std::vector<std::string> added_;
    std::vector<std::string> changed_;
    std::vector<std::pair<std::string, std::string>> sentences_; // node, sentence
    std::string pressedState_;                                   // a state pressed: a click on it listens
    std::vector<double> spectrumBefore_;
    std::vector<double> spectrumAfter_;

    float zoom_{1.0f};
    juce::Point<float> origin_; // the graph point at the top left of the graph area
    bool framed_{false};
    bool dragging_{false};
    juce::Point<float> dragStart_;
    juce::Point<float> originAtDrag_;

    // A gesture of the left button: what was pressed, and where the mouse is.
    enum class Pulling
    {
        nothing,
        effect, // an effect node, to a link
        send,   // a strip's way out, to a bus
        output  // the end of an output, to a bus or the master
    };
    Pulling pulling_{Pulling::nothing};

    // A volume, a pan or a send turned: one gesture, one entry of history. Its
    // level, from 0 to 1, where the hand was at the last step, and the drag to
    // the right that crosses its range: a bar's width, a knob's upward travel
    // (knobTurn).
    struct Turn
    {
        enum class What
        {
            volume,
            pan,
            send
        };
        What what{What::volume};
        domain::TrackId strip;
        domain::TrackId bus; // the send's
        double level{0.0};
        domain::GestureId gesture;
        juce::Point<float> last;
        double across{1.0};
    };
    std::optional<Turn> turn_;
    [[nodiscard]] const domain::flux::Link* knobAt(juce::Point<float> at) const;
    void paintKnob(juce::Graphics& g, const domain::flux::Link& link) const;
    std::string pulled_; // the effect node, or the strip's way out
    bool pullMoved_{false};
    juce::Point<float> pullAt_;

    FrameTicker frames_{*this, [this] { frame(); }};
};

} // namespace daw::ui
