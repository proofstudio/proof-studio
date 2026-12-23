// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/FramedWindow.h"

#include "daw/domain/Tr.h"
#include "daw/ui/model/WindowSnap.h"

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <utility>

// Compiled into Proof and into the plugin's host (core/host): nothing here
// reads the tokens; frameLook, which does, is in FrameLook.cpp.
namespace daw::ui
{
namespace
{

const juce::Identifier lookId{"frame"};
const juce::Identifier backgroundId{"background"};
const juce::Identifier barId{"bar"};
const juce::Identifier lineId{"line"};
const juce::Identifier textId{"text"};
const juce::Identifier hoverId{"hover"};
const juce::Identifier barHeightId{"barHeight"};
const juce::Identifier buttonWidthId{"buttonWidth"};
const juce::Identifier paddingId{"padding"};
const juce::Identifier insetId{"inset"};
const juce::Identifier strokeId{"stroke"};
const juce::Identifier fontHeightId{"fontHeight"};
const juce::Identifier markId{"mark"};
const juce::Identifier markHeightId{"markHeight"};
const juce::Identifier quietId{"quiet"};
const juce::Identifier whereId{"where"};
const juce::Identifier nearId{"beside"};
const juce::Identifier bypassableId{"bypassable"};
const juce::Identifier bypassedId{"bypassed"};
const juce::Identifier onId{"on"};
const juce::Identifier offId{"off"};
const juce::Identifier nearGapId{"nearGap"};

juce::var colourVar(juce::Colour colour)
{
    return static_cast<juce::int64>(colour.getARGB());
}

juce::Colour colourOf(const juce::ValueTree& tree, const juce::Identifier& id)
{
    return juce::Colour(static_cast<juce::uint32>(static_cast<juce::int64>(tree[id])));
}

// The cross: the window's « × », drawn as the main window's title bar draws
// its own, a band of the hover colour under the pointer.
class Cross final : public juce::Button
{
public:
    explicit Cross(const FrameLook& look)
        : juce::Button(tr("Fermer"))
        , look_(look)
    {
        setTooltip(tr("Fermer"));
        setWantsKeyboardFocus(false);
    }

    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        if (over || down)
        {
            g.setColour(look_.hover);
            g.fillRect(getLocalBounds());
        }
        g.setColour(look_.text);
        g.setFont(look_.font);
        g.drawText(juce::String::fromUTF8("\xc3\x97"), getLocalBounds(), juce::Justification::centred, false);
    }

private:
    const FrameLook& look_;
};

// A plugin's switch, the dot of its case: filled in the accent while it plays, a ring when it is
// bypassed. A click asks Proof, which keeps the state.
class BypassDot final : public juce::Button
{
public:
    explicit BypassDot(const FrameLook& look)
        : juce::Button(tr("Contourner"))
        , look_(look)
    {
        setTooltip(tr("Contourner le plugin, ou le rallumer"));
        setWantsKeyboardFocus(false);
    }

    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        if (over || down)
        {
            g.setColour(look_.hover);
            g.fillRect(getLocalBounds());
        }
        const auto side = static_cast<float>(juce::jmin(getWidth(), getHeight())) / 3.0f;
        const auto dot = getLocalBounds().toFloat().withSizeKeepingCentre(side, side);
        g.setColour(look_.bypassed ? look_.off : look_.on);
        if (look_.bypassed)
            g.drawEllipse(dot, static_cast<float>(juce::jmax(1, look_.stroke)));
        else
            g.fillEllipse(dot);
    }

private:
    const FrameLook& look_;
};

} // namespace

juce::ValueTree FrameLook::asTree() const
{
    juce::ValueTree tree{lookId};
    tree.setProperty(backgroundId, colourVar(background), nullptr);
    tree.setProperty(barId, colourVar(bar), nullptr);
    tree.setProperty(lineId, colourVar(line), nullptr);
    tree.setProperty(textId, colourVar(text), nullptr);
    tree.setProperty(hoverId, colourVar(hover), nullptr);
    tree.setProperty(barHeightId, barHeight, nullptr);
    tree.setProperty(buttonWidthId, buttonWidth, nullptr);
    tree.setProperty(paddingId, padding, nullptr);
    tree.setProperty(insetId, inset, nullptr);
    tree.setProperty(strokeId, stroke, nullptr);
    tree.setProperty(fontHeightId, static_cast<double>(font.getHeight()), nullptr);
    tree.setProperty(markId, colourVar(mark), nullptr);
    tree.setProperty(markHeightId, markHeight, nullptr);
    tree.setProperty(quietId, colourVar(quiet), nullptr);
    tree.setProperty(whereId, where, nullptr);
    tree.setProperty(nearId, beside.toString(), nullptr);
    tree.setProperty(nearGapId, nearGap, nullptr);
    tree.setProperty(bypassableId, bypassable, nullptr);
    tree.setProperty(bypassedId, bypassed, nullptr);
    tree.setProperty(onId, colourVar(on), nullptr);
    tree.setProperty(offId, colourVar(off), nullptr);
    return tree;
}

