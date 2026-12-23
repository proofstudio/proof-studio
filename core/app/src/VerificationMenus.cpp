// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "Verification.h"
#include "daw/domain/commands/AutomationCommands.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/MixCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/PageWindow.h"
#include "daw/ui/panels/BrowserPanel.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/ChannelRackPanel.h"
#include "daw/ui/panels/FluxPanel.h"
#include "daw/ui/panels/InsertSlots.h"
#include "daw/ui/panels/MixerPanel.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

// A context menu opens under the mouse. One step per menu, in --verify-gestes;
// the real pointer is put on the point, since JUCE opens such a menu where Windows says the pointer is.

namespace daw::app
{

void Verification::menuUnderPointer(juce::Component& target,
                                    juce::Point<int> at,
                                    const std::string& what,
                                    bool alt)
{
    // One of the menu's corners is on the pointer, its border aside.
    constexpr int border = 8;
    const auto pointer = target.localPointToGlobal(at);
    juce::Desktop::getInstance().getMainMouseSource().setScreenPosition(pointer.toFloat());
    if (alt)
    {
        // The hand holds no Alt: the press goes straight to the component.
        const auto now = juce::Time::getCurrentTime();
        target.mouseDown(juce::MouseEvent{
            juce::Desktop::getInstance().getMainMouseSource(),
            at.toFloat(),
            juce::ModifierKeys{juce::ModifierKeys::rightButtonModifier | juce::ModifierKeys::altModifier},
            juce::MouseInputSource::defaultPressure,
            0.0f,
            0.0f,
            0.0f,
            0.0f,
            &target,
            &target,
            now,
            at.toFloat(),
            now,
            1,
            false});
    }
    else
    {
        handMove(target, at);
        handMove(target, at, juce::ModifierKeys{juce::ModifierKeys::rightButtonModifier});
        handMove(target, at);
    }
    const auto* menu = juce::Component::getCurrentlyModalComponent();
    check(menu != nullptr, what + " : le menu s'ouvre");
    if (menu != nullptr)
    {
        const auto where = menu->localAreaToGlobal(menu->getLocalBounds());
        // A menu wider than each side of the pointer cannot hang from it: JUCE keeps it on the screen, over
        // the pointer (every installed effect, on a small screen).
        const auto* display =
            juce::Desktop::getInstance().getDisplays().getDisplayForPoint(pointer.toFloat());
        const auto screen = display != nullptr ? display->userBounds.toNearestInt() : where;
        const auto hangs =
            where.getWidth() + border <= std::max(screen.getRight() - pointer.x, pointer.x - screen.getX());
        check(where.expanded(border).contains(pointer) &&
                  (!hangs || std::abs(where.getX() - pointer.x) <= border ||
                   std::abs(where.getRight() - pointer.x) <= border),
              what + " : le menu à " + where.toString().toStdString() + ", la souris à " +
                  pointer.toString().toStdString() + ", l'écran " + screen.toString().toStdString());
    }
    juce::PopupMenu::dismissAllActiveMenus();
    parkPointer();
    settle();
}

void Verification::addMenuSteps()
{
    struct Menus
    {
        domain::TrackId track{};
        domain::TrackId insert{};
        domain::TrackId send{};
        domain::LaneId lane{};
        domain::AutomationLineId line{};
        juce::File folder;
        std::string bytes;
        std::size_t depth{0};
    };
    auto run = std::make_shared<Menus>();

    const auto mixer = [this]
    {
        view_.showPage("mixer", true);
        return dynamic_cast<ui::MixerPanel*>(panel("mixer"));
    };
    const auto canvas = [this]
    {
        view_.showPage("canvas", true);
        return dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
    };
    const auto flux = [this, mixer]
    {
        auto* shown = mixer();
        if (shown != nullptr)
            shown->showView(ui::MixerPanel::View::flux);
        settle();
        return fluxPanel();
    };

    add("Menus : un canal sur son insert, un effet, un envoi, une ligne de la toile, une ligne d'automation, "
        "un dossier du navigateur",
        [this, run, mixer]
        {
            run->bytes = domain::json::write(state_.toValue());
            run->depth = bus_.undoDepth();
            run->track = domain::TrackId::generate();
            run->insert = domain::TrackId::generate();
            run->send = domain::TrackId::generate();
            run->lane = domain::LaneId::generate();
            run->line = domain::AutomationLineId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddTrack>(run->track, "Menus"));
            commands.push_back(std::make_unique<domain::AddBus>(run->insert, "Menus"));
            commands.push_back(std::make_unique<domain::AddBus>(run->send, "Envoi"));
            commands.push_back(std::make_unique<domain::SetTrackOutput>(run->track, run->insert));
            commands.push_back(std::make_unique<domain::SetTrackSend>(run->track, run->send, -6.0));
            commands.push_back(std::make_unique<domain::CreateLane>(run->lane, "Menus", 0));
            commands.push_back(std::make_unique<domain::CreateAutomationLine>(
                run->line, domain::AutomationTarget::volumeOf(run->track)));
            domain::GroupOptions group{};
            group.label = "menus : de quoi les ouvrir";
            check(bus_.executeGroup(std::move(commands), group).ok(), "tout est créé");
            settle();

            auto* shown = mixer();
            if (shown != nullptr)
            {
                shown->showView(ui::MixerPanel::View::strips);
                shown->showStrip(run->insert);
            }
            settle();
            auto* slots = shown != nullptr ? shown->insertsOf(run->insert) : nullptr;
            if (slots == nullptr)
                return check(false, "la tranche de l'insert");
            const auto& effect = domain::internalEffects().front();
            slots->insert(domain::PluginRef{std::string{domain::PluginRef::internalFormat},
                                            std::string{effect.identifier},
                                            std::string{effect.name}});
            settle();

            run->folder = folder_.getChildFile("menus");
            static_cast<void>(run->folder.createDirectory());
            samples_.addFolder(run->folder);
        });

