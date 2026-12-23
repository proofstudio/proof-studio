// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "Verification.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/ui/PageWindow.h"
#include "daw/ui/panels/ChannelRackPanel.h"
#include "daw/ui/panels/HistoryPanel.h"

#include <memory>
#include <string>

// (--verify-canvas): the windows held together by the
// hand, and the channel rack and the history that scroll. One step a gesture:
// a window dragged near another lands on its edge; the edge they share,
// dragged, moves both; the wheel, the middle button and F in the rack; the
// wheel in the history, which keeps its rows when something is added under
// the hand and follows the newest at the top.

namespace daw::app
{
namespace
{

ui::PageWindow* windowOf(juce::Component* panel)
{
    return panel != nullptr ? panel->findParentComponentOfClass<ui::PageWindow>() : nullptr;
}

juce::Component* borderOf(ui::PageWindow& window)
{
    for (auto* child : window.getChildren())
    {
        if (dynamic_cast<juce::ResizableBorderComponent*>(child) != nullptr)
            return child;
    }
    return nullptr;
}

juce::MouseEvent mouseAt(juce::Component& target,
                         juce::Point<int> at,
                         juce::ModifierKeys held,
                         juce::Point<int> from,
                         bool dragged)
{
    const auto now = juce::Time::getCurrentTime();
    return juce::MouseEvent{juce::Desktop::getInstance().getMainMouseSource(),
                            at.toFloat(),
                            held,
                            juce::MouseInputSource::defaultPressure,
                            0.0f,
                            0.0f,
                            0.0f,
                            0.0f,
                            &target,
                            &target,
                            now,
                            from.toFloat(),
                            now,
                            1,
                            dragged};
}

// A window moved by its title bar in one move of the hand. The verification's
// own drag goes through every pixel in coordinates of a target that does not
// move; a window moves under the pointer, so each step would count twice.
void dragTitle(ui::PageWindow& window, juce::Point<int> by, int titleHeight)
{
    const juce::Point<int> grip{titleHeight * 2, titleHeight / 2};
    const auto held = juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier};
    window.mouseDown(mouseAt(window, grip, held, grip, false));
    window.mouseDrag(mouseAt(window, grip + by, held, grip, true));
    window.mouseUp(mouseAt(window, grip + by, held.withoutMouseButtons(), grip, true));
}

} // namespace

