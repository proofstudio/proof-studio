// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"

#include <string>

#include <doctest/doctest.h>

using daw::Language;
using daw::missingWords;
using daw::setLanguage;
using daw::tr;

namespace
{

// French again whatever the case found: every other test reads French.
struct English
{
    explicit English(std::string_view table) { setLanguage(Language::english, table); }
    ~English() { setLanguage(Language::french); }
};

} // namespace

TEST_CASE("In French the code's own text comes back, without its sense")
{
    CHECK(std::string{tr("Retour au début")} == "Retour au début");
    CHECK(std::string{tr("Annuler##boîte")} == "Annuler");
    CHECK(tr("Cloner « {1} »", std::string{"Batterie"}) == "Cloner « Batterie »");
    CHECK(tr("{2} sur {1}", 3, "deux") == "deux sur 3");
}

TEST_CASE("A count picks its word: exactly one, or below two")
{
    CHECK(tr("{1} {1|note|notes}", 1) == "1 note");
    CHECK(tr("{1} {1|note|notes}", 0) == "0 notes");
    CHECK(tr("{1} {1<2|note|notes}", 0) == "0 note");
    CHECK(tr("{1} {1<2|note|notes}", 2) == "2 notes");
    CHECK(tr("{1} temps{1<2|| pleins}", std::string{"1,5"}) == "1,5 temps");
    CHECK(tr("{1} temps{1<2|| pleins}", std::string{"2,5"}) == "2,5 temps pleins");
}

TEST_CASE("A brace that is not a value stays as it is written")
{
    CHECK(tr("{x} {3} {1", 1) == "{x} {3} {1");
}

TEST_CASE("In English the table answers, each sense its own word")
{
    const English english{"# a comment\n"
                          "\"Annuler\" = \"Undo\"\n"
                          "\"Annuler##boîte\" = \"Cancel\"\n"
                          "\"« {1} » sur {2}\" = \"{2}: “{1}”\"\n"
                          "\"{1} {1<2|note|notes}\" = \"{1} {1|note|notes}\"\n"
                          "\"deux\\nlignes \\\"ici\\\"\" = \"two\\nlines \\\"here\\\"\"\n"};
    CHECK(std::string{tr("Annuler")} == "Undo");
    CHECK(std::string{tr("Annuler##boîte")} == "Cancel");
    CHECK(tr("« {1} » sur {2}", "Kick", "Drums") == "Drums: “Kick”");
    CHECK(tr("{1} {1<2|note|notes}", 0) == "0 notes");
    CHECK(std::string{tr("deux\nlignes \"ici\"")} == "two\nlines \"here\"");
    CHECK(missingWords().empty());
}

TEST_CASE("A text the table does not hold is shown in French and told")
{
    const English english{"\"Annuler\" = \"Undo\"\n"};
    CHECK(std::string{tr("Oublié##ici")} == "Oublié");
    CHECK(tr("Oublié {1}", 2) == "Oublié 2");
    REQUIRE(missingWords().size() == 2);
    CHECK(missingWords()[0] == "Oublié {1}");
    CHECK(missingWords()[1] == "Oublié##ici");
}

TEST_CASE("Numbers follow the language")
{
    const English english{"\"centre\" = \"center\"\n\"{1} % G\" = \"{1}% L\"\n"};
    CHECK(daw::domain::written(-3.5) == "-3.5");
    CHECK(daw::domain::panWord(0.0) == "center");
    CHECK(daw::domain::panWord(-0.25) == "25% L");
}