    add("Menus : clic droit sur un canal du rack, le menu sous la souris",
        [this, run]
        {
            view_.showPage("channel_rack", true);
            auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
            if (rack == nullptr)
                return check(false, "le rack");
            rack->frameChannel(run->track);
            settle();
            const auto& tracks = state_.tracks();
            for (std::size_t row = 0; row < tracks.size(); ++row)
                if (tracks[row].id == run->track)
                    menuUnderPointer(
                        *rack, rack->channelBounds(static_cast<int>(row)).getCentre(), "le canal");
        });

    add("Menus : clic droit sur le nom d'une ligne de la toile, le menu sous la souris",
        [this, run, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            if (view->rollOpen())
                static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
            settle();
            // Its line, wherever the earlier steps left the view.
            const auto& lanes = state_.lanes();
            const auto lane = static_cast<int>(std::distance(lanes.begin(),
                                                             std::find_if(lanes.begin(),
                                                                          lanes.end(),
                                                                          [run](const domain::Lane& line)
                                                                          { return line.id == run->lane; })));
            const auto area = view->timelineArea();
            for (int notch = 0; notch < 400 && !area.contains(area.getCentreX(), view->pointFor(lane, 0.0).y);
                 ++notch)
                wheel(*view, area.getCentre(), view->pointFor(lane, 0.0).y < area.getY() ? 0.1f : -0.1f);
            settle();
            menuUnderPointer(*view, {area.getX() / 2, view->pointFor(lane, 0.0).y}, "la ligne");
        });

    add("Menus : clic droit sur le nom d'une ligne d'automation, le menu sous la souris",
        [this, run, canvas]
        {
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile");
            selection_.showAutomation(run->line);
            settle();
            const auto lane = view->laneOfAutomation(run->line);
            if (!lane.has_value())
                return check(false, "la ligne d'automation est sur la toile");
            menuUnderPointer(*view,
                             {view->timelineArea().getX() / 2, view->pointFor(*lane, 0.0).y},
                             "la ligne d'automation");
        });

    add("Menus : clic droit sur un effet de la tranche, le menu sous la souris",
        [this, run, mixer]
        {
            auto* shown = mixer();
            if (shown != nullptr)
            {
                shown->showView(ui::MixerPanel::View::strips);
                shown->showStrip(run->insert);
            }
            settle();
            auto* slots = shown != nullptr ? shown->insertsOf(run->insert) : nullptr;
            if (slots == nullptr || slots->addArea().getY() <= 0)
                return check(false, "un effet sur la tranche");
            menuUnderPointer(*slots, {slots->getWidth() / 2, slots->addArea().getY() / 2}, "l'effet");
        });

    add("Menus : clic droit sur le nom d'une tranche, le menu sous la souris",
        [this, run, mixer]
        {
            auto* shown = mixer();
            auto* strip = shown != nullptr ? shown->stripOf(run->insert) : nullptr;
            auto* slots = shown != nullptr ? shown->insertsOf(run->insert) : nullptr;
            if (strip == nullptr || slots == nullptr)
                return check(false, "la tranche de l'insert");
            // The name sits above the slots.
            menuUnderPointer(*strip, {strip->getWidth() / 2, slots->getY() / 2}, "le nom de la tranche");
        });

