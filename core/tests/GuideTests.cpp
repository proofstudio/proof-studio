// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/command/CommandRegistry.h"
#include "daw/ui/model/Gestures.h"
#include "daw/ui/model/Guide.h"

#include <algorithm>
#include <array>
#include <ostream>
#include <set>
#include <string>
#include <utility>

#include <doctest/doctest.h>

namespace guide = daw::ui::guide;
namespace gestures = daw::ui::gestures;

TEST_CASE("guide: every target shows a line of F1, word for word, on its page")
{
    for (const auto& target : guide::targets())
    {
        CAPTURE(target.id);
        const auto& lines = gestures::of(target.page);
        CHECK(std::any_of(lines.begin(),
                          lines.end(),
                          [&target](const gestures::Gesture& line)
                          { return line.gesture == target.gesture; }));
    }
}

TEST_CASE("guide: the targets are told once, and wait for what exists")
{
    const auto registry = daw::domain::CommandRegistry::withBuiltinCommands();
    const auto types = registry.types();
    std::set<std::string> seen;
    for (const auto& target : guide::targets())
    {
        CAPTURE(target.id);
        CHECK(seen.insert(std::string{target.id}).second);
        CHECK_FALSE(target.what.empty());
        CHECK_FALSE(target.spot.empty());
        if (target.done == guide::Done::command)
            CHECK(std::find(types.begin(), types.end(), std::string{target.expects}) != types.end());
        if (target.done == guide::Done::state)
            CHECK_FALSE(target.expects.empty());
        CHECK(guide::find(target.id) == &target);
    }
    CHECK(guide::find("canvas.fondu") == nullptr);
}

TEST_CASE("guide: a sentence asks to be shown, or to take a guide up again")
{
    CHECK(guide::asksToBeShown("Montre-moi comment déplier le piano-roll"));
    CHECK(guide::asksToBeShown("où est le tempo ?"));
    CHECK(guide::asksToBeShown("apprends-moi à poser une réverbe"));
    CHECK_FALSE(guide::asksToBeShown("monte le kick de 3 dB"));
    CHECK(guide::asksToResume("reprends"));
    CHECK(guide::asksToResume("Continue !"));
    CHECK_FALSE(guide::asksToResume("reprends le kick de la mesure 4 et double-le partout"));
    // A request that starts with the word is a request of its own.
    CHECK_FALSE(guide::asksToResume("continue la mélodie"));
    CHECK(guide::asksToResume("reprends le guide"));
}

TEST_CASE("guide: the routes written by hand use the table, eight steps at most")
{
    for (const auto* asked : {"montre-moi comment faire un beat de zéro",
                              "montre-moi comment écrire une mélodie",
                              "montre-moi comment déplier le piano-roll",
                              "montre-moi comment enregistrer ma voix",
                              "montre-moi comment mettre une réverbe",
                              "montre-moi comment mixer le morceau",
                              "montre-moi comment ouvrir le mixer"})
    {
        CAPTURE(asked);
        const auto plan = guide::route(asked);
        REQUIRE(plan.has_value());
        CHECK_FALSE(plan->steps.empty());
        CHECK(plan->steps.size() <= guide::maxSteps);
        for (const auto& step : plan->steps)
            CHECK(guide::find(step.target) != nullptr);
    }
    // « Ton premier beat »: the rows, four blocks. The departure lays the
    // kit and the pattern, so the guide starts on the kick's steps, never on the Kit page.
    const auto first = guide::route("montre-moi comment faire un beat de zéro");
    REQUIRE(first.has_value());
    REQUIRE(first->steps.size() >= 7);
    CHECK(first->steps.front().target == "rack.steps4");
    CHECK(first->steps.front().subject == "Kick");
    CHECK(first->steps[1].subject == "Caisse claire");
    CHECK(first->steps[4].target == "canvas.blocks4");
    // Then SONG, by its state, and the song heard.
    CHECK(first->steps[5].target == "transport.song");
    CHECK(guide::find("transport.song")->done == guide::Done::state);
    CHECK(first->steps.back().target == "transport.listen");
    CHECK(guide::find("transport.listen")->done == guide::Done::state);
    for (const auto& step : first->steps)
        CHECK(step.target.rfind("kit.", 0) != 0);
    CHECK(guide::route("ton premier beat")->steps.size() == first->steps.size());
    CHECK(guide::route("montre-moi comment ouvrir le mixer")->steps.front().subject == "mixer");
    CHECK(guide::route("montre-moi comment ouvrir le mixer")->steps.front().target == "transport.windows");
    // The pages without a place on the wheel, by « Fenêtres ».
    CHECK(guide::route("montre-moi comment ouvrir le kit")->steps.front().subject == "kit");
    CHECK(guide::route("montre-moi comment ouvrir la direction")->steps.front().subject == "direction");
    CHECK_FALSE(guide::route("montre-moi comment faire un fondu enchaîné").has_value());
}

TEST_CASE("guide: without a model, F1's words find the target")
{
    CHECK(guide::search("montre-moi comment zoomer", 3).front() == "canvas.zoom");
    CHECK(guide::search("comment ajouter un instrument ?", 3).front() == "rack.add_instrument");
    CHECK(guide::search("où je change le tempo", 3).front() == "transport.tempo");
    CHECK(guide::search("montre-moi comment dupliquer un bloc", 3).front() == "canvas.duplicate");
    CHECK(guide::search("montre-moi comment faire un fondu enchaîné", 3).empty());
    CHECK(guide::search("montre-moi comment zoomer", 2).size() <= 2);
    // A page to open, alone, says nothing of which one.
    for (const auto& id : guide::search("comment ouvrir une fenêtre ?", 4))
        CHECK(id != "transport.windows");
}

TEST_CASE("guide: words are compared without case or accents")
{
    CHECK(guide::words("Écrire, une MÉLODIE !") == std::vector<std::string>{"ecrire", "une", "melodie"});
}

TEST_CASE("guide: an English sentence takes the route of its French twin")
{
    for (const auto& [french, english] : std::array<std::pair<const char*, const char*>, 6>{{
             {"montre-moi comment faire un beat", "show me how to make a beat"},
             {"montre-moi comment écrire une mélodie", "show me how to write a melody"},
             {"montre-moi comment enregistrer ma voix", "how do I record my voice?"},
             {"montre-moi comment ajouter un effet", "teach me to add effects"},
             {"montre-moi comment mixer le morceau", "show me how to mix the song"},
             {"montre-moi comment ouvrir le mixer", "show me how to open the mixer"},
         }})
    {
        CAPTURE(english);
        CHECK(guide::asksToBeShown(english));
        const auto read = guide::route(english);
        const auto twin = guide::route(french);
        REQUIRE(twin.has_value());
        REQUIRE(read.has_value());
        REQUIRE(read->steps.size() == twin->steps.size());
        for (std::size_t at = 0; at < read->steps.size(); ++at)
            CHECK(read->steps[at].target == twin->steps[at].target);
    }
    CHECK_FALSE(guide::asksToBeShown("raise the kick by 2 dB"));
    CHECK(guide::asksToResume("resume the guide"));
    CHECK_FALSE(guide::asksToResume("continue the melody"));
}
