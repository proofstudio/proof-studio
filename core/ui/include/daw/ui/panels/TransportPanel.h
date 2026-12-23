// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"
#include "daw/ui/FrameTicker.h"
#include "daw/ui/Icons.h"
#include "daw/ui/PanelRegistry.h"
#include "daw/ui/PlayKey.h"
#include "daw/ui/model/TrackColours.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace daw::ui
{

// Play, stop, the playhead, the tempo, undo and redo. The workspace switch has
// moved to the title bar: it does not act on the music.
//
// Every button goes through the bus, including undo and redo, in « … »:
// the panel holds no state of its own about the project, and asks the bus
// what it is allowed to offer. A redo that is offered because the panel thinks
// something was undone lies the first time a command arrives from elsewhere —
// from MCP, from a copilot, from a replay.
//
// PAT and SONG choose what play plays: the pattern being edited, alone and
// looping from its start, or the whole arrangement. The two buttons are one
// transient command each, and the lit one is read from the transport state,
// so a copilot that switches mode lights the right button with no code here.
//
// The playhead is the exception, and a deliberate one. It does not come from
// the project: it comes from the clock, at every image of the screen, because
// that is where it actually is.
//
// The pattern being edited is chosen here, next to PAT, the way FL keeps it
// in its toolbar: the chooser and "+ Pattern". The rack only brings
// sounds in, and the piano roll writes in the pattern this chooser names.
// Choosing is not an edit: it goes to the Selection, never to the bus.
//
// The tempo and the signature are FL's readouts:
//   wheel over the tempo             the project's tempo, one BPM a notch
//   double-click on the tempo        type it in place
//   right-click on the tempo         a menu: type it, or automate it
//   wheel over the signature         the numerator, one a notch
//   double-click on the signature    type it in place: "6/8"
// A turn of the wheel is one history entry, however many notches it counted.
// A value typed in place: Entrée keeps it,
// Échap gives the old one back, a click elsewhere keeps it as Entrée would;
// nothing is written before, and no box opens.
// The tempo shown is the project's — the point at the origin — even where the
// tempo is automated further on; the caption says when it is.
//
// A click on the position shows it in bars or in time, a setting of this
// machine (PositionReadoutHost).
class TransportPanel final : public juce::Component,
                             public juce::TooltipClient,
                             private juce::ChangeListener,
                             private juce::AsyncUpdater
{
public:
    explicit TransportPanel(const PanelContext& context);
    ~TransportPanel() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

    void mouseDown(const juce::MouseEvent& event) override;
    void mouseDoubleClick(const juce::MouseEvent& event) override;
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;
    // What is not a control on the band moves the window, as a title bar does.
    [[nodiscard]] WindowControlKind findControlAtPoint(juce::Point<float> point) const override;
    // What the readouts do, said under the pointer.
    [[nodiscard]] juce::String getTooltip() override;

    // The last entry of the chooser, "Cloner …": a copy of the pattern shown,
    // with a line of its own, chosen and shown in PAT. One
    // history entry. Called by the verification too.
    void clonePattern();

    // A right-click on the chooser: « Cloner » and
    // « Supprimer « … »… », which asks first, says how many blocks go with
    // it, and removes it in one entry (pattern.remove). Where the chooser is,
    // for the verification's hand.
    [[nodiscard]] juce::Rectangle<int> patternChooserBounds() const { return patternChooser_.getBounds(); }

    // What the live line says: the track the keys play, the octave, the
    // take. Read by the verification.
    [[nodiscard]] juce::String liveLine() const { return liveLine_.getText(); }
    [[nodiscard]] bool keyboardButtonLit() const { return keyboard_.getToggleState(); }
    [[nodiscard]] bool recordButtonLit() const { return record_.getToggleState(); }

    // Whether every control of the line is on it: a control with no room is
    // taken off whole, and the verification says so at the size the window opens.
    [[nodiscard]] bool lineComplete() const;
    // Undo and redo on the line: at the opening size the « ? » can send the click to « … »,
    // never them.
    [[nodiscard]] bool undoOnLine() const { return undo_.isVisible() && redo_.isVisible(); }

    // « … » at the end of the line: undo, redo, the computer's keyboard, its
    // velocity and the count-in, always; then
    // what does not fit: each control taken off the line is an item, the
    // same action; nothing is lost at the narrowest window. Where the button
    // is, and the items it offers, in their order.
    [[nodiscard]] juce::Rectangle<int> moreBounds() const;
    [[nodiscard]] std::vector<std::string> moreLabels();
    // Where the arrow keys find an item: the items before it that can be
    // chosen, plus one; 0 if it is not there or cannot be chosen.
    [[nodiscard]] int morePosition(const std::string& label);
    void showMoreMenu();

    // « Montre-moi »: where a target of the guide is on the line, by the spot its table
    // names (ui::guide::Target::spot); « … » when the control went into it; nothing for another spot.
    // `inMore` says the control is in « … ».
    [[nodiscard]] std::optional<juce::Rectangle<int>> guideSpot(std::string_view spot, bool& inMore) const;

    // Where the readouts are drawn. The verification aims at them.
    [[nodiscard]] juce::Rectangle<int> positionArea() const { return readoutArea(0); }
    [[nodiscard]] juce::String positionShown() const { return lastPosition_; }
    [[nodiscard]] juce::Rectangle<int> tempoArea() const { return readoutArea(1); }
    // The x of each filet between two groups of the line, for the checks.
    [[nodiscard]] const std::vector<int>& filets() const noexcept { return separators_; }
    // The play button, for the checks.
    [[nodiscard]] const PlayKey& playKey() const noexcept { return *play_; }
    [[nodiscard]] juce::Rectangle<int> signatureArea() const { return readoutArea(2); }

    // The field a value is typed in, where it is read; null when none is open.
    // The verification types in it.
    [[nodiscard]] juce::TextEditor* fieldInPlace() { return inPlace_.isVisible() ? &inPlace_ : nullptr; }

    // The menu a right-click on the tempo opens, in its order.
    enum TempoMenu
    {
        typeTempoItem = 1,
        automateTempoItem = 2
    };

private:
    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void frame();
    void handleAsyncUpdate() override;

    // Pattern mode plays the pattern the chooser shows, and nothing else.
    void followCurrentPattern();
    void rebuildPatternChooser();
    void createPattern();

    void refresh();
    void paintReadout(juce::Graphics& g,
                      juce::Rectangle<int> area,
                      const juce::String& value,
                      const juce::String& label,
                      bool strong,
                      bool alarm = false) const;

    [[nodiscard]] juce::String positionText() const;
    [[nodiscard]] juce::String tempoText() const;
    [[nodiscard]] juce::String signatureText() const;

    // 0 the position, 1 the tempo, 2 the signature.
    [[nodiscard]] juce::Rectangle<int> readoutArea(int index) const;
    // The value of a readout, above its caption: where a value is typed in place.
    [[nodiscard]] juce::Rectangle<int> valueArea(int index) const;

    // A value typed where it is read: `keep` gets the text when it is kept.
    void typeInPlace(juce::Rectangle<int> area,
                     const juce::String& text,
                     const juce::Font& font,
                     const juce::String& hint,
                     std::function<void(const juce::String&)> keep);
    void closeInPlace(bool keep);
    juce::TextEditor inPlace_;
    std::function<void(const juce::String&)> inPlaceKeep_;
    juce::Component::SafePointer<juce::Component> inPlaceBefore_; // the focus given back
    juce::String inPlaceOpened_; // the text shown: kept untouched, nothing is written
    // Each readout where the line laid it; one with no room has no width.
    std::array<juce::Rectangle<int>, 3> readouts_;
    juce::Rectangle<int> modes_; // the capsule behind PAT and SONG
    bool positionSmall_{false};  // a window too narrow for it in its big figures
    // Where the groups of the line end, for the filets paint() draws.
    std::vector<int> separators_;

    // The band's line: PAT and SONG on the left, play on the very middle, the readouts on the right.
    void layoutLine();
    juce::String laidSignature_; // the line gives it its width, and is laid again when it changes

    // An item of the « … » menu: the control it stands for, its state and its action;
    // a velocity or a pattern chosen in a list has the choices as children.
    struct MoreEntry
    {
        std::string label;
        bool ticked{false};
        bool enabled{true};
        std::function<void()> act;
        std::vector<MoreEntry> children;
    };
    [[nodiscard]] std::vector<MoreEntry> moreEntries();

    void showTempoMenu();
    void typeTempo();
    void typeSignature();
    void automateTempo();

    // The gesture a turn of the wheel runs in, opened by its first notch and
    // closed when the wheel has rested long enough.
    [[nodiscard]] domain::ExecuteOptions wheelOptions(const std::string& label);
    void closeWheelGesture();

    const Tokens& tokens_;
    DawLookAndFeel& lookAndFeel_;
    domain::CommandBus& bus_;
    const domain::ProjectState& state_;
    ProjectObserver& project_;
    const TransportClock& clock_;
    Selection& selection_;

    std::unique_ptr<IconButton> rewind_;
    std::unique_ptr<PlayKey> play_;
    LevelSource& levels_;
    int workspacesOffered_{1};
    std::unique_ptr<IconButton> stop_;

    juce::TextButton patternMode_{"PAT"};
    juce::TextButton songMode_{"SONG"};

    juce::ComboBox patternChooser_;
    TrackColours colours_; // the dots of each pattern's channels, in the chooser
    // What the chooser was last built from: built again only when it changes,
    // not at each Space.
    std::string chooserBuiltFrom_;

    // The chooser opens its list on a left click; a right-click opens its menu.
    struct ChooserMenu final : juce::MouseListener
    {
        explicit ChooserMenu(TransportPanel& owner)
            : owner_{owner}
        {
        }
        void mouseDown(const juce::MouseEvent& event) override
        {
            if (event.mods.isPopupMenu())
                owner_.showPatternMenu();
        }
        TransportPanel& owner_;
    };
    ChooserMenu chooserMenu_{*this};
    GlyphButton addPattern_{tokens_, Icon::plus, tr("+ Pattern")};
    void showPatternMenu();
    void askRemovePattern();

public:
    // The pattern's length by hand, typed in place over the
    // chooser, in bars.
    void askPatternLength();
    void fitPatternLength();

private:
    // Playing live: the take, the computer's keyboard as a piano, the
    // click, the count-in, the keys' velocity, and a line that says which
    // track the keys play and what the last take did. The keyboard, its
    // velocity and the count-in are not on the line: « … » acts through
    // them, and the line says what is played only while something is.
    LiveHost& live_;
    PositionReadoutHost& positionReadout_;
    GlyphButton more_{tokens_, Icon::more, u8"\u2026"};
    GlyphButton record_{tokens_, Icon::record, u8"\u25CF", "color.accent.record"};
    juce::TextButton keyboard_{tr("Clavier")};
    GlyphButton metronome_{tokens_, Icon::metronome, tr("Métronome")};
    GlyphButton undo_{tokens_, Icon::undo, tr("Annuler##action")};
    GlyphButton redo_{tokens_, Icon::redo, tr("Rétablir")};
    juce::TextButton countIn_{tr("Décompte")};
    juce::Slider velocity_;
    juce::Label liveLine_;
    juce::String lastLive_;
    bool liveWorthSaying_{false};
    void refreshLive();
    void sayLiveElsewhere();

    // What the last refresh drew, so a tick that changes nothing repaints
    // nothing. The readout is redrawn thirty times a second and the rest of the
    // panel almost never.
    juce::String lastPosition_;
    juce::String lastNotice_; // the sound card, under the position

    std::optional<domain::GestureId> wheelGesture_;
    juce::uint32 lastWheelMs_{0};

    // Last, so the first to go: no image is asked of a panel being taken
    // apart. One call per image of the screen.
    FrameTicker frames_{*this, [this] { frame(); }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TransportPanel)
};

} // namespace daw::ui