    add("Menus : dans le flux, clic droit sur un envoi, le menu sous la souris",
        [this, run, flux]
        {
            auto* graph = flux();
            if (graph == nullptr)
                return check(false, "le flux");
            // The whole graph: framed on the strip, its send runs under the Mixer's lower part.
            graph->frameAll();
            settle();
            for (const auto& link : graph->graph().links)
                if (link.kind == domain::flux::LinkKind::send &&
                    link.from == domain::flux::afterFader(run->track))
                    return menuUnderPointer(*graph, graph->middleOf(link), "l'envoi");
            check(false, "l'envoi est dans le graphe");
        });

    add("Menus : dans le flux, clic droit sur un lien d'une chaîne, le menu sous la souris",
        [this, flux]
        {
            auto* graph = flux();
            if (graph == nullptr)
                return check(false, "le flux");
            graph->frameAll();
            settle();
            const auto ends = graph->chainEnds();
            if (ends.empty())
                return check(false, "une chaîne dans le graphe");
            menuUnderPointer(*graph, graph->middleOf(*ends.front()), "le lien");
        });

    add("Menus : dans le flux, clic droit dans le vide, le menu sous la souris",
        [this, flux]
        {
            auto* graph = flux();
            if (graph == nullptr)
                return check(false, "le flux");
            graph->frameAll();
            settle();
            // The graph framed leaves its top corner empty; its bottom is the detail's.
            menuUnderPointer(
                *graph, graph->getLocalBounds().getTopLeft() + juce::Point<int>{20, 20}, "le vide");
        });

    add("Menus : clic droit sur un dossier du navigateur, le menu sous la souris",
        [this, run]
        {
            view_.showPage("browser", true);
            if (auto* browser = dynamic_cast<ui::BrowserPanel*>(panel("browser")); browser != nullptr)
                browser->refresh();
            settle();
            auto* item = browserItem(run->folder);
            auto* tree = item != nullptr ? item->getOwnerView() : nullptr;
            if (tree == nullptr)
                return check(false, "le dossier est au navigateur");
            menuUnderPointer(*tree, item->getItemPosition(true).getCentre(), "le dossier");
        });

    // The heads: played by no pass in earlier versions. Shown at all times.
    add("Cadres : –, □ et × toujours sur la tête d'une page ; □ l'agrandit et la rend, × la ferme",
        [this]
        {
            view_.showPage("history", true);
            settle();
            auto* page = panel("history");
            auto* window = page != nullptr ? page->findParentComponentOfClass<ui::PageWindow>() : nullptr;
            if (window == nullptr)
                return check(false, "la page Historique est à l'écran");
            auto* maximise = &window->maximiseButton();
            auto* close = &window->closeButton();

            const auto putHand = [this, window](juce::Point<int> at)
            {
                juce::Desktop::getInstance().getMainMouseSource().setScreenPosition(
                    window->localPointToGlobal(at).toFloat());
                handMove(*window, at);
                settle();
            };
            const auto title = juce::Point<int>{window->getWidth() / 2,
                                                ui::Tokens::builtIn().integer("metric.page.titleHeight") / 2};
            putHand(title);
            check(close->isShowing() && close->getAlpha() > 0.5f && maximise->getAlpha() > 0.5f,
                  "sur la tête, ils sont là");
            putHand(window->getLocalBounds().getCentre());
            check(close->isShowing() && close->getAlpha() > 0.5f && maximise->getAlpha() > 0.5f &&
                      window->minimiseButton().getAlpha() > 0.5f,
                  "hors de la tête, ils restent");

            const auto before = window->getBounds();
            putHand(maximise->getBounds().getCentre());
            handClick(*window, maximise->getBounds().getCentre());
            settle();
            check(window->getWidth() > before.getWidth(), "□ l'agrandit");
            putHand(maximise->getBounds().getCentre());
            handClick(*window, maximise->getBounds().getCentre());
            settle();
            check(window->getBounds() == before, "□, de nouveau, la rend");

            putHand(close->getBounds().getCentre());
            handClick(*window, close->getBounds().getCentre());
            settle();
            check(!page->isShowing(), "× la ferme");
            parkPointer();
            view_.showPage("history", true);
            settle();
            check(page->isShowing(), "elle revient");
        });

    add("Menus : tout est défait, le projet à l'octet",
        [this, run, mixer]
        {
            if (auto* shown = mixer(); shown != nullptr)
                shown->showView(ui::MixerPanel::View::flux);
            samples_.removeFolder(run->folder);
            while (bus_.undoDepth() > run->depth && bus_.undo().ok())
                settle();
            check(domain::json::write(state_.toValue()) == run->bytes, "le projet comme avant");
            view_.showPage("canvas", true);
            settle();
        });
}

} // namespace daw::app
