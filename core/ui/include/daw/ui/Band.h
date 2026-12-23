// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/Tokens.h"

namespace daw::ui
{

// The band across the top of the main window: one line for the
// menus, the transport and the window's buttons. The menus and the buttons belong to the shell, the
// transport to the workspace; each has to leave the other its place, and neither can see the other.
// So the edges are worked out here, from the tokens and the width alone, the same for both.
struct BandEdges
{
    int left{0};      // the menus, then the project's name when it fits
    int buttons{0};   // minimise, maximise, close
    int right{0};     // those, the page badge and the « ? » before them
    bool name{false}; // whether the name has its place
};

[[nodiscard]] inline BandEdges bandEdges(const Tokens& tokens, int width, int workspacesOffered)
{
    BandEdges edges;
    edges.name = width >= tokens.integer("metric.titleBar.nameFrom");
    const auto gap = tokens.integer("space.xs");
    edges.left = tokens.integer("space.sm") + tokens.integer("metric.titleBar.fileWidth") + gap +
                 tokens.integer("metric.titleBar.windowsWidth") + gap;
    // The workspace switch of a workshop launch (--atelier); a normal launch offers one and shows none.
    if (workspacesOffered > 1)
        edges.left += workspacesOffered * (tokens.integer("metric.titleBar.switchWidth") + gap);
    if (edges.name)
        edges.left += tokens.integer("metric.titleBar.nameWidth");
    edges.buttons = tokens.integer("metric.titleBar.buttonWidth") * 3;
    // The « ? » left of the badge, as wide as a small button of the line.
    edges.right = edges.buttons + gap + tokens.integer("metric.transport.badgeWidth") + gap +
                  tokens.integer("metric.row.medium");
    return edges;
}

} // namespace daw::ui
