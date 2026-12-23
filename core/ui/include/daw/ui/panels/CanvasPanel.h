// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/direction/Direction.h"
#include "daw/domain/generation/Harmony.h"
#include "daw/domain/humanize/Humanize.h"
#include "daw/domain/midi/Midi.h"
#include "daw/ui/FrameTicker.h"
#include "daw/ui/PanelRegistry.h"
#include "daw/ui/model/CanvasBands.h"
#include "daw/ui/model/GhostProposal.h"
#include "daw/ui/model/Magnet.h"
#include "daw/ui/model/Motion.h"
#include "daw/ui/model/PatternPreviews.h"
#include "daw/ui/model/PromptReader.h"
#include "daw/ui/model/ProofDesk.h"
#include "daw/ui/model/RollScale.h"
#include "daw/ui/model/RollScaleHost.h"
#include "daw/ui/model/ToolRow.h"
#include "daw/ui/model/TrackColours.h"
#include "daw/ui/model/TransformProposal.h"
#include "daw/ui/model/ZoneProposal.h"
#include "daw/ui/panels/GenerationPanel.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace daw::ui
{

// The playlist: the arrangement, on free lines the way FL Studio has them,
// then one lane per automation line.
// A line is the project's (domain::Lane): the user names it, orders it and
// files any block on it — a placement or an audio clip. It sounds of nothing:
// what a block plays is its pattern's tracks or its clip's track, whatever
// line it is on. Under the last line, one more, empty and unnamed: dropping or
// laying something there creates the line in the same history entry.
//
// The gestures are FL Studio's:
//   click on a line            lays a pattern there, at the bar: the one the
//                              line was made for, else the one being edited
//   drop a sample              a new track and an audio.place, on the line
//                              under the pointer, at the bar
//   drag a block               the whole selection moves, sideways and from
//                              line to line, one history entry
//   right-click a block        removes it, or the whole selection
//   Ctrl + drag on empty       selects every block the rectangle touches
//   Ctrl + click               adds a block to the selection, or takes it out
// (Ctrl + Shift + click, the gesture, too)
//   Ctrl+C, Ctrl+V             copies the selection, pastes it at the playhead,
//                              each block on the line it was copied from
//   Ctrl+B                     duplicates the selection right after itself,
//                              on the same lines
//   Delete                     removes the selection
//   drag a line's name         moves the line, its blocks with it
//   double-click a line's name renames it; right-click: rename, insert,
//                              remove, and the pattern the line was made for
// Placing and moving snap to the bar; Shift snaps to the beat.
//
// The view, which is this screen's and never the project's:
//   wheel                      scrolls the lanes
//   Shift + wheel              scrolls the timeline (a trackpad's sideways
//                              swipe does too)
//   Ctrl + wheel               zooms the timeline around the pointer
//   F, Shift+F                 frames the selected blocks; shows the song
//   middle button + drag       drags the view on both axes
//   the two scroll bars        what they always do
// At rest the whole song fits the width, as it did before there was a zoom —
// but never narrower than a readable bar: past that, the timeline scrolls.
// Zooming out stops there. In song mode, while playing, the view turns the
// page when the playhead leaves it.
//
// There is no resize. A pattern's length belongs to the pattern, and an audio
// clip lasts as long as its sample.
//
// Under the ruler, as soon as the tempo changes past the origin, the tempo
// lane: FL's tempo automation, drawn as the step line it is. Its gestures are
// described in CanvasTempoLane.cpp.
//
// Then one lane per automation line, strip by strip: the same grammar as the
// tempo lane, described in CanvasAutomationLane.cpp.
//
// Alt + drag over several lines draws a zone of generation: one prompt,
// a part per line in the role the line's name or content says, heard before it
// is written and written as one history entry. Described in CanvasZone.cpp.
//
// The canvas is this panel built with `canvas`: the same lines, the same
// blocks, the same gestures, and a zoom that goes on into the notes. Each line
// unfolds into one band per track its blocks play (CanvasBands); as the zoom
// grows, the grid of each band fades in and the notes of a block take their
// colour, and past the threshold they can be grabbed where they are drawn,
// with the piano roll's gestures. Editing a note edits the pattern: every other
// block of the same pattern is lit while the hand is on one. Described in
// CanvasPanelNotes.cpp.
class CanvasPanel final : public juce::Component,
                          public juce::TooltipClient,
                          public juce::DragAndDropTarget,
                          public juce::FileDragAndDropTarget,
                          private juce::ChangeListener,
                          private juce::ScrollBar::Listener,
                          private ProofDesk::Canvas
{
public:
    explicit CanvasPanel(const PanelContext& context);
    ~CanvasPanel() override;

    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;
    void resized() override;

    void mouseDown(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;
    void mouseUp(const juce::MouseEvent& event) override;
    void mouseDoubleClick(const juce::MouseEvent& event) override;
    void mouseMove(const juce::MouseEvent& event) override;
    void mouseExit(const juce::MouseEvent& event) override;
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;
    bool keyPressed(const juce::KeyPress& key) override;

    // A sample from the browser, or a file from the system.
    bool isInterestedInDragSource(const SourceDetails& details) override;
    void itemDropped(const SourceDetails& details) override;
    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

    // What reads a .mid dropped on the canvas: the application's (engine::readMidiFile), given
    // once; without one, a .mid is not taken.
    using MidiReader = std::function<std::optional<domain::midi::Song>(const juce::File&)>;
    static void setMidiReader(MidiReader reader);
    // What « Exporter ce pattern en MIDI… » calls: the application's export, which asks where.
    using MidiExporter = std::function<void(domain::PatternId)>;
    static void setMidiExporter(MidiExporter exporter);

    // One block of the playlist: a placement of a pattern, or an audio clip.
    struct Item
    {
        bool audio{false};
        std::string id;

        friend bool operator==(const Item& lhs, const Item& rhs)
        {
            return lhs.audio == rhs.audio && lhs.id == rhs.id;
        }
    };

    // What is selected, in the order it was selected. Read by the scripted
    // verification, which checks what a Ctrl + drag caught.
    [[nodiscard]] const std::vector<Item>& selected() const noexcept { return selected_; }
    // Where a laid block is drawn; empty when it is not.
    [[nodiscard]] juce::Rectangle<int> blockArea(domain::PlacementId placement) const;
    // Whether a block follows another of its pattern end to end, its name said once by the first.
    [[nodiscard]] bool blockFollows(domain::PlacementId placement) const;

    // Where a beat of a lane is drawn now, scrolled and zoomed as the view is,
    // and the area blocks are drawn in. The verification aims its clicks with
    // them, and scrolls with the wheel when a target is out of sight.
    [[nodiscard]] juce::Point<int> pointFor(int lane, double beats) const;
    [[nodiscard]] juce::Rectangle<int> timelineArea() const { return gridArea(); }
    // The ruler, where the verification's hand drags the playhead and the loop.
    [[nodiscard]] juce::Rectangle<int> rulerBounds() const { return rulerArea(); }

    // The view: pixels per beat, and the first beat on the left. The wheel
    // zooms over the ruler, or with Ctrl anywhere; the middle button held
    // down drags the view on both axes. The ruler is read by the verification.
    [[nodiscard]] juce::Rectangle<int> ruler() const { return rulerArea(); }

    // « Arranger comme la référence », in the header: the
    // button while there are sections to follow, then « Garder » and
    // « Refuser » while the arrangement is heard. Empty when not shown.
    [[nodiscard]] juce::Rectangle<int> arrangeButton() const;
    [[nodiscard]] juce::Rectangle<int> arrangeKeepButton() const;
    [[nodiscard]] juce::Rectangle<int> arrangeRefuseButton() const;
    [[nodiscard]] bool rulerShowsSections() const { return rulerHovered_ && !referenceSections_.empty(); }
    [[nodiscard]] int firstLane() const { return firstLanePixel(); }
    [[nodiscard]] double beatWidth() const;
    [[nodiscard]] double firstBeat() const;

    // How many pattern previews were built since the panel was made: one per
    // pattern and per change of its notes, never per repaint and never per
    // placement. Read by the verification.
    [[nodiscard]] std::size_t previewBuilds() const noexcept { return previews_.builds(); }

    // The tempo lane, empty while the tempo is not automated, and where a
    // tempo change at that beat and that tempo is drawn. The verification
    // aims with them.
    [[nodiscard]] juce::Rectangle<int> tempoLane() const { return tempoLaneArea(); }
    [[nodiscard]] juce::Point<int> tempoPointFor(double beats, double bpm) const;

    // The lane of an automation line, and where a value at a beat is drawn
    // in it. Nothing for a line the playlist does not show. The verification
    // aims with them.
    [[nodiscard]] std::optional<int> laneOfAutomation(domain::AutomationLineId line) const;
    [[nodiscard]] std::optional<juce::Point<int>>
    automationPointFor(domain::AutomationLineId line, double beats, double value) const;

    // The line the last request to see one named: its lane is lit.
    [[nodiscard]] domain::AutomationLineId shownAutomation() const noexcept { return shownAutomation_; }

    // --- the tools of FL (CanvasTools.cpp), read by the
    // verification: which one the hand holds, and where its button is.
    enum class Tool
    {
        draw,   // P: a click lays the pattern of the selector
        paint,  // B: a drag lays it end to end
        slice,  // C: a click cuts a block in two
        select, // E: a drag picks blocks
    };
    [[nodiscard]] Tool tool() const noexcept { return tool_; }
    // What the bar of tools says after them, for the verification.
    [[nodiscard]] const juce::String& toolHint() const noexcept { return toolHint_; }
    // The name of what a click of the pencil lays: a pattern or a sample.
    [[nodiscard]] juce::String brushName() const;
    [[nodiscard]] juce::Rectangle<int> toolArea(std::size_t index) const;

    // --- the zone of generation (CanvasZone.cpp), read by the verification
    [[nodiscard]] bool hasZone() const noexcept { return zone_.has_value(); }
    [[nodiscard]] juce::Rectangle<int> zoneDoor() const { return zonePill(); }
    [[nodiscard]] const ZoneProposal* zoneProposal() const noexcept
    {
        return zoneProposal_.has_value() ? &*zoneProposal_ : nullptr;
    }
    [[nodiscard]] GenerationPanel& generationBar() noexcept { return bar_; }

    // Opens the window on the zone drawn; Ctrl+G does the same.
    void openZonePrompt();

    // Alt + right-click on a block of a pattern, "Rendre unique": the block
    // plays a copy of its pattern from now on, the others are unchanged.
    // One history entry. Called by the verification too.
    void makeBlockUnique(domain::PlacementId placement);

    // Alt + right click on an audio clip: « Séparer en stems », « En faire des notes ». A plain
    // right click still removes, as it has. Opened by the verification too: Windows gives Alt from
    // the real keyboard, which its hand cannot press; the menu is then chosen by its keys.
    void showAudioClipMenu(domain::AudioClipId clip);

    // How many times the blocks and lanes the paint reads were built: read by
    // the verification, which proves a scroll builds nothing.
    [[nodiscard]] std::size_t contentBuilds() const noexcept { return contentBuilds_; }

    // How many times the playhead was moved on screen: compared by the
    // verification with the images the display showed meanwhile.
    [[nodiscard]] std::size_t playheadMoves() const noexcept { return playheadMoves_; }

    // Where the playhead is drawn: one bar across the canvas in song mode;
    // in pattern mode, one in each block of the pattern that plays, where
    // the loop is in it. Empty when it is nowhere in sight.
    [[nodiscard]] std::vector<juce::Rectangle<int>> playheadBars() const;

    // --- the canvas (CanvasPanelNotes.cpp), read by the verification

    // Whether the notes can be grabbed at this zoom.
    [[nodiscard]] bool notesGrabbable() const;

    // The piano roll of a channel, unfolded in its band: at
    // the scale of notes a double-click in a band opens it, tall rows and a
    // keyboard; notes are written only there. Escape, or a double-click off
    // the bands, folds it and gives the view back. It
    // is as tall as the canvas allows, the wheel moving its pitches over the
    // 128, the other channels of the pattern in grey, a key clicked sounding.
    [[nodiscard]] bool rollOpen() const noexcept { return roll_.has_value(); }

    // The scale the roll lights: the Direction's key
    // by default, none, or one of twenty-four chosen in the roll's « Gamme »
    // menu. A setting of this machine; the project never holds it.
    enum ScaleMenu
    {
        directionItem = 1,
        noneItem = 2,
        firstScaleItem = 3 // then the twenty-four, major from do, then minor
    };
    [[nodiscard]] const rollScale::Choice& scaleChoice() const noexcept { return scale_; }
    // The scale to light now, for the roll's channel: none on a sample channel.
    [[nodiscard]] std::optional<domain::generation::Key> effectiveScale() const;
    // Where the « Gamme » button is, in this panel; empty with no roll unfolded.
    [[nodiscard]] std::optional<juce::Rectangle<int>> scaleButtonBounds() const;

    // The « Canal » menu of the unfolded roll, FL's « Target channel »:
    // every channel of the rack, ticked when it has notes in the pattern
    // being edited, the roll's own in the accent. Opened from the roll's bar, in
    // the row of tools: the roll's channel by name, a chevron, and « Gamme ».
    [[nodiscard]] std::optional<juce::Rectangle<int>> channelButtonBounds() const;
    // The channels the menu lists, in its order: the rack's.
    [[nodiscard]] std::vector<domain::TrackId> rollChannels() const;
    // Whether a channel has notes in the pattern being edited: its tick.
    [[nodiscard]] bool rollChannelPlays(domain::TrackId track) const;
    // The notes of the pattern's other channels under the roll's, FL's ghosts:
    // Alt+V shows or hides them.
    [[nodiscard]] static bool ghostsShown() noexcept { return ghostsShown_; }
    void chooseScale(const rollScale::Choice& choice);
    // The x of the unfolded roll's keyboard, its keys' middle: for the checks.
    [[nodiscard]] int rollKeysX() const;
    // The height of the unfolded roll's rows: Ctrl and the wheel on its keyboard
    // set it, kept on the machine.
    [[nodiscard]] int rollRowHeight() const noexcept { return rollRow_; }
    // The height the roll's rows are drawn at, tighter than rollRowHeight when the band has no room for an
    // octave of them; 0 without a roll unfolded.
    [[nodiscard]] int rollRowDrawn() const;
    // The tallest row the band shows as chosen, an octave of it in the room: the wheel and the
    // grip grow the rows up to it, never higher. rollRowMax without a roll unfolded.
    [[nodiscard]] int rollRowMost() const;
    // Where « + Nouvelle ligne » says its words. The verification reads them.
    [[nodiscard]] juce::Rectangle<int> freshLineBounds() const { return freshLineArea(); }
    // The bar on the right: the lines of the canvas, or the pitches while a roll is shown. Read by the
    // verification, which takes its thumb by the hand.
    [[nodiscard]] juce::Rectangle<int> rightBarBounds() const { return vertical_.getBounds(); }
    [[nodiscard]] juce::Range<double> rightBarShown() const { return vertical_.getCurrentRange(); }
    [[nodiscard]] double rightBarLength() const { return vertical_.getMaximumRangeLimit(); }
    // The grip of the rows' height, at the end of the ruler: nothing while no roll is shown. The
    // verification aims with it.
    [[nodiscard]] std::optional<juce::Rectangle<int>> rowGripBounds() const;
    [[nodiscard]] domain::TrackId rollTrack() const noexcept
    {
        return roll_.has_value() ? roll_->track : domain::TrackId{};
    }
    // « Montre-moi » (CanvasGuide.cpp): where a target of the guide is drawn, by the spot
    // its table names (ui::guide::Target::spot) and the name the screen gives its subject; nothing
    // when it is not on the canvas. Whether a state a step waits for is there; guideMark() keeps
    // what « zoomed » is counted from.
    [[nodiscard]] std::optional<juce::Rectangle<int>> guideSpot(std::string_view spot,
                                                                const juce::String& subject) const;
    [[nodiscard]] bool guideState(std::string_view state, const juce::String& subject) const;
    void guideMark() { guideZoom_ = beatWidth(); }
    // While it teaches the first melody: the song playing never turns the unfolded roll's page
    // off the notes being written. guideRoom() shows its block and as much after it: where a suite comes.
    void guideStay(bool stay);
    void guideRoom();
    // The line a guide names: by its label, else the line of a block of that pattern.
    [[nodiscard]] std::optional<int> guideLane(const juce::String& subject) const;
    // The line the unfolded roll is on, nil with none: by identifier, as the roll holds it.
    [[nodiscard]] domain::LaneId rollLane() const noexcept
    {
        return roll_.has_value() ? roll_->lane : domain::LaneId{};
    }
    void closeRoll();

    // The big window of the piano roll: the same
    // canvas in a window of its own, the roll in one place at a time. `giveRoll`
    // folds the roll and says what it was; `takeRoll` unfolds the one handed.
    // The canvas of the Toile page docks with the host; the window's does not.
    [[nodiscard]] std::optional<RollHandover> giveRoll();
    void takeRoll(const RollHandover& roll);
    [[nodiscard]] bool inWindow() const noexcept { return inWindow_; }
    // « Détacher », an icon at the end of the row of tools over the unfolded roll,
    // on the Toile page only. Nothing when it is not on screen.
    [[nodiscard]] std::optional<juce::Rectangle<int>> detachButtonBounds() const;

    // The three departures of an empty project (CanvasDepartures.cpp):
    // « Partir d'un morceau que j'aime », « Partir d'un kit », « Page blanche ».
    [[nodiscard]] bool departuresShown() const;
    // A file dropped while they are shown is a song to start from from this
    // length on, a sample below it; a
    // file whose length cannot be read is a song, as before.
    static constexpr double shortestSongSeconds = 10.0;
    [[nodiscard]] juce::Button& departureButton(std::size_t which) noexcept { return departures_[which]; }
    [[nodiscard]] std::size_t departureCount() const noexcept { return departures_.size(); }
    [[nodiscard]] juce::TextEditor& beatField() noexcept { return beatField_; }
    // A canvas too short for the departures' card in one column (the smallest window):
    // its buttons on two columns, the air tighter, the drop sentence silent.
    [[nodiscard]] bool departuresFolded() const;
    [[nodiscard]] int departuresGap() const;
    // « Ouvrir un projet… », under the departures: Fichier > Ouvrir's dialog.
    [[nodiscard]] juce::Button& openProjectButton() noexcept { return openProject_; }
    // For a check: the bar under the timeline, moved as a hand moves it.
    [[nodiscard]] juce::ScrollBar& horizontalBar() noexcept { return horizontal_; }
    [[nodiscard]] bool scrollBarsShown() const noexcept
    {
        return horizontal_.isVisible() || vertical_.isVisible();
    }
    // For a check: the song the next chooser gives, without the chooser.
    void chooseSongForCheck(const juce::File& song) { songForCheck_ = song; }

    // The pitches the unfolded roll shows, lowest and highest; where a key of
    // it is drawn. Nothing when it is folded or out of sight.
    [[nodiscard]] std::optional<std::pair<int, int>> rollPitches() const;
    [[nodiscard]] std::optional<juce::Point<int>> rollKey(int pitch) const;
    // Where the unfolded roll's parts are, in this panel's pixels, for the
    // measure: its rows in sight, a row's height, the keyboard, the
    // column left of the grid (the keyboard in it), the velocity strip (empty
    // without one). Nothing when it is folded or out of sight.
    struct RollParts
    {
        juce::Rectangle<int> rows;
        double row{0.0};
        juce::Rectangle<int> keys;
        juce::Rectangle<int> column;
        juce::Rectangle<int> velocity;
    };
    [[nodiscard]] std::optional<RollParts> rollParts() const;
    // The unfolded roll's velocities: their height, from metric.canvas.rollVelocityMin to half
    // the roll's room, kept on the machine (roll.velocity); and the band along their top edge that the
    // hand pulls to change it. Nothing when it is not on screen.
    [[nodiscard]] int rollVelocityHeight() const;
    [[nodiscard]] std::optional<juce::Rectangle<int>> velocityEdge() const;

    // Where a note of a block is drawn; where a click lands on a beat of the
    // pattern and a pitch, in the band of a track, in a block. Nothing when
    // the block, the band or the note is not on the canvas.
    [[nodiscard]] std::optional<juce::Rectangle<int>> noteBoundsIn(domain::PlacementId placement,
                                                                   domain::NoteId note) const;
    [[nodiscard]] std::optional<juce::Point<int>>
    notePointIn(domain::PlacementId placement, domain::TrackId track, double beats, int pitch) const;

    // The pattern of the selector, as the verification finds it:
    // the canvas always shows the song, so the pattern is shown when a
    // block of it is laid, and the block aimed at is its first laying. Until
    // then the transport on PAT showed the pattern alone, at the origin.
    [[nodiscard]] bool showsPattern() const { return !patternBlock().isNil(); }
    [[nodiscard]] domain::PlacementId patternBlock() const;
    // The blocks drawn: in PAT as in SONG, every laying and every clip.
    [[nodiscard]] std::size_t blockCount() const { return content().blocks.size(); }
    [[nodiscard]] int lanesShown() const { return freeLaneCount(); }
    // The light of a line, as FL's: a click silences the line, a right click leaves
    // it alone to play. Empty where it is not shown: under an unfolded roll, on a thin strip.
    [[nodiscard]] juce::Rectangle<int> laneLedBounds(int lane) const;
    // The clip a drop just laid: scrolled to and ringed once, for motion.duration.swap.
    [[nodiscard]] std::optional<domain::AudioClipId> dropShown() const { return dropShown_; }

    // The « + piste » band of a line, where the verification clicks.
    [[nodiscard]] std::optional<juce::Rectangle<int>> addBandIn(domain::PlacementId placement) const;
    // A channel's band in a block, a strip of the stack or the roll: what the verification measures.
    [[nodiscard]] std::optional<juce::Rectangle<int>> bandIn(domain::PlacementId placement,
                                                             domain::TrackId track) const;
    // The folded stack over the roll, read by the verification: its rows in sight, the channels it counts
    // out of sight, where its counter is.
    [[nodiscard]] int pileRowsShown() const;
    [[nodiscard]] int pileRowsHidden() const;
    [[nodiscard]] juce::Rectangle<int> pileCounter() const;
    // The height of a line, as drawn: 18 px beside an unfolded roll.
    [[nodiscard]] int lineHeight(int lane) const { return laneHeightOf(lane); }

    // The generation in a band, read by the verification: the grey notes
    // shown, and the zone they are for.
    [[nodiscard]] std::size_t ghostCount() const
    {
        return bandGen_.has_value() ? bandGen_->ghosts.size() : 0;
    }
    [[nodiscard]] bool bandGenerationOpen() const noexcept { return bandGen_.has_value(); }
    [[nodiscard]] std::vector<domain::generation::GhostNote> ghostNotes() const
    {
        return bandGen_.has_value() ? bandGen_->ghosts : std::vector<domain::generation::GhostNote>{};
    }
    [[nodiscard]] std::optional<std::pair<double, double>> bandZone() const
    {
        const auto target = bandGen_.has_value() ? std::optional<BandTarget>{bandGen_->where} : bandRange_;
        if (!target.has_value())
            return std::nullopt;
        return std::make_pair(target->fromBeats, target->toBeats);
    }
    [[nodiscard]] bool proposing() const { return bandProposing(); }

    // The suite in grey (CanvasSuite.cpp), as the verification reads it: the notes
    // shown, their range in the pattern, the variant, and why the last pause showed none.
    static constexpr int suitePauseMs = 1500;
    [[nodiscard]] bool suiteShown() const noexcept { return suite_.has_value() && !suite_->drawn.empty(); }
    [[nodiscard]] bool suiteWaiting() const noexcept { return suiteWait_.has_value(); }
    [[nodiscard]] std::vector<domain::generation::GhostNote> suiteNotes() const;
    [[nodiscard]] std::optional<domain::generation::SuiteRange> suiteRange() const;
    [[nodiscard]] int suiteRank() const noexcept { return suite_.has_value() ? suite_->rank : 0; }
    // Who answered the suite shown: « markov », or the service's model.
    [[nodiscard]] std::string suiteSource() const
    {
        return suiteShown() ? suite_->sources[static_cast<std::size_t>(suite_->rank)] : std::string{};
    }
    [[nodiscard]] const std::string& suiteRefusal() const noexcept { return suiteRefusal_; }
    // What the roll says where the suite would come, until the next gesture; empty when nothing.
    [[nodiscard]] juce::String suiteSaid() const
    {
        return suiteSaid_.has_value() ? suiteSaid_->text : juce::String{};
    }
    [[nodiscard]] bool listeningToSuite() const noexcept { return listeningSuite_; }
    // From the hand let go to the suite shown, in ms, as the canvas measured the last one.
    [[nodiscard]] double suiteWaitedMs() const noexcept { return suiteShownAtMs_ - suiteArmedAtMs_; }
    // How many suites came in by their sweep, and whether the grey of a kept one is leaving.
    [[nodiscard]] int suiteSweeps() const noexcept { return suiteSweeps_; }
    [[nodiscard]] bool suiteGreyLeaving() const noexcept { return suiteGrey_.has_value(); }
    // « Suite · Alt+S », a chip in the row of tools after « Gamme »: a click switches it.
    [[nodiscard]] std::optional<juce::Rectangle<int>> suiteSwitchBounds() const;
    [[nodiscard]] const GhostProposal* proposal() const noexcept
    {
        return bandGen_.has_value() && bandGen_->proposal.has_value() ? &*bandGen_->proposal : nullptr;
    }
    // Notes of the zone reworked rather than new ones: open when the
    // zone held notes at the prompt.
    [[nodiscard]] const TransformProposal* rework() const noexcept
    {
        return bandGen_.has_value() && bandGen_->rework.has_value() ? &*bandGen_->rework : nullptr;
    }
    [[nodiscard]] juce::TextEditor& promptField() noexcept { return bar_.field(); }
    [[nodiscard]] bool generationOpen() const noexcept { return bar_.isVisible(); }
    [[nodiscard]] bool listeningToProposal() const noexcept { return listeningHere_; }
    [[nodiscard]] int variantRank() const noexcept;
    // The sentence under the grey notes, in a musician's words; the technical
    // line, shown folded under « Détails ».
    [[nodiscard]] juce::String proposalSentence() const;
    [[nodiscard]] juce::String proposalLine() const;
    // How long the last variant took to draw, and building the style at the
    // last prompt: the project counted, mixed with the others and the base.
    [[nodiscard]] double lastGenerationMs() const noexcept;
    [[nodiscard]] double lastStyleMs() const noexcept { return lastStyleMs_; }

    // The pattern under the hand, whose other blocks are lit.
    [[nodiscard]] domain::PatternId litPattern() const noexcept { return hoveredPattern_; }

    // The notes picked on the canvas, in the order they were picked: by a
    // click, Ctrl + click, or a Ctrl + drag band at the scale of notes.
    // A note is picked once, through the block it was caught in, and lit in
    // every block of its pattern.
    struct PickedNote
    {
        domain::PlacementId placement{};
        domain::ClipId clip{};
        domain::NoteId note{};
    };
    [[nodiscard]] const std::vector<PickedNote>& pickedNotes() const noexcept { return pickedNotes_; }
    // The magnets, for a check: their button where the hand aims, the key chosen.
    [[nodiscard]] std::optional<juce::Rectangle<int>> magnetButtonBounds() const;
    // « … » of a narrow row, for a check: where the hand aims, none when the row has the room.
    // What the last « Arranger comme la référence » said when it laid nothing, for a check.
    [[nodiscard]] const std::string& arrangeSaid() const noexcept { return arrangeSaid_; }
    [[nodiscard]] std::optional<juce::Rectangle<int>> moreButtonBounds() const
    {
        const auto area = canvasMoreArea();
        return area.isEmpty() ? std::nullopt : std::optional<juce::Rectangle<int>>{area};
    }
    [[nodiscard]] std::string_view magnetKey(bool roll) const noexcept
    {
        return roll ? rollMagnet_ : canvasMagnet_;
    }

    // « Humaniser avec Proof »: the trial of the picked notes, heard at once, kept or
    // refused. Its controls, at the right of the canvas's header: the feel, the amount, « Avant » or
    // « Après », « Garder », « Refuser ». Empty when no trial is open.
    [[nodiscard]] bool humanizing() const noexcept { return humanize_.has_value(); }
    [[nodiscard]] juce::Rectangle<int> humanizeFeelButton() const;
    [[nodiscard]] juce::Rectangle<int> humanizeAmountButton() const;
    [[nodiscard]] juce::Rectangle<int> humanizeToggleButton() const;
    [[nodiscard]] juce::Rectangle<int> humanizeKeepButton() const;
    [[nodiscard]] juce::Rectangle<int> humanizeRefuseButton() const;
    void startHumanize();

    // « Caler sur la grille »: under a take played on
    // the keys, while its group is the last of the history, at the right of the row of tools. A click sets
    // its notes on the roll's magnet in one entry of its own; « Laisser » takes the offer away, writing
    // nothing. Empty when nothing is offered.
    [[nodiscard]] juce::Rectangle<int> takeGridButton() const;
    [[nodiscard]] juce::Rectangle<int> takeLeaveButton() const;
    // Ctrl+L: the lyrics of the picked notes, typed as one line
    // and written under them, one syllable per note in the order of time.
    void editLyrics();

    // The velocity strip under the band of the chosen track, in a block: where
    // the verification draws a stroke. Nothing when it is not on screen.
    [[nodiscard]] std::optional<juce::Rectangle<int>> velocityStripIn(domain::PlacementId placement) const;
    // Where the stem of a note of that block reaches at a velocity, in the
    // strip: where a click sets it.
    [[nodiscard]] std::optional<juce::Point<int>>
    velocityPointIn(domain::PlacementId placement, domain::NoteId note, int velocity) const;

    // F with the pointer on a block: the view frames it at the scale of notes.
    // Shift+F: the whole song again.
    void frameBlock(domain::PlacementId placement);

    // A double-click on a block opens its pattern (as FL): the
    // roll of the given channel, else of the first of the rack with notes in
    // the block, framed on them. False when there is nothing to open.
    bool openBlock(domain::PlacementId placement, std::optional<domain::TrackId> track = std::nullopt);
    void showWholeSong();

    // The wheel's zoom, around a point, on both axes on the canvas.
    // Glides on the fluid pace when asked; the verification asks for none.
    void zoomAround(juce::Point<int> anchor, double factor, bool glides = false);

    // How long the last repaint of the whole panel took, in milliseconds.
    [[nodiscard]] double lastPaintMs() const noexcept { return lastPaintMs_; }
    [[nodiscard]] std::size_t bandBuilds() const noexcept { return bands_.builds(); }
    [[nodiscard]] std::size_t imageBuilds() const noexcept { return imageBuilds_; }

private:
    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void scrollBarMoved(juce::ScrollBar* bar, double newRangeStart) override;
    void frame();

    // --- lanes
    //
    // The lines of the project first, in their order; then the empty one that
    // makes a new line; then, strip by strip, the automation lanes. A lane
    // below freeLaneCount() is a line of the project.
    struct Lane
    {
        enum class Kind
        {
            line,
            fresh,
            automation
        };

        Kind kind{Kind::line};
        domain::LaneId id{};
        domain::TrackId track{};
        domain::AutomationLineId line{};
    };
    [[nodiscard]] const std::vector<Lane>& lanes() const;
    [[nodiscard]] int freeLaneCount() const;
    [[nodiscard]] int laneCount() const;

    // What a line is called on screen: its name, or, unnamed, what it was
    // made for — its pattern or its track, or its rank.
    [[nodiscard]] juce::String laneLabel(const domain::Lane& lane, int rank) const;

    // --- geometry
    [[nodiscard]] juce::Rectangle<int> bodyArea() const;   // above the generation window
    [[nodiscard]] juce::Rectangle<int> headerArea() const; // the lane names
    // The column of the lane names; under an unfolded roll, its keyboard's alone.
    [[nodiscard]] int columnWidth() const;
    // The row of tools and the ruler, lower under an unfolded roll.
    [[nodiscard]] int toolRowHeight() const;
    [[nodiscard]] int rulerHeight() const;
    // True while the roll is unfolded at this zoom, as the layout reads it: rollShown() asks the
    // layout back (the zoom is counted from the grid's width), so it is kept, by resized() and
    // setView(). Zoomed out with a roll kept, the song's column comes back.
    bool rollColumn_{false};
    void fitColumn();
    void refitColumn(); // resized() when it changed
    // « + Nouvelle ligne »: its button, in the column; under an unfolded roll its words spill over its
    // line's empty row, the column being the keyboard's.
    [[nodiscard]] juce::Rectangle<int> freshLineArea() const;
    [[nodiscard]] juce::Rectangle<int> rulerArea() const;
    [[nodiscard]] juce::Rectangle<int> gridArea() const;

    // The widest a beat may be drawn: the playlist's, or the canvas's, which
    // goes on to the piano roll's.
    [[nodiscard]] double widestBeatWidth() const;

    // On the canvas, the lane and the height within it that stay under a
    // row of the screen while the zoom changes.
    void keepRowUnder(int lane, double within, int y);

    // How long the timeline is: the arrangement and four bars of room after
    // it, never fewer than sixteen bars. Read at paint time, so the timeline
    // grows as the song does, except during a drag: at the scale that
    // fits the timeline, a block drawn past the end would shrink the scale under
    // the hand, and the hand would draw further.
    [[nodiscard]] double timelineBeats() const;
    std::optional<double> heldTimeline_;

    // The width at which the whole timeline fits, never under the readable
    // floor. The narrowest a beat can be drawn, and the width at rest.
    [[nodiscard]] double fitBeatWidth() const;
    [[nodiscard]] double viewBeats() const; // how many beats the grid shows
    [[nodiscard]] int lanesHeight() const;
    [[nodiscard]] int firstLanePixel() const;

    // Where a lane starts and how tall it is, in pixels from the top of the
    // first lane: a playlist line is as tall as the next, a canvas line as
    // tall as its bands. laneTop(laneCount()) is the height of them all.
    [[nodiscard]] int laneTop(int lane) const;
    [[nodiscard]] int laneHeightOf(int lane) const;
    // A line's height in the stack over an unfolded roll.
    [[nodiscard]] int stackStripOf(int lane) const;
    // A thin strip of the stack, too small for its name: the line it is, for the tooltip.
    [[nodiscard]] bool thinStrip(int lane) const;
    [[nodiscard]] int laneAtContentY(int y) const; // may be past the last lane

    // Moves the view, clamped to the timeline, and the scroll bars with it.
    void setView(double firstBeat, std::optional<double> zoom);
    void setFirstLanePixel(int pixel);
    void updateScrollBars();
    void followPlayhead();
    [[nodiscard]] double beatAtX(int x) const;
    [[nodiscard]] int xForBeat(double beats) const;
    [[nodiscard]] int laneAtY(int y) const; // -1 outside any lane
    [[nodiscard]] double snap(double beats, bool fine) const;

    // A bar of the project's signature, in beats: 4 in 4/4, 3 in 6/8.
    [[nodiscard]] double barBeats() const;

    // --- the tempo lane (CanvasTempoLane.cpp)
    struct TempoRange
    {
        double low{0.0};
        double high{0.0};
    };
    [[nodiscard]] int tempoLaneHeight() const; // 0 while not automated
    [[nodiscard]] juce::Rectangle<int> tempoLaneArea() const;
    [[nodiscard]] juce::Rectangle<int> tempoHeaderArea() const;
    [[nodiscard]] TempoRange tempoRange() const;
    [[nodiscard]] int yForTempo(double bpm, TempoRange range) const;
    [[nodiscard]] double tempoAtY(int y, TempoRange range) const;
    [[nodiscard]] std::optional<domain::TempoPointId> tempoPointAt(juce::Point<int> point) const;
    void paintTempoLane(juce::Graphics& g) const;

    // Each answers true when the event was the lane's.
    bool tempoMouseDown(const juce::MouseEvent& event);
    bool tempoMouseDrag(const juce::MouseEvent& event);
    bool tempoMouseUp();
    bool tempoDoubleClick(juce::Point<int> point);
    bool tempoWheel(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel);
    void closeTempoWheel(bool onlyWhenRested = false);

    // --- the automation lanes (CanvasAutomationLane.cpp)
    [[nodiscard]] juce::Rectangle<int> laneArea(int lane) const;
    [[nodiscard]] const domain::AutomationLine* automationLineIn(int lane) const;
    [[nodiscard]] int
    yForValue(juce::Rectangle<int> area, const domain::AutomationTarget& target, double value) const;
    [[nodiscard]] double
    valueAtY(juce::Rectangle<int> area, const domain::AutomationTarget& target, int y) const;
    [[nodiscard]] std::optional<domain::AutomationPointId> automationPointAt(int lane,
                                                                             juce::Point<int> point) const;
    void paintAutomation(juce::Graphics& g, juce::Rectangle<int> grid) const;
    void showAutomationMenu(domain::AutomationLineId line);
    void revealAutomation(domain::AutomationLineId line);

    bool automationMouseDown(const juce::MouseEvent& event);
    bool automationMouseDrag(const juce::MouseEvent& event);
    bool automationMouseUp();
    bool automationDoubleClick(juce::Point<int> point);
    bool automationWheel(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel);
    void closeAutomationWheel(bool onlyWhenRested = false);

    // --- items

    // What the paint reads of the arrangement: every block with where it
    // starts, how long it is, its line and its name; every lane and its name;
    // where the song ends. Built again when the project's revision moved,
    // never at a paint that follows a scroll or a zoom: the paint
    // used to rebuild the list of blocks and parse three identifiers per block
    // for every beat it turned into a pixel.
    struct Block
    {
        Item item;
        double start{0.0};
        double length{0.0};
        int lane{-1};
        domain::PatternId pattern{};
        std::optional<domain::AudioClipId> clip;
        juce::String label;
        // A run of blocks of one pattern laid end to end wears its name once,
        // over the run: the first says where the run ends, the
        // others that they follow. « Pattern 4 » is « 4 » when it does not fit.
        double runEnd{0.0};
        bool follows{false};
        juce::String shortLabel;
        // Measured once with the content, never at a repaint.
        int labelWidth{0};
        int shortWidth{0};
    };
    struct Content
    {
        std::uint64_t revision{0};
        bool built{false};
        std::vector<Block> blocks;
        std::vector<Lane> lanes;
        std::vector<juce::String> laneLabels;
        double end{0.0};
    };
    [[nodiscard]] const Content& content() const;
    // The unfolded roll's first block in sight, and the rows drawn over it (« Montre-moi »).
    [[nodiscard]] std::optional<std::pair<const Block*, juce::Rectangle<int>>> rolledBlock() const;
    [[nodiscard]] juce::Rectangle<int>
    blockBounds(const Block& block, double offsetBeats, int laneOffset) const;

    [[nodiscard]] std::vector<Item> items() const;
    [[nodiscard]] std::optional<double> startOf(const Item& item) const;
    [[nodiscard]] double lengthOf(const Item& item) const;
    [[nodiscard]] int laneOf(const Item& item) const;
    [[nodiscard]] juce::Rectangle<int>
    bounds(const Item& item, double offsetBeats = 0.0, int laneOffset = 0) const;
    [[nodiscard]] std::optional<Item> itemAt(juce::Point<int> point) const;

    // What the blocks being moved cover where they are drawn now, with their
    // outline: a step of the move repaints this before and after.
    [[nodiscard]] juce::Rectangle<int> movingArea() const;
    [[nodiscard]] bool isSelected(const Item& item) const;

    // --- painting
    void paintRuler(juce::Graphics& g, juce::Rectangle<int> area) const;
    // A note of the unfolded piano-roll as FL draws it:
    // rounded, in its channel's colour, a darker edge, its velocity
    // a bar along its top, its name inside when it is wide enough.
    void paintRollNote(juce::Graphics& g,
                       juce::Rectangle<int> rect,
                       juce::Colour channel,
                       const domain::Note& note) const;
    // A channel's notes asked for (Selection::showNotes): its first block
    // framed, its piano-roll unfolded; a sampler's steps are in its band.
    void showChannelNotes(domain::TrackId track);
    [[nodiscard]] std::optional<domain::TrackId> onlyChannelOf(domain::LaneId lane) const;
    // The block a click on the line's name opens: in sight with notes, else
    // the first with notes, else the first.
    [[nodiscard]] std::optional<domain::PlacementId> blockToOpen(domain::LaneId lane) const;
    std::size_t notesHandled_{0};
    std::size_t laneClicks_{0}; // a click on a line's name, waiting out the double-click
    [[nodiscard]] juce::Rectangle<int> arrangeArea() const;
    void paintArrange(juce::Graphics& g) const;
    bool arrangeMouseDown(juce::Point<int> point);
    std::string arrangeSaid_; // why the last ask laid nothing, until the next
    void paintLanes(juce::Graphics& g, juce::Rectangle<int> grid, juce::Rectangle<int> headers) const;
    void paintBlocks(juce::Graphics& g, juce::Rectangle<int> grid) const;

    // What a block shows of its content, under its name: the notes of its
    // pattern, or the waveform of its sample. Nothing under the width below
    // which a picture would be a smear.
    void paintPreview(juce::Graphics& g, const PatternPreview& preview, juce::Rectangle<int> area) const;
    void paintWaveform(juce::Graphics& g,
                       const WaveformPeaks& peaks,
                       juce::Rectangle<int> block,
                       juce::Rectangle<int> area,
                       juce::Rectangle<int> visible) const;
    void paintPlayhead(juce::Graphics& g) const;
    void paintEmpty(juce::Graphics& g) const;

    // --- editing
    void placeAt(int lane, double beats);
    void showLaneMenu(int lane);

    // --- the stem separator
    void showPatternBlockMenu(domain::PlacementId placement);
    // The separation in flight, in the header: its stage, its progress, and
    // « Annuler ». Empty when nothing runs and nothing failed.
    [[nodiscard]] juce::Rectangle<int> stemsArea() const;
    [[nodiscard]] juce::Rectangle<int> stemsCancelArea() const;
    void paintStems(juce::Graphics& g) const;
    void renamePattern(domain::PatternId patternId);
    void renameLane(domain::LaneId laneId);
    void dropSample(const juce::File& file, juce::Point<int> at);
    void dropMidi(const juce::File& file, juce::Point<int> at);
    // Why a dropped .mid laid nothing, in plain words: before, nothing happened and nothing was
    // said.
    void sayMidiRefused(const juce::File& file, const juce::String& why);

    // The line a lane index names, for a command: an existing line, or, on
    // the fresh lane, a new one whose lane.create goes first in `commands`.
    // Nothing outside the lines.
    [[nodiscard]] std::optional<domain::LaneId>
    lineFor(int lane, std::vector<std::unique_ptr<domain::Command>>& commands) const;

    void moveSelection(double offsetBeats, int laneOffset, bool copy = false);

    // --- the tools (CanvasTools.cpp)
    struct EdgeHit
    {
        domain::PlacementId placement{};
        bool left{false};
    };
    struct BlockEdge
    {
        domain::PlacementId placement{};
        bool left{false};
        double startBeats{0.0};
        double offsetBeats{0.0};
        double endBeats{0.0};
        domain::GestureId gesture{};

        // The right edge of a block of a selection of several:
        // every selected block grows or shrinks by as much, drawn so
        // while the hand holds them, written in one group when it lets go.
        struct Held
        {
            domain::PlacementId placement{};
            double played{0.0};
        };
        std::vector<Held> held;
        double shiftBeats{0.0};
    };
    Tool tool_{Tool::draw};
    double guideZoom_{0.0}; // the width of a beat when a step of « Montre-moi » began
    bool guideStays_{false};
    juce::String toolHint_;
    std::optional<BlockEdge> blockEdge_;
    // How much longer a block is drawn while the hand stretches it with others.
    [[nodiscard]] double heldStretch(const Item& item) const;
    bool toolCursor_{false}; // the cursor is an edge's or the cut's
    void paintTools(juce::Graphics& g) const;
    bool toolsMouseDown(juce::Point<int> point);
    bool toolKey(const juce::KeyPress& key);
    void chooseTool(Tool tool);
    [[nodiscard]] std::optional<EdgeHit> edgeAt(juce::Point<int> point) const;
    bool edgeMouseDown(const juce::MouseEvent& event);
    bool edgeMouseDrag(const juce::MouseEvent& event);
    bool edgeMouseUp();
    // The edge of a block, the knife: on the beat, or the canvas's magnet when it is finer; Shift, the
    // step; Alt, where the hand is.
    [[nodiscard]] double snapNear(double beats, juce::ModifierKeys mods) const;
    // The magnet: the step under the hand, 0 with Alt held or none chosen. The canvas's in beats,
    // its bar resolved; Shift on a block, the beat or the magnet when it is finer.
    [[nodiscard]] double rollStep(juce::ModifierKeys mods) const;
    // Ctrl+Q and the arrows: the magnet, the sixteenth without one.
    [[nodiscard]] double keyStep() const;
    // Under this, a dragged note is where it was.
    [[nodiscard]] double dragTolerance(double step) const;
    [[nodiscard]] double blockStep(juce::ModifierKeys mods) const;
    [[nodiscard]] double canvasStep() const;
    void showMagnetMenu(bool roll, juce::Rectangle<int> button);
    void chooseMagnet(bool roll, std::string_view key);
    void paintMagnetButton(juce::Graphics& g, juce::Rectangle<int> area, std::string_view key) const;
    // The canvas's button, after the tools; empty over a roll, whose bar has its own, or without room.
    [[nodiscard]] juce::Rectangle<int> canvasMagnetArea() const;
    // « … » after the tools (or the magnet) when the row is narrow: what does not fit any more, the magnet
    // and « Arranger comme la référence ».
    [[nodiscard]] juce::Rectangle<int> canvasMoreArea() const;
    [[nodiscard]] bool arrangeOffered() const;
    void showCanvasMoreMenu(juce::Rectangle<int> button);
    // The room the row's text has right of `left`, before what asks for a decision.
    [[nodiscard]] juce::Rectangle<int> zoneRightOf(int left) const;
    bool sliceMouseDown(const juce::MouseEvent& event);
    void cutAt(domain::PlacementId placement, double beats);

    // --- the zone of generation (CanvasZone.cpp)
    struct Zone
    {
        int firstLane{0}; // lines of the project, both included
        int lastLane{0};
        double fromBeats{0.0};
        double toBeats{0.0};
    };
    [[nodiscard]] std::optional<Zone> zoneBetween(juce::Point<int> from, juce::Point<int> to) const;
    [[nodiscard]] juce::Rectangle<int> zoneArea(const Zone& zone) const;
    [[nodiscard]] juce::Rectangle<int> zonePill() const; // « ✦ Générer », at the zone's corner
    void paintZone(juce::Graphics& g, juce::Rectangle<int> grid) const;
    bool zoneKey(const juce::KeyPress& key);
    void generateZone();
    void showZoneProposal();
    void showZoneVariant(int delta);
    void acceptZone();
    void closeZone();
    void toggleZoneListening();
    void listenZoneAgain();
    void stopZoneListening();
    // --- the canvas (CanvasPanelNotes.cpp)
    struct BandArea
    {
        CanvasBand band;
        juce::Rectangle<int> area; // across the whole grid
        double row{1.0};

        // The velocity strip under the band of the chosen track, at the
        // scale of notes; empty for every other band.
        juce::Rectangle<int> velocity;
    };

    // What is under a point of a block, at the scale of notes: the block, the
    // band, the note if one is there, and whether the point is on the note's
    // right edge or on an edge of the band.
    struct NoteSpot
    {
        domain::PlacementId placement{};
        domain::PatternId pattern{};
        domain::ClipId clip{};
        int lane{0};
        double blockStart{0.0};
        double patternLength{0.0};
        double beats{0.0}; // in the pattern
        BandArea band;
        std::optional<domain::Note> note;
        bool grip{false};
        int edge{0}; // 1: the band's top, -1: its bottom
    };

    [[nodiscard]] canvas::Scale canvasScale() const;
    [[nodiscard]] double canvasRow() const;
    [[nodiscard]] int canvasChrome() const;
    [[nodiscard]] const std::vector<int>& laneEdges() const;
    [[nodiscard]] int computedLaneHeight(int lane, const Lane& entry) const;
    [[nodiscard]] std::vector<CanvasBand> bandsOfLane(int lane) const;
    [[nodiscard]] std::vector<CanvasBand> emptyLineBand(domain::LaneId laneId) const;
    void addChosenBand(domain::LaneId laneId, std::vector<CanvasBand>& bands) const;
    [[nodiscard]] int velocityStripOf(const std::vector<CanvasBand>& bands) const;

    // Under the bands of a line, in song mode and at the scale of notes, one
    // more, thin: « + piste », when a channel of the rack plays in no pattern
    // of the line. A click in a block there offers those channels; the one
    // chosen gets a row in that block's pattern. Never over the unfolded
    // roll, whose « Canal » menu lists the rack.
    [[nodiscard]] std::vector<domain::TrackId>
    channelsMissingFrom(const std::vector<CanvasBand>& bands) const;
    [[nodiscard]] int addBandOf(int lane, const std::vector<CanvasBand>& bands) const;
    [[nodiscard]] juce::Rectangle<int> addBandArea(int lane) const;
    bool addBandMouseDown(const juce::MouseEvent& event);
    void
    paintAddBand(juce::Graphics& g, int lane, juce::Rectangle<int> block, juce::Rectangle<int> content) const;
    [[nodiscard]] std::vector<BandArea> bandAreas(int lane) const;
    [[nodiscard]] std::optional<NoteSpot> spotAt(juce::Point<int> point) const;
    [[nodiscard]] int pitchAt(const BandArea& band, int y) const;
    [[nodiscard]] juce::Rectangle<int>
    noteRect(const BandArea& band, double blockStart, double patternLength, const domain::Note& note) const;
    [[nodiscard]] bool isPickedNote(domain::NoteId note) const;
    void paintCanvasBlock(juce::Graphics& g,
                          const domain::Placement& placement,
                          const domain::Pattern& pattern,
                          juce::Rectangle<int> block,
                          int lane,
                          juce::Rectangle<int> grid) const;
    void
    paintBandNames(juce::Graphics& g, int lane, juce::Rectangle<int> name, const juce::String& title) const;
    // A block in its track's colour: strong for the pattern being edited,
    // soft for the others.
    [[nodiscard]] juce::Colour patternColour(const domain::Pattern& pattern, bool lit) const;
    [[nodiscard]] juce::Colour trackColour(domain::TrackId track, bool lit) const;

    [[nodiscard]] const juce::Image& canvasBlockImage(const domain::Placement& placement,
                                                      const domain::Pattern& pattern,
                                                      juce::Rectangle<int> inside,
                                                      const std::vector<BandArea>& areas,
                                                      float near,
                                                      bool lit) const;
    void renderCanvasBlock(juce::Graphics& g,
                           const domain::Placement& placement,
                           const domain::Pattern& pattern,
                           juce::Rectangle<int> inside,
                           juce::Rectangle<int> content,
                           const std::vector<BandArea>& areas,
                           float near,
                           bool lit) const;
    void contentChanged();
    void catchUp();
    bool canvasMouseDown(const juce::MouseEvent& event);
    bool canvasMouseDrag(const juce::MouseEvent& event);
    bool canvasMouseUp();

    // The brush of a sampler's band: a stroke along its row
    // writes a step at each sixteenth crossed, or, with the right button,
    // takes them away. Drawn as the hand goes, sent as one group on release,
    // as the velocity stroke is.
    struct BrushStroke
    {
        domain::PlacementId placement{};
        domain::PatternId pattern{};
        domain::TrackId track{};
        double blockStart{0.0};
        double patternLength{0.0};
        double lastBeats{0.0};
        int pitch{0};
        bool erase{false};
        bool anyPitch{false};   // a row of the stack: every pitch folded in it, erased whatever its own
        std::vector<int> steps; // the ones the release will change
    };
    std::optional<BrushStroke> brush_;

    // The block brush: a click on a line lays the pattern there, a drag to
    // the right lays it again end to end; drawn as the hand goes, sent as one
    // group on release.
    struct BlockStroke
    {
        int lane{0};
        domain::PatternId pattern{};
        double length{0.0};
        std::vector<double> starts;
        double pressedBeats{0.0}; // where the pencil pressed, snapped
        // A sample the stroke lays instead of the pattern.
        domain::AudioClipId audio{};
    };
    std::optional<BlockStroke> blockStroke_;
    // What the pencil and the brush lay, as FL remembers the last clip
    // clicked: the sample of this clip, once clicked or
    // dropped; a pattern block clicked, or another pattern chosen in the
    // selector, gives the pattern back.
    domain::AudioClipId brushAudio_{};
    std::optional<domain::AudioClipId> dropShown_; // a state of the screen, for motion.duration.swap
    [[nodiscard]] const domain::AudioClip* brushClip() const;
    // The block the last single click laid: the second click of a
    // double-click on an empty line finds it under the hand, and leaves it
    // be — no move, no framing.
    domain::PlacementId laidByClick_{};
    // Only within a double-click's time: a block laid by a click a while ago
    // takes a double-click like any other.
    juce::uint32 laidByClickAt_{0};
    [[nodiscard]] bool justLaidByClick() const
    {
        return !laidByClick_.isNil() &&
               juce::Time::getMillisecondCounter() - laidByClickAt_ <=
                   static_cast<juce::uint32>(juce::MouseEvent::getDoubleClickTimeout());
    }
    // The trial of « Humaniser avec Proof »: one entry in the history, its group kept, so that « Avant »
    // undoes it and « Après » does it again; any other entry since closes it, untouched.
    struct HumanizeTrial
    {
        std::vector<PickedNote> notes;
        std::optional<domain::humanize::Feel> feel;  // the person's correction; else each row's own
        std::optional<domain::humanize::Feel> shown; // the first row's own, said in the header
        double amount{domain::humanize::defaultAmount};
        std::uint64_t seed{0};
        std::optional<domain::GroupId> group;
        bool applied{false};
        bool after{false};
        bool fromProof{false}; // opened by the Proof panel, whose card says it too
    };
    std::optional<HumanizeTrial> humanize_;
    void beginHumanize(std::vector<PickedNote> notes, bool fromProof);
    void applyHumanize();
    void toggleHumanize();
    void endHumanize(bool keep);
    // « 12 notes · mélodie · 25 % »: the history's label and the panel's card.
    [[nodiscard]] std::string humanizeLine() const;
    [[nodiscard]] bool humanizeCurrent() const;
    [[nodiscard]] juce::Rectangle<int> humanizeArea() const;
    void paintHumanize(juce::Graphics& g) const;
    bool humanizeMouseDown(juce::Point<int> point);

    // The take « Caler sur la grille » offers, and its words: the step, as the roll's magnet says it.
    [[nodiscard]] std::optional<LiveHost::WrittenTake> takeOffered() const;
    [[nodiscard]] bool takeIsOffered() const; // the group alone, at each image
    [[nodiscard]] juce::String takeGridText() const;
    [[nodiscard]] int takeWordWidth(const juce::String& word) const;
    void paintTakeOffer(juce::Graphics& g) const;
    bool takeMouseDown(juce::Point<int> point);
    std::optional<domain::GroupId> takeLeft_; // the take « Laisser » took away
    bool humanizeWheel(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel);
    void showHumanizeFeelMenu();

    // What the last plain click laid, wrote or grabbed: picked, but not a
    // choice. A click in the empty lets a choice go and lays nothing, as FL; after a hand's
    // pick it lays at once. A selection gesture forgets them.
    std::vector<Item> handBlocks_;
    domain::NoteId handNote_{};
    [[nodiscard]] bool choosing() const;
    void forgetHand();

    // The key the direction settled, read when the project
    // changes: the unfolded piano roll greys the rows out of its scale.
    std::optional<domain::generation::Key> key_;
    void paintScaleRows(juce::Graphics& g,
                        const BandArea& area,
                        juce::Rectangle<int> band,
                        const domain::generation::Key& scale) const;
    void commitBlockStroke();
    void paintBlockStroke(juce::Graphics& g) const;
    [[nodiscard]] bool brushes(const NoteSpot& spot) const;
    void startBrush(const NoteSpot& spot, juce::Point<int> at, bool erase);
    void brushSteps(const std::vector<int>& steps);
    void commitBrush();
    void paintBrush(juce::Graphics& g,
                    const domain::Placement& placement,
                    const domain::Pattern& pattern,
                    const std::vector<BandArea>& areas,
                    juce::Rectangle<int> content) const;
    bool canvasDoubleClick(juce::Point<int> point);
    bool canvasKey(const juce::KeyPress& key);
    bool frameKey(const juce::KeyPress& key); // F, Shift+F: in both modes
    void hover(std::optional<NoteSpot> spot);
    // Proof's cursor for where the hand rests: one per tool, the grab, the edges, the zone.
    [[nodiscard]] juce::MouseCursor handCursor(const std::optional<NoteSpot>& spot,
                                               juce::Point<int> at) const;

    void placeBar();
    void removeSelection();
    void copySelection();
    void pasteAt(double beats);
    void duplicateSelection();

    const Tokens& tokens_;
    DawLookAndFeel& lookAndFeel_;
    domain::CommandBus& bus_;
    const domain::ProjectState& state_;
    ProjectObserver& project_;
    Selection& selection_;
    // A plugin parameter's lane is named as its plugin names the parameter.
    PluginHost& plugins_;
    const TransportClock& clock_;
    SampleHost& samples_;
    // A take being recorded: its notes, drawn where they will be
    // written, in the colour of recording, before they are in the project.
    LiveHost& live_;
    std::size_t takeSignature_{0};
    // The audio clips there were when a take began: the one it writes is
    // shown when it ends.
    std::optional<std::vector<domain::AudioClipId>> clipsBeforeTake_;

    std::vector<Item> selected_;

    // A tempo point being dragged, in one gesture. Its tempo follows the hand
    // relative to where it was grabbed, so a drag is not stopped by the edge
    // of the lane's range.
    struct TempoDrag
    {
        enum class Axis
        {
            none,
            tempo,
            position
        };

        domain::TempoPointId pointId{};
        juce::Point<int> grab;
        double grabBpm{0.0};
        double bpmPerPixel{1.0};
        Axis axis{Axis::none};
        domain::GestureId gesture{};
    };
    std::optional<TempoDrag> tempoDrag_;
    std::optional<domain::GestureId> tempoWheelGesture_;
    juce::uint32 lastTempoWheelMs_{0};
    bool tempoLaneShown_{false};

    // A point being dragged, on both axes at once, in one gesture.
    struct AutomationDrag
    {
        domain::AutomationLineId line{};
        domain::AutomationPointId point{};
        domain::GestureId gesture{};
    };
    std::optional<AutomationDrag> automationDrag_;
    std::optional<domain::GestureId> automationWheelGesture_;
    juce::uint32 lastAutomationWheelMs_{0};
    domain::AutomationLineId shownAutomation_{};
    std::size_t automationRequests_{0};

    // A move in progress: the selection is drawn shifted, and one group of
    // moves leaves when the mouse is released — one history entry however
    // many blocks moved and however long the hand hesitated.
    struct Move
    {
        double grabBeats{0.0};
        int grabLane{0};
        double offsetBeats{0.0};
        int laneOffset{0};
        // Maj at the press: the selection stays, a copy follows the hand.
        bool copy{false};
    };
    std::optional<Move> move_;

    // A line's name being dragged up or down: one lane.move per line crossed,
    // merged by the gesture into one history entry.
    struct LaneDrag
    {
        domain::LaneId id{};
        domain::GestureId gesture{};
        bool moved{false};
    };
    std::optional<LaneDrag> laneDrag_;

    // A Ctrl + drag in progress, in panel coordinates.
    std::optional<juce::Rectangle<int>> band_;
    juce::Point<int> bandStart_;

    // What Ctrl+C took: each block with its start relative to the first one.
    struct Copied
    {
        bool audio{false};
        domain::PatternId patternId{};
        domain::TrackId trackId{};
        domain::LaneId laneId{};
        std::optional<domain::SampleRef> sample;
        double offsetBeats{0.0};

        // What a cut block keeps of its pattern: a copy keeps the same part,
        // and whether it repeats.
        double partOffsetBeats{0.0};
        std::optional<double> partLengthBeats;
        bool repeats{false};
    };
    std::vector<Copied> clipboard_;

    std::vector<juce::Rectangle<int>> paintedPlayhead_;
    std::size_t playheadMoves_{0};

    // What glides on the fluid pace: the page turning under the
    // playhead, and the zoom towards where the wheel aimed it.
    struct ZoomGlide
    {
        Glide width;
        double anchorBeats{0.0};
        int anchorX{0};
        int anchorLane{-1}; // the canvas keeps the row under the pointer too
        double anchorWithin{0.0};
        int anchorY{0};
    };
    std::optional<Glide> pageTurn_;
    std::optional<ZoomGlide> zoomGlide_;
    // The hand moved the view in time (the bar, a sideways wheel, a zoom) while the song plays: no page
    // turns until the playhead is in sight again, or the song stops (the bar pulled back
    // under the hand at every image).
    bool handHoldsView_{false};
    void glide();

    // Built when the project changes, read when painting.
    PatternPreviews previews_;

    // The colour of each track and pattern, drawn from the identifiers;
    // refreshed with the previews, when the project changed.
    TrackColours colours_;

    // The view. No zoom means "fit": the width follows the song.
    std::optional<double> zoom_;

    // A drag of the middle button: where it started, and the view then.
    struct Pan
    {
        juce::Point<int> start;
        double firstBeat{0.0};
        int firstLanePixel{0};
    };
    std::optional<Pan> pan_;
    double firstBeat_{0.0};
    int firstLanePixel_{0};
    juce::ScrollBar horizontal_{false};
    juce::ScrollBar vertical_{true};

    // True in a page window, whose title bar names the panel already.
    bool titled_{false};

    // The zone of generation, being drawn or drawn, and what was proposed.
    ListeningHost& listening_;
    StemHost& stems_;
    DirectionHost& direction_;
    // The reference's sections on the project's grid, refreshed with the
    // project: a band on the ruler while the pointer is over it.
    std::vector<domain::direction::GridSection> referenceSections_;
    bool rulerHovered_{false};
    GenerationPanel bar_;
    std::optional<Zone> zone_;
    std::optional<juce::Point<int>> zoneStart_;

    // The ruler held (as FL): the left button drags the
    // playhead; the right one draws the one loop, and a right-click that does
    // not move takes it away.
    bool rulerHeld_{false};
    std::optional<double> loopFrom_;
    bool loopDrawn_{false};
    bool rulerMouseDown(const juce::MouseEvent& event);
    bool rulerMouseDrag(const juce::MouseEvent& event);
    bool rulerMouseUp();
    std::optional<ZoneProposal> zoneProposal_;
    juce::String promptedText_;
    bool listeningHere_{false};

    // --- the canvas
    CanvasBands bands_;

    // Rows added by hand to a band, by line and track: the screen's.
    std::map<std::pair<std::string, std::string>, CanvasExtension> extensions_;

    // The top of each lane, recomputed when the content, the zoom or the grid's height changed
    // (an unfolded roll takes the height of the canvas).
    mutable std::vector<int> edges_;
    mutable double edgesWidth_{-1.0};
    mutable int edgesHeight_{-1};
    mutable std::uint64_t edgesVersion_{0};
    std::uint64_t version_{1};

    // A note being moved or stretched, in one gesture. The bands of its line
    // hold still under the hand: a range that grew as the note reached its
    // edge would slide the rows away from the pointer.
    struct NoteDrag
    {
        domain::ClipId clip{};
        domain::NoteId note{};
        domain::PlacementId placement{};
        int lane{0};
        domain::TrackId track{};
        double grabOffset{0.0};
        double patternLength{0.0};
        double moveRoom{0.0}; // where a move stops: stepRoomOf at the note's start
        bool resize{false};
        bool copy{false}; // Maj at the press: the copies move, the notes stay
        domain::GestureId gesture{};
        bool changed{false};

        // Several picked notes, moved together as in FL, or
        // stretched together by the edge of one of them:
        // drawn moved while the hand holds them, written in one group when it
        // lets go. One note alone moves as before, a command per step.
        struct Held
        {
            domain::ClipId clip{};
            domain::NoteId note{};
            double start{0.0};
            int pitch{0};
            double patternLength{0.0};
            double length{0.0};
            double moveRoom{0.0};
        };
        std::vector<Held> held;
        double grabbedStart{0.0};
        int grabbedPitch{0};
        double grabbedLength{0.0};
        double shiftBeats{0.0};
        int shiftPitch{0};
        double shiftLength{0.0};
        bool freed{false}; // Alt was held during this drag: let go, the note goes to its line, however near
        double step{0.25}; // the magnet of this drag, as the last move left it: 0 with Alt held
    };
    std::optional<NoteDrag> noteDrag_;
    // The length a click writes, as FL: the last note
    // pressed or stretched gives its own; a sixteenth until then.
    double noteLength_{0.0};
    // The notes the hand holds: left out of the pictures of the blocks, drawn over them.
    [[nodiscard]] bool draggedByHand(domain::NoteId note) const;
    std::string_view rollMagnet_{magnet::rollDefault};
    std::string_view canvasMagnet_{magnet::canvasDefault};
    [[nodiscard]] bool heldByHand(domain::NoteId note) const;
    // A note as the hand holds it: where it will land, as long as it will be.
    [[nodiscard]] domain::Note heldNote(const domain::Note& note) const;
    void dragHeldNotes(double start, int pitch);
    void stretchHeldNotes(double length);
    void dropHeldNotes();
    std::optional<std::pair<domain::LaneId, std::vector<CanvasBand>>> frozen_;

    // An edge of a band being dragged: rows added or taken back.
    struct EdgeDrag
    {
        std::pair<std::string, std::string> key;
        bool top{false};
        int grabY{0};
        CanvasExtension start;
        double row{1.0};
    };
    std::optional<EdgeDrag> edgeDrag_;

    std::vector<PickedNote> pickedNotes_;

    // What the Ctrl + drag band catches, decided when it starts: notes at
    // the scale of notes, blocks above. A zoom during the drag does not
    // change it.
    bool bandPicksNotes_{false};
    void pickNotesIn(juce::Rectangle<int> area);

    // Ctrl+C, Ctrl+V, Ctrl+B on picked notes. The notes go to the
    // application's clipboard, the piano roll's: copied here, they paste
    // there, and back. What Ctrl+V pastes on the canvas is what was copied
    // last on it, notes or blocks.
    Clipboard& notesClipboard_;
    RollScaleHost& scaleHost_;
    rollScale::Choice scale_;

    // The big window of the piano roll: this canvas is the window's, or the
    // Toile page's, which docks with the host.
    RollWindowHost& rollWindow_;
    // The Proof panel: what is chosen here, and the trial it asks for.
    ProofDesk& proof_;
    bool inWindow_{false};
    // The unfolded band in sight, a line above it.
    void bringRollInSight(int lane, domain::TrackId track);

    // The roll's bar: written to be hosted by any row with room (the row of
    // tools here, a window's bar later). `space` is that room; the bar sits at
    // its right end, the channel's name given what is left.
    struct RollBar
    {
        juce::Rectangle<int> channel; // the name and its chevron: « Canal »; empty when no room
        juce::Rectangle<int> snap;    // « Aimant 1/16 »; empty when no room
        juce::Rectangle<int> scale;   // « Gamme »
        juce::Rectangle<int> suite;   // « Suite · Alt+S »
        juce::Rectangle<int> detach;  // « Détacher »; empty in the big window
        [[nodiscard]] bool empty() const { return scale.isEmpty(); }
        // Where the bar begins: what lies to its left stops short of it.
        [[nodiscard]] int left() const { return channel.isEmpty() ? scale.getX() : channel.getX(); }
    };
    // True while the roll is drawn: unfolded, and at the scale of notes (zoomed
    // out, the canvas shows the song and no roll, and its bar goes with it).
    [[nodiscard]] bool rollShown() const;
    // The row of tools as toolRow reasons about it; the tools as their letters
    // when the roll's bar has not the room beside them (their name in a tooltip).
    [[nodiscard]] toolRow::Row toolRowOf() const;
    [[nodiscard]] juce::String getTooltip() override;
    // The stems' status and the arrangement's question share the right end of
    // the row of tools; an unfolded roll's bar has priority there, and they
    // take what is left, hidden when it is under metric.canvas.zoneMin.
    [[nodiscard]] juce::Rectangle<int> headerZone() const;
    // What asks for a decision keeps its place at the right end of the row: « Garder »
    // and « Refuser » of a proposal waiting (two halves of metric.playlist.headerWidth),
    // « Annuler » of a separation running (one half). A failed separation asks for
    // nothing. The text of the question, of the progress or of the failure yields to
    // the bar as « Arranger comme la référence » does (headerZone).
    [[nodiscard]] int decisionWidth() const;
    [[nodiscard]] juce::Rectangle<int> decisionArea() const;
    [[nodiscard]] juce::Rectangle<int> rollBarSpace() const;
    [[nodiscard]] RollBar rollBarLayout(juce::Rectangle<int> space) const;
    [[nodiscard]] juce::String rollChannelName() const;
    void paintRollBar(juce::Graphics& g) const;
    void paintChannelChevron(juce::Graphics& g, juce::Rectangle<int> area) const;
    // The pattern the roll's menu is about: the one being edited when it is
    // laid on the roll's line, else the first laid there.
    [[nodiscard]] const domain::Pattern* rolledPattern() const;
    [[nodiscard]] std::vector<domain::TrackId> channelsMissingFrom(const domain::Pattern& pattern) const;
    void showChannelMenu();
    // The channels the pattern does not hold yet, to add one (the « Ajouter un
    // canal » band's menu, and the « Canal » menu's last item).
    void showAddChannelMenu(domain::PatternId pattern, juce::PopupMenu::Options options);
    void paintScaleButton(juce::Graphics& g, juce::Rectangle<int> area) const;
    void showScaleMenu();
    bool lastCopyWasNotes_{false};

    // --- the pattern mode (CanvasPanelNotes.cpp)
    //
    // What the canvas shows, read through these and never from the
    // arrangement directly: the project's lines and blocks, in PAT as in SONG.
    //
    [[nodiscard]] std::optional<domain::Placement> shownPlacement(domain::PlacementId placement) const;

    // How far the hand may write in a block, from its pattern's origin:
    // a block never cut or stretched lets notes go past its
    // end, up to the next block of its line, and its pattern follows them; a
    // cut or stretched one keeps its own length.
    [[nodiscard]] double roomOf(const domain::Placement& placement) const;
    // From a block's start to the next block or audio clip on its line, or 64 bars.
    [[nodiscard]] double gapAfter(const domain::Placement& placement) const;
    // The room a note keeps in its pattern, for a step aside (Shift with ← or →)
    // and for a drag of the mouse alike: the shortest of the
    // rooms the pattern's blocks that show the note leave it, `noteStart` being where it starts
    // (noteArrows::shortestRoom), whichever block the note was picked through. It does not
    // grow from one gesture to the next, and a note already past it is not taken back by it.
    [[nodiscard]] double stepRoomOf(domain::PatternId pattern, double noteStart) const;

    // Every hand edit of notes goes through here: the pattern's length
    // fitted to them in the same group (patternFit::fitLengths), one
    // command alone executed as one.
    bool executeNotes(std::vector<std::unique_ptr<domain::Command>> commands, const std::string& label);

    // A note dragged alone is moved by a command per step, in its gesture;
    // when the hand lets go past the pattern's end, or leaves its last bar
    // empty, that entry is undone and written again with the length, as one.
    void fitDraggedNote();

    // Where a block's pattern starts on the timeline: the block's own start,
    // less what a cut took off its front. The notes are drawn and written
    // from there, so they stay where they sound.
    [[nodiscard]] static double originOf(const domain::Placement& placement) noexcept
    {
        return placement.startBeats - placement.offsetBeats;
    }
    [[nodiscard]] std::optional<int> shownLaneIndex(domain::LaneId lane) const;
    [[nodiscard]] domain::LaneId lineId(int lane) const;
    // A view to come back to: the piano roll gives back the one it unfolded from.
    struct SavedView
    {
        bool saved{false};
        double firstBeat{0.0};
        std::optional<double> zoom;
        int lanePixel{0};
    };

    // The piano roll unfolded: its line and its channel, and the view it
    // gives back when it folds.
    struct Roll
    {
        domain::LaneId lane{};
        domain::TrackId track{};
        SavedView before;
        // The highest pitch shown: the band holds as many rows as the canvas
        // has room for, and the wheel moves them.
        int top{domain::Note::highestPitch};
    };
    std::optional<Roll> roll_;
    // How many rows the unfolded band shows: the canvas's height, less a line
    // above (when `lane` has one) and one below.
    // `others`: the line's other bands, a strip each of the stack,
    // which share the canvas's height with the roll.
    [[nodiscard]] int rollRows(int lane, int others) const;
    [[nodiscard]] int rollRoom(int lane, int others) const;
    // The roll's velocities on `lane` under `others` strips of its pile.
    [[nodiscard]] int rollVelocityHeight(int lane, int others) const;
    // rollRoom before the velocities take their part.
    [[nodiscard]] int rollRoomWithVelocities(int lane, int others) const;

public:
    // How many rows the canvas leaves the roll, before the minimum of an octave
    // (negative or small on a short canvas): what the verification writes beside the
    // pitches it sees, to tell a roll held to its minimum from a reserve that cuts it.
    [[nodiscard]] int rollRoomRows() const;
    // True while the tools are drawn as their letters (the roll's bar needs the room).
    // The black key whose name is painted on the roll's keyboard, held or under
    // the pointer; none when the roll is not drawn (the verification reads it).
    [[nodiscard]] std::optional<int> litBlackKey() const;
    // The column left of the grid: the keyboard's under a roll unfolded at this zoom, the
    // lane names' otherwise.
    [[nodiscard]] int laneColumnWidth() const { return columnWidth(); }

private:
    // The strips the stack takes over the roll: its rows in sight, and its counter when it is folded.
    [[nodiscard]] int otherBands(int lane, const std::vector<CanvasBand>& bands) const;
    // The stack folded: the roll keeps two octaves whatever the
    // channels of the line; past `stackShown` rows the others scroll, the rest counted (« +19 »).
    struct Pile
    {
        int count{0}; // the line's channels other than the roll's
        int shown{0}; // their rows in sight
        int first{0}; // the first one in sight, among them
        [[nodiscard]] bool folded() const noexcept { return shown < count; }
        [[nodiscard]] int strips() const noexcept { return shown + (folded() ? 1 : 0); }
    };
    [[nodiscard]] Pile pileOf(int lane, const std::vector<CanvasBand>& bands) const;
    // Where the folded stack scrolls to; of the screen, clamped by pileOf.
    int pileFirst_{0};
    void scrollPile(int rows);
    // The counter's row, under the stack's rows: empty when the stack is not folded.
    [[nodiscard]] juce::Rectangle<int> pileCounterArea(int lane) const;
    // The stack and its counter, the name column included: where the wheel scrolls it.
    [[nodiscard]] juce::Rectangle<int> pileArea(int lane) const;
    // A row of the stack: a click writes a hit there, at the channel's own pitch.
    [[nodiscard]] bool inPile(const NoteSpot& spot) const;
    // shortcut: for the session and both canvases (the page's and the big window's), not a setting
    // of the machine; kept on the machine if FL's habit asks for it.
    static inline bool ghostsShown_{true};
    // The steps a single click painted in a sampler's band: the double-click that
    // follows unfolds its roll, and takes them back.
    juce::uint32 brushedAt_{0};
    std::size_t brushedDepth_{0};
    // The wheel over the roll's channel name: the next channel with notes (Ctrl: any).
    bool channelWheel(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel);
    // The key of the unfolded roll under the pointer: named while it is there.
    // Only tracked while a roll is unfolded.
    std::optional<int> hoverKey_;
    void updateHoverKey(juce::Point<int> at);
    // A key of the unfolded roll held by the mouse, sounding.
    std::optional<int> heldKey_;
    // A note written by a click in the roll sounds as long as the click is held, as FL's.
    std::optional<int> soundingNote_;
    void soundWritten(int pitch);
    // The band whose key is held: a glide over the keyboard plays each key
    // the pointer reaches, as FL's does.
    std::optional<BandArea> heldKeyBand_;
    // The height of the roll's rows, the machine's; read again when the roll
    // comes back from the other canvas, which may have changed it.
    int rollRow_{0};
    [[nodiscard]] int keptRollRow() const;
    // The keyboard of a band, against the grid.
    [[nodiscard]] juce::Rectangle<int> rollKeysOf(const BandArea& area) const;
    // The roll's band whose keyboard is under the point.
    [[nodiscard]] std::optional<BandArea> rollKeysAt(juce::Point<int> at) const;
    // Ctrl and the wheel on the keyboard: the rows taller or shorter, the pitch under
    // the pointer kept under it. False when the pointer is not on the keyboard.
    bool zoomRollRows(juce::Point<int> at, float wheel);
    // The notches of the wheel a movement makes: a touchpad's small ones add up to one.
    [[nodiscard]] int rowNotches(float wheel);
    float rowWheel_{0.0f};
    // The velocities' top edge, pulled by the hand.
    struct VelocityPull
    {
        int startY{0};
        int startHeight{0};
    };
    int velocityHeight_{0};
    std::optional<VelocityPull> velocityPull_;
    // The grip of the rows' height: held, a pull upward or the wheel makes the rows
    // taller, the note in the middle of the view staying there.
    struct RowGrip
    {
        int startY{0};
        int startRow{0};
        int pitch{0}; // the one in the middle of the view at the press
    };
    std::optional<RowGrip> rowGrip_;
    [[nodiscard]] juce::Rectangle<int> rowGripArea() const;
    void paintRowGrip(juce::Graphics& g) const;
    void setRollRow(const BandArea& area, int y, int wanted);
    void gripRollRow(int wanted);
    [[nodiscard]] std::optional<BandArea> rollArea() const;
    [[nodiscard]] int rollMiddle(const BandArea& area) const;
    [[nodiscard]] int keptVelocityHeight() const;
    [[nodiscard]] int rollVelocityOf(int height) const;
    void pullVelocity(int y);
    void paintVelocityEdge(juce::Graphics& g) const;
    // The channel whose piano roll is unfolded on that line, at this zoom.
    [[nodiscard]] std::optional<domain::TrackId> rollOn(int lane) const;
    // `others`: the line's bands other than the roll's (otherBands), which share its room.
    [[nodiscard]] double bandRow(int lane, const CanvasBand& band, int others) const;
    // The row the roll is drawn at: the one chosen, tighter when an octave of it does not hold.
    [[nodiscard]] int rollRowShown(int lane, int others) const;
    void openRoll(int lane, domain::TrackId track, juce::Point<int> at);
    // The unfolded roll's view on the notes the block shows of that channel,
    // from the first to the end of the last, a bar at least.
    void frameRollOn(const domain::Placement& placement, domain::TrackId track);
    void paintRollKeys(juce::Graphics& g, const BandArea& area) const;
    [[nodiscard]] juce::Rectangle<int> keysRepaintArea() const;

    // --- generation in a band (CanvasBandGeneration.cpp)
    struct BandTarget
    {
        domain::PlacementId placement{};
        domain::PatternId pattern{};
        domain::TrackId track{};
        double fromBeats{0.0}; // in the pattern
        double toBeats{0.0};
    };
    struct BandGeneration
    {
        BandTarget where;
        std::optional<GhostProposal> proposal;
        std::optional<TransformProposal> rework;
        std::vector<domain::generation::GhostNote> ghosts;
        juce::String prompted;
        double styleShare{0.0};
        juce::String styleLine; // where the style comes from: the base, or what was learned
        // Asked by the Proof panel: what it said, and the channel it made
        // for chords, undone with a refusal and folded into the group kept.
        std::optional<proof::Action> fromProof;
        // Not in the project during the trial:
        // heard on a voice of the engine, created by « Garder » in its group.
        struct Made
        {
            domain::TrackId track;
            domain::TrackId insert;
        };
        std::optional<Made> made;
    };
    double lastStyleMs_{0.0};
    std::optional<BandTarget> bandRange_;
    std::optional<double> rangeAnchor_;
    std::optional<BandGeneration> bandGen_;
    // The project with the chords' channel of a trial in it, as « Garder » would make it; empty when
    // it cannot be made.
    [[nodiscard]] std::optional<domain::ProjectState>
    withChordsChannel(const BandGeneration::Made& made) const;
    [[nodiscard]] std::optional<BandTarget> bandTarget() const;
    bool bandRangeMouseDown(const juce::MouseEvent& event);
    bool bandRangeMouseDrag(const juce::MouseEvent& event);
    bool bandRangeMouseUp();
    bool bandGenKey(const juce::KeyPress& key);
    void openBandPrompt();
    // « Demander à ton IA », for the band and for the zone: the words and their place laid in the field of
    // the terminal's AI, and the window closed.
    void askAssistant();
    [[nodiscard]] bool bandZoneHasNotes() const;
    void generateInBand();
    void proposeInBand(const BandTarget& where, const PromptReader::Reading& reading);
    [[nodiscard]] const domain::generation::Interpretation* bandInterpretation() const;
    [[nodiscard]] bool bandProposing() const;
    void showBandProposal();
    void showBandVariant(int delta);
    void setGhosts(std::vector<domain::generation::GhostNote> ghosts);
    void acceptBand();
    void closeBand();
    // --- the Proof panel (CanvasProof.cpp)
    [[nodiscard]] proof::Focus canvasFocus() const;
    void publishFocus();
    void publishTrial();
    std::string tryOut(proof::Action action) override;
    void shift(int delta) override;
    void listen() override;
    void keep() override;
    void refuse() override;
    void beforeAfter(bool after) override;
    void startFirstBeat() override;
    // The notes of a row that start in the zone, as « Humaniser » takes them from a block.
    [[nodiscard]] std::vector<PickedNote> zoneNotes(const BandTarget& zone) const;
    // The canvas's own handling of the hand and the keys; the overrides say
    // what is chosen after it (CanvasProof.cpp).
    void mouseDownHere(const juce::MouseEvent& event);
    void mouseUpHere(const juce::MouseEvent& event);
    bool keyPressedHere(const juce::KeyPress& key);
    void refreshBand();
    bool bandGenWheel(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel);
    void toggleBandListening();
    void listenBandAgain();
    void stopListening();
    void paintBandGeneration(juce::Graphics& g,
                             const domain::Placement& placement,
                             const domain::Pattern& pattern,
                             const std::vector<BandArea>& areas,
                             juce::Rectangle<int> content) const;
    void paintTake(juce::Graphics& g,
                   const domain::Placement& placement,
                   const domain::Pattern& pattern,
                   const std::vector<BandArea>& areas,
                   juce::Rectangle<int> content) const;

    // --- the suite in grey (CanvasSuite.cpp)
    //
    // A pause after a note written by hand in the unfolded roll: the waiting, a
    // ticket that a click, a key or another note makes stale. Then the suite:
    // the row as it was (a change erases it), the request, the variants drawn.
    struct SuiteWait
    {
        std::uint64_t ticket{0};
        domain::PlacementId placement{};
        domain::ClipId row{};
        domain::NoteId note{};
    };
    struct Suite
    {
        domain::PlacementId placement{};
        domain::PatternId pattern{};
        domain::TrackId track{};
        domain::ClipId row{};
        std::vector<domain::Note> written;
        domain::generation::SuiteRequest request;
        std::shared_ptr<domain::generation::NoteSource> source;
        std::vector<std::vector<domain::generation::GhostNote>> drawn;
        std::vector<std::string> sources; // who answered each one drawn: a service may fall back
        std::vector<int> variants;        // the variant asked for each one drawn, doubles skipped
        int rank{0};
        int nextVariant{0};
        std::uint64_t asked{0};
        bool pending{false}; // a source that answers later has not answered
        bool fromProof{false};
    };
    SuiteHost& suiteHost_;

    // The three departures: shown while the base host offers them and
    // the project holds no music; the first gesture here ends them.
    BaseHost& base_;
    KitHost& kit_;
    CopilotHost& copilot_; // « Ton premier beat », the fourth departure: a route written by hand
    std::array<juce::TextButton, 5> departures_;
    juce::TextEditor beatField_; // « Fais-moi un beat »'s sentence, beside its button
    juce::TextButton openProject_;
    std::unique_ptr<juce::FileChooser> songChooser_;
    juce::File songForCheck_;
    void makeDepartures();
    void makeBeat();
    void updateDepartures();
    void endDepartures();
    void departFromSong(const juce::File& song);
    void layFirstBeat();
    [[nodiscard]] juce::Rectangle<int> departuresArea() const;
    void paintDepartures(juce::Graphics& g) const;

    std::optional<SuiteWait> suiteWait_;
    std::optional<Suite> suite_;
    std::uint64_t suiteTickets_{0};
    std::string suiteRefusal_;
    // Why no suite came, said in the roll where it would have come, until the next
    // gesture: never in the log alone.
    struct SuiteSaid
    {
        int lane{0};
        domain::TrackId track{};
        double beat{0.0};
        juce::String text;
    };
    std::optional<SuiteSaid> suiteSaid_;
    void saySuiteRefusal(domain::PlacementId placement, domain::ClipId row, const std::string& why);
    void paintSuiteSaid(juce::Graphics& g, juce::Rectangle<int> grid) const;
    bool listeningSuite_{false};
    double suiteArmedAtMs_{0.0};
    double suiteShownAtMs_{0.0};
    // What moves of the suite: only its rectangle is repainted.
    struct SuiteGrey
    {
        domain::PlacementId placement;
        domain::TrackId track;
        double toBeats{0.0};
        std::vector<domain::generation::GhostNote> notes;
        Glide fade;
    };
    std::optional<Glide> suiteSweep_;
    std::optional<SuiteGrey> suiteGrey_;
    mutable juce::Rectangle<int> suiteDrawn_;
    int suiteSweeps_{0};
    void moveSuite();
    void paintGhosts(juce::Graphics& g,
                     juce::Rectangle<int> grid,
                     const domain::PlacementId& id,
                     const domain::TrackId& track,
                     double toBeats,
                     const std::vector<domain::generation::GhostNote>& notes,
                     float alpha,
                     double reveal) const;
    void armSuite(domain::PlacementId placement, domain::ClipId row, domain::NoteId note);
    void suiteDue(std::uint64_t ticket);
    [[nodiscard]] std::string suiteBlocked() const;
    // Shows the suite of the row in that block; why not, in French, else empty.
    std::string openSuite(domain::PlacementId placement, domain::ClipId row, bool fromProof);
    void askSuite(int variant, int tries);
    void suiteChanged(bool first);
    void shiftSuite(int delta);
    void keepSuite();
    // Erased without being kept: counted as refused. closeSuite counts nothing.
    void eraseSuite();
    void closeSuite();
    void followSuite();
    void toggleSuiteListening();
    void stopSuiteListening();
    bool suiteKey(const juce::KeyPress& key);
    bool suiteWheel(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel);
    // A click: the pause is over and the suite erased; true when it was on « Suite · Alt+S ».
    bool suiteMouseDown(juce::Point<int> point);
    void suiteMouseUp();
    void paintSuite(juce::Graphics& g, juce::Rectangle<int> grid) const;
    void paintSuiteSwitch(juce::Graphics& g, juce::Rectangle<int> chip) const;
    [[nodiscard]] juce::String suiteLabel() const;
    // As wide as the longest of its words: the bar does not move when it switches. Measured once.
    [[nodiscard]] int suiteChipWidth() const;
    // The least the chip takes, « Suite » alone: what the bar asks before it shows.
    [[nodiscard]] int suiteChipLeast() const;
    mutable int suiteChip_{0};
    void paintDetachButton(juce::Graphics& g, juce::Rectangle<int> area) const;
    [[nodiscard]] std::string suiteSentence() const;

    // Where the hand was last seen over the panel: where Ctrl+V pastes.
    juce::Point<int> pointer_;

    // The velocity strip (CanvasPanelNotes.cpp): a stroke drawn over the
    // stems of one block, sent as one group when the hand lets go; and the
    // gesture of Alt + wheel on a note.
    struct VelocityStroke
    {
        domain::PlacementId placement{};
        domain::PatternId pattern{};
        domain::ClipId clip{};
        domain::TrackId track{};
        int lane{0};
        juce::Point<int> last;
        std::vector<std::pair<domain::NoteId, int>> values;
    };
    std::optional<VelocityStroke> velocityStroke_;
    domain::TrackId stripTrack_{};
    domain::PatternId stripPattern_{}; // the chosen pattern: its blocks carry the chosen channel's band
    std::optional<domain::GestureId> velocityWheelGesture_;
    juce::uint32 lastVelocityWheelMs_{0};
    // Alt + wheel on picked notes: a gesture merges one note's velocities, not two
    // notes', so the wheel's group is undone and laid again at each notch, one entry for the gesture.
    struct WheelGroup
    {
        std::vector<std::pair<domain::ClipId, domain::Note>> before;
        std::vector<int> now;
        std::optional<domain::GroupId> group;
        bool laid{false};
    };
    std::optional<WheelGroup> wheelGroup_;
    [[nodiscard]] int yForVelocity(juce::Rectangle<int> strip, int velocity) const;
    [[nodiscard]] int velocityAtY(juce::Rectangle<int> strip, int y) const;
    [[nodiscard]] bool velocityEditable(domain::ClipId clip, domain::NoteId note) const;
    void paintVelocityStrip(juce::Graphics& g,
                            const domain::Placement& placement,
                            const domain::Pattern& pattern,
                            const BandArea& area,
                            juce::Rectangle<int> clip,
                            bool stroke) const;
    bool velocityMouseDown(const juce::MouseEvent& event);
    void strokeVelocity(juce::Point<int> to);
    void commitVelocityStroke();
    bool velocityWheel(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel);
    void closeVelocityWheel(bool onlyWhenRested = false);
    // Ctrl+A: everything where the hand works — the notes of the unfolded
    // piano roll, the pattern's notes in PAT, else every block.
    void pickAll();
    void copyPickedNotes();
    bool pasteNotesUnderHand();
    void duplicatePickedNotes();
    void editPickedNotes(
        const std::string& verb,
        const std::function<std::unique_ptr<domain::Command>(domain::ClipId, std::vector<domain::NoteId>)>&
            make);
    // Shift with ← or →: the picked notes a step aside, in one entry, as a drag
    // would move them; all of them, or none when one would leave.
    void stepPickedNotes(double beats);
    void pickPasted(domain::PlacementId placement,
                    domain::PatternId pattern,
                    const std::vector<domain::NoteId>& notes);
    domain::PatternId hoveredPattern_{};
    domain::PlacementId hoveredPlacement_{};
    domain::NoteId hoveredNote_{};
    double lastPaintMs_{0.0};

    // The picture of each block, by pattern, line, size and shade: drawn once,
    // laid as often as the block is laid (CanvasPanelNotes.cpp).
    mutable std::map<std::string, juce::Image> blockImages_;
    mutable std::uint64_t imagesVersion_{0};
    mutable std::size_t imageBuilds_{0};

    mutable Content content_;
    mutable std::size_t contentBuilds_{0};

    // The project's revision at the last change heard: what changed since is
    // what the next one has to repaint.
    std::uint64_t handledRevision_{0};

    // Last, so the first to go: no image is asked of a panel being taken
    // apart. One call per image of the screen.
    FrameTicker frames_{*this, [this] { frame(); }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CanvasPanel)
};

} // namespace daw::ui
