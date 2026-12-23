// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/WorkspaceView.h"

#include "daw/domain/Tr.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/ui/Band.h"
#include "daw/ui/Icons.h"
#include "daw/ui/Typing.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>

namespace daw::ui
{
namespace
{

// The function keys a page may be bound to, by the name the manifest uses.
[[nodiscard]] int functionKeyCode(const std::string& name)
{
    static const int codes[] = {juce::KeyPress::F1Key,
                                juce::KeyPress::F2Key,
                                juce::KeyPress::F3Key,
                                juce::KeyPress::F4Key,
                                juce::KeyPress::F5Key,
                                juce::KeyPress::F6Key,
                                juce::KeyPress::F7Key,
                                juce::KeyPress::F8Key,
                                juce::KeyPress::F9Key,
                                juce::KeyPress::F10Key,
                                juce::KeyPress::F11Key,
                                juce::KeyPress::F12Key};

    if (name.size() < 2 || name.front() != 'F')
        return 0;

    const auto number = std::atoi(name.c_str() + 1);
    if (number < 1 || number > 12)
        return 0;

    return codes[number - 1];
}

[[nodiscard]] Rect toRect(juce::Rectangle<int> area)
{
    return Rect{area.getX(), area.getY(), area.getWidth(), area.getHeight()};
}

[[nodiscard]] juce::Rectangle<int> toJuce(Rect rect)
{
    return {rect.x, rect.y, rect.width, rect.height};
}

} // namespace

WorkspaceView::WorkspaceView(const PanelServices& services, const PanelRegistry& registry)
    : services_(services)
    , registry_(registry)
{
    setLookAndFeel(&services_.lookAndFeel);
    setOpaque(true); // paint() fills the whole rectangle: what is behind is never painted
    addChildComponent(leaving_);

    // Without this, a click on a panel that wants no focus leaves the key
    // press with nobody to hand it to.
    setWantsKeyboardFocus(true);

    automationRequests_ = services_.selection.automationRequests();
    fluxRequests_ = services_.selection.fluxRequests();
    services_.selection.addChangeListener(this);
    pageRequests_ = services_.proof.pageRequests();
    services_.proof.addChangeListener(this);

    radial_ = std::make_unique<RadialMenu>(services_.tokens, services_.lookAndFeel);
    radial_->onChoose = [this](const std::string& panel)
    {
        // A page chosen on the wheel is opened, or brought to the front; never
        // closed, as a function key pressed on the page in front does.
        if (auto* slot = slotFor(panel); slot != nullptr)
        {
            if (slot->open)
                bringToFront(*slot);
            else
                setOpen(*slot, true);
        }
        radial_->toFront(false);
    };
    addChildComponent(*radial_);
    addMouseListener(&pointer_, true);
    tabDown_ = [] { return juce::KeyPress::isKeyCurrentlyDown(juce::KeyPress::tabKey); };
    movePointer_ = [this](juce::Point<int> to) { juce::Desktop::setMousePosition(localPointToGlobal(to)); };
}

WorkspaceView::~WorkspaceView()
{
    services_.selection.removeChangeListener(this);
    services_.proof.removeChangeListener(this);
    removeMouseListener(&pointer_);
    pages_.clear();
    panels_.clear();
    setLookAndFeel(nullptr);
}

void WorkspaceView::show(const WorkspaceManifest& manifest)
{
    pages_.clear();
    panels_.clear();

    layout_ = manifest.layout;
    workspaceId_ = juce::String(manifest.id);
    if (memory_ != nullptr)
        tabRowShown_ = memory_->getIntValue("view.tabRow", 0) != 0;
    pageBadge_.setVisible(false); // buildPages() shows it; fixed splits have no pages

    if (manifest.windows.has_value())
    {
        for (const auto& id : manifest.windows->bar)
        {
            PanelContext context{services_, id};
            auto panel = registry_.create(context);
            addAndMakeVisible(*panel);
            panels_.push_back(Placed{juce::String(id), std::move(panel)});
        }

        buildPages(*manifest.windows);
    }
    else
    {
        // The order is the one the layout places them in, so the rectangles
        // that come back from layoutPanels() line up with this list index for
        // index.
        for (const auto& id : manifest.placedPanels())
        {
            PanelContext context{services_, id};
            auto panel = registry_.create(context);

            addAndMakeVisible(*panel);
            panels_.push_back(Placed{juce::String(id), std::move(panel)});
        }
    }

    resized();
    repaint();

    // The view takes the focus when the screen is built, so a shortcut works
    // before anything has been clicked. A panel that wants the focus takes it
    // from here on the first click, and the key press still comes back up.
    grabKeyboardFocus();
}

// --- windows ----------------------------------------------------------------

void WorkspaceView::buildPages(const WindowedLayout& layout)
{
    pages_.reserve(layout.pages.size());

    juce::String described;
    for (const auto& page : layout.pages)
        described << page.panel << ':' << page.x << ',' << page.y << ',' << page.width << ',' << page.height
                  << ';';
    layoutSignature_ = juce::String::toHexString(described.hashCode64());

    for (const auto& page : layout.pages)
    {
        PanelContext context{services_, page.panel, true};

        PageSlot slot{};
        slot.page = page;
        slot.open = page.open;
        slot.place = PageFractions{page.x, page.y, page.width, page.height};
        recall(slot);

        slot.window = std::make_unique<PageWindow>(services_.tokens,
                                                   services_.lookAndFeel,
                                                   juce::String::fromUTF8(page.title.c_str()),
                                                   registry_.create(context));

        const auto label = page.shortcut.empty() ? page.title : page.title + "  " + page.shortcut;
        slot.tab = std::make_unique<juce::TextButton>(juce::String::fromUTF8(label.c_str()));
        slot.tab->setClickingTogglesState(false);
        slot.label = std::make_unique<juce::TextButton>(juce::String::fromUTF8(page.title.c_str()));
        slot.label->setWantsKeyboardFocus(false);
        const auto give =
            page.shortcut.empty() ? tr("Rendre la page") : tr("Rendre la page ({1})", page.shortcut);
        slot.label->setTooltip(DawLookAndFeel::keysSaid(juce::String::fromUTF8(give.c_str())));
        DawLookAndFeel::makePill(*slot.label);

        pages_.push_back(std::move(slot));
    }

    // Wired once the vector no longer moves: each callback finds its slot by
    // panel name, never by an address that a reallocation would invalidate.
    for (auto& slot : pages_)
    {
        const auto name = slot.page.panel;
        auto& window = *slot.window;

        window.desktop = [this] { return desktopArea(); };

        // The windows it can land on and be held to: the others open and not
        // maximised, in the order of the pages, both ways.
        const auto others = [this, name]
        {
            std::vector<PageSlot*> found;
            for (auto& other : pages_)
            {
                if (other.page.panel != name && other.open && !other.maximised && other.window->isVisible())
                    found.push_back(&other);
            }
            return found;
        };
        window.neighbours = [others]
        {
            std::vector<juce::Rectangle<int>> areas;
            for (const auto* other : others())
                areas.push_back(other->window->getBounds());
            return areas;
        };
        window.paintBehind = [this, &window](juce::Graphics& g) { paintBackdrop(g, window.getPosition()); };
        window.colourBehind = [this, &window](const juce::Graphics& g, juce::Point<float> at)
        { return groundAt(g, at + window.getPosition().toFloat()); };
        window.placeNeighbours = [this, others](const std::vector<juce::Rectangle<int>>& areas)
        {
            const auto found = others();
            for (std::size_t index = 0; index < found.size() && index < areas.size(); ++index)
            {
                auto& other = *found[index];
                if (other.window->getBounds() == areas[index])
                    continue;
                other.window->setBounds(areas[index]);
                other.place = pageFractions(toRect(areas[index]), toRect(desktopArea()));
                remember(other);
            }
        };

        window.onClose = [this, name]
        {
            if (auto* found = slotFor(name); found != nullptr)
                setOpen(*found, false);
        };

        window.onMinimise = [this, name]
        {
            if (auto* found = slotFor(name); found != nullptr)
            {
                setOpen(*found, false);
                found->minimised = true;
                remember(*found);
                placeLabels();
            }
        };
        slot.label->onClick = [this, name]
        {
            if (auto* found = slotFor(name); found != nullptr)
                setOpen(*found, true);
        };

        window.onMaximise = [this, name]
        {
            if (auto* found = slotFor(name); found != nullptr)
            {
                found->maximised = !found->maximised;
                found->halved = false;
                placePage(*found);
                bringToFront(*found);
            }
        };

        window.onFront = [this, name]
        {
            if (auto* found = slotFor(name); found != nullptr)
                markActive(found);
        };

        window.onMoved = [this, name]
        {
            auto* found = slotFor(name);
            if (found == nullptr || placing_)
                return;

            // A moved window is no longer maximised: the user has put it
            // somewhere, and that somewhere is what is remembered.
            found->maximised = false;
            found->halved = false;
            found->place = pageFractions(toRect(found->window->getBounds()), toRect(desktopArea()));
            remember(*found);
            raiseOverlapping();
        };

        slot.tab->onClick = [this, name]
        {
            if (auto* found = slotFor(name); found != nullptr)
            {
                if (found->open && found->window->isActive())
                    setOpen(*found, false);
                else
                    setOpen(*found, true);
            }
        };

        if (slot.page.tab)
            addChildComponent(*slot.tab);
        slot.tab->setVisible(slot.page.tab && tabRowShown_);
        addChildComponent(*slot.window);
        slot.window->setVisible(slot.open);
        slot.tab->setToggleState(slot.open, juce::dontSendNotification);
    }

    // The badge, over the end of the bar.
    pageBadge_.setWantsKeyboardFocus(false);
    DawLookAndFeel::makePill(pageBadge_);
    pageBadge_.onClick = [this]
    {
        // Opened by a click, not by Tab held: the wheel stays and a click
        // chooses. At the middle of the view: under the badge, in a corner of
        // the window, half of it would be cut off.
        pointer_.at = getLocalBounds().getCentre();
        if (!radial_->isOpen() && openRadial())
            radialHeld_ = false;
    };
    addAndMakeVisible(pageBadge_);
    pageBadge_.toFront(false);

    help_ = std::make_unique<GlyphButton>(services_.tokens, Icon::help, "?");
    help_->setWantsKeyboardFocus(false);
    help_->setTooltip(DawLookAndFeel::keysSaid(tr("Les gestes de la page (F1)")));
    help_->onClick = [this] { static_cast<void>(toggleGestures(false)); };
    addAndMakeVisible(*help_);
    help_->toFront(false);

    // The last open page in the manifest's order starts in front.
    for (auto slot = pages_.rbegin(); slot != pages_.rend(); ++slot)
    {
        if (slot->open)
        {
            markActive(&*slot);
            break;
        }
    }
    updateBadge();
}

bool WorkspaceView::inWindowsMenu(const PageSlot& slot) const
{
    // "À propos" is the File menu's. With the tab row hidden, no page has a
    // tab to reach it by: the menu lists them all.
    return (!slot.page.tab || !tabRowShown_) && slot.page.panel != "about";
}

std::vector<std::string> WorkspaceView::windowsMenuPanels() const
{
    std::vector<std::string> names;
    for (const auto& slot : pages_)
        if (inWindowsMenu(slot))
            names.push_back(slot.page.panel);
    return names;
}

bool WorkspaceView::hasWindowsMenu() const
{
    return !windowsMenuPanels().empty();
}

void WorkspaceView::setTabRowShown(bool shown)
{
    if (tabRowShown_ == shown)
        return;
    tabRowShown_ = shown;
    if (memory_ != nullptr)
        memory_->setValue("view.tabRow", shown ? 1 : 0);
    for (auto& slot : pages_)
        slot.tab->setVisible(shown && slot.page.tab);
    resized();
    repaint();
}

juce::String WorkspaceView::frontPageTitle() const
{
    const auto front = frontPage();
    const auto found = std::find_if(
        pages_.begin(), pages_.end(), [&front](const PageSlot& slot) { return slot.page.panel == front; });
    return front.empty() || found == pages_.end() ? juce::String{"Pages"}
                                                  : juce::String::fromUTF8(found->page.title.c_str());
}

void WorkspaceView::updateBadge()
{
    const auto text = frontPageTitle() + juce::String::fromUTF8(u8"  ·  Tab");
    if (text == pageBadge_.getButtonText())
        return;
    const auto first = pageBadge_.getButtonText().isEmpty();
    pageBadge_.setButtonText(text);
    // A new page in front: the badge swells from its centre and settles. Never at launch, while a
    // verification holds the screen still, nor with « Réduire les animations ».
    if (first || !pageBadge_.isShowing() || !FrameTicker::animates() || FrameTicker::reduced())
        return;
    const auto& tokens = services_.tokens;
    badgeSpring_ = Spring{tokens.number("motion.badge.from"),
                          1.0,
                          0.0,
                          FrameTicker::nowMs(),
                          tokens.number("motion.spring.page.stiffness"),
                          tokens.number("motion.spring.page.damping")};
    swellBadge();
    if (badgeTicker_ == nullptr)
        badgeTicker_ = std::make_unique<FrameTicker>(*this, [this] { swellBadge(); });
}

void WorkspaceView::swellBadge()
{
    const auto now = FrameTicker::nowMs();
    if (badgeSpring_.done(now, 0.001, 0.01))
    {
        pageBadge_.setTransform({});
        // Never freed inside its own call.
        juce::MessageManager::callAsync(
            [safe = juce::Component::SafePointer<WorkspaceView>{this}]
            {
                // Not one a new page restarted meanwhile.
                if (safe != nullptr && safe->badgeSpring_.done(FrameTicker::nowMs(), 0.001, 0.01))
                    safe->badgeTicker_.reset();
            });
        return;
    }
    const auto scale = static_cast<float>(badgeSpring_.at(now));
    const auto centre = pageBadge_.getBounds().getCentre().toFloat();
    pageBadge_.setTransform(juce::AffineTransform::scale(scale, scale, centre.x, centre.y));
}

void WorkspaceView::showWindowsMenu(juce::Component& target)
{
    juce::PopupMenu menu;
    const auto names = windowsMenuPanels();
    for (std::size_t index = 0; index < names.size(); ++index)
    {
        const auto& slot = *slotFor(names[index]);
        // Its key at the right of the line, as every menu says it.
        juce::PopupMenu::Item item{juce::String::fromUTF8(slot.page.title.c_str())};
        item.itemID = static_cast<int>(index + 1);
        item.isTicked = slot.open;
        item.shortcutKeyDescription = juce::String::fromUTF8(slot.page.shortcut.c_str());
        menu.addItem(std::move(item));
    }
    juce::Component::SafePointer<WorkspaceView> safe{this};
    menu.showMenuAsync(
        juce::PopupMenu::Options{}.withTargetComponent(&target),
        [safe, names](int chosen)
        {
            if (safe == nullptr || chosen <= 0 || chosen > static_cast<int>(names.size()))
                return;
            // Opened and in front, or closed when it is — in front for the eye too: a
            // ticked page another one covers is shown, never closed.
            if (auto* found = safe->slotFor(names[static_cast<std::size_t>(chosen - 1)]); found != nullptr)
                safe->setOpen(*found, !(found->open && found->window->isActive() && !safe->covered(*found)));
        });
}

WorkspaceView::PageSlot* WorkspaceView::slotFor(std::string_view panel)
{
    const auto found = std::find_if(
        pages_.begin(), pages_.end(), [panel](const PageSlot& slot) { return slot.page.panel == panel; });
    return found == pages_.end() ? nullptr : &(*found);
}

juce::Rectangle<int> WorkspaceView::barArea() const
{
    auto area = getLocalBounds();
    // The band is there even without a panel on it: the shell's menus and buttons lie on it.
    const auto band = services_.tokens.integer("metric.transport.height");
    return area.removeFromTop(services_.tokens.integer("metric.page.gap") +
                              band * juce::jmax(1, static_cast<int>(panels_.size())));
}

juce::Rectangle<int> WorkspaceView::badgeStrip() const
{
    // Left of the window's buttons, which the shell lays on the band's end.
    const auto edges =
        bandEdges(services_.tokens, getWidth(), static_cast<int>(services_.workspaces.available().size()));
    const auto gap = services_.tokens.integer("metric.page.gap");
    auto first =
        barArea().withTrimmedTop(gap).removeFromTop(services_.tokens.integer("metric.transport.height"));
    first.removeFromRight(gap + edges.buttons + services_.tokens.integer("space.xs"));
    return first.removeFromRight(services_.tokens.integer("metric.transport.badgeWidth"));
}

juce::Rectangle<int> WorkspaceView::tabArea() const
{
    auto area = getLocalBounds();
    area.removeFromTop(barArea().getHeight());
    return area.removeFromTop(tabRowShown_ ? services_.tokens.integer("metric.page.tabHeight") : 0);
}

juce::Rectangle<int> WorkspaceView::desktopArea() const
{
    auto area = getLocalBounds();
    area.removeFromTop(barArea().getHeight() + tabArea().getHeight());
    // Half the gap: each page leaves the other half around itself (PageWindow::island).
    return area.reduced(services_.tokens.integer("metric.page.gap") / 2);
}

void WorkspaceView::placePage(PageSlot& slot)
{
    const auto desktop = toRect(desktopArea());

    const PageLimits limits{services_.tokens.integer("metric.page.minWidth"),
                            services_.tokens.integer("metric.page.minHeight")};

    // Halved (F4): the right half of the desktop, the place as a fraction of it.
    const auto bounds =
        slot.maximised ? desktop
        : slot.halved
            ? pageBounds(0.5, 0.0, 0.5, 1.0, desktop, limits)
            : pageBounds(slot.place.x, slot.place.y, slot.place.width, slot.place.height, desktop, limits);

    placing_ = true;
    slot.window->setBounds(toJuce(bounds));
    placing_ = false;
}

void WorkspaceView::setOpen(PageSlot& slot, bool open)
{
    const auto appearing = open && !slot.window->isVisible() && isShowing();
    if (!open && slot.window->isVisible() && isShowing() && FrameTicker::animates())
        leaving_.leave(*slot.window);
    slot.open = open;
    // Opened or closed by any way, a reduced page is reduced no more; the reducing sets it again after.
    slot.minimised = false;
    if (!open && slot.halved)
    {
        slot.halved = false; // closed, it comes back at its place
        placePage(slot);
    }
    slot.window->setVisible(open);
    if (appearing)
        slot.window->appear();
    slot.tab->setToggleState(open, juce::dontSendNotification);

    if (open)
    {
        placePage(slot);
        bringToFront(slot);
    }
    else if (slot.window->isActive())
    {
        // The focus goes back to the view, so the keys still reach it.
        slot.window->setActive(false);
        grabKeyboardFocus();
    }
    // Closed, the page in front is no longer this one.
    updateBadge();
    raiseOverlapping();
    placeLabels();

    remember(slot);
}

void WorkspaceView::placeLabels()
{
    const auto& tokens = services_.tokens;
    const auto height = tokens.integer("metric.row.large");
    const auto space = tokens.integer("space.sm");
    auto row = desktopArea().reduced(space).removeFromBottom(height);
    const auto font = services_.lookAndFeel.typography().sans("font.size.body", "font.weight.semibold");
    for (auto& slot : pages_)
    {
        // A child only while its page is reduced: hidden, it would still be a button named like the page.
        if (!slot.minimised)
        {
            removeChildComponent(slot.label.get());
            continue;
        }
        addAndMakeVisible(*slot.label);
        const auto width = juce::GlyphArrangement::getStringWidthInt(font, slot.label->getButtonText()) +
                           tokens.integer("space.lg") * 2;
        slot.label->setBounds(row.removeFromLeft(width));
        row.removeFromLeft(space);
        // Over the pages, as FL leaves its reduced windows.
        slot.label->toFront(false);
    }
}

juce::Button* WorkspaceView::reducedLabel(std::string_view panel) const
{
    for (const auto& slot : pages_)
    {
        if (slot.page.panel == panel)
            return slot.minimised ? slot.label.get() : nullptr;
    }
    return nullptr;
}

void WorkspaceView::bringToFront(PageSlot& slot)
{
    slot.window->toFront(false);
    markActive(&slot);
}

void WorkspaceView::markActive(const PageSlot* front)
{
    for (auto& slot : pages_)
        slot.window->setActive(&slot == front);
    updateBadge();
    raiseOverlapping();
    placeLabels(); // a page brought to the front never covers the label of a reduced one
}

void WorkspaceView::raiseOverlapping()
{
    // More than half a gap in common: pages laid side by side by the hand or by rounding share an edge or
    // a pixel, and are not raised. Past that, an opaque page's gap would cover the other's island.
    const auto edge = services_.tokens.integer("metric.page.gap") / 2;
    for (auto& slot : pages_)
    {
        auto raised = false;
        if (slot.open && !slot.maximised)
        {
            const auto above = getIndexOfChildComponent(slot.window.get());
            for (const auto& other : pages_)
            {
                const auto shared = slot.window->getBounds().getIntersection(other.window->getBounds());
                raised = raised || (&other != &slot && other.open && other.window->isVisible() &&
                                    getIndexOfChildComponent(other.window.get()) < above &&
                                    shared.getWidth() > edge && shared.getHeight() > edge);
            }
        }
        slot.window->setRaised(raised);
    }
}

bool WorkspaceView::covered(const PageSlot& slot) const
{
    const auto edge = services_.tokens.integer("metric.page.gap") / 2;
    const auto below = getIndexOfChildComponent(slot.window.get());
    return std::any_of(pages_.begin(),
                       pages_.end(),
                       [&](const PageSlot& other)
                       {
                           const auto shared =
                               slot.window->getBounds().getIntersection(other.window->getBounds());
                           return &other != &slot && other.open && other.window->isVisible() &&
                                  getIndexOfChildComponent(other.window.get()) > below &&
                                  shared.getWidth() > edge && shared.getHeight() > edge;
                       });
}

void WorkspaceView::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    // A page the Proof panel opens: the Kit, or the Mixer on its buses.
    if (source == &services_.proof)
    {
        if (const auto asked = services_.proof.pageRequests(); asked != pageRequests_)
        {
            pageRequests_ = asked;
            if (auto* slot = slotFor(services_.proof.page() == "buses" ? "mixer" : services_.proof.page());
                slot != nullptr)
            {
                if (slot->open)
                    bringToFront(*slot);
                else
                    setOpen(*slot, true);
                // The canvas, where a door tries something, comes out and keeps the keys without
                // passing over the panel; a page the panel opens (the Kit) comes over it.
                if (auto* proof = slotFor("copilot");
                    services_.proof.page() == "canvas" && proof != nullptr && proof != slot && proof->open)
                {
                    proof->window->toFront(false);
                    raiseOverlapping();
                }
            }
        }
        return;
    }
    if (source != &services_.selection)
        return;