FrameLook FrameLook::fromTree(const juce::ValueTree& tree, const juce::Typeface::Ptr& face)
{
    FrameLook look;
    look.background = colourOf(tree, backgroundId);
    look.bar = colourOf(tree, barId);
    look.line = colourOf(tree, lineId);
    look.text = colourOf(tree, textId);
    look.hover = colourOf(tree, hoverId);
    look.barHeight = tree[barHeightId];
    look.buttonWidth = tree[buttonWidthId];
    look.padding = tree[paddingId];
    look.inset = tree[insetId];
    look.stroke = tree[strokeId];
    // Missing from an older Proof's tree: no trait, no place said.
    look.mark = colourOf(tree, markId);
    look.markHeight = tree[markHeightId];
    look.quiet = colourOf(tree, quietId);
    look.where = tree[whereId].toString();
    look.beside = juce::Rectangle<int>::fromString(tree[nearId].toString());
    look.nearGap = tree[nearGapId];
    look.bypassable = tree[bypassableId];
    look.bypassed = tree[bypassedId];
    look.on = colourOf(tree, onId);
    look.off = colourOf(tree, offId);
    const auto height = static_cast<float>(static_cast<double>(tree[fontHeightId]));
    look.font = face != nullptr ? juce::Font{juce::FontOptions{face}.withHeight(height)}
                                : juce::Font{juce::FontOptions{}.withHeight(height)};
    return look;
}

// The window's content: the bar, and under it what the window holds.
class FramedWindow::Frame final : public juce::Component
{
public:
    explicit Frame(const FrameLook& look)
        : look_(look)
        , cross_(look)
    {
        addAndMakeVisible(cross_);
    }

    ~Frame() override { hold(nullptr, false); }

    void hold(juce::Component* held, bool owned)
    {
        if (held_ != nullptr)
            removeChildComponent(held_);
        owned_.reset();
        held_ = held;
        if (held_ == nullptr)
            return;
        if (owned)
            owned_.reset(held_);
        addAndMakeVisible(*held_);
        fit();
    }

    [[nodiscard]] juce::Component* held() const { return held_; }

    void addToBar(juce::Component& component, int width)
    {
        // First among the children: the bar's controls before what is held.
        addAndMakeVisible(component, 0);
        bar_.emplace_back(&component, width);
        resized();
    }

    [[nodiscard]] juce::Button& cross() { return cross_; }

    // True on the bar where nothing of its own is: Windows moves the window there.
    [[nodiscard]] bool isCaption(juce::Point<float> point) const
    {
        if (point.y < 0.0F || point.y >= static_cast<float>(look_.barHeight))
            return false;
        if (cross_.getBounds().toFloat().contains(point))
            return false;
        for (const auto& [component, width] : bar_)
        {
            if (component->isVisible() && component->getBounds().toFloat().contains(point))
                return false;
        }
        return true;
    }

    void paint(juce::Graphics& g) override
    {
        auto bar = getLocalBounds().removeFromTop(look_.barHeight);
        g.setColour(look_.bar);
        g.fillRect(bar);
        g.setColour(look_.line);
        g.fillRect(bar.removeFromBottom(look_.stroke));
        // A plugin's: its track's colour along the top.
        if (!look_.mark.isTransparent() && look_.markHeight > 0)
        {
            g.setColour(look_.mark);
            g.fillRect(getLocalBounds().removeFromTop(look_.markHeight));
        }
        auto words = bar.withTrimmedRight(cross_.getWidth()).withTrimmedLeft(look_.padding);
        for (const auto& [component, width] : bar_)
            words.removeFromRight(width);
        g.setColour(look_.text);
        g.setFont(look_.font);
        const auto name = getName();
        g.drawText(name, words, juce::Justification::centredLeft, true);
        if (look_.where.isNotEmpty())
        {
            // Where it lives, after its name, quieter: « Insert 3 · Lead ».
            const auto after = juce::GlyphArrangement::getStringWidthInt(look_.font, name) + look_.padding;
            g.setColour(look_.quiet);
            g.drawText(look_.where, words.withTrimmedLeft(after), juce::Justification::centredLeft, true);
        }
    }

    void resized() override
    {
        const juce::ScopedValueSetter<bool> laying{laying_, true};
        auto area = getLocalBounds();
        auto bar = area.removeFromTop(look_.barHeight);
        bar.removeFromBottom(look_.stroke);
        cross_.setBounds(bar.removeFromRight(look_.buttonWidth));
        for (const auto& [component, width] : bar_)
            component->setBounds(bar.removeFromRight(width).reduced(look_.inset));
        if (held_ != nullptr)
            held_->setBounds(area);
    }

