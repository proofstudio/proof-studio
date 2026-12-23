// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/ToolRow.h"

#include <doctest/doctest.h>

namespace toolRow = daw::ui::toolRow;

namespace
{

// The numbers of the canvas's row: four tools of 32 px from 108 (the word TOILE first; from 12 in
// a page whose title bar says it), a gap of 8, 12 px kept at the right, and a bar of 76 px at
// the least (the chevron and « Gamme »).
toolRow::Row row(int width, int kept = 0, int left = 108)
{
    toolRow::Row made;
    made.width = width;
    made.left = left;
    made.toolWidth = 32;
    made.toolCount = 4;
    made.right = 12;
    made.gap = 8;
    made.kept = kept;
    made.minBar = 76;
    return made;
}

} // namespace

TEST_CASE("a wide row gives the bar what the tools leave")
{
    const auto wide = row(900);
    CHECK(toolRow::barShown(wide));
    CHECK(toolRow::toolsRight(wide) == 108 + 4 * 32);
    CHECK(toolRow::roomFor(wide) == 888 - (108 + 4 * 32 + 8));
}

TEST_CASE("the bar is withdrawn only when the tools leave it less than its minimum")
{
    CHECK_FALSE(toolRow::barShown(row(300)));
    CHECK(toolRow::barShown(row(108 + 4 * 32 + 8 + 76 + 12)));
    CHECK_FALSE(toolRow::barShown(row(108 + 4 * 32 + 8 + 76 + 12 - 1)));
}

TEST_CASE("a place kept at the right end for a decision comes before the bar")
{
    // 900 px with « Garder » and « Refuser » kept (132).
    const auto kept = row(900, 132);
    CHECK(toolRow::barShown(kept));
    CHECK(toolRow::barRight(kept) == 888 - 132 - 8);
    CHECK(toolRow::barShown(row(600, 132)));

    // 400 px: the tools leave no 76 px beside the decisions: the bar is withdrawn.
    CHECK_FALSE(toolRow::barShown(row(400, 132)));
}
