// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/FrameTicker.h"
#include "daw/ui/Glass.h"
#include "daw/ui/PageWindow.h"
#include "daw/ui/PanelRegistry.h"
#include "daw/ui/RadialMenu.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/model/Motion.h"
#include "daw/ui/workspace/LayoutTree.h"
#include "daw/ui/workspace/WorkspaceManifest.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace daw::ui
{

// The screen, built from a manifest.
//
// Hygiene rule 2 has exactly two exceptions in the whole interface: this view
// and the PageWindow it creates are the only components that call setBounds on
// a panel. The panels they hold are components they were handed by the
// registry; they know their identifiers and their rectangles, and nothing
// else about them.
//
// A manifest is laid out one of two ways:
//
//   splits   the surface is cut into panels by the layout tree, and the
//            separators are painted here — a rule drawn by a panel is a rule
//            that knows it has a neighbour;
//   windows  a bar across the top, a row of page tabs under it (hidden by
// default, the page badge and the wheel take
//            its place), and pages in
//            windows over the desktop underneath, the way FL Studio shows its
//            playlist and channel rack. F5, F6 … open a page,
//            bring it to the front, or close it when it is already there.
//
// It is also the drag-and-drop container: a sample dragged out of the browser
// page travels over the view to the rack or the playlist page it is dropped on.
class WorkspaceView final : public juce::Component,
                            public juce::DragAndDropContainer,
                            private juce::ChangeListener
{
public:
    WorkspaceView(const PanelServices& services, const PanelRegistry& registry);
    ~WorkspaceView() override;

    // Where pages are remembered between two launches: open or closed, and
    // their place as fractions of the desktop. Optional; without it every
    // launch opens the pages where the manifest says. Not the project: where a
    // window sits is a matter of this machine's screen.
    void setPageMemory(juce::PropertySet* memory) noexcept { memory_ = memory; }

    // Tears down the panels of the previous workspace and builds the new ones.
    // Switching workspace is exactly this call: the manifest is the screen.
    void show(const WorkspaceManifest& manifest);

    [[nodiscard]] const juce::String& workspaceId() const noexcept { return workspaceId_; }

    // Opens a page and brings it to the front, or closes it. The same thing
    // the tabs and the function keys do. False when the workspace has no such
    // page.
    bool showPage(std::string_view panel, bool visible);

    // Where a page stands across the desktop, as fractions: for a verification
    // whose rulers were written at another width than the manifest's.
    bool setPageColumn(std::string_view panel, double x, double width);

    // The panel of a page or of the bar, by identifier: what a scripted
    // verification drives. Null when this workspace does not hold it.
    [[nodiscard]] juce::Component* panel(std::string_view id) const;

    // What the backdrop took the last time it was drawn (for a verification).
    [[nodiscard]] double backdropTookMs() const noexcept { return backdropTookMs_; }
    // Where the logo of the backdrop lies, in this view's units.
    [[nodiscard]] juce::Rectangle<int> backdropMarkArea() const noexcept
    {
        return markPixels_.toFloat()
            .transformedBy(juce::AffineTransform::scale(1.0f / backdropScale_))
            .getSmallestIntegerContainer();
    }
    // For a check: the image of a page that was just closed, fading.
    [[nodiscard]] const juce::Component& leavingPage() const noexcept { return leaving_; }

    void paint(juce::Graphics& g) override;
    [[nodiscard]] WindowControlKind findControlAtPoint(juce::Point<float> point) const override;
    void resized() override;

    // Ctrl+Z and Ctrl+Y live here and not in a panel, for the reason hygiene
    // rule 2 exists: undo belongs to the project, not to whatever has the
    // focus. JUCE hands an unhandled key press up the parent chain, so this
    // is the last component to see it — which is exactly where a shortcut
    // that must work everywhere belongs. The page keys live here for the same
    // reason, and so does Space, which starts and stops playback.
    //
    // A text field that handles its own Ctrl+Z keeps it: typing a request to
    // the copilot and undoing a word must not undo an edit of the project.
    bool keyPressed(const juce::KeyPress& key) override;

    // F1: the gestures of the page under the pointer, else of the one in
    // front; F1 again takes them away. True when the key was used.
    // `underMouse` false: the page in front, wherever the mouse is — the File menu's entry, whose
    // mouse is on the menu.
    bool toggleGestures(bool underMouse = true);
    [[nodiscard]] bool showsGestures(std::string_view panel) const;
    // The window of a page, by its panel, for the checks; none when it has none.
    [[nodiscard]] PageWindow* pageWindow(std::string_view panel) const;
    // As the hand would drag it (for a verification).
    void movePage(std::string_view panel, juce::Rectangle<int> bounds);
    // The label a reduced page leaves at the foot of the desktop; none when it is not reduced.
    [[nodiscard]] juce::Button* reducedLabel(std::string_view panel) const;

    // The page wheel (RadialMenu.h): Tab held opens it under
    // the pointer, never while a text field has the keys. Released here when
    // Tab is no longer down; a check releases it the same way.
    bool keyStateChanged(bool isKeyDown) override;
    void releaseRadial();
    [[nodiscard]] RadialMenu& radial() noexcept { return *radial_; }
    // The wheel's eight pages, in its order (the first at the top, clockwise).
    [[nodiscard]] static const std::array<const char*, 8>& wheelPages();
    // The page in front, by its panel; empty when none is.
    [[nodiscard]] std::string frontPage() const;
    // Its title as the page badge says it; « Pages » when none is in front.
    [[nodiscard]] juce::String frontPageTitle() const;
    // For the checks: whether Tab is down, in place of the keyboard's state.
    void setTabDownForTest(std::function<bool()> down) { tabDown_ = std::move(down); }
    // For the checks: what brings the pointer to the wheel's centre when the wheel opens near an edge, in
    // place of the mouse itself.
    void setPointerMoverForTest(std::function<void(juce::Point<int>)> mover)
    {
        movePointer_ = std::move(mover);
    }

    // The row of page tabs: hidden by
    // default, the badge at the end of the bar says the page in front and Tab.
    // Shown again by Fichier > Affichage; a setting of this machine, kept in
    // the page memory.
    void setTabRowShown(bool shown);
    [[nodiscard]] bool tabRowShown() const noexcept { return tabRowShown_; }

    // The badge: the page in front by name, and "Tab". A click opens the wheel.
    [[nodiscard]] juce::TextButton& pageBadge() noexcept { return pageBadge_; }

    // The pages off the tab row in a menu, opened under `target` (the title
    // bar's « Fenêtres »). With the tab row hidden it lists every page.
    void showWindowsMenu(juce::Component& target);
    [[nodiscard]] bool hasWindowsMenu() const;
    // The pages the menu lists, in its order (the first is item 1).
    [[nodiscard]] std::vector<std::string> windowsMenuPanels() const;

private:
    bool openRadial();
    std::unique_ptr<RadialMenu> radial_;
    // Where the pointer last was over this view or any of its pages: the
    // wheel's centre, and what its release reads.
    struct PointerWatch final : juce::MouseListener
    {
        explicit PointerWatch(juce::Component& view)
            : view_(view)
        {
        }
        void mouseMove(const juce::MouseEvent& event) override
        {
            at = event.getEventRelativeTo(&view_).getPosition();
        }
        void mouseDrag(const juce::MouseEvent& event) override { mouseMove(event); }
        juce::Component& view_;
        juce::Point<int> at;
    };
    PointerWatch pointer_{*this};
    bool radialHeld_{false};
    double radialPressedAtMs_{0.0};
    std::function<bool()> tabDown_;
    std::function<void(juce::Point<int>)> movePointer_;

    // A request to see an automation line opens the playlist, where lines are.
    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    std::size_t automationRequests_{0};
    std::size_t fluxRequests_{0};
    std::size_t pageRequests_{0};

    struct Placed
    {
        juce::String id;
        std::unique_ptr<juce::Component> panel;
    };

    // One page: what the manifest said, where it is now, and its window.
    struct PageSlot
    {
        Page page;
        bool open{true};
        bool maximised{false};
        // On the right half of the desktop by F4 (the Proof panel); F4 again, a move or a
        // close gives it back its place.
        bool halved{false};
        PageFractions place{};
        bool remembered{false}; // its place came from the page memory, not the manifest
        // Reduced: closed, its name left in a label at the foot of the desktop, which gives
        // it back; its place is kept like a closed page's.
        bool minimised{false};
        std::unique_ptr<PageWindow> window;
        std::unique_ptr<juce::TextButton> tab;
        std::unique_ptr<juce::TextButton> label;
    };
    // The labels of the reduced pages, left to right from the desktop's lower left corner.
    void placeLabels();

    // A small screen: at the first placing, the pages the memory does not place take the
    // manifest's compact place when the desktop is under metric.page.compactWidth or compactHeight.
    bool compactChecked_{false};
    bool compactAsked_{false};
    void placeCompactOnce();
    void decideCompact();

    [[nodiscard]] Rect surface() const;
    [[nodiscard]] LayoutOptions options() const;

    // --- windows
    [[nodiscard]] bool windowed() const noexcept { return !pages_.empty(); }
    [[nodiscard]] juce::Rectangle<int> barArea() const;
    [[nodiscard]] juce::Rectangle<int> tabArea() const;
    // The right end of the bar's first row, where the page badge sits.
    [[nodiscard]] juce::Rectangle<int> badgeStrip() const;
    [[nodiscard]] juce::Rectangle<int> desktopArea() const;
    // What lies behind the pages: the logo in the middle, discreet,
    // the version at the foot. Painted here, never a component: it takes no click and covers nothing.
    void paintBackdrop(juce::Graphics& g, juce::Point<int> origin);
    // The ground at a point of this view, as this engine draws it, without its noise.
    [[nodiscard]] juce::Colour groundAt(const juce::Graphics& g, juce::Point<float> at) const;
    // The ground, then what is read on it: the logo and the version show whole or not at all, a page's
    // edge leaving no sliver of them in a gap between two pages.
    struct Backdrop
    {
        juce::Image ground;
        juce::Image mark;
        juce::Image said;
    };
    std::map<int, Backdrop> backdrops_; // by kind of image: a snapshot in light mode is Direct2D's
    juce::Rectangle<int> markPixels_;
    juce::Rectangle<int> saidPixels_;
    float backdropScale_{1.0f};
    juce::Point<int> backdropPixels_;
    double backdropTookMs_{0.0};

    void buildPages(const WindowedLayout& layout);
    void placePage(PageSlot& slot);
    void setOpen(PageSlot& slot, bool open);
    void bringToFront(PageSlot& slot);
    // Another open page lies over it, by more than the shared edge raiseOverlapping() allows.
    [[nodiscard]] bool covered(const PageSlot& slot) const;
    void markActive(const PageSlot* front);
    // A page laid over a page under it is raised (a line all round, a shadow); the others are not.
    void raiseOverlapping();
    void remember(const PageSlot& slot) const;
    void recall(PageSlot& slot) const;
    [[nodiscard]] PageSlot* slotFor(std::string_view panel);

    PanelServices services_;
    LeavingPage leaving_{services_.tokens};
    const PanelRegistry& registry_;
    juce::PropertySet* memory_{nullptr};

    LayoutNode layout_;
    juce::String workspaceId_;

    // A hash of the manifest's pages, part of every remembered key.
    juce::String layoutSignature_;
    std::vector<Placed> panels_;
    std::vector<PageSlot> pages_;

    // The pages off the tab band, in a menu, now the title
    // bar's: six tabs, as FL keeps a few buttons and the rest in its menus.
    [[nodiscard]] bool inWindowsMenu(const PageSlot& slot) const;

    bool tabRowShown_{false};
    juce::TextButton pageBadge_;
    void updateBadge();
    // The badge swells on a spring when the page in front changes.
    Spring badgeSpring_;
    std::unique_ptr<FrameTicker> badgeTicker_;
    void swellBadge();
    // The band in glass, over the ground behind the pages; frozen again when its place or the
    // screen's scale changes. The shell's menus and buttons and the transport lie on it unfilled.
    FrozenGlass bandGlass_;
    juce::Rectangle<int> bandGlassArea_;
    float bandGlassScale_{0.0f};
    [[nodiscard]] juce::Rectangle<int> bandArea() const;
    // Left of the badge: F1 by a click, the gestures of the page in front.
    std::unique_ptr<juce::TextButton> help_;

public:
    [[nodiscard]] juce::Button* helpButton() noexcept { return help_.get(); } // null without pages

private:
    // True while this view is placing windows itself: a window it moves is not
    // a window the user moved, and must not be remembered as one.
    bool placing_{false};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WorkspaceView)
};

} // namespace daw::ui