    // « Voir dans le flux »: the flux comes to the front, opened if closed.
    if (const auto asked = services_.selection.fluxRequests(); asked != fluxRequests_)
    {
        fluxRequests_ = asked;
        // The flux is a view of the Mixer.
        auto* slot = slotFor("flux");
        if (slot == nullptr)
            slot = slotFor("mixer");
        if (slot != nullptr)
        {
            if (slot->open)
                bringToFront(*slot);
            else
                setOpen(*slot, true);
        }
    }

    const auto requests = services_.selection.automationRequests();
    if (requests == automationRequests_)
        return;
    automationRequests_ = requests;

    // Closed or behind another page, the canvas comes to the front.
    if (auto* slot = slotFor("canvas"); slot != nullptr)
    {
        if (slot->open)
            bringToFront(*slot);
        else
            setOpen(*slot, true);
    }
}

bool WorkspaceView::setPageColumn(std::string_view panel, double x, double width)
{
    auto* slot = slotFor(panel);
    if (slot == nullptr)
        return false;

    slot->place.x = x;
    slot->place.width = width;
    placePage(*slot);
    return true;
}

bool WorkspaceView::showPage(std::string_view panel, bool visible)
{
    auto* slot = slotFor(panel);
    if (slot == nullptr)
        return false;

    setOpen(*slot, visible);
    return true;
}

