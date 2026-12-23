// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/DawLookAndFeel.h"
#include "daw/ui/FrameTicker.h"
#include "daw/ui/Icons.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/model/Gestures.h"
#include "daw/ui/model/Motion.h"
#include "daw/ui/model/WindowSnap.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace daw::ui
{

class GestureSheet;

// What a closed page leaves for its fade: its image, which takes no click. The page is closed
// and the pages around it have its room already: nothing waits for this.
class LeavingPage final : public juce::Component
{
public:
    explicit LeavingPage(const Tokens& tokens);
    void leave(juce::Component& page);
    void paint(juce::Graphics& g) override;

private:
    void frame();

    const Tokens& tokens_;
    juce::Image image_;
    std::optional<Glide> fade_;
    FrameTicker frames_{*this, [this] { frame(); }};

    JUCE_DECLARE_NON_COPYABLE(LeavingPage)
};

// One page of a windowed workspace: a panel in a window that moves, resizes,
// maximises and closes, over the desktop of the main window — the way FL
// Studio shows its playlist, channel rack and piano roll.
//
// It is a layout host like WorkspaceView, and for the same reason: it places
// the panel it was handed and knows nothing else about it. The panel still
// does not know where it is; it only knows it has a rectangle.
//
// The window does not remember where it goes. The view does, as fractions of
// the desktop, and hands them to the application's settings: a window moved on
// this screen reopens in the same place on the next one.
class PageWindow final : public juce::Component
{
public:
    PageWindow(const Tokens& tokens,
               DawLookAndFeel& lookAndFeel,
               juce::String title,
               std::unique_ptr<juce::Component> panel);
    ~PageWindow() override;

    // The rectangle the window may occupy. Asked for on every move, so a
    // window cannot be dragged under the bar or off the desktop.
    std::function<juce::Rectangle<int>()> desktop;

    // The other windows open on the desktop, and where they go when an edge
    // they share with this one is dragged: the same order both ways.
    // A window dragged lands on their edges; see WindowSnap.h.
    std::function<std::vector<juce::Rectangle<int>>()> neighbours;
    std::function<void(const std::vector<juce::Rectangle<int>>&)> placeNeighbours;

    std::function<void()> onClose;
    std::function<void()> onMinimise;
    std::function<void()> onMaximise;
    std::function<void()> onFront;

    // Called when the user has moved or resized the window, never when the
    // view placed it: the view stores the first and computes the second.
    std::function<void()> onMoved;

    void setActive(bool active);

    // Laid over another page (the Mixer over the rack): a line all round and a shadow under it.
    // Laid beside them, a page draws one line on its right and bottom edges, so two pages share
    // one line. The view says which, from where the pages are.
    void setRaised(bool raised);
    [[nodiscard]] bool isRaised() const noexcept { return raised_; }

    // Opened by the hand (F5, a tab): on the fluid pace the window fades in,
    // transparent to opaque (motion.duration.panel). Closing is immediate: a
    // window still fading out would still take clicks.
    void appear();
    // For a check: whether it is still on its way in.
    [[nodiscard]] bool appearing() const noexcept { return fade_.has_value(); }
    [[nodiscard]] bool isActive() const noexcept { return active_; }

    [[nodiscard]] juce::Component& panel() noexcept { return *panel_; }

    // The head's buttons (always shown, for the checks).
    [[nodiscard]] juce::Button& minimiseButton() noexcept { return minimise_; }
    [[nodiscard]] juce::Button& maximiseButton() noexcept { return maximise_; }
    [[nodiscard]] juce::Button& closeButton() noexcept { return close_; }
    // The half, quarter or whole of the desktop a drag by the head shows, while the pointer is on an
    // edge (WindowSnap.h zone()); none otherwise. In the parent's coordinates.
    [[nodiscard]] std::optional<juce::Rectangle<int>> zoneShown() const noexcept { return zone_; }

    // F1: the gestures of the page, laid over it; F1 again, Échap or a click
    // takes them away. True when they are shown after.
    bool toggleGestures(const std::vector<gestures::Gesture>& shown);
    [[nodiscard]] bool showsGestures() const noexcept { return sheet_ != nullptr; }
    // How many rows F1 has laid (every gesture of the page, none cut), the height they
    // need at this width and the room they have; more than the room scrolls. For the
    // verification; zero without the sheet.
    [[nodiscard]] std::size_t gestureRows() const noexcept;
    [[nodiscard]] int gestureRowsHeight() const noexcept;
    [[nodiscard]] int gestureRoomHeight() const noexcept;
    // How far the rows are scrolled (the top of the view, in pixels), for the verification.
    [[nodiscard]] int gestureScrolled() const noexcept;

    void paint(juce::Graphics& g) override;

    void paintOverChildren(juce::Graphics& g) override;

    // What is behind the page, from the page's corner, and its colour at a point of the page: its host
    // knows, the page does not.
    std::function<void(juce::Graphics&)> paintBehind;
    std::function<juce::Colour(const juce::Graphics&, juce::Point<float>)> colourBehind;
    void resized() override;
    void moved() override;
    void broughtToFront() override;
    void visibilityChanged() override;
    void parentHierarchyChanged() override;

    void mouseDown(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;
    void mouseUp(const juce::MouseEvent& event) override;
    void mouseDoubleClick(const juce::MouseEvent& event) override;

private:
    // Keeps the whole window inside the desktop rectangle, whatever the parent
    // is: the bar across the top is part of the parent and not of the desktop.
    class Constrainer final : public juce::ComponentBoundsConstrainer
    {
    public:
        explicit Constrainer(PageWindow& owner)
            : owner_(owner)
        {
        }

        void checkBounds(juce::Rectangle<int>& bounds,
                         const juce::Rectangle<int>& previous,
                         const juce::Rectangle<int>& limits,
                         bool stretchingTop,
                         bool stretchingLeft,
                         bool stretchingBottom,
                         bool stretchingRight) override;

        void resizeStart() override;
        void resizeEnd() override;

    private:
        PageWindow& owner_;

        // Read on the first step of a resize: the windows held to the edges
        // it moves, and where everything was. Every later step starts again
        // from there, so a neighbour that stopped at its least size does not
        // drift.
        std::optional<snap::Box> start_;
        std::vector<snap::Box> startOthers_;
        std::vector<snap::Link> links_;
    };

    [[nodiscard]] juce::Rectangle<int> titleArea() const;
    [[nodiscard]] juce::Rectangle<int> island() const;
    [[nodiscard]] bool inTitle(const juce::MouseEvent& event) const;
    // A drag by the head: the zone under the pointer, its preview, and the size the page had before it
    // was laid in one, given back when it is dragged out (the way Windows does).
    void showZone(std::optional<juce::Rectangle<int>> zone);
    std::optional<juce::Rectangle<int>> zone_;
    std::optional<juce::Point<int>> sizeBeforeZone_;
    class ZonePreview;
    std::unique_ptr<ZonePreview> preview_;

    const Tokens& tokens_;
    DawLookAndFeel& lookAndFeel_;
    juce::String title_;
    std::unique_ptr<juce::Component> panel_;

    Constrainer constrainer_{*this};
    juce::Point<int> grip_; // where the head was taken, in the page
    std::unique_ptr<juce::ResizableBorderComponent> border_;

    // Always shown, not under the pointer only.
    IconButton minimise_;
    IconButton maximise_;
    IconButton close_;
    // The shadow waits for the end of a fade: it ignores its page's alpha. One sibling laid just
    // behind the page, made once and shown or hidden: a juce::DropShadower made at each raise
    // (four windows, their listeners) slowed the change of page.
    bool raised_{false};
    class Shadow;
    std::unique_ptr<Shadow> shadow_;
    void placeShadow();
    void keepOpaque();

    std::unique_ptr<GestureSheet> sheet_;
    // F1 closed gives the keyboard back where it was.
    juce::Component::SafePointer<juce::Component> focusBeforeSheet_;
    void closeGestures();

    bool active_{false};
    bool dragging_{false};

    void frame();
    std::optional<Glide> fade_;

    // Last, so the first to go.
    FrameTicker frames_{*this, [this] { frame(); }};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PageWindow)
};

} // namespace daw::ui
