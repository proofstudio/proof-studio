// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/MenuWindow.h"

#include "daw/ui/FrameTicker.h"
#include "daw/ui/Glass.h"
#include "daw/ui/model/Motion.h"

#include <memory>

namespace daw::ui
{

namespace
{

// The glass of one menu window: deletes itself with the window.
class MenuGlass final : public juce::Component, private juce::ComponentListener
{
public:
    MenuGlass(juce::Component& window, const Tokens& tokens)
        : window_{window}
        , tokens_{tokens}
    {
        setInterceptsMouseClicks(false, false);
        setAccessible(false);
        window_.addComponentListener(this);
        window_.addAndMakeVisible(this, 0);
        follow();
        open();
    }

    ~MenuGlass() override { window_.removeComponentListener(this); }

    void paint(juce::Graphics& g) override
    {
        // The island inside the window's shadow margin (getPopupMenuBorderSize keeps it free of items), its
        // shadow here and not in the window's paint, so that it grows with the island.
        const auto margin = tokens_.integer("metric.menu.shadow");
        juce::Path shape;
        shape.addRoundedRectangle(island(), tokens_.number("radius.lg"));
        juce::DropShadow{tokens_.colour("color.shadow.page"), margin, {0, margin / 4}}.drawForPath(g, shape);
        glass_.paint(g, tokens_);
    }

private:
    [[nodiscard]] juce::Rectangle<float> island() const
    {
        return getLocalBounds().toFloat().reduced(static_cast<float>(tokens_.integer("metric.menu.shadow")));
    }

    void follow()
    {
        setBounds(window_.getLocalBounds());
        glass_.freeze(*this, island(), tokens_.number("radius.lg"), tokens_);
        repaint();
    }

    // It swells from where it was asked for, 82 % to 100 %, and settles with a little bounce.
    // Never while a verification holds the screen still, nor with « Réduire les
    // animations ».
    void open()
    {
        if (!FrameTicker::animates() || FrameTicker::reduced())
            return;
        const auto mouse = window_.getLocalPoint(nullptr, juce::Desktop::getMousePosition());
        origin_ = getLocalBounds().getConstrainedPoint(mouse).toFloat();
        spring_ = Spring{tokens_.number("motion.menu.from"),
                         1.0,
                         0.0,
                         FrameTicker::nowMs(),
                         tokens_.number("motion.spring.choose.stiffness"),
                         tokens_.number("motion.spring.choose.damping")};
        swell();
        ticker_ =
            std::make_unique<FrameTicker>(*this,
                                          [this]
                                          {
                                              swell();
                                              if (spring_.done(FrameTicker::nowMs(), 0.001, 0.01))
                                                  juce::MessageManager::callAsync(
                                                      [safe = juce::Component::SafePointer<MenuGlass>{this}]
                                                      {
                                                          if (safe != nullptr)
                                                              safe->ticker_.reset();
                                                      });
                                          });
    }

    void swell()
    {
        const auto now = FrameTicker::nowMs();
        const auto scale = static_cast<float>(spring_.at(now));
        const auto done = spring_.done(now, 0.001, 0.01);
        const auto transform =
            done ? juce::AffineTransform{} : juce::AffineTransform::scale(scale, scale, origin_.x, origin_.y);
        for (auto* child : window_.getChildren())
            child->setTransform(transform);
    }

    void componentMovedOrResized(juce::Component&, bool, bool wasResized) override
    {
        if (wasResized)
            follow();
    }

    void componentBeingDeleted(juce::Component&) override { delete this; }

    juce::Component& window_;
    const Tokens& tokens_;
    FrozenGlass glass_;
    Spring spring_;
    juce::Point<float> origin_;
    std::unique_ptr<FrameTicker> ticker_;
};

} // namespace

void attachMenuGlass(juce::Component& window, const Tokens& tokens)
{
    new MenuGlass(window, tokens); // owned by the window's life: see componentBeingDeleted
}

MenuShadowClicks::MenuShadowClicks(int margin)
    : margin_{margin}
{
    juce::Desktop::getInstance().addGlobalMouseListener(this);
}

MenuShadowClicks::~MenuShadowClicks()
{
    juce::Desktop::getInstance().removeGlobalMouseListener(this);
}

void MenuShadowClicks::mouseDown(const juce::MouseEvent& event)
{
    // A menu window: temporary and modal (JUCE's MenuWindow). Its island is inside the margin.
    auto* window = event.eventComponent != nullptr ? event.eventComponent->getTopLevelComponent() : nullptr;
    const auto* peer = window != nullptr ? window->getPeer() : nullptr;
    if (peer == nullptr || (peer->getStyleFlags() & juce::ComponentPeer::windowIsTemporary) == 0 ||
        !window->isCurrentlyModal(false))
        return;
    const auto at = window->getLocalPoint(nullptr, event.getScreenPosition()).roundToInt();
    if (window->getLocalBounds().reduced(margin_).contains(at))
        return;
    // After the click: the window that receives it is not deleted under it.
    juce::MessageManager::callAsync([] { static_cast<void>(juce::PopupMenu::dismissAllActiveMenus()); });
}

} // namespace daw::ui
