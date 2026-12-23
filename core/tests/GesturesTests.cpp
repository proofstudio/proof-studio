// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/FnKeys.h"
#include "daw/ui/model/Gestures.h"

#include <algorithm>
#include <set>
#include <string>

#include <doctest/doctest.h>

namespace gestures = daw::ui::gestures;

TEST_CASE("F1 has gestures to show on every page a song is made in")
{
    for (const auto* panel : {"canvas", "channel_rack", "transport", "browser", "mixer", "flux"})
    {
        CAPTURE(panel);
        CHECK_FALSE(gestures::of(panel).empty());
    }
    CHECK(gestures::of("about").empty());
}

TEST_CASE("the pages the copilot reads are the ones F1 shows")
{
    const auto pages = gestures::pages();
    CHECK(std::set<std::string>(pages.begin(), pages.end()) == std::set<std::string>{"audio",
                                                                                     "browser",
                                                                                     "canvas",
                                                                                     "channel_rack",
                                                                                     "copilot",
                                                                                     "direction",
                                                                                     "flux",
                                                                                     "history",
                                                                                     "kit",
                                                                                     "mixer",
                                                                                     "roll",
                                                                                     "sample",
                                                                                     "transport"});
    for (const auto& page : pages)
        CHECK_FALSE(gestures::of(page).empty());
}

TEST_CASE("each page tells each gesture once")
{
    for (const auto& panel : gestures::pages())
    {
        CAPTURE(panel);
        std::set<std::string> seen;
        for (const auto& gesture : gestures::of(panel))
        {
            CHECK_FALSE(gesture.effect.empty());
            CHECK(seen.insert(gesture.gesture).second);
        }
    }
}

TEST_CASE("the canvas tells the brushes and the piano roll it unfolds")
{
    const auto& canvas = gestures::of("canvas");
    const auto tells = [&canvas](const std::string& words)
    {
        return std::any_of(canvas.begin(),
                           canvas.end(),
                           [&words](const gestures::Gesture& gesture)
                           { return (gesture.gesture + gesture.effect).find(words) != std::string::npos; });
    };
    CHECK(tells("bout à bout"));
    CHECK(tells("écrit des pas"));
    CHECK(tells("déplie son piano-roll"));
    CHECK(tells("Rendre unique"));
    // Ctrl+A, and the keys the unfolded piano roll shares
    // with the canvas.
    CHECK(tells("Ctrl+A"));
    CHECK(tells("tout choisir"));
    CHECK(tells("les notes du piano-roll déplié"));
    // The tools of FL, and a block's edges.
    CHECK(tells("crayon"));
    CHECK(tells("pinceau"));
    CHECK(tells("couper"));
    CHECK(tells("le raccourcit"));
    // The scale the roll lights.
    CHECK(tells("Gamme"));
    CHECK(tells("vingt-quatre gammes"));
    // « Ajouter un canal », readable and in sight; off the
    // unfolded roll, whose « Canal » menu lists the rack.
    CHECK(tells("Ajouter un canal"));
    CHECK(tells("piano-roll replié"));
    // The roll's bar, in the row of tools: « Canal » and « Gamme ».
    CHECK(tells("rangée d'outils"));
    CHECK(tells("Canal"));
    // FL's menu, every channel of the rack; the stack; the ghosts.
    CHECK(tells("tous les canaux du rack"));
    // A row of the stack is written in, the stack folds and counts.
    CHECK(tells("rangée de la pile"));
    CHECK(tells("pose un coup pour ce canal"));
    CHECK(tells("son compteur"));
    CHECK(tells("Alt+V"));
    // A narrow row: the tools as their letters, the bar withdrawn last.
    CHECK(tells("lettres"));
    CHECK(tells("en dernier recours"));
    // Shift and the arrows, as FL; the arrows alone kept.
    CHECK(tells("Maj + gauche et droite"));
    CHECK(tells("toutes ou aucune"));
    CHECK(tells("écart à FL"));
    CHECK(tells("sauf avec Maj"));
    // The big window of the piano roll, and back.
    CHECK(tells("Détacher"));
    CHECK(tells("Rattacher"));
    CHECK(tells("second écran"));
    CHECK(tells("bascule le piano-roll"));
    CHECK(tells("y rattache le roll"));
}

TEST_CASE("the transport tells the page badge, the hidden tab row and the windows menu")
{
    const auto& transport = gestures::of("transport");
    const auto tells = [&transport](const std::string& words)
    {
        return std::any_of(transport.begin(),
                           transport.end(),
                           [&words](const gestures::Gesture& gesture)
                           { return (gesture.gesture + gesture.effect).find(words) != std::string::npos; });
    };
    // The tab row is hidden by default.
    CHECK(tells("pastille"));
    CHECK(tells("Rangée des pages"));
    CHECK(tells("Fenêtres"));
}

TEST_CASE("the mixer and the flux tell where an effect is put, and the new bus")
{
    const auto tells = [](const char* panel, const std::string& words)
    {
        const auto& shown = gestures::of(panel);
        return std::any_of(shown.begin(),
                           shown.end(),
                           [&words](const gestures::Gesture& gesture)
                           { return (gesture.gesture + gesture.effect).find(words) != std::string::npos; });
    };
    CHECK(tells("mixer", "« ＋ effet »"));
    CHECK(tells("mixer", "Voir dans le flux"));
    CHECK(tells("mixer", "Nouvel insert"));
    CHECK(tells("mixer", "glisser un plugin du navigateur"));
    CHECK(tells("flux", "« ＋ » au survol d'un lien"));
    CHECK(tells("flux", "glisser un plugin du navigateur"));
    CHECK(tells("flux", "Nouvel insert"));
}

TEST_CASE("a laptop says its F keys with Fn, a desktop as they are")
{
    namespace fnkeys = daw::ui::fnkeys;
    CHECK(fnkeys::withFn("F5") == "Fn+F5");
    CHECK(fnkeys::withFn("Ctrl+F12 ou F1, Échap") == "Ctrl+Fn+F12 ou Fn+F1, Échap");
    CHECK(fnkeys::withFn("Détacher · F7") == "Détacher · Fn+F7");
    // Already said, not a key, not an F key.
    CHECK(fnkeys::withFn("Fn+F3") == "Fn+F3");
    CHECK(fnkeys::withFn("F13, F0, F123, AF1, F1a, FL") == "F13, F0, F123, AF1, F1a, FL");
    CHECK(fnkeys::withFn("« F5 »") == "« Fn+F5 »");

    CHECK(fnkeys::said("F5") == "F5");
    fnkeys::setBattery(true);
    CHECK(fnkeys::said("F5") == "Fn+F5");
    fnkeys::setBattery(false);
}
