// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"
#include "daw/ui/FrameTicker.h"
#include "daw/ui/PanelRegistry.h"
#include "daw/ui/Skeleton.h"
#include "daw/ui/model/Motion.h"
#include "daw/ui/model/TrackColours.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace daw::ui
{

// The channel rack: the instruments of the project, as FL lays them out. The
// pattern being edited is chosen in the transport.
//
// Each row, left to right:
//   M, S              mute and solo
//   volume, pan       dragged up or down; a double-click puts them back
//   → output          where the channel goes; a click lists the master and
//                     the buses
//   name              a click chooses the channel and opens its instrument;
//                     a double-click renames it
//   steps             a sampler channel's steps in the chosen pattern: a click
//                     lights or clears one, a drag paints, the right button
//                     clears; one stroke, one entry
// and under the channels:
//   + Sample          a new channel playing a sample of the machine
//   + Instrument      a new channel on a VST or CLAP instrument, or on the
//                     synth Tracktion ships with
//   + Audio           a channel for a voice, armed
//   drop a sample     on a channel: that channel plays it from now on;
//                     below the channels: a new one
//   double-click      rename it, outside the controls and the steps
//   right-click       rename it, or remove it
//   click a grey name accept the name the channel's preset, sample or notes
// suggest, shown next to a name nobody chose
// The list scrolls by the grammar: the wheel, the middle button
// held, F to bring the chosen channel into view.
// Each is one command or one group: one Ctrl+Z.
//
// The steps were once taken out, so that one place wrote the notes;
// they are back, the decision reopened: lighting
// steps is FL's quickest gesture for drums. They write the same notes the
// canvas shows, through the same commands.
class ChannelRackPanel final : public juce::Component,
                               public juce::DragAndDropTarget,
                               public juce::FileDragAndDropTarget,
                               public juce::TooltipClient,
                               private juce::ChangeListener
{
public:
    explicit ChannelRackPanel(const PanelContext& context);
    ~ChannelRackPanel() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

    void mouseDown(const juce::MouseEvent& event) override;
    void mouseMove(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;
    void mouseUp(const juce::MouseEvent& event) override;
    void mouseDoubleClick(const juce::MouseEvent& event) override;
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;
    bool keyPressed(const juce::KeyPress& key) override;

    // Scrolls the list so that a channel's row is in view, as F does for the
    // chosen one. False when there is no such channel.
    bool frameChannel(domain::TrackId id);

    // How far the list is scrolled, in pixels: what the verification reads.
    [[nodiscard]] int scrolled() const noexcept { return scroll_; }

    // A sample dropped on a channel makes it a sampler channel on that sample;
    // dropped below the channels, it makes a new one. From the browser or from
    // the system, the way FL takes both.
    bool isInterestedInDragSource(const SourceDetails& details) override;
    void itemDropped(const SourceDetails& details) override;
    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

    // Where a channel's row is drawn, and the row under the channels where a
    // drop makes a new one. The verification aims with them.
    [[nodiscard]] juce::Rectangle<int> channelBounds(int row) const;

    // The parts of a channel's row, where the verification aims.
    enum class Part
    {
        mute,
        solo,
        volume,
        pan,
        output,
        name,
        steps
    };
    [[nodiscard]] juce::Rectangle<int> partBounds(int row, Part part) const;

    // What is under the pointer, said: M, S, the volume in dB, the
    // pan, the insert, the name.
    juce::String getTooltip() override;

    // A step of the chosen pattern on a sampler channel's row; empty when it
    // is not shown.
    [[nodiscard]] juce::Rectangle<int> stepBounds(int row, int step) const;
    /// The band over the rows that numbers the first step of each beat; empty without a sampler.
    [[nodiscard]] juce::Rectangle<int> rulerBounds() const;
    /// The channel whose sound just changed: its row is lit once in its colour and says the new
    /// sound, for motion.duration.swap, and the rack scrolls to it. Whoever changed it: a drop, the
    /// browser, « Remplacer ce son », the copilot, Ctrl+Z. Never for several channels at once.
    [[nodiscard]] std::optional<domain::TrackId> swapShown() const;

    // What a channel plays, as its row says it: the sample, the instrument,
    // or the built-in synth.
    [[nodiscard]] juce::String instrumentName(const domain::Track& track) const;
    // « arrêté » when the instrument's host stopped, else nothing.
    [[nodiscard]] std::string stoppedInstrument(const domain::Track& track) const;

    // The menu "+ Instrument" opens, in its order: the piano of Proof, the built-in synth,
    // then the instruments installed here.
    enum InstrumentMenu
    {
        builtInSynthItem = 1,
        rescanItem = 2,
        pianoItem = 3,
        firstPluginItem = 100
    };

    enum ChannelMenu
    {
        renameItem = 1,
        removeItem = 2,
        armItem = 3,
        monitorItem = 4,
        replaceItem = 5 // a sampler channel's, last: the others keep their place
    };

    // The name a channel's own clues suggest, when its name is one nobody
    // chose (« Piste 3 », the plugin's name): what the preset, the sample or
    // the notes say it plays. Empty when there is nothing to suggest.
    // Computed, never stored: the project keeps only the name accepted.
    [[nodiscard]] std::string suggestedName(const domain::Track& track) const;

    // Where that suggestion is drawn, for the row: a click there accepts it.
    [[nodiscard]] juce::Rectangle<int> suggestionBounds(int row) const;

private:
    void changeListenerCallback(juce::ChangeBroadcaster* source) override;

    [[nodiscard]] juce::Rectangle<int> channelArea() const;
    [[nodiscard]] int rowAtY(int y) const; // -1 outside any row
    [[nodiscard]] int contentHeight() const;
    void scrollTo(int offset);

    void paintChannels(juce::Graphics& g, juce::Rectangle<int> area) const;
    void paintEmpty(juce::Graphics& g) const;
    void paintRuler(juce::Graphics& g) const;
    void paintControls(juce::Graphics& g, const domain::Track& track, int row) const;
    // The colours computed once per paint (they read every block of the song).
    void
    paintSteps(juce::Graphics& g, const domain::Track& track, int row, const TrackColours& colours) const;

    // The steps shown: the chosen pattern's, a sixteenth each (the volume, the
    // pan and the output give way when they do not all fit), and the first
    // shown when they do not all fit.
    [[nodiscard]] int stepCount() const;
    [[nodiscard]] int stepsShown(int row) const;
    [[nodiscard]] int firstSamplerRow() const;
    [[nodiscard]] bool stepLit(const domain::Track& track, int step) const;
    void paintStepsAt(int row, juce::Point<int> at);
    void commitSteps();
    void chooseOutput(int row);
    void openInstrument(const domain::Track& track);

    void chooseSample();
    void showInstrumentMenu();
    void addInstrument(const std::optional<domain::PluginRef>& ref);
    void showChannelMenu(int row);
    void renameChannel(int row);
    void dropSample(const juce::File& file, int y);

    const Tokens& tokens_;
    // What a wait will put here; mutable: painted by paintChannels, which is const.
    mutable Skeleton skeleton_{*this, tokens_};
    DawLookAndFeel& lookAndFeel_;
    domain::CommandBus& bus_;
    const domain::ProjectState& state_;
    ProjectObserver& project_;
    Selection& selection_;
    ProofDesk& proof_;
    SampleHost& samples_;
    LiveHost& live_;
    PluginHost& plugins_;

    juce::TextButton addSample_{tr("+ Sample")};
    juce::TextButton addInstrument_{"+ Instrument"};
    // A channel for a voice: made armed, so that ● records
    // the microphone on it.
    juce::TextButton addAudio_{tr("+ Audio")};
    void addAudioChannel();
    std::unique_ptr<juce::FileChooser> chooser_;

    // True in a page window, whose title bar names the panel already.
    bool titled_{false};

    // What each channel played at the last change of the project, to see a sound replaced; and the
    // row lit for it. A state of the screen, never of the project.
    struct Swap
    {
        domain::TrackId track;
        double startMs{0.0};
    };
    void noteSounds();
    std::vector<std::pair<domain::TrackId, std::string>> sounds_;
    bool soundsRead_{false};
    std::optional<Swap> swap_;
    std::unique_ptr<FrameTicker> swapTicker_; // alive only while a row fades: no image at rest

    // The list scrolled, and where a middle-button drag started from: a state
    // of the screen, never of the project.
    int scroll_{0};
    int dragFrom_{0};
    bool middleDragging_{false};

    // A volume or a pan dragged: one gesture, one entry. Its level, from 0 to
    // 1 along the bar, and where the hand was at the last step (knobTurn).
    struct Turn
    {
        domain::TrackId track;
        bool pan{false};
        double level{0.0};
        domain::GestureId gesture;
        juce::Point<float> last;
    };
    std::optional<Turn> turn_;

    // A stroke over the steps, written at the release.
    struct StepStroke
    {
        domain::TrackId track;
        domain::PatternId pattern;
        bool erase{false};
        int last{0};
        std::vector<int> steps;
    };
    std::optional<StepStroke> stroke_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ChannelRackPanel)
};

} // namespace daw::ui
