// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/FramedWindow.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/Typography.h"

namespace daw::ui
{

// The bar of a panel (metric.panel.headerHeight) and the cross of the main
// window's title bar: a window outside the main one looks like a page of it.
FrameLook frameLook(const Tokens& tokens, const Typography& typography)
{
    FrameLook look;
    look.background = tokens.colour("color.surface.base");
    look.bar = tokens.colour("color.surface.panel");
    look.line = tokens.colour("color.border.hairline");
    look.text = tokens.colour("color.text.primary");
    look.hover = tokens.colour("color.state.hover");
    look.barHeight = tokens.integer("metric.panel.headerHeight");
    look.buttonWidth = tokens.integer("metric.titleBar.buttonWidth");
    look.padding = tokens.integer("space.md");
    look.inset = tokens.integer("space.xxs");
    look.stroke = tokens.integer("stroke.hairline");
    look.font = typography.sans("font.size.caption", "font.weight.semibold");
    look.quiet = tokens.colour("color.text.tertiary");
    look.on = tokens.colour("color.accent.primary");
    look.off = tokens.colour("color.text.disabled");
    look.markHeight = tokens.integer("metric.plugin.markHeight");
    return look;
}

} // namespace daw::ui
