// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "AppShellView.h"
#include "Verification.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/ui/FrameTicker.h"
#include "daw/ui/WorkspaceView.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/TransportPanel.h"

#include <memory>
#include <string>

namespace daw::app
{

// The graphic direction: the band, the play button and its light,
// what lies behind the pages, and « Réduire les animations ».
void Verification::addDirectionSteps()
{
    const auto transportOf = [this] { return dynamic_cast<ui::TransportPanel*>(panel("transport")); };

    // Each control and readout of the line, against all the others, the two ends of the band included.
    const auto overlapsOnBar = [this, transportOf]
    {
        auto* transport = transportOf();
        if (transport == nullptr)
            return -1;
        const auto inWindow = [this](juce::Component& c)
        { return window_.getLocalArea(&c, c.getLocalBounds()); };
        std::vector<juce::Rectangle<int>> parts{
            inWindow(titleBar_), inWindow(titleBar_.windowButtons()), inWindow(view_.pageBadge())};
        for (auto* child : transport->getChildren())
            if (child->isVisible() && !child->getBounds().isEmpty() && child != transport->fieldInPlace())
                parts.push_back(inWindow(*child));
        for (const auto& area :
             {transport->positionArea(), transport->tempoArea(), transport->signatureArea()})
            if (!area.isEmpty())
                parts.push_back(window_.getLocalArea(transport, area));
        auto overlaps = 0;
        for (std::size_t a = 0; a < parts.size(); ++a)
            for (std::size_t b = a + 1; b < parts.size(); ++b)
                overlaps += parts[a].intersects(parts[b]) ? 1 : 0;
        return overlaps;
    };

    add("La barre : une bande, Lecture au centre exact de la fenêtre, rien de perdu, rien sur rien",
        [this, transportOf, overlapsOnBar]
        {
            auto* transport = transportOf();
            if (transport == nullptr)
                return check(false, "le transport");
            const auto middle =
                window_.getLocalPoint(transport, transport->playKey().getBounds().getCentre());
            const auto off = std::abs(middle.x - window_.getWidth() / 2);
            check(off <= 1, "Lecture à " + std::to_string(off) + " unité du centre de la fenêtre");

            const auto inWindow = [this](juce::Component& c)
            { return window_.getLocalArea(&c, c.getLocalBounds()); };
            const auto top = inWindow(*transport).getY();
            check(inWindow(titleBar_).getY() == top && inWindow(titleBar_.windowButtons()).getY() == top,
                  "les menus, le transport et les boutons de la fenêtre sur une seule ligne");
            // The click may be in « … » at this size since the « ? ».
            for (const auto* word : {"PAT", "SONG", "+ Pattern", "Annuler", "Rétablir"})
            {
                auto* found = button(*transport, juce::String::fromUTF8(word));
                check(found != nullptr && found->isVisible(), std::string{"sur la barre : "} + word);
            }
            check(button(titleBar_, "Fichier") != nullptr && !transport->tempoArea().isEmpty() &&
                      !transport->signatureArea().isEmpty() && !transport->positionArea().isEmpty(),
                  "Fichier, la position, le tempo et la signature");
            check(transport->undoOnLine(),
                  "Annuler et Rétablir tiennent sur la ligne à la taille d'ouverture");

            check(overlapsOnBar() == 0, std::to_string(overlapsOnBar()) + " recouvrement sur la barre");
        });

    add("La barre étroite : Lecture reste au centre, rien sur rien, ce qui ne tient plus passe dans « … »",
        [this, transportOf, overlapsOnBar]
        {
            auto* transport = transportOf();
            if (transport == nullptr)
                return check(false, "le transport");
            const auto wide = window_.getWidth();
            window_.setSize(tokens_.integer("window.minimum.width"), window_.getHeight());
            settle();
            const auto middle =
                window_.getLocalPoint(transport, transport->playKey().getBounds().getCentre());
            check(std::abs(middle.x - window_.getWidth() / 2) <= 1,
                  "Lecture au centre de la fenêtre étroite");
            check(!transport->lineComplete(), "la ligne ne tient plus toute");
            check(overlapsOnBar() == 0,
                  std::to_string(overlapsOnBar()) + " recouvrement sur la barre étroite");
            auto saidTempo = false;
            for (const auto& label : transport->moreLabels())
                saidTempo = saidTempo || label.rfind("Tempo", 0) == 0;
            check(saidTempo || !transport->tempoArea().isEmpty(),
                  "le tempo reste, sur la barre ou dans « … »");
            snapshot("barre-etroite");

            // What the bar says, whole even here: a disk full must not go unseen.
            auto* shell = dynamic_cast<AppShellView*>(&shell_);
            if (shell == nullptr)
                return check(false, "la fenêtre et sa barre");
            const auto said = juce::String::fromUTF8("3 actions non enregistrées : le disque est plein");
            const auto before = shell_.createComponentSnapshot(shell_.getLocalBounds(), true, 1.0f);
            titleBar_.setStatus(said, true);
            settle();
            const auto area = shell->statusArea();
            check(area.getWidth() >=
                          juce::GlyphArrangement::getStringWidthInt(titleBar_.statusFont(), said) &&
                      shell_.getLocalBounds().contains(area),
                  "la phrase tient toute dans la fenêtre");
            const auto after = shell_.createComponentSnapshot(shell_.getLocalBounds(), true, 1.0f);
            const juce::Image::BitmapData was{before, juce::Image::BitmapData::readOnly};
            const juce::Image::BitmapData now{after, juce::Image::BitmapData::readOnly};
            auto changed = 0;
            for (auto y = area.getY(); y < area.getBottom(); ++y)
                for (auto x = area.getX(); x < area.getRight(); ++x)
                    changed += was.getPixelColour(x, y) != now.getPixelColour(x, y) ? 1 : 0;
            check(changed >= area.getWidth(), "elle se voit sous la barre");
            snapshot("barre-phrase");
            titleBar_.setStatus({}, true);
            settle();
            check(shell->statusArea().isEmpty(), "dite, elle part");
            window_.setSize(wide, window_.getHeight());
            settle();
        });

    // Behind the pages: every page closed, the logo in the middle, nothing that takes a click.
    add("Le fond : le logo derrière les pages fermées, aucun composant, aucun clic pris",
        [this]
        {
            std::vector<std::string> closed;
            for (const auto* id : {"browser", "canvas", "channel_rack", "history", "copilot", "mixer"})
                if (const auto* page = view_.pageWindow(id); page != nullptr && page->isVisible())
                {
                    static_cast<void>(view_.showPage(id, false));
                    closed.emplace_back(id);
                }
            settle();
            const auto image = view_.createComponentSnapshot(view_.getLocalBounds(), true, 1.0f);
            const juce::Image::BitmapData pixels{image, juce::Image::BitmapData::readOnly};
            const auto area = view_.getLocalBounds();
            // The stroke of the logo crosses the middle of the desktop: its edges against a few pixels
            // beside them, on the row. The gradient and its dither move less than that.
            const auto beside = tokens_.integer("space.xs");
            auto marked = 0;
            for (auto x = area.getWidth() / 2 - tokens_.integer("metric.backdrop.markWidth") / 2;
                 x < area.getWidth() / 2 + tokens_.integer("metric.backdrop.markWidth") / 2;
                 ++x)
            {
                const auto c = pixels.getPixelColour(x, area.getHeight() / 2);
                const auto b = pixels.getPixelColour(x - beside, area.getHeight() / 2);
                marked += std::abs(c.getBrightness() - b.getBrightness()) > 0.015f ? 1 : 0;
            }
            check(marked > 0, "le trait du logo se lit au milieu (" + std::to_string(marked) + " points)");
            check(view_.getComponentAt(area.getCentre()) == &view_,
                  "le milieu n'est aucun composant : rien ne prend le clic");
            note("le fond dessiné en " + std::to_string(juce::roundToInt(view_.backdropTookMs())) + " ms");
            snapshot("fond");

            // A page over a part of the logo: what it leaves still shows (the logo is always
            // painted, the pages over it; « whole or not at all » until then).
            if (auto* page = view_.pageWindow("history"); page != nullptr)
            {
                static_cast<void>(view_.showPage("history", true));
                settle();
                check(!page->isRaised() && page->isOpaque(),
                      "une page seule sur le fond est opaque : un repeint en elle n'y descend pas");
                const auto was = page->getBounds();
                const auto mark = view_.backdropMarkArea();
                view_.movePage(
                    "history",
                    was.withPosition(mark.getX() + mark.getWidth() / 3 - was.getWidth(), mark.getY()));
                const auto over = view_.createComponentSnapshot(view_.getLocalBounds(), true, 1.0f);
                const juce::Image::BitmapData left{over, juce::Image::BitmapData::readOnly};
                auto slivers = 0;
                for (auto y = mark.getY(); y < mark.getBottom(); y += beside)
                    for (auto x = page->getRight() + tokens_.integer("space.xl"); x < mark.getRight(); ++x)
                        slivers += std::abs(left.getPixelColour(x, y).getBrightness() -
                                            left.getPixelColour(x - beside, y).getBrightness()) > 0.015f
                                       ? 1
                                       : 0;
                check(slivers > 0,
                      "une page sur une part du logo : le reste se voit toujours (" +
                          std::to_string(slivers) + " points)");
                view_.movePage("history", was);
                static_cast<void>(view_.showPage("history", false));
            }
            for (const auto& id : closed)
                static_cast<void>(view_.showPage(id, true));
            settle();
        });

    // A page comes in by a fade and a rise, at its duration; closed, its image fades; reduced, neither.
    // Timed in the step's own wait: between two steps lie their settling and a capture.
    // A tool shows its icon and its letter, its name in the bubble.
    add("Un outil : son icône et sa lettre, à la largeur de la famille",
        [this]
        {
            auto* view = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (view == nullptr || !view->isShowing())
                return check(false, "la toile");
            const auto area = view->toolArea(1);
            const auto width =
                tokens_.integer("metric.canvas.toolIconWidth") - 2 * tokens_.integer("space.xxs");
            check(area.getWidth() == width, "la place d'un outil : " + std::to_string(area.getWidth()));
            const auto image = view->createComponentSnapshot(area, true, 1.0f);
            const juce::Image::BitmapData pixels{image, juce::Image::BitmapData::readOnly};
            const auto ground = pixels.getPixelColour(0, 0);
            auto ink = 0;
            for (auto y = 0; y < pixels.height; ++y)
                for (auto x = 0; x < pixels.width / 2; ++x)
                    ink += pixels.getPixelColour(x, y) != ground ? 1 : 0;
            check(ink >= tokens_.integer("metric.canvas.toolIcon"),
                  "l'icône à gauche de sa lettre : " + std::to_string(ink) + " points");
        });

    const auto since = std::make_shared<double>(0.0);
    const auto took = std::make_shared<double>(0.0);
    const auto wasOpen = std::make_shared<bool>(false);
    add(
        "Une page s'ouvre : fondu et montée, puis elle est posée",
        [this, since, took, wasOpen]
        {
            ui::FrameTicker::holdStill(false);
            ui::FrameTicker::setReduced(false);
            const auto* page = view_.pageWindow("history");
            if (page == nullptr)
                return check(false, "la page Historique");
            *wasOpen = page->isVisible();
            static_cast<void>(view_.showPage("history", false));
            settle();
            static_cast<void>(view_.showPage("history", true));
            *since = ui::FrameTicker::nowMs();
            *took = 0.0;
            check(page->appearing() && page->getAlpha() < 0.5f, "elle commence transparente");
            check(!page->getTransform().isIdentity(), "elle commence plus bas");
        },
        [this, since, took]
        {
            const auto* page = view_.pageWindow("history");
            if (page == nullptr || page->appearing())
                return false;
            if (*took == 0.0)
                *took = ui::FrameTicker::nowMs() - *since;
            return true;
        });
    add(
        "Une page se ferme aussitôt, son image s'efface sans rien retenir",
        [this, since, took]
        {
            const auto panel = tokens_.number("motion.duration.panel");
            check(*took >= panel - 20.0 && *took <= panel + 250.0,
                  "posée en " + std::to_string(static_cast<int>(*took)) + " ms");
            const auto* page = view_.pageWindow("history");
            check(page != nullptr && page->getAlpha() == 1.0f && page->getTransform().isIdentity(),
                  "posée : opaque, à sa place");
            static_cast<void>(view_.showPage("history", false));
            *since = ui::FrameTicker::nowMs();
            *took = 0.0;
            check(page != nullptr && !page->isVisible(), "la page est fermée aussitôt");
            check(view_.leavingPage().isVisible(), "son image est là");
            auto self = true;
            auto children = true;
            view_.leavingPage().getInterceptsMouseClicks(self, children);
            check(!self && !children, "elle ne prend aucun clic");
        },
        [this, since, took]
        {
            if (view_.leavingPage().isVisible())
                return false;
            if (*took == 0.0)
                *took = ui::FrameTicker::nowMs() - *since;
            return true;
        });
    add("Une page fermée : à sa durée ; « Réduire les animations » : ni fondu, ni montée, ni image",
        [this, took, wasOpen]
        {
            const auto leave = tokens_.number("motion.duration.leave");
            check(*took >= leave - 20.0 && *took <= leave + 250.0,
                  "partie en " + std::to_string(static_cast<int>(*took)) + " ms");
            ui::FrameTicker::setReduced(true);
            static_cast<void>(view_.showPage("history", true));
            const auto* page = view_.pageWindow("history");
            check(page != nullptr && !page->appearing() && page->getAlpha() == 1.0f &&
                      page->getTransform().isIdentity(),
                  "ouverte d'un coup");
            static_cast<void>(view_.showPage("history", false));
            check(!view_.leavingPage().isVisible(), "fermée d'un coup, sans image");
            ui::FrameTicker::setReduced(false);
            ui::FrameTicker::holdStill(true);
            static_cast<void>(view_.showPage("history", *wasOpen));
            settle();
        });

    // The light moves only while the music plays; stopped, the key asks for no image; reduced, no light.
    auto askedAtStart = std::make_shared<int>(0);
    add(
        "Lecture : le logo se trace, la lumière passe, seule sa touche se repeint",
        [this, transportOf, askedAtStart]
        {
            ui::FrameTicker::holdStill(false);
            ui::FrameTicker::setReduced(false);
            if (auto* transport = transportOf(); transport != nullptr)
                *askedAtStart = transport->playKey().repaintsAsked();
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
        },
        [transportOf, askedAtStart]
        {
            auto* transport = transportOf();
            return transport != nullptr && transport->playKey().lightShown() &&
                   transport->playKey().repaintsAsked() > *askedAtStart + 10;
        });
    add(
        "Lecture : la lumière passe tant que ça joue",
        [this, transportOf]
        {
            auto* transport = transportOf();
            check(transport != nullptr && transport->playKey().lightShown(),
                  "la lumière est là pendant la lecture");
            check(transport != nullptr && transport->playKey().getToggleState(), "la touche dit que ça joue");
            snapshot("lecture-lumiere");
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
        },
        [transportOf]
        {
            auto* transport = transportOf();
            return transport != nullptr && !transport->playKey().getToggleState();
        });
    auto askedAtRest = std::make_shared<int>(0);
    auto restSince = std::make_shared<double>(0.0);
    add(
        "Lecture arrêtée : la touche attend le départ de son logo",
        [askedAtRest, restSince] { *restSince = ui::FrameTicker::nowMs(); },
        [restSince, this]
        { return ui::FrameTicker::nowMs() - *restSince > tokens_.number("motion.duration.leave") * 3.0; });
    add(
        "Lecture arrêtée : plus aucune image demandée",
        [transportOf, askedAtRest, restSince]
        {
            if (auto* transport = transportOf(); transport != nullptr)
                *askedAtRest = transport->playKey().repaintsAsked();
            *restSince = ui::FrameTicker::nowMs();
        },
        [restSince] { return ui::FrameTicker::nowMs() - *restSince > 400.0; });
    add(
        "Réduire les animations : la lecture sans lumière, le réglage par le menu",
        [this, transportOf, askedAtRest]
        {
            auto* transport = transportOf();
            if (transport == nullptr)
                return check(false, "le transport");
            check(transport->playKey().repaintsAsked() == *askedAtRest,
                  "à l'arrêt, la touche ne demande aucune image");
            titleBar_.runMenuItem(ui::TitleBarView::reduceMotionItem);
            check(ui::FrameTicker::reduced(), "Fichier > Affichage > Réduire les animations le coche");
            check(!ui::FrameTicker::animates(), "plus rien ne s'anime");
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
        },
        [transportOf]
        {
            auto* transport = transportOf();
            return transport != nullptr && transport->playKey().getToggleState();
        });
    add("Réduire les animations : le logo fixe, aucune lumière ; la lecture arrêtée, le réglage rendu",
        [this, transportOf]
        {
            auto* transport = transportOf();
            if (transport == nullptr)
                return check(false, "le transport");
            check(!transport->playKey().lightShown(), "aucune lumière");
            snapshot("lecture-reduite");
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            titleBar_.runMenuItem(ui::TitleBarView::reduceMotionItem);
            check(!ui::FrameTicker::reduced(), "décoché, il est rendu");
            ui::FrameTicker::holdStill(true);
        });
}

} // namespace daw::app