juce::Component* WorkspaceView::panel(std::string_view id) const
{
    for (const auto& placed : panels_)
    {
        if (placed.id == juce::String(std::string{id}))
            return placed.panel.get();
    }

    for (const auto& slot : pages_)
    {
        if (slot.page.panel == id)
            return &slot.window->panel();
    }

    return nullptr;
}

// The key carries a signature of the manifest's pages: when a manifest gains a
// page or moves one, the places kept for the old layout would lay the new one
// under them, so they are dropped and the manifest's own layout is used again.
void WorkspaceView::remember(const PageSlot& slot) const
{
    if (memory_ == nullptr)
        return;

    const auto key = "page." + workspaceId_ + "." + layoutSignature_ + "." + juce::String(slot.page.panel);
    // A sixth field, written only for a reduced page, so an older Proof still reads
    // every other one; five fields read as not reduced.
    auto value = juce::String(slot.open ? 1 : 0) + ";" + juce::String(slot.place.x, 4) + ";" +
                 juce::String(slot.place.y, 4) + ";" + juce::String(slot.place.width, 4) + ";" +
                 juce::String(slot.place.height, 4);
    if (slot.minimised)
        value += ";1";
    memory_->setValue(key, value);
}

void WorkspaceView::recall(PageSlot& slot) const
{
    if (memory_ == nullptr)
        return;

    const auto key = "page." + workspaceId_ + "." + layoutSignature_ + "." + juce::String(slot.page.panel);
    const auto parts = juce::StringArray::fromTokens(memory_->getValue(key), ";", {});
    if (parts.size() != 5 && parts.size() != 6)
        return;

    // A stored place that is not a place is ignored rather than trusted: the
    // manifest's own place is always there to fall back on.
    const auto fraction = [&parts](int index) { return parts[index].getDoubleValue(); };
    if (fraction(3) <= 0.0 || fraction(4) <= 0.0)
        return;

    slot.open = parts[0].getIntValue() != 0;
    slot.minimised = !slot.open && parts.size() == 6 && parts[5].getIntValue() != 0;
    slot.place = PageFractions{fraction(1), fraction(2), fraction(3), fraction(4)};
    slot.remembered = true;
}

