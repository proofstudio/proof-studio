// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "Verification.h"
#include "daw/ui/GestureSheetView.h"
#include "daw/ui/Icons.h"
#include "daw/ui/PageWindow.h"

#include <functional>
#include <string>

// The screen of a beginner (--verify-gestes): what the hand meets out of the canvas. Proof's
// cursors on a page's edge and on a slider; a click in a menu's shadow closes the menu.

namespace daw::app
{
namespace
{

// The first descendant of `root` that is a T, depth first.
template <typename T>
T* firstOf(juce::Component& root)
{
    for (auto* child : root.getChildren())
    {
        if (auto* found = dynamic_cast<T*>(child); found != nullptr)
            return found;
        if (auto* deeper = firstOf<T>(*child); deeper != nullptr)
            return deeper;
    }
    return nullptr;
}

} // namespace

// Any sheet of F1 shown under `root`: the first found may be another, hidden (the big roll's canvas).
bool Verification::showsSheet(juce::Component& root)
{
    for (auto* child : root.getChildren())
    {
        if (!child->isVisible())
            continue;
        if (dynamic_cast<ui::GestureSheet*>(child) != nullptr || showsSheet(*child))
            return true;
    }
    return false;
}

void Verification::addScreenSteps()
{
    add("Écran : le bord d'une page, sous la main, montre le curseur ↔ de Proof",
        [this]
        {
            static_cast<void>(view_.showPage("channel_rack", true));
            settle();
            auto* rackPanel = panel("channel_rack");
            auto* window =
                rackPanel != nullptr ? rackPanel->findParentComponentOfClass<ui::PageWindow>() : nullptr;
            auto* border = window != nullptr ? firstOf<juce::ResizableBorderComponent>(*window) : nullptr;
            if (border == nullptr)
                return check(false, "la page du rack et son bord");
            handMove(*border, {border->getWidth() - 2, border->getHeight() / 2});
            const auto shown = border->getLookAndFeel().getMouseCursorFor(*border);
            check(shown == ui::iconCursor(tokens_, ui::Icon::resizeAcross, {8.0f, 8.0f}),
                  "le bord droit : le ↔ de Proof, pas celui de Windows");
        });

    add("Écran : un curseur du Mixer montre le ↕ de Proof",
        [this]
        {
            static_cast<void>(view_.showPage("mixer", true));
            settle();
            auto* mixer = panel("mixer");
            auto* slider = mixer != nullptr ? firstOf<juce::Slider>(*mixer) : nullptr;
            if (slider == nullptr)
                return check(false, "un curseur dans le Mixer");
            const auto wanted = slider->isHorizontal() ? ui::Icon::resizeAcross : ui::Icon::resizeUpDown;
            check(slider->getLookAndFeel().getMouseCursorFor(*slider) ==
                      ui::iconCursor(tokens_, wanted, {8.0f, 8.0f}),
                  "le curseur de Proof sur un curseur à glisser");
            static_cast<void>(view_.showPage("mixer", false));
        });

    // The « ? » left of the badge: a click shows the gestures of the page in front, a second takes
    // them away.
    add("Écran : le « ? » de la barre montre F1 de la page de devant, un second clic le referme",
        [this]
        {
            auto* help = view_.helpButton();
            if (help == nullptr || !help->isShowing())
                return check(false, "le « ? » est à l'écran");
            const auto anyShown = [this]
            {
                for (const auto* page : {"canvas", "channel_rack", "mixer", "browser", "copilot", "history"})
                    if (view_.showsGestures(page))
                        return true;
                return false;
            };
            check(!anyShown(), "aucune feuille de F1 avant le clic");
            handClick(*help, help->getLocalBounds().getCentre());
            settle();
            check(anyShown(), "un clic : la feuille de F1 sur une page");
            handClick(*help, help->getLocalBounds().getCentre());
            settle();
            check(!anyShown(), "un second clic : plus de feuille");
        });

    const auto modalOpen = [] { return juce::Component::getCurrentlyModalComponent() != nullptr; };
    add(
        "Écran : « Fichier » ouvert par la main",
        [this]
        {
            auto* file = button(titleBar_, "Fichier");
            if (file == nullptr)
                return check(false, "« Fichier » dans la barre");
            handClick(*file, file->getLocalBounds().getCentre());
        },
        modalOpen);

    add(
        "Écran : un clic dans l'ombre du menu le ferme",
        [this]
        {
            auto* menu = juce::Component::getCurrentlyModalComponent();
            if (menu == nullptr)
                return check(false, "le menu est ouvert");
            // In the margin JUCE keeps free of items, where the island's shadow is drawn.
            const juce::Point<int> shadow{2, menu->getHeight() / 2};
            check(!menu->getLocalBounds().reduced(tokens_.integer("metric.menu.shadow")).contains(shadow),
                  "le point est dans l'ombre, hors de l'île");
            handClick(*menu, shadow);
        },
        [modalOpen] { return !modalOpen(); });
}

} // namespace daw::app
