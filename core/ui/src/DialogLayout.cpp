// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/DialogLayout.h"

#include "daw/domain/Tr.h"
#include "daw/ui/DawLookAndFeel.h"
#include "daw/ui/Glass.h"

#include <memory>

namespace daw::ui::dialogs
{

namespace
{

// The light veil laid over the window while its box is open: the eye goes to
// the box, and the work stays seen beneath. It takes no click: the box is
// modal already.
class Veil final : public juce::Component
{
public:
    Veil() { setInterceptsMouseClicks(false, false); }

    void paint(juce::Graphics& g) override
    {
        if (auto* look = dynamic_cast<DawLookAndFeel*>(&getLookAndFeel()); look != nullptr)
            g.fillAll(look->tokens().colour("color.surface.scrim"));
    }
};

} // namespace

juce::Component* windowOf(juce::Component* over)
{
    if (over != nullptr)
        return over->getTopLevelComponent();

    juce::Component* found = nullptr;
    for (int index = 0; index < juce::TopLevelWindow::getNumTopLevelWindows(); ++index)
    {
        auto* window = juce::TopLevelWindow::getTopLevelWindow(index);
        if (dynamic_cast<juce::AlertWindow*>(window) != nullptr || !window->isShowing())
            continue;
        if (found == nullptr || window->isActiveWindow())
            found = window;
    }
    return found;
}

void show(juce::AlertWindow* box, juce::Component* over, std::function<void(int)> answered)
{
    // The button Entrée presses is the box's action: filled.
    for (int index = 0; index < box->getNumButtons(); ++index)
        if (auto* button = box->getButton(index);
            button->isRegisteredForShortcut(juce::KeyPress{juce::KeyPress::returnKey}))
            DawLookAndFeel::makePrimary(*button);

    // shortcut: the veil is laid once, a window resized while its box is open
    // leaves an edge unveiled; follow the window if a box ever stays open long.
    std::shared_ptr<Veil> veil;
    if (auto* window = windowOf(over); window != nullptr)
    {
        // On a window's content, never on the window itself: a ResizableWindow
        // is deleted without children of its own.
        auto* resizable = dynamic_cast<juce::ResizableWindow*>(window);
        auto* under = resizable != nullptr && resizable->getContentComponent() != nullptr
                          ? resizable->getContentComponent()
                          : window;
        veil = std::make_shared<Veil>();
        under->addAndMakeVisible(*veil);
        veil->setBounds(under->getLocalBounds());
        box->centreAroundComponent(window, box->getWidth(), box->getHeight());
    }

    // Its glass, taken before it is shown, the veil already laid beneath: the frame only, the veil
    // stays a veil. The window is no longer opaque, its corners round.
    std::shared_ptr<GlassHolder> holder;
    if (auto* look = dynamic_cast<DawLookAndFeel*>(&box->getLookAndFeel()); look != nullptr)
    {
        box->setOpaque(false);
        holder = std::make_shared<GlassHolder>();
        box->addChildComponent(*holder);
        holder->setBounds(box->getLocalBounds());
        holder->glass.freeze(
            *holder, holder->getLocalBounds().toFloat(), look->tokens().number("radius.lg"), look->tokens());
    }

    // The keyboard goes back where it was by itself: the box is a window of its own,
    // and the window it leaves gives the focus back to its last focused component.
    box->enterModalState(true,
                         juce::ModalCallbackFunction::create(
                             [veil, holder, answered = std::move(answered)](int result) mutable
                             {
                                 veil.reset();
                                 holder.reset();
                                 if (answered)
                                     answered(result);
                             }),
                         true);
}

void tell(const juce::String& title, const juce::String& message, juce::Component* over)
{
    auto* box = new juce::AlertWindow(title, message, juce::MessageBoxIconType::NoIcon, over);
    // A button says what it does (the audit, C11): here, that the message is read.
    box->addButton(tr("Compris"),
                   1,
                   juce::KeyPress{juce::KeyPress::returnKey},
                   juce::KeyPress{juce::KeyPress::escapeKey});
    show(box, over);
}

} // namespace daw::ui::dialogs