void WorkspaceView::placeCompactOnce()
{
    // Not at the first layout: the window has not its size yet (892 × 494 inside a window of 1280, seen by
    // the passes). Once the window is laid, after the layouts that are waiting.
    if (compactChecked_ || compactAsked_)
        return;
    compactAsked_ = true;
    juce::Component::SafePointer<WorkspaceView> safe{this};
    juce::MessageManager::callAsync(
        [safe]
        {
            if (safe != nullptr)
                safe->decideCompact();
        });
}

void WorkspaceView::decideCompact()
{
    const auto desktop = desktopArea();
    const auto& tokens = services_.tokens;
    compactChecked_ = true;
    if (desktop.getWidth() >= tokens.integer("metric.page.compactWidth") &&
        desktop.getHeight() >= tokens.integer("metric.page.compactHeight"))
    {
        juce::Logger::writeToLog("disposition : " + juce::String{desktop.getWidth()} + " x " +
                                 juce::String{desktop.getHeight()} + ", les places du manifeste");
        return;
    }
    for (auto& slot : pages_)
    {
        if (slot.remembered || !slot.page.compact.has_value())
            continue;
        const auto& compact = *slot.page.compact;
        slot.place = PageFractions{compact.x, compact.y, compact.width, compact.height};
        slot.open = compact.open;
        slot.window->setVisible(slot.open);
        slot.tab->setToggleState(slot.open, juce::dontSendNotification);
        placePage(slot);
    }
    raiseOverlapping();
    juce::Logger::writeToLog(juce::String::fromUTF8("disposition : petit écran (") +
                             juce::String{desktop.getWidth()} + " x " + juce::String{desktop.getHeight()} +
                             "), les places du compact");
}

