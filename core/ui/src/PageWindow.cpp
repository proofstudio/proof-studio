// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/PageWindow.h"

#include "daw/domain/Tr.h"
#include "daw/ui/GestureSheetView.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace daw::ui
{
namespace
{

// Every edge has to stay on the desktop: a window whose title bar has left the
// screen is a window that cannot be moved back or closed.
constexpr int wholeWindow = 1 << 20;

snap::Box toBox(juce::Rectangle<int> area)
{
    return {area.getX(), area.getY(), area.getWidth(), area.getHeight()};
}

juce::Rectangle<int> toArea(snap::Box box)
{
    return {box.x, box.y, box.width, box.height};
}

} // namespace

void PageWindow::Constrainer::checkBounds(juce::Rectangle<int>& bounds,
                                          const juce::Rectangle<int>& previous,
                                          const juce::Rectangle<int>& limits,
                                          bool stretchingTop,
                                          bool stretchingLeft,
                                          bool stretchingBottom,
                                          bool stretchingRight)
{
    const auto area = owner_.desktop ? owner_.desktop() : limits;
    ComponentBoundsConstrainer::checkBounds(
        bounds, previous, area, stretchingTop, stretchingLeft, stretchingBottom, stretchingRight);

    // The edges of the desktop and of the other windows hold the hand.
    std::vector<snap::Box> others;
    if (owner_.neighbours)
    {
        for (const auto& other : owner_.neighbours())
            others.push_back(toBox(other));
    }
    const auto reach = owner_.tokens_.integer("metric.page.snap");
    const unsigned edges = (stretchingLeft ? snap::left : 0U) | (stretchingTop ? snap::top : 0U) |
                           (stretchingRight ? snap::right : 0U) | (stretchingBottom ? snap::bottom : 0U);

    if (edges == 0U)
    {
        bounds = toArea(snap::moved(toBox(bounds), toBox(area), others, reach));
        return;
    }

    if (!start_.has_value())
    {
        start_ = toBox(previous);
        startOthers_ = others;
        links_ = snap::linked(*start_, edges, startOthers_);
    }

    auto box = snap::resized(toBox(bounds), edges, toBox(area), startOthers_, reach);
    if (!links_.empty())
    {
        auto followed = snap::follow(*start_,
                                     box,
                                     links_,
                                     startOthers_,
                                     owner_.tokens_.integer("metric.page.minWidth"),
                                     owner_.tokens_.integer("metric.page.minHeight"));
        box = followed.window;
        if (owner_.placeNeighbours)
        {
            std::vector<juce::Rectangle<int>> placed;
            for (const auto& other : followed.others)
                placed.push_back(toArea(other));
            owner_.placeNeighbours(placed);
        }
    }
    bounds = toArea(box);
}

void PageWindow::Constrainer::resizeStart()
{
    // Resized by the hand: the size it is given is its own, no longer a zone's.
    owner_.sizeBeforeZone_.reset();
    start_.reset();
    startOthers_.clear();
    links_.clear();
}

void PageWindow::Constrainer::resizeEnd()
{
    if (owner_.onMoved)
        owner_.onMoved();
}

// Under the pages it falls on, never on the page itself, which is opaque and covers the middle.
class PageWindow::Shadow final : public juce::Component
{
public:
    explicit Shadow(const PageWindow& page)
        : page_(page)
    {
        setInterceptsMouseClicks(false, false);
        setAccessible(false);
    }

    void paint(juce::Graphics& g) override
    {
        const auto area = getLocalArea(&page_, page_.island());
        g.excludeClipRegion(area);
        const auto radius = page_.tokens_.integer("metric.page.shadow");
        juce::DropShadow{page_.tokens_.colour("color.shadow.page"), radius, {0, radius / 4}}.drawForRectangle(
            g, area);
    }

private:
    const PageWindow& page_;
};

// Where a page dragged by its head will lie once let go: the half, the quarter or the
// whole of the desktop, laid behind the page in the accent, as Windows shows it.
class PageWindow::ZonePreview final : public juce::Component
{
public:
    explicit ZonePreview(const Tokens& tokens)
        : tokens_(tokens)
    {
        setInterceptsMouseClicks(false, false);
        setAccessible(false);
    }

    void paint(juce::Graphics& g) override
    {
        // As a page lies there: half the gap left all round.
        const auto area = getLocalBounds().reduced(tokens_.integer("metric.page.gap") / 2).toFloat();
        const auto corner = tokens_.number("radius.page");
        g.setColour(tokens_.colour("color.state.selected"));
        g.fillRoundedRectangle(area, corner);
        g.setColour(tokens_.colour("color.accent.fill"));
        const auto line = tokens_.number("stroke.focus");
        g.drawRoundedRectangle(area.reduced(line * 0.5f), corner, line);
    }

private:
    const Tokens& tokens_;
};

PageWindow::PageWindow(const Tokens& tokens,
                       DawLookAndFeel& lookAndFeel,
                       juce::String title,
                       std::unique_ptr<juce::Component> panel)
    : tokens_(tokens)
    , lookAndFeel_(lookAndFeel)
    , title_(std::move(title))
    , panel_(std::move(panel))
    , minimise_(tokens, Icon::windowMinimise, tr("Réduire"))
    , maximise_(tokens, Icon::windowMaximise, tr("Agrandir"))
    , close_(tokens, Icon::windowClose, tr("Fermer"))
    , shadow_(std::make_unique<Shadow>(*this))
{
    preview_ = std::make_unique<ZonePreview>(tokens_);
    setLookAndFeel(&lookAndFeel_);
    // An island, and still opaque on the desktop: paint() lays what is behind in its gap and
    // corners, so a repaint inside the page never reaches the desktop under it.
    keepOpaque();

    addAndMakeVisible(*panel_);

    // A click anywhere in the page brings it to the front, the way a window
    // does: the panel's own clicks are heard here too, and passed on untouched.
    panel_->addMouseListener(this, true);

    constrainer_.setMinimumSize(tokens_.integer("metric.page.minWidth"),
                                tokens_.integer("metric.page.minHeight"));
    constrainer_.setMinimumOnscreenAmounts(wholeWindow, wholeWindow, wholeWindow, wholeWindow);

    // Added after the panel so it sits above it; it only answers on its edges.
    border_ = std::make_unique<juce::ResizableBorderComponent>(this, &constrainer_);
    border_->setBorderThickness(juce::BorderSize<int>{tokens_.integer("metric.page.border")});
    addAndMakeVisible(*border_);

    // Icons of the house, never characters; the cross reddens.
    for (auto* button : {&minimise_, &maximise_, &close_})
    {
        DawLookAndFeel::makeGhost(*button);
        button->setWantsKeyboardFocus(false);
        addAndMakeVisible(*button);
    }
    close_.setHoverColour("color.accent.danger");
    minimise_.onClick = [this]
    {
        if (onMinimise)
            onMinimise();
    };
    maximise_.onClick = [this]
    {
        if (onMaximise)
            onMaximise();
    };
    close_.onClick = [this]
    {
        if (onClose)
            onClose();
    };
}

PageWindow::~PageWindow()
{
    panel_->removeMouseListener(this);
    setLookAndFeel(nullptr);
}

LeavingPage::LeavingPage(const Tokens& tokens)
    : tokens_(tokens)
{
    setInterceptsMouseClicks(false, false);
    setWantsKeyboardFocus(false);
}

void LeavingPage::leave(juce::Component& page)
{
    image_ = FrameTicker::imageOf(page, page.getLocalBounds());
    setBounds(page.getBounds());
    setAlpha(1.0f);
    fade_ =
        Glide{1.0, 0.0, FrameTicker::nowMs(), static_cast<double>(tokens_.integer("motion.duration.leave"))};
    toBehind(&page);
    setVisible(true);
}

void LeavingPage::paint(juce::Graphics& g)
{
    g.setOpacity(1.0f);
    g.drawImage(image_, getLocalBounds().toFloat());
}

void LeavingPage::frame()
{
    if (!fade_.has_value())
        return;
    const auto now = FrameTicker::nowMs();
    setAlpha(static_cast<float>(fade_->at(now)));
    if (fade_->done(now))
    {
        fade_.reset();
        setVisible(false);
        image_ = {};
    }
}

void PageWindow::appear()
{
    if (!FrameTicker::animates())
    {
        fade_.reset();
        keepOpaque();
        setAlpha(1.0f);
        setTransform({});
        return;
    }

    // Transparent while it fades: an opaque window would hide what is under
    // it from the repaint, and what is under it shows through.
    setAlpha(0.0f);
    setTransform(juce::AffineTransform::translation(0.0f, tokens_.number("metric.page.rise")));
    fade_ =
        Glide{0.0, 1.0, FrameTicker::nowMs(), static_cast<double>(tokens_.integer("motion.duration.panel"))};
    keepOpaque();
    placeShadow();
}

void PageWindow::frame()
{
    if (!fade_.has_value())
        return;

    const auto now = FrameTicker::nowMs();
    const auto value = fade_->at(now);
    setAlpha(static_cast<float>(value));
    setTransform(juce::AffineTransform::translation(
        0.0f, tokens_.number("metric.page.rise") * static_cast<float>(1.0 - value)));
    if (fade_->done(now))
    {
        fade_.reset();
        keepOpaque();
        setAlpha(1.0f);
        setTransform({});
        placeShadow();
    }
}

void PageWindow::setActive(bool active)
{
    if (active_ == active)
        return;

    active_ = active;
    repaint(titleArea());
}

void PageWindow::setRaised(bool raised)
{
    if (raised == raised_)
        return;

    raised_ = raised;
    keepOpaque();
    placeShadow();
    resized();
    repaint();
}

void PageWindow::keepOpaque()
{
    // A raised page has another page behind its corners, a fading one what shows through.
    setOpaque(!raised_ && !fade_.has_value());
}

void PageWindow::placeShadow()
{
    auto* parent = getParentComponent();
    if (!raised_ || fade_.has_value() || parent == nullptr || !isVisible())
    {
        shadow_->setVisible(false);
        return;
    }
    if (shadow_->getParentComponent() != parent)
        parent->addChildComponent(*shadow_);
    const auto radius = tokens_.integer("metric.page.shadow");
    shadow_->setBounds(getBounds().expanded(radius + radius / 4).translated(0, radius / 4));
    shadow_->toBehind(this);
    shadow_->setVisible(true);
}

void PageWindow::moved()
{
    placeShadow();
}

void PageWindow::broughtToFront()
{
    placeShadow();
}

void PageWindow::visibilityChanged()
{
    if (!isVisible())
    {
        dragging_ = false;
        showZone(std::nullopt);
    }
    placeShadow();
}

void PageWindow::parentHierarchyChanged()
{
    placeShadow();
}

void PageWindow::showZone(std::optional<juce::Rectangle<int>> zone)
{
    if (zone == zone_)
        return;
    zone_ = zone;
    auto* parent = getParentComponent();
    if (!zone_.has_value() || parent == nullptr)
    {
        preview_->setVisible(false);
        return;
    }
    if (preview_->getParentComponent() != parent)
        parent->addChildComponent(*preview_);
    preview_->setBounds(*zone_);
    preview_->toBehind(this);
    preview_->setVisible(true);
}

juce::Rectangle<int> PageWindow::titleArea() const
{
    return island().removeFromTop(tokens_.integer("metric.page.titleHeight"));
}

juce::Rectangle<int> PageWindow::island() const
{
    // The page keeps its whole place, so its share of the desktop does not change; half the gap is
    // left all around it, for two pages side by side make one gap, and its edges still take the mouse.
    return getLocalBounds().reduced(tokens_.integer("metric.page.gap") / 2);
}

bool PageWindow::inTitle(const juce::MouseEvent& event) const
{
    return event.eventComponent == this && titleArea().contains(event.getPosition());
}

std::size_t PageWindow::gestureRows() const noexcept
{
    return sheet_ != nullptr ? sheet_->rowsLaid() : 0;
}

int PageWindow::gestureRowsHeight() const noexcept
{
    return sheet_ != nullptr ? sheet_->rowsHeight() : 0;
}

int PageWindow::gestureRoomHeight() const noexcept
{
    return sheet_ != nullptr ? sheet_->roomHeight() : 0;
}

int PageWindow::gestureScrolled() const noexcept
{
    return sheet_ != nullptr ? sheet_->scrolled() : 0;
}

bool PageWindow::toggleGestures(const std::vector<gestures::Gesture>& shown)
{
    if (sheet_ != nullptr)
    {
        closeGestures();
        return false;
    }

    // Closed from inside its own click: put off until the click is over.
    juce::Component::SafePointer<PageWindow> safe{this};
    sheet_ = std::make_unique<GestureSheet>(tokens_,
                                            lookAndFeel_,
                                            shown,
                                            [safe]
                                            {
                                                juce::MessageManager::callAsync(
                                                    [safe]
                                                    {
                                                        if (safe != nullptr)
                                                            safe->closeGestures();
                                                    });
                                            });
    addAndMakeVisible(*sheet_);
    resized();
    focusBeforeSheet_ = juce::Component::getCurrentlyFocusedComponent();
    sheet_->grabKeyboardFocus();
    return true;
}

void PageWindow::closeGestures()
{
    sheet_.reset();
    if (focusBeforeSheet_ != nullptr && focusBeforeSheet_->isShowing())
        focusBeforeSheet_->grabKeyboardFocus();
    focusBeforeSheet_ = nullptr;
}

void PageWindow::paint(juce::Graphics& g)
{
    if (isOpaque() && paintBehind)
        paintBehind(g);

    const auto whole = island().toFloat();
    const auto corner = tokens_.number("radius.page");
    const auto line = tokens_.integer("stroke.hairline");
    g.setColour(tokens_.colour("color.surface.panel"));
    g.fillRoundedRectangle(whole, corner);

    g.setColour(tokens_.colour("color.border.hairline"));
    g.fillRect(titleArea().removeFromBottom(line));

    // The name in the caption size, as written: small capitals at ten pixels
    // were the hardest text of the screen to read. The window in front has a point
    // in the accent before its name, and only that one: with several pages open, the eye has to find
    // where the keys go (the line across its top would cut its rounded corners).
    auto text = titleArea();
    text.removeFromLeft(tokens_.integer("space.md"));
    if (active_)
    {
        const auto dot = tokens_.number("metric.page.activeDot");
        g.setColour(tokens_.colour("color.accent.primary"));
        g.fillEllipse(
            text.removeFromLeft(tokens_.integer("space.md")).toFloat().withSizeKeepingCentre(dot, dot));
    }
    g.setColour(tokens_.colour(active_ ? "color.text.primary" : "color.text.tertiary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.body", "font.weight.semibold"));
    g.drawText(title_, text.withRight(minimise_.getX()), juce::Justification::centredLeft, true);

    g.setColour(tokens_.colour(isRaised() ? "color.border.strong" : "color.surface.edge"));
    g.drawRoundedRectangle(whole.reduced(static_cast<float>(line) * 0.5f), corner, static_cast<float>(line));
}

void PageWindow::paintOverChildren(juce::Graphics& g)
{
    // The panel is a rectangle, the island is not: at its two lower corners, the colour behind it goes
    // over the panel. One colour for those few pixels: neither an image nor a clip of this shape at each
    // repaint of the panel. A raised page has another page behind it: its panel stops short of the corners
    // instead (resized()).
    if (isRaised() || !colourBehind)
        return;
    const auto whole = island();
    const auto corner = tokens_.integer("radius.page");
    for (const auto square :
         {whole.withTrimmedTop(whole.getHeight() - corner).withWidth(corner),
          whole.withTrimmedTop(whole.getHeight() - corner).withTrimmedLeft(whole.getWidth() - corner)})
    {
        if (!g.clipRegionIntersects(square))
            continue;
        const juce::Graphics::ScopedSaveState keep{g};
        const auto disc =
            (square.getX() == whole.getX() ? whole.getBottomLeft() + juce::Point<int>{corner, -corner}
                                           : whole.getBottomRight() - juce::Point<int>{corner, corner})
                .toFloat();
        juce::Path outside;
        outside.setUsingNonZeroWinding(false);
        outside.addRectangle(square.expanded(corner));
        outside.addEllipse(
            juce::Rectangle<float>{static_cast<float>(corner) * 2.0f, static_cast<float>(corner) * 2.0f}
                .withCentre(disc));
        g.reduceClipRegion(square);
        g.setColour(colourBehind(g, disc));
        g.fillPath(outside);
    }
}

void PageWindow::resized()
{
    auto area = island();
    auto title = area.removeFromTop(tokens_.integer("metric.page.titleHeight"));

    const auto button = tokens_.integer("metric.page.buttonWidth");
    title.removeFromRight(tokens_.integer("space.xs"));
    close_.setBounds(title.removeFromRight(button));
    maximise_.setBounds(title.removeFromRight(button));
    minimise_.setBounds(title.removeFromRight(button));

    panel_->setBounds(isRaised() ? area.withTrimmedBottom(tokens_.integer("radius.page")) : area);
    if (sheet_ != nullptr)
        sheet_->setBounds(panel_->getBounds());
    border_->setBounds(getLocalBounds());
    placeShadow();
}

void PageWindow::mouseDown(const juce::MouseEvent& event)
{
    toFront(false);
    if (onFront)
        onFront();

    showZone(std::nullopt);
    dragging_ = inTitle(event);
    if (dragging_)
        grip_ = event.getPosition();
}

void PageWindow::mouseDrag(const juce::MouseEvent& event)
{
    auto* parent = getParentComponent();
    if (!dragging_ || parent == nullptr)
        return;

    const auto pointer = event.getEventRelativeTo(parent).getPosition();
    const auto reach = tokens_.integer("metric.page.snap");

    // Laid in a zone, then taken away from it: the size it had before, under the pointer at the
    // same share of its head (the way Windows does).
    if (sizeBeforeZone_.has_value() && event.getDistanceFromDragStart() > reach)
    {
        const auto share = static_cast<double>(grip_.x) / juce::jmax(1, getWidth());
        setSize(sizeBeforeZone_->x, sizeBeforeZone_->y);
        grip_.x = juce::roundToInt(share * getWidth());
        sizeBeforeZone_.reset();
    }

    constrainer_.setBoundsForComponent(
        this, getBounds().withPosition(pointer - grip_), false, false, false, false);

    // A page taken near an edge it already touches is moved, not laid, until the hand has gone a reach.
    std::optional<juce::Rectangle<int>> zone;
    if (desktop && event.getDistanceFromDragStart() > reach)
    {
        const auto area = desktop();
        if (const auto box = snap::zone(pointer.x, pointer.y, toBox(area), reach); box.has_value())
            zone = toArea(*box);
    }
    showZone(zone);
}

void PageWindow::mouseUp(const juce::MouseEvent& event)
{
    juce::ignoreUnused(event);

    if (!dragging_)
        return;

    dragging_ = false;
    if (zone_.has_value() && desktop && *zone_ == desktop() && onMaximise)
    {
        // The whole desktop is « Agrandir », so □ and a double-click give the page back where it
        // was let go: moved first (no longer maximised), then maximised.
        showZone(std::nullopt);
        if (onMoved)
            onMoved();
        onMaximise();
        return;
    }
    else if (zone_.has_value())
    {
        // A page laid from one zone into another goes back to the size it had before the first.
        if (!sizeBeforeZone_.has_value())
            sizeBeforeZone_ = juce::Point<int>{getWidth(), getHeight()};
        setBounds(*zone_);
        showZone(std::nullopt);
    }
    if (onMoved)
        onMoved();
}

void PageWindow::mouseDoubleClick(const juce::MouseEvent& event)
{
    if (inTitle(event) && onMaximise)
        onMaximise();
}

} // namespace daw::ui
