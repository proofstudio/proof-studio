// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/SingerLine.h"

#include <doctest/doctest.h>

using daw::ui::singerLine;

TEST_CASE("A pasted singer line is cut at its first colon, blanks and line ends taken out")
{
    const auto read = singerLine("  abc123xyz : rpa_KEY:WITH:COLONS \r\n");
    CHECK(read.refusal.empty());
    CHECK(read.point == "abc123xyz");
    CHECK(read.key == "rpa_KEY:WITH:COLONS");
    CHECK(read.soundsPoint.empty());
}

TEST_CASE("A RunPod line names the singer, then the sounds, then the key")
{
    const auto read = singerLine(" abcd1234efgh56 : wxyz7890stuv12 : rpa_KEY:WITH:COLONS\n");
    CHECK(read.refusal.empty());
    CHECK(read.point == "abcd1234efgh56");
    CHECK(read.soundsPoint == "wxyz7890stuv12");
    CHECK(read.key == "rpa_KEY:WITH:COLONS");
    // A second identifier with nothing after it is a key, as in a line of the singing alone.
    const auto alone = singerLine("abc123:def456:");
    CHECK(alone.soundsPoint.empty());
    CHECK(alone.key == "def456:");
}

TEST_CASE("A singer line that lacks its identifier or its key is refused, and nothing pasted is said back")
{
    for (const auto* pasted : {"", "rpa_SECRETSEUL", ":rpa_SECRET", "abc123:", "Pas-Un-Id:rpa_SECRET", " : "})
    {
        CAPTURE(pasted);
        const auto read = singerLine(pasted);
        CHECK(read.point.empty());
        CHECK(read.key.empty());
        CHECK(read.refusal == "Il manque l'identifiant ou la clé : colle la ligne entière.");
        CHECK(read.refusal.find("SECRET") == std::string::npos);
    }
}