// --- shared -------------------------------------------------------------------

// The wheel's eight pages, always in this order and at these places: the
// hand learns where a page is.
const std::array<const char*, 8>& WorkspaceView::wheelPages()
{
    static const std::array<const char*, 8> order{
        "canvas", "channel_rack", "mixer", "browser", "copilot", "history", "direction", "plugin_chain"};
    return order;
}

bool WorkspaceView::openRadial()
{
    std::vector<RadialMenu::Sector> sectors;
    for (const auto* panel : wheelPages())
    {
        RadialMenu::Sector sector;
        sector.panel = panel;
        if (const auto* slot = slotFor(panel); slot != nullptr)
        {
            sector.name = juce::String::fromUTF8(slot->page.title.c_str());
            sector.key = juce::String{slot->page.shortcut};
            sector.front = slot->open && slot->window->isActive();
        }
        else
        {
            sector.exists = false;
        }
        sectors.push_back(std::move(sector));
    }
    radialPressedAtMs_ = FrameTicker::nowMs();
    radialHeld_ = true;
    // Escape and the repeats of Tab come here while it is open.
    grabKeyboardFocus();
    // Near an edge the wheel is kept whole in the view, and the pointer brought to its centre, as Blender
    // does (it was cut off by the window). Without the pointer at the centre, releasing Tab at
    // once would choose the sector the pointer happens to lie in.
    const auto reach =
        services_.tokens.integer("metric.radial.radius") + services_.tokens.integer("metric.page.gap");
    const auto disc = keptInside(Rect{pointer_.at.x - reach, pointer_.at.y - reach, 2 * reach, 2 * reach},
                                 toRect(getLocalBounds()));
    if (const juce::Point<int> centre{disc.x + reach, disc.y + reach}; centre != pointer_.at)
    {
        movePointer_(centre);
        pointer_.at = centre;
    }
    radial_->open(std::move(sectors), pointer_.at);
    return true;
}

std::string WorkspaceView::frontPage() const
{
    for (const auto& slot : pages_)
        if (slot.open && slot.window->isActive())
            return slot.page.panel;
    return {};
}

void WorkspaceView::releaseRadial()
{
    if (!radialHeld_)
        return;
    radialHeld_ = false;
    const auto at = pointer_.at;
    // A brief press with the pointer still in the centre: the wheel stays,
    // and a click chooses.
    const auto brief = FrameTicker::nowMs() - radialPressedAtMs_ <
                       static_cast<double>(services_.tokens.integer("motion.duration.briefPress"));
    if (brief && !radial_->sectorAt(at).has_value())
        return;
    radial_->chooseAt(at);
}

bool WorkspaceView::keyStateChanged(bool isKeyDown)
{
    if (radialHeld_ && !tabDown_())
        releaseRadial();
    return juce::Component::keyStateChanged(isKeyDown);
}

