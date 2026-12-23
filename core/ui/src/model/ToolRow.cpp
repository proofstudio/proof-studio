// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/ToolRow.h"

namespace daw::ui::toolRow
{

int toolsRight(const Row& row) noexcept
{
    return row.left + row.toolCount * row.toolWidth;
}

int barRight(const Row& row) noexcept
{
    const auto end = row.width - row.right;
    return row.kept > 0 ? end - row.kept - row.gap : end;
}

int roomFor(const Row& row) noexcept
{
    return barRight(row) - (toolsRight(row) + row.gap);
}

bool barShown(const Row& row) noexcept
{
    return roomFor(row) >= row.minBar;
}

} // namespace daw::ui::toolRow