    void childBoundsChanged(juce::Component* child) override
    {
        // The held component changed its own size: the window follows.
        if (!laying_ && child != nullptr && child == held_)
            fit();
    }

private:
    void fit()
    {
        if (held_ != nullptr)
            setSize(held_->getWidth(), held_->getHeight() + look_.barHeight);
    }

    const FrameLook& look_;
    Cross cross_;
    juce::Component* held_{nullptr};
    std::unique_ptr<juce::Component> owned_;
    std::vector<std::pair<juce::Component*, int>> bar_;
    bool laying_{false};
};

void FramedWindow::resized()
{
    const juce::ScopedValueSetter<bool> laying{layingOut_, true};
    juce::DocumentWindow::resized();
}

FramedWindow::FramedWindow(const juce::String& title, FrameLook look)
    : juce::DocumentWindow(title, look.background, 0)
    , look_(std::move(look))
{
    setUsingNativeTitleBar(false);
    setTitleBarHeight(0);
    frame_ = new Frame(look_);
    frame_->setName(title);
    frame_->cross().onClick = [this] { closeButtonPressed(); };
    setContentOwned(frame_, true);
    if (look_.bypassable)
    {
        bypass_ = std::make_unique<BypassDot>(look_);
        bypass_->onClick = [this]
        {
            if (onBypass)
                onBypass();
        };
        frame_->addToBar(*bypass_, look_.buttonWidth);
    }
}

void FramedWindow::setBypassed(bool bypassed)
{
    if (look_.bypassed == bypassed)
        return;
    look_.bypassed = bypassed;
    if (bypass_ != nullptr)
        bypass_->repaint();
}

FramedWindow::~FramedWindow()
{
    // What is held goes first, while the window around it is whole.
    hold(nullptr, false);
}

void FramedWindow::hold(juce::Component* held, bool owned)
{
    frame_->hold(held, owned);
}

juce::Component* FramedWindow::held() const
{
    return frame_->held();
}

void FramedWindow::addToBar(juce::Component& component, int width)
{
    frame_->addToBar(component, width);
}

void FramedWindow::ownedBy(void* nativeOwner)
{
#if JUCE_WINDOWS
    // An owned window stays above its owner and is hidden when the owner is
    // minimised, by Windows, even across two processes.
    if (auto* peer = getPeer(); peer != nullptr && nativeOwner != nullptr)
        SetWindowLongPtrW(static_cast<HWND>(peer->getNativeHandle()),
                          GWLP_HWNDPARENT,
                          reinterpret_cast<LONG_PTR>(nativeOwner));
#else
    juce::ignoreUnused(nativeOwner);
#endif
}

void FramedWindow::closeButtonPressed()
{
    if (onClose)
        onClose();
}

void FramedWindow::setName(const juce::String& name)
{
    juce::DocumentWindow::setName(name);
    if (frame_ != nullptr)
    {
        frame_->setName(name);
        frame_->repaint();
    }
}

void FramedWindow::paint(juce::Graphics& g)
{
    // The border JUCE leaves around the content (a resizing band when the
    // window can be resized), and a hairline at its edge.
    g.fillAll(look_.background);
    g.setColour(look_.line);
    g.drawRect(getLocalBounds(), look_.stroke);
}

juce::Point<int>
FramedWindow::firstPlace(juce::Point<int> centred, int width, int height, juce::Rectangle<int> available)
{
    // Placed once already (a plugin that resizes itself, its zoom): where it is, within the screen, not
    // centred again away from its case.
    if (placed_)
    {
        const auto at = getPosition();
        return {
            juce::jlimit(available.getX(), juce::jmax(available.getX(), available.getRight() - width), at.x),
            juce::jlimit(
                available.getY(), juce::jmax(available.getY(), available.getBottom() - height), at.y)};
    }
    placed_ = true;
    const auto& beside = look_.beside;
    if (beside.isEmpty())
        return centred;
    const auto box =
        snap::besideOf({beside.getX(), beside.getY(), beside.getWidth(), beside.getHeight()},
                       look_.nearGap,
                       width,
                       height,
                       {available.getX(), available.getY(), available.getWidth(), available.getHeight()});
    return {box.x, box.y};
}

auto FramedWindow::findControlAtPoint(juce::Point<float> point) const -> WindowControlKind
{
    if (const auto edge = juce::DocumentWindow::findControlAtPoint(point); edge != WindowControlKind::client)
        return edge;
    if (frame_ != nullptr && frame_->isCaption(point - frame_->getPosition().toFloat()))
        return WindowControlKind::caption;
    return WindowControlKind::client;
}

int FramedWindow::getDesktopWindowStyleFlags() const
{
    // Without the taskbar flag JUCE makes a tool window: no button in the
    // taskbar, no entry in Alt+Tab.
    return juce::DocumentWindow::getDesktopWindowStyleFlags() & ~juce::ComponentPeer::windowAppearsOnTaskbar;
}

} // namespace daw::ui