bool WorkspaceView::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress{juce::KeyPress::tabKey})
    {
        if (radialHeld_ || radial_->isOpen())
            return true; // the key repeating while held
        // A text field keeps the key, and the terminal; so does a view where pages are not.
        if (typesText(juce::Component::getCurrentlyFocusedComponent()) || !windowed())
            return false;
        return openRadial();
    }
    if (radial_->isOpen() && key == juce::KeyPress{juce::KeyPress::escapeKey})
    {
        radialHeld_ = false;
        radial_->close();
        return true;
    }

    const auto undo = juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0};
    const auto redo = juce::KeyPress{'y', juce::ModifierKeys::ctrlModifier, 0};
    const auto redoAlternative =
        juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::shiftModifier, 0};

    if (key == undo)
    {
        static_cast<void>(services_.bus.undo());
        return true;
    }

    if (key == redo || key == redoAlternative)
    {
        static_cast<void>(services_.bus.redo());
        return true;
    }

    // Space starts and stops, from anywhere the key reaches: a text field that
    // takes the space keeps it, so typing a request to the copilot never
    // starts the song.
    if (key == juce::KeyPress{juce::KeyPress::spaceKey})
    {
        // The toggle decides on the engine, not on the domain: the engine is
        // what is heard. The decision is logged with both, because a Space
        // that started the song instead of stopping it is one of the shapes
        // of an intermittent "no effect".
        // « Avant » or « Après » of a mix or of a bus sounding: Espace silences it and starts nothing
        // (the song started over it, the same sound twice).
        if (services_.mix.listening() || services_.buses.listening())
        {
            services_.mix.stopListening();
            services_.buses.stopListening();
            return true;
        }
        const auto enginePlaying = services_.clock.isPlaying();
        juce::Logger::writeToLog(juce::String("ui: Space -> ") + (enginePlaying ? "stop" : "play") +
                                 " (engine " + (enginePlaying ? "playing" : "stopped") + ", domain " +
                                 (services_.state.transport().playing ? "playing" : "stopped") + ")");
        if (enginePlaying)
            static_cast<void>(services_.bus.execute(std::make_unique<domain::TransportStop>()));
        else
            static_cast<void>(services_.bus.execute(std::make_unique<domain::TransportPlay>()));
        return true;
    }

    // Ctrl+T: the computer's keyboard plays the chosen track, or stops,
    // the shortcut FL gives the same button.
    if (key == juce::KeyPress{'t', juce::ModifierKeys::ctrlModifier, 0})
    {
        services_.live.setKeyboardPlaying(!services_.live.keyboardPlaying());
        return true;
    }

    // Ctrl+R: a take starts, or ends and is written.
    if (key == juce::KeyPress{'r', juce::ModifierKeys::ctrlModifier, 0})
    {
        services_.live.toggleRecording();
        return true;
    }

    // F1: the gestures of the page under the pointer, else of the one in
    // front, laid over it.
    if (key == juce::KeyPress{juce::KeyPress::F1Key})
        return toggleGestures();

    // F4: the Proof panel on the right half of
    // the desktop, its terminal given the keys; F4 again gives it back its place.
    if (key == juce::KeyPress{juce::KeyPress::F4Key})
        if (auto* proof = slotFor("copilot"); proof != nullptr)
        {
            if (proof->open && proof->halved)
            {
                proof->halved = false;
                placePage(*proof);
                bringToFront(*proof);
                return true;
            }
            // Halved before it opens: a closed panel shows straight at its half, never first at its place.
            proof->maximised = false;
            proof->halved = true;
            if (!proof->open)
                setOpen(*proof, true);
            placePage(*proof);
            bringToFront(*proof);
            services_.proof.askTerminal();
            return true;
        }

    // A page key opens its page, brings it to the front, or closes it when it
    // is already the one in front — the way F5, F6 and F7 behave in FL.
    for (auto& slot : pages_)
    {
        const auto code = functionKeyCode(slot.page.shortcut);
        if (code == 0 || key.getKeyCode() != code || key.getModifiers().isAnyModifierKeyDown())
            continue;

        if (slot.open && slot.window->isActive())
            setOpen(slot, false);
        else if (slot.open)
            bringToFront(slot);
        else
            setOpen(slot, true);

        return true;
    }

    // F7, as FL's « Toggle Piano roll »: the roll
    // unfolded on the Toile page into its big window, and back. No page takes F7.
    if (key == juce::KeyPress{juce::KeyPress::F7Key} && services_.rollWindow.toggle())
        return true;

    // F3 asks for the flux, which the Mixer shows: it opens
    // the Mixer on its flux, or closes it when it is the one in front.
    if (key == juce::KeyPress{juce::KeyPress::F3Key} && slotFor("flux") == nullptr)
    {
        if (auto* mixer = slotFor("mixer");
            mixer != nullptr && mixer->open && mixer->window->isActive() && services_.selection.fluxShown())
            setOpen(*mixer, false);
        else
            services_.selection.showInFlux({});
        return true;
    }

    return false;
}

bool WorkspaceView::toggleGestures(bool underMouse)
{
    const auto mouse = getLocalPoint(nullptr, juce::Desktop::getMousePosition());
    // The page in front under the mouse, by the order the windows are stacked in, never one hidden
    // behind it (F1 landed on a covered page at the first press); no page
    // under the mouse, the one in front.
    PageSlot* target = nullptr;
    PageSlot* active = nullptr;
    PageSlot* frontMost = nullptr; // the page in front by the order of the windows (the « ? »)
    int front = -1;
    int frontOrder = -1;
    for (auto& slot : pages_)
    {
        if (!slot.open || slot.window == nullptr)
            continue;
        if (slot.window->showsGestures())
        {
            slot.window->toggleGestures({});
            return true;
        }
        if (slot.window->isActive())
            active = &slot;
        const auto order = getIndexOfChildComponent(slot.window.get());
        if (slot.window->isVisible() && order > frontOrder)
        {
            frontOrder = order;
            frontMost = &slot;
        }
        if (underMouse && order > front && slot.window->getBounds().contains(mouse))
        {
            front = order;
            target = &slot;
        }
    }
    if (target == nullptr)
        target = active != nullptr ? active : frontMost;
    if (target == nullptr)
        return false;
    // The Mixer on its flux says the flux's gestures.
    const auto flux = target->page.panel == "mixer" && services_.selection.fluxShown();
    target->window->toggleGestures(gestures::of(flux ? "flux" : target->page.panel));
    return true;
}

bool WorkspaceView::showsGestures(std::string_view panel) const
{
    return std::any_of(pages_.begin(),
                       pages_.end(),
                       [panel](const PageSlot& slot) {
                           return slot.page.panel == panel && slot.window != nullptr &&
                                  slot.window->showsGestures();
                       });
}

PageWindow* WorkspaceView::pageWindow(std::string_view panel) const
{
    for (const auto& slot : pages_)
        if (slot.page.panel == panel)
            return slot.window.get();
    return nullptr;
}

Rect WorkspaceView::surface() const
{
    // Under the band: the shell's menus and buttons lie on it, whatever is shown below.
    const auto band =
        services_.tokens.integer("metric.transport.height") + services_.tokens.integer("metric.page.gap");
    return Rect{0, band, getWidth(), getHeight() - band};
}

LayoutOptions WorkspaceView::options() const
{
    LayoutOptions layoutOptions{};
    layoutOptions.separator = services_.tokens.integer("stroke.hairline");
    return layoutOptions;
}

juce::Component::WindowControlKind WorkspaceView::findControlAtPoint(juce::Point<float> point) const
{
    // Around the band, the window's own edge of it: a title bar moves the window. Rectangles only.
    if (!windowed() || !barArea().toFloat().contains(point))
        return WindowControlKind::client;
    return bandArea().toFloat().contains(point) ? WindowControlKind::client : WindowControlKind::caption;
}

