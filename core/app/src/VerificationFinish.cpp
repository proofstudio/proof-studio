// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "AppShellView.h"
#include "LivePlay.h"
#include "Verification.h"
#include "daw/ui/DawLookAndFeel.h"
#include "daw/ui/PageWindow.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/model/FnKeys.h"

#include <memory>
#include <string>

// At the end of --verify-gestes: the gestures no other pass plays.
// « Les gestes » in Fichier; F1 on the page under the mouse; « Fenêtres » bringing back a covered
// page; the line of what the keys play in the bar at 1280; the keys said « Fn+F5 »; « Relancer » after the
// theme's sentence, seen (a click would end the pass: it quits and opens another Proof).

namespace daw::app
{

void Verification::addFinishSteps()
{
    const auto modalOpen = [] { return juce::Component::getCurrentlyModalComponent() != nullptr; };
    const auto anySheet = [this]
    {
        for (const auto& page : view_.windowsMenuPanels())
            if (view_.showsGestures(page))
                return true;
        return false;
    };

    add(
        "Finition : « Fichier » ouvert par la main",
        [this, anySheet]
        {
            check(!anySheet(), "aucune feuille de F1 avant");
            auto* file = button(titleBar_, "Fichier");
            if (file == nullptr)
                return check(false, "« Fichier » dans la barre");
            handClick(*file, file->getLocalBounds().getCentre());
        },
        modalOpen);

    add(
        "Finition : « Les gestes » au menu Fichier montre F1 de la page de devant",
        [this] { chooseMenuItem("Les gestes"); },
        // On the page that is active, else the one in front by the order of the windows (toggleGestures).
        [anySheet] { return anySheet(); },
        3000.0);

    add(
        "Finition : F1 referme la feuille",
        [this]
        {
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::F1Key}));
            settle();
        },
        [anySheet] { return !anySheet(); },
        3000.0);

    // Two pages over each other: F1 shows the sheet of the one on top under the mouse, by the order of the
    // windows, not the one that was active. The pointer is the real one (JUCE reads it from
    // Windows).
    struct Pair
    {
        juce::Rectangle<int> canvas;
        juce::Rectangle<int> rack;
        bool saved{false};
    };
    auto pair = std::make_shared<Pair>();
    const auto onTop = [this](const char* upper, const char* lower)
    {
        auto* up = view_.pageWindow(upper);
        auto* down = view_.pageWindow(lower);
        return up != nullptr && down != nullptr &&
               view_.getIndexOfChildComponent(up) > view_.getIndexOfChildComponent(down);
    };
    add("Finition : F1 sur deux pages l'une sur l'autre montre celle du dessus, sous la souris",
        [this, pair, onTop]
        {
            static_cast<void>(view_.showPage("canvas", true));
            static_cast<void>(view_.showPage("channel_rack", true));
            settle();
            auto* canvas = view_.pageWindow("canvas");
            auto* rack = view_.pageWindow("channel_rack");
            if (canvas == nullptr || rack == nullptr)
                return check(false, "la toile et le rack");
            pair->canvas = canvas->getBounds();
            pair->rack = rack->getBounds();
            pair->saved = true;
            const auto shared =
                canvas->getBounds().withSizeKeepingCentre(canvas->getWidth() / 2, canvas->getHeight() / 2);
            view_.movePage("canvas", shared);
            view_.movePage("channel_rack", shared);
            canvas->toFront(true); // the canvas active and on top
            settle();
            check(onTop("canvas", "channel_rack"), "la toile au-dessus du rack");
            juce::Desktop::getInstance().getMainMouseSource().setScreenPosition(
                view_.localPointToGlobal(shared.getCentre()).toFloat());
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::F1Key}));
            settle();
            check(view_.showsGestures("canvas") && !view_.showsGestures("channel_rack"),
                  "la feuille de la toile, celle du dessus");
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::F1Key}));
            settle();

            rack->toFront(false); // the rack on top, the canvas still the active page
            settle();
            check(onTop("channel_rack", "canvas"), "le rack au-dessus de la toile");
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::F1Key}));
            settle();
            check(view_.showsGestures("channel_rack") && !view_.showsGestures("canvas"),
                  "la feuille du rack, celle du dessus sous la souris, pas celle de la page active");
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::F1Key}));
            settle();
        });

    // « Fenêtres » on a page that is checked but covered brings it to the front instead of closing it.
    add(
        "Finition : « Fenêtres » ouvert par la main, la toile couverte par le rack",
        [this, onTop]
        {
            auto* canvas = view_.pageWindow("canvas");
            auto* rack = view_.pageWindow("channel_rack");
            if (canvas == nullptr || rack == nullptr)
                return check(false, "la toile et le rack");
            canvas->toFront(true);
            rack->toFront(false);
            settle();
            check(canvas->isVisible() && onTop("channel_rack", "canvas"), "la toile ouverte, sous le rack");
            parkPointer();
            auto& windows = titleBar_.windowsButton();
            handClick(windows, windows.getLocalBounds().getCentre());
        },
        modalOpen);

    add(
        "Finition : « Toile » choisie : la page couverte revient devant, elle ne se ferme pas",
        [this] { chooseMenuItem("Toile"); },
        [this, onTop]
        {
            auto* canvas = view_.pageWindow("canvas");
            return canvas != nullptr && canvas->isVisible() && onTop("canvas", "channel_rack");
        },
        3000.0);

    add("Finition : les deux pages reprennent leur place",
        [this, pair]
        {
            if (!pair->saved)
                return check(false, "les places d'avant ont été gardées");
            view_.movePage("canvas", pair->canvas);
            view_.movePage("channel_rack", pair->rack);
            settle();
            check(view_.pageWindow("canvas") != nullptr && view_.pageWindow("canvas")->isVisible(),
                  "la toile encore ouverte");
        });

    // At 1280 the transport has no room for the line of what the keys play: the bar says it where the
    // project's name is (TransportPanel::sayLiveElsewhere).
    // A track armed by a step before lights the line too: put aside, then given back with the size.
    auto armed = std::make_shared<domain::TrackId>();
    const auto saysKeys = [this] { return titleBar_.liveLine().contains("clavier"); };
    add(
        "Finition : à 1280, les touches éteintes : le clavier n'est pas dit à la place du nom du projet",
        [this, armed]
        {
            if (live_ != nullptr)
            {
                *armed = live_->armedTrack();
                live_->setArmedTrack({});
            }
            constexpr int laptopWidth = 1280; // 1920 px at 150 %, as VerificationCaptures
            constexpr int laptopHeight = 719;
            savedBounds_ = window_.getBounds();
            window_.setSize(laptopWidth, laptopHeight);
            // The keys may still play from a step before: off first, so Ctrl+T is the one that lights them.
            if (live_ != nullptr && live_->keyboardPlaying())
                live_->keys().setPlaying(false);
        },
        [saysKeys]
        {
            // Something else may still be said there (a take's sentence, a MIDI input): only the keys count.
            return !saysKeys();
        },
        3000.0);

    add(
        "Finition : à 1280, Ctrl+T : la ligne du jeu dit le clavier à la place du nom du projet",
        [this]
        {
            static_cast<void>(handKey(juce::KeyPress{'t', juce::ModifierKeys::ctrlModifier, 0}));
            if (live_ != nullptr && !live_->keyboardPlaying())
            {
                note("Raw Input absent : le jeu allumé par la vérification");
                live_->keys().setPlaying(true);
            }
        },
        saysKeys,
        3000.0);

    add(
        "Finition : Ctrl+T de nouveau : le nom du projet revient ; la fenêtre reprend sa taille",
        [this]
        {
            check(titleBar_.projectName().isNotEmpty(), "le nom du projet est gardé, peint après le jeu");
            static_cast<void>(handKey(juce::KeyPress{'t', juce::ModifierKeys::ctrlModifier, 0}));
            if (live_ != nullptr && live_->keyboardPlaying())
                live_->keys().setPlaying(false);
        },
        [saysKeys] { return !saysKeys(); },
        3000.0);

    add("Finition : la fenêtre reprend sa taille",
        [this, armed]
        {
            if (live_ != nullptr)
                live_->setArmedTrack(*armed);
            window_.setSize(savedBounds_.getWidth(), savedBounds_.getHeight());
            settle();
            check(window_.getWidth() == savedBounds_.getWidth() &&
                      window_.getHeight() == savedBounds_.getHeight(),
                  "à sa taille");
        });

    // A machine with a battery says « Fn+F5 ». A pass never reads the battery (its numbers are
    // the same on every machine): the step lends one, then gives it back. No hand presses Fn: Windows never
    // sees that key, the keyboard turns F5 into it.
    add("Finition : une machine à batterie dit « Fn+F5 » ; rendue sans batterie, « F5 »",
        [this]
        {
            check(ui::DawLookAndFeel::keysSaid("F5") == "F5", "sans batterie : « F5 »");
            ui::fnkeys::setBattery(true);
            check(ui::DawLookAndFeel::keysSaid("F5") == "Fn+F5", "avec : « Fn+F5 »");
            check(ui::DawLookAndFeel::keysSaid("Ctrl+F7") == "Ctrl+Fn+F7",
                  "une touche F avec Ctrl : « Ctrl+Fn+F7 »");
            check(ui::DawLookAndFeel::keysSaid("Ctrl+Z") == "Ctrl+Z", "une autre touche ne change pas");
            ui::fnkeys::setBattery(false);
            check(ui::DawLookAndFeel::keysSaid("F5") == "F5", "rendue : « F5 »");
        });

    // « Relancer » at the end of the theme's sentence. Seen, not clicked: it saves, quits and
    // opens Proof again, which would end this pass (a second process would have to take over, as
    // --verify-reopen does).
    add("Finition : l'autre thème choisi au menu : sa phrase porte « Relancer » ; rendu, elle part",
        [this]
        {
            const auto dark = ui::Tokens::theme() == "sombre";
            titleBar_.runMenuItem(dark ? ui::TitleBarView::lightThemeItem : ui::TitleBarView::darkThemeItem);
            settle();
            check(titleBar_.status().contains("prochain lancement"),
                  "la phrase : « " + titleBar_.status().toStdString() + " »");
            check(titleBar_.statusAction().label == "Relancer", "son bouton dit « Relancer »");
            auto* shell = dynamic_cast<AppShellView*>(&shell_);
            check(shell != nullptr && shell->statusButton().isShowing() &&
                      shell->statusButton().getButtonText() == "Relancer",
                  "« Relancer » est à l'écran, au bout de la phrase");
            titleBar_.runMenuItem(dark ? ui::TitleBarView::darkThemeItem : ui::TitleBarView::lightThemeItem);
            settle();
            check(titleBar_.statusAction().label.isEmpty(), "le thème rendu : plus de « Relancer »");
        });
}

} // namespace daw::app