void Verification::addWindowSteps()
{
    add("le rack glissé près du bord du bureau s'y pose",
        [this]
        {
            for (const auto* id : {"channel_rack", "history"})
                static_cast<void>(view_.showPage(id, true));
            auto* rack = windowOf(panel("channel_rack"));
            auto* history = windowOf(panel("history"));
            if (rack == nullptr || history == nullptr || !rack->isShowing() || !history->isShowing() ||
                !rack->desktop)
            {
                check(false, "le rack et l'historique sont des fenêtres ouvertes");
                return;
            }
            const auto desktop = rack->desktop();
            const auto r = rack->getBounds();
            dragTitle(*rack, {desktop.getX() + 6 - r.getX(), 0}, tokens_.integer("metric.page.titleHeight"));
            note("bureau " + desktop.toString().toStdString() + ", rack posé en " +
                 rack->getBounds().toString().toStdString());
            check(rack->getX() == desktop.getX(), "lâché à 6 px du bord gauche, il est sur le bord");
        });

    add("la page Historique glissée près du rack se pose sur son bord",
        [this]
        {
            auto* rack = windowOf(panel("channel_rack"));
            auto* history = windowOf(panel("history"));
            if (rack == nullptr || history == nullptr || !rack->desktop)
                return;
            const auto desktop = rack->desktop();

            // Room on its right for the history, made by the hand: the rack's
            // right edge pulled in first if the desktop has not enough.
            const auto missing = history->getWidth() + 6 - (desktop.getRight() - rack->getRight());
            if (missing > 0)
            {
                auto* border = borderOf(*rack);
                if (border == nullptr || rack->getWidth() - missing < tokens_.integer("metric.page.minWidth"))
                {
                    check(false, "de la place à droite du rack");
                    return;
                }
                const juce::Point<int> grip{rack->getWidth() - 2, rack->getHeight() / 2};
                drag(*border, grip, grip - juce::Point<int>{missing, 0});
            }

            const auto r = rack->getBounds();
            const auto h = history->getBounds();
            dragTitle(*history,
                      {r.getRight() + 6 - h.getX(), r.getY() + 4 - h.getY()},
                      tokens_.integer("metric.page.titleHeight"));

            const auto placed = history->getBounds();
            note("rack " + r.toString().toStdString() + ", historique posé en " +
                 placed.toString().toStdString());
            check(placed.getX() == r.getRight(),
                  "son bord gauche est sur le bord droit du rack, lâché à 6 px");
            check(placed.getY() == r.getY(), "son haut sur celui du rack, lâché à 4 px");
        });

    add("tirer le bord qu'ils partagent les déplace ensemble",
        [this]
        {
            auto* rack = windowOf(panel("channel_rack"));
            auto* history = windowOf(panel("history"));
            if (rack == nullptr || history == nullptr)
                return;
            auto& left = *rack;
            auto& right = *history;
            auto* border = borderOf(left);
            if (border == nullptr)
            {
                check(false, "la fenêtre a un bord à tirer");
                return;
            }

            const auto before = right.getBounds();
            const auto by = left.getWidth() - 40 >= tokens_.integer("metric.page.minWidth") ? -40 : 40;
            const juce::Point<int> grip{left.getWidth() - 2, left.getHeight() / 2};
            drag(*border, grip, grip + juce::Point<int>{by, 0});

            note("bord tiré de " + std::to_string(by) + " px : " + left.getBounds().toString().toStdString() +
                 " | " + right.getBounds().toString().toStdString());
            check(left.getRight() == before.getX() + by, "le bord a bougé de " + std::to_string(by) + " px");
            check(right.getX() == left.getRight(), "la voisine le suit : elles se touchent toujours");
            check(right.getRight() == before.getRight(), "son autre bord n'a pas bougé");
        });

    add("le rack défile à la molette, au clic-molette, et F montre le canal choisi",
        [this]
        {
            auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
            if (rack == nullptr)
            {
                check(false, "le rack");
                return;
            }

            // More channels than the page shows.
            domain::TrackId last{};
            for (int index = 1; index <= 30; ++index)
            {
                last = domain::TrackId::generate();
                static_cast<void>(bus_.execute(
                    std::make_unique<domain::AddTrack>(last, "Défile " + std::to_string(index))));
            }

            const auto inside = rack->channelBounds(0).getCentre();
            check(rack->scrolled() == 0, "il part du haut");
            wheel(*rack, inside, -0.25f);
            const auto wheeled = rack->scrolled();
            check(wheeled > 0, "un cran de molette le descend de " + std::to_string(wheeled) + " px");

            const auto at = rack->getLocalBounds().getCentre();
            drag(*rack, at, at + juce::Point<int>{0, 20}, false, true);
            check(rack->scrolled() == std::max(0, wheeled - 20), "le clic-molette le remonte de 20 px");

            selection_.selectTrack(last);
            check(rack->keyPressed(juce::KeyPress{'f'}), "F est pris par le rack");
            const auto shown = rack->channelBounds(static_cast<int>(state_.tracks().size()) - 1);
            check(rack->getLocalBounds().contains(shown), "F montre le dernier canal, choisi");
        });

    add(
        "l'historique défile, et garde sous la main ce qu'il montre",
        [this]
        {
            auto* history = dynamic_cast<ui::HistoryPanel*>(panel("history"));
            if (history == nullptr || state_.tracks().empty())
            {
                check(false, "l'historique");
                return;
            }
            const auto inside = history->getLocalBounds().getCentre();

            wheel(*history, inside, -0.25f);
            const auto down = history->scrolled();
            check(down > 0, "un cran de molette le descend de " + std::to_string(down) + " px");

            // A command while scrolled down: the same entries stay in sight.
            // The list hears of it on the next message.
            historyScrolled_ = down;
            static_cast<void>(bus_.execute(
                std::make_unique<domain::RenameTrack>(state_.tracks().back().id, "Défile, renommée")));
        },
        [this]
        {
            auto* history = dynamic_cast<ui::HistoryPanel*>(panel("history"));
            return history != nullptr && history->scrolled() != historyScrolled_;
        },
        2000.0);

    add(
        "une entrée ajoutée sous la main, puis en haut, puis F",
        [this]
        {
            auto* history = dynamic_cast<ui::HistoryPanel*>(panel("history"));
            if (history == nullptr)
                return;
            const auto rowHeight = tokens_.integer("metric.history.rowHeight");
            const auto inside = history->getLocalBounds().getCentre();
            check(history->scrolled() == historyScrolled_ + rowHeight,
                  "une entrée ajoutée : il descend d'une ligne avec elle (" +
                      std::to_string(history->scrolled()) + " px)");

            // At the top, it shows the newest.
            wheel(*history, inside, 10.0f);
            check(history->scrolled() == 0, "remonté en haut");
            static_cast<void>(bus_.execute(
                std::make_unique<domain::RenameTrack>(state_.tracks().back().id, "Défile, encore")));
        },
        [this]
        {
            auto* history = dynamic_cast<ui::HistoryPanel*>(panel("history"));
            return history != nullptr && history->entryCount() == history_.entries().size();
        },
        2000.0);

    add("en haut il reste en haut ; F revient à l'entrée en cours",
        [this]
        {
            auto* history = dynamic_cast<ui::HistoryPanel*>(panel("history"));
            if (history == nullptr)
                return;
            const auto inside = history->getLocalBounds().getCentre();
            check(history->scrolled() == 0, "en haut, il reste en haut et montre la dernière");

            wheel(*history, inside, -10.0f);
            check(history->scrolled() > 0, "redescendu");
            check(history->keyPressed(juce::KeyPress{'f'}), "F est pris par l'historique");
            check(history->scrolled() == 0, "F remonte à l'entrée en cours, la dernière");
        });

    add("la tête d'une page montre –, □ et × sans la souris, à leur taille",
        [this]
        {
            auto* rack = windowOf(panel("channel_rack"));
            if (rack == nullptr)
            {
                check(false, "le rack est une fenêtre");
                return;
            }
            hoverAt(view_, view_.getLocalBounds().getBottomRight() - juce::Point<int>{1, 1});
            const auto side = tokens_.integer("metric.page.buttonWidth");
            for (auto* button : {&rack->minimiseButton(), &rack->maximiseButton(), &rack->closeButton()})
            {
                const auto name = button->getTooltip().toStdString();
                check(button->isShowing() && juce::exactlyEqual(button->getAlpha(), 1.0f),
                      "« " + name + " » se voit, la souris hors de la tête");
                check(button->getWidth() == side && button->getHeight() == side,
                      "« " + name + " » fait " + std::to_string(button->getWidth()) + " × " +
                          std::to_string(button->getHeight()) + " (" + std::to_string(side) + " attendus)");
            }
        });

    add("– réduit le rack en étiquette en bas à gauche ; l'étiquette le rend à sa place",
        [this]
        {
            auto* rack = windowOf(panel("channel_rack"));
            if (rack == nullptr || rack->desktop == nullptr)
                return;
            const auto before = rack->getBounds();
            const auto desktop = rack->desktop();
            click(rack->minimiseButton(), rack->minimiseButton().getLocalBounds().getCentre());
            auto* label = view_.reducedLabel("channel_rack");
            check(!rack->isVisible(), "la page n'est plus à l'écran");
            check(label != nullptr && label->isShowing(), "son étiquette est à l'écran");
            if (label == nullptr)
                return;
            const auto at = label->getBounds();
            note("étiquette en " + at.toString().toStdString() + ", bureau " +
                 desktop.toString().toStdString());
            check(at.getX() - desktop.getX() < desktop.getWidth() / 4 &&
                      desktop.getBottom() - at.getBottom() < desktop.getHeight() / 4,
                  "en bas à gauche du bureau");
            click(*label, label->getLocalBounds().getCentre());
            check(rack->isVisible() && view_.reducedLabel("channel_rack") == nullptr,
                  "un clic sur l'étiquette rend la page, l'étiquette partie");
            check(rack->getBounds() == before, "à sa place et à sa taille");
        });

    add("le rack tiré au bord gauche montre la moitié, la prend, et retrouve sa taille retiré",
        [this]
        {
            auto* rack = windowOf(panel("channel_rack"));
            if (rack == nullptr || rack->desktop == nullptr)
                return;
            const auto desktop = rack->desktop();
            const auto before = rack->getBounds();
            const auto head = tokens_.integer("metric.page.titleHeight");
            const juce::Point<int> grip{head * 2, head / 2};
            const auto held = juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier};
            // The pointer on the desktop's left edge, in the page's coordinates as it is now.
            const auto edge = juce::Point<int>{desktop.getX(), desktop.getCentreY()} - rack->getPosition();
            rack->mouseDown(mouseAt(*rack, grip, held, grip, false));
            rack->mouseDrag(mouseAt(*rack, edge, held, grip, true));
            const juce::Rectangle<int> half{
                desktop.getX(), desktop.getY(), desktop.getWidth() / 2, desktop.getHeight()};
            const auto shown = rack->zoneShown();
            note("aperçu " + (shown ? shown->toString().toStdString() : std::string{"aucun"}));
            check(shown == half, "l'aperçu montre la moitié gauche du bureau");
            rack->mouseUp(mouseAt(*rack, edge, held.withoutMouseButtons(), grip, true));
            check(rack->getBounds() == half && !rack->zoneShown().has_value(),
                  "lâché, il prend la moitié et l'aperçu part");

            // Taken away from the edge: its size before, under the pointer.
            const juce::Point<int> start{half.getWidth() / 4, head / 2};
            rack->mouseDown(mouseAt(*rack, start, held, start, false));
            rack->mouseDrag(
                mouseAt(*rack, start + juce::Point<int>{desktop.getWidth() / 2, 0}, held, start, true));
            rack->mouseUp(mouseAt(*rack, start, held.withoutMouseButtons(), start, true));
            note("retiré : " + rack->getBounds().toString().toStdString() + ", avant " +
                 before.toString().toStdString());
            check(rack->getWidth() == before.getWidth() && rack->getHeight() == before.getHeight(),
                  "retiré du bord, il retrouve sa taille d'avant");
        });

    add("tiré en haut, tout le bureau ; dans le coin haut droit, le quart",
        [this]
        {
            auto* rack = windowOf(panel("channel_rack"));
            if (rack == nullptr || rack->desktop == nullptr)
                return;
            const auto desktop = rack->desktop();
            const auto head = tokens_.integer("metric.page.titleHeight");
            const juce::Point<int> grip{head * 2, head / 2};
            const auto held = juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier};
            const auto local = [rack](juce::Point<int> at) { return at - rack->getPosition(); };

            rack->mouseDown(mouseAt(*rack, grip, held, grip, false));
            rack->mouseDrag(
                mouseAt(*rack, local({desktop.getCentreX(), desktop.getY() - 1}), held, grip, true));
            check(rack->zoneShown() == desktop, "le pointeur au-dessus du bureau : l'aperçu le prend tout");
            rack->mouseDrag(mouseAt(*rack, local({desktop.getRight(), desktop.getY()}), held, grip, true));
            const juce::Rectangle<int> quarter{desktop.getX() + desktop.getWidth() / 2,
                                               desktop.getY(),
                                               desktop.getWidth() - desktop.getWidth() / 2,
                                               desktop.getHeight() / 2};
            const auto shown = rack->zoneShown();
            note("coin : " + (shown ? shown->toString().toStdString() : std::string{"aucun"}));
            check(shown == quarter, "dans le coin haut droit : le quart");
            rack->mouseDrag(mouseAt(*rack, local(desktop.getCentre()), held, grip, true));
            check(!rack->zoneShown().has_value(), "au milieu : plus d'aperçu");
            rack->mouseUp(mouseAt(*rack, local(desktop.getCentre()), held.withoutMouseButtons(), grip, true));
        });
}

} // namespace daw::app