juce::Rectangle<int> WorkspaceView::bandArea() const
{
    const auto gap = services_.tokens.integer("metric.page.gap");
    return barArea().withTrimmedTop(gap).reduced(gap, 0);
}

namespace
{
[[nodiscard]] bool drawnInSoftware(const juce::Graphics& g)
{
    return g.getInternalContext().getPreferredImageTypeForTemporaryImages()->getTypeID() ==
           juce::SoftwareImageType{}.getTypeID();
}
} // namespace

void WorkspaceView::paintBackdrop(juce::Graphics& g, juce::Point<int> origin)
{
    const auto area = getLocalBounds();
    if (area.isEmpty())
        return;

    // Drawn once per size and scale: a page dragged over it uncovers an image, nothing more.
    const auto scale = FrameTicker::screenScale(*this);
    const auto wide = juce::roundToInt(static_cast<float>(area.getWidth()) * scale);
    const auto high = juce::roundToInt(static_cast<float>(area.getHeight()) * scale);
    // One per engine. The software renderer took 17 ms to draw the whole image through what the pages leave,
    // twice at each command in light mode: there the ground is flat, the logo and the version on it.
    const auto kind = g.getInternalContext().getPreferredImageTypeForTemporaryImages();
    const auto software = drawnInSoftware(g);
    // One size at a time: the logo's and the version's places are for all of them.
    if (backdropScale_ != scale || backdropPixels_ != juce::Point<int>{wide, high})
        backdrops_.clear();
    backdropPixels_ = {wide, high};
    auto& drawn = backdrops_[kind->getTypeID()];
    if (!drawn.ground.isValid())
    {
        const auto startedAt = juce::Time::getMillisecondCounterHiRes();
        const auto& tokens = services_.tokens;
        backdropScale_ = scale;

        const auto whole = area.toFloat();
        const auto centre = desktopArea().getCentre().toFloat();

        // By hand: the glow and the base are a few levels apart, and 8 bits show them as rings. One
        // noise on the three channels (interleaved gradient noise) takes each level across its step.
        juce::Image ground{juce::Image::ARGB, wide, high, false, juce::SoftwareImageType{}};
        if (software)
        {
            ground.clear(ground.getBounds(), tokens.colour("color.surface.base"));
        }
        else
        {
            const auto glow = tokens.colour("color.surface.baseGlow");
            const auto base = tokens.colour("color.surface.base");
            const auto from = centre * scale;
            const auto reach = from.getDistanceFrom(whole.getBottomRight() * scale);
            const auto fraction = [](float value) { return value - std::floor(value); };
            const juce::Image::BitmapData pixels{ground, juce::Image::BitmapData::writeOnly};
            for (auto y = 0; y < high; ++y)
            {
                auto* line = reinterpret_cast<juce::PixelARGB*>(pixels.getLinePointer(y));
                const auto dy = static_cast<float>(y) - from.y;
                for (auto x = 0; x < wide; ++x)
                {
                    const auto dx = static_cast<float>(x) - from.x;
                    const auto share = std::min(1.0f, std::sqrt(dx * dx + dy * dy) / reach);
                    const auto noise = fraction(52.9829189f * fraction(0.06711056f * static_cast<float>(x) +
                                                                       0.00583715f * static_cast<float>(y)));
                    const auto level = [share, noise](juce::uint8 a, juce::uint8 b)
                    {
                        return static_cast<juce::uint8>(
                            static_cast<float>(a) + (static_cast<float>(b) - static_cast<float>(a)) * share +
                            noise);
                    };
                    line[x].setARGB(255,
                                    level(glow.getRed(), base.getRed()),
                                    level(glow.getGreen(), base.getGreen()),
                                    level(glow.getBlue(), base.getBlue()));
                }
            }
        }
        drawn.ground = kind->convert(ground);
        // Composed on a copy, then cut out: the ground stays bare for what a page covers in part.
        auto composed = drawn.ground.createCopy();
        {
            juce::Graphics into{composed};
            into.addTransform(juce::AffineTransform::scale(scale));

            // The stroke of the logo, its point at its end, a little above the middle.
            auto stroke = juce::Drawable::parseSVGPath(
                "M44 104 C 54 104, 56 84, 64 84 S 74 124, 82 124 S 90 96, 96 100 "
                "L 112 120 L 156 70");
            const auto logo = stroke.getBounds();
            const auto units = tokens.number("metric.backdrop.markWidth") / logo.getWidth();
            stroke.applyTransform(
                juce::AffineTransform::translation(-logo.getCentre())
                    .scaled(units)
                    .translated(centre.x, centre.y - tokens.number("metric.backdrop.lift")));
            into.setColour(tokens.colour("color.backdrop.mark"));
            into.strokePath(stroke,
                            juce::PathStrokeType{tokens.number("metric.backdrop.stroke"),
                                                 juce::PathStrokeType::curved,
                                                 juce::PathStrokeType::rounded});
            const auto dot = tokens.number("metric.backdrop.dot");
            into.setColour(tokens.colour("color.backdrop.point"));
            into.fillEllipse(
                juce::Rectangle<float>{dot * 2.0f, dot * 2.0f}.withCentre(stroke.getCurrentPosition()));
            markPixels_ = (stroke.getBounds().expanded(tokens.number("metric.backdrop.stroke") + dot) * scale)
                              .getSmallestIntegerContainer();

            into.setColour(tokens.colour("color.text.tertiary"));
            const auto font =
                services_.lookAndFeel.typography().sans("font.size.caption", "font.weight.regular");
            into.setFont(font);
            const auto said = juce::String::fromUTF8(
                (services_.about.name() + " · " + services_.about.version() + " " +
                 juce::String::fromUTF8(u8"\u00b7").toStdString() + tr(" Windows 64 bits"))
                    .c_str());
            const auto line = whole.withTop(whole.getBottom() - tokens.number("metric.row.large"));
            into.setOpacity(1.0f);
            into.drawText(said, line.toNearestInt(), juce::Justification::centred, false);
            saidPixels_ = (line.withSizeKeepingCentre(juce::GlyphArrangement::getStringWidth(font, said) +
                                                          tokens.number("space.xl"),
                                                      line.getHeight()) *
                           scale)
                              .getSmallestIntegerContainer();
        }
        const auto picture = composed.getBounds();
        markPixels_ = markPixels_.getIntersection(picture);
        saidPixels_ = saidPixels_.getIntersection(picture);
        drawn.mark = composed.getClippedImage(markPixels_).createCopy();
        drawn.said = composed.getClippedImage(saidPixels_).createCopy();
        backdropTookMs_ = juce::Time::getMillisecondCounterHiRes() - startedAt;
    }
    g.setOpacity(1.0f);
    const auto place = [&](const juce::Image& image, juce::Point<int> pixels)
    {
        // A page repaints its gap and corners through here: most miss the logo, and draw none of it.
        const auto at =
            (juce::Rectangle<int>{pixels.getX(), pixels.getY(), image.getWidth(), image.getHeight()}
                 .toFloat() /
             scale)
                .translated(-static_cast<float>(origin.getX()), -static_cast<float>(origin.getY()));
        if (!g.getClipBounds().toFloat().intersects(at))
            return;
        g.drawImageTransformed(
            image,
            juce::AffineTransform::scale(1.0f / scale)
                .translated(static_cast<float>(pixels.getX()) / scale - static_cast<float>(origin.getX()),
                            static_cast<float>(pixels.getY()) / scale - static_cast<float>(origin.getY())));
    };
    if (software)
        g.fillAll(services_.tokens.colour("color.surface.base"));
    else
        place(drawn.ground, {});
    // Always painted, the pages over them (a choice): a sliver of the mark may show in the gap between two
    // pages.
    place(drawn.mark, markPixels_.getPosition());
    place(drawn.said, saidPixels_.getPosition());
}

juce::Colour WorkspaceView::groundAt(const juce::Graphics& g, juce::Point<float> at) const
{
    if (drawnInSoftware(g))
        return services_.tokens.colour("color.surface.base");
    const auto from = desktopArea().getCentre().toFloat();
    const auto reach = from.getDistanceFrom(getLocalBounds().toFloat().getBottomRight());
    return services_.tokens.colour("color.surface.baseGlow")
        .interpolatedWith(services_.tokens.colour("color.surface.base"),
                          std::min(1.0f, from.getDistanceFrom(at) / reach));
}

void WorkspaceView::movePage(std::string_view panel, juce::Rectangle<int> bounds)
{
    if (auto* page = pageWindow(panel); page != nullptr)
        page->setBounds(bounds);
}

void WorkspaceView::paint(juce::Graphics& g)
{
    g.fillAll(services_.tokens.colour("color.surface.base"));

    if (windowed())
    {
        paintBackdrop(g, {});
        // The band in glass over that ground, the one picture it covers: painted again, not snapshot, for a
        // snapshot would take the band with it.
        const auto band = bandArea();
        const auto scale = FrameTicker::screenScale(*this);
        // Frozen again too when « Verre » or the light pace comes back on (it froze nothing while off).
        if (band != bandGlassArea_ || scale != bandGlassScale_ ||
            (!bandGlass_.frozen() && FrozenGlass::active()))
        {
            bandGlassArea_ = band;
            bandGlassScale_ = scale;
            bandGlass_.freezeOver(band.toFloat(),
                                  services_.tokens.number("radius.page"),
                                  services_.tokens,
                                  scale,
                                  [this](juce::Graphics& under) { paintBackdrop(under, {}); });
        }
        bandGlass_.paint(g, services_.tokens);
        g.setColour(services_.tokens.colour("color.surface.panel"));

        auto tabs = tabArea();
        if (tabs.isEmpty())
            return;
        g.fillRect(tabs);
        g.setColour(services_.tokens.colour("color.border.hairline"));
        g.fillRect(tabs.removeFromBottom(services_.tokens.integer("stroke.hairline")));
        return;
    }

    g.setColour(services_.tokens.colour("color.border.hairline"));
    for (const auto& rule : layoutSeparators(layout_, surface(), options()))
        g.fillRect(rule.x, rule.y, rule.width, rule.height);
}

void WorkspaceView::resized()
{
    radial_->setBounds(getLocalBounds());

    if (windowed())
    {
        // Each panel of the bar has the whole row: the transport keeps its middle on the middle of
        // the window, and leaves the ends of the band to what lies on them.
        const auto pageGap = services_.tokens.integer("metric.page.gap");
        auto bar = barArea().withTrimmedTop(pageGap);
        const auto strip = badgeStrip();
        for (auto& placed : panels_)
        {
            // Short of the band's rounded ends, which the shell's two parts draw, as much on each side.
            const auto row = bar.removeFromTop(services_.tokens.integer("metric.transport.height"));
            placed.panel->setBounds(row.reduced(pageGap + services_.tokens.integer("radius.page"), 0));
        }
        pageBadge_.setBounds(strip.withSizeKeepingCentre(
            strip.getWidth(), services_.tokens.integer("metric.transport.badgeHeight")));
        const auto help = services_.tokens.integer("metric.row.medium");
        if (help_ != nullptr)
            help_->setBounds(juce::Rectangle<int>{help, help}.withCentre(
                {strip.getX() - services_.tokens.integer("space.xs") - help / 2, strip.getCentreY()}));

        auto tabs =
            tabArea().reduced(services_.tokens.integer("space.sm"), services_.tokens.integer("space.xs"));

        // On a narrow screen the tabs share the bar instead of running past
        // the window (at 1280 px, the copilot's was gone).
        const auto gap = services_.tokens.integer("space.xs");
        const auto count = static_cast<int>(
            std::count_if(pages_.begin(), pages_.end(), [](const auto& slot) { return slot.page.tab; }));
        const auto width = count > 0 ? std::min(services_.tokens.integer("metric.page.tabWidth"),
                                                (tabs.getWidth() - gap * (count - 1)) / count)
                                     : 0;
        for (auto& slot : pages_)
        {
            if (!slot.page.tab)
                continue;
            slot.tab->setBounds(tabs.removeFromLeft(width));
            tabs.removeFromLeft(gap);
        }

        // Pages keep their place as fractions, so a larger main window gives
        // larger pages instead of a band of empty desktop.
        placeCompactOnce();
        for (auto& slot : pages_)
            placePage(slot);
        raiseOverlapping();
        placeLabels();

        return;
    }

    const auto placed = layoutPanels(layout_, surface(), options());

    for (std::size_t index = 0; index < panels_.size() && index < placed.size(); ++index)
    {
        const auto& bounds = placed[index].bounds;
        panels_[index].panel->setBounds(bounds.x, bounds.y, bounds.width, bounds.height);
    }
}

} // namespace daw::ui
