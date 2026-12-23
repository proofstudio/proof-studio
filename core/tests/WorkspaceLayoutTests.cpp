// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/workspace/LayoutTree.h"
#include "daw/ui/workspace/WorkspaceManifest.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::ui;
using daw::domain::ErrorCode;

namespace
{

// The shape of a real manifest, small enough to reason about: a strip on top,
// and a row of two underneath.
constexpr const char* simpleManifest = R"({
  "schemaVersion": 1,
  "id": "test",
  "label": "Test",
  "panels": ["transport", "tracks", "piano_roll"],
  "layout": {
    "split": "vertical",
    "children": [
      { "panel": "transport", "weight": 1 },
      { "split": "horizontal", "weight": 3,
        "children": [
          { "panel": "tracks", "weight": 1 },
          { "panel": "piano_roll", "weight": 3 }
        ] }
    ]
  }
})";

[[nodiscard]] LayoutNode leaf(std::string name, double weight)
{
    LayoutNode node{};
    node.panel = std::move(name);
    node.weight = weight;
    return node;
}

[[nodiscard]] LayoutNode split(LayoutNode::Split direction, std::vector<LayoutNode> children)
{
    LayoutNode node{};
    node.split = direction;
    node.children = std::move(children);
    return node;
}

} // namespace

TEST_CASE("a manifest is read into a tree, and the tree names its panels in order")
{
    auto manifest = WorkspaceManifest::parse(simpleManifest);
    REQUIRE(manifest.ok());

    CHECK(manifest.value().id == "test");
    CHECK(manifest.value().label == "Test");

    const auto placed = manifest.value().placedPanels();
    REQUIRE(placed.size() == 3);
    CHECK(placed[0] == "transport");
    CHECK(placed[1] == "tracks");
    CHECK(placed[2] == "piano_roll");
}

TEST_CASE("a layout that places a panel the manifest never declared is refused")
{
    const auto text = std::string{R"({"schemaVersion":1,"id":"test","label":"Test",)"} +
                      R"("panels":["transport"],"layout":{"panel":"mixer"}})";

    auto manifest = WorkspaceManifest::parse(text);
    REQUIRE(!manifest.ok());
    CHECK(manifest.error().code == ErrorCode::invalidPayload);
}

TEST_CASE("a panel that is declared but never placed is refused")
{
    const auto text = std::string{R"({"schemaVersion":1,"id":"test","label":"Test",)"} +
                      R"("panels":["transport","mixer"],"layout":{"panel":"transport"}})";

    auto manifest = WorkspaceManifest::parse(text);
    REQUIRE(!manifest.ok());
    CHECK(manifest.error().code == ErrorCode::invalidPayload);
}

TEST_CASE("a node that is both a panel and a split is refused, not guessed at")
{
    const auto text = std::string{R"({"schemaVersion":1,"id":"test","label":"Test","panels":["a"],)"} +
                      R"("layout":{"panel":"a","split":"vertical","children":[]}})";

    auto manifest = WorkspaceManifest::parse(text);
    REQUIRE(!manifest.ok());
    CHECK(manifest.error().code == ErrorCode::invalidPayload);
}

TEST_CASE("a manifest from a schema this build does not know is refused whole")
{
    const auto text = std::string{R"({"schemaVersion":2,"id":"test","label":"Test","panels":["a"],)"} +
                      R"("layout":{"panel":"a"}})";

    auto manifest = WorkspaceManifest::parse(text);
    REQUIRE(!manifest.ok());
    CHECK(manifest.error().code == ErrorCode::invalidPayload);
}

TEST_CASE("weights divide the surface, and the parts cover it exactly")
{
    const auto root = split(LayoutNode::Split::horizontal, {leaf("a", 1.0), leaf("b", 1.0), leaf("c", 1.0)});

    // 1000 over three is not an integer, which is exactly the case that leaves
    // a gap when each part is rounded on its own.
    const auto panels = layoutPanels(root, Rect{0, 0, 1000, 400});

    REQUIRE(panels.size() == 3);
    CHECK(panels[0].bounds.x == 0);
    CHECK(panels[2].bounds.right() == 1000);

    for (std::size_t index = 1; index < panels.size(); ++index)
        CHECK(panels[index].bounds.x == panels[index - 1].bounds.right());
}

TEST_CASE("a vertical split stacks, a horizontal split puts side by side")
{
    const auto vertical = split(LayoutNode::Split::vertical, {leaf("a", 1.0), leaf("b", 1.0)});
    const auto stacked = layoutPanels(vertical, Rect{0, 0, 200, 100});
    CHECK(stacked[0].bounds == Rect{0, 0, 200, 50});
    CHECK(stacked[1].bounds == Rect{0, 50, 200, 50});

    const auto horizontal = split(LayoutNode::Split::horizontal, {leaf("a", 1.0), leaf("b", 1.0)});
    const auto side = layoutPanels(horizontal, Rect{0, 0, 200, 100});
    CHECK(side[0].bounds == Rect{0, 0, 100, 100});
    CHECK(side[1].bounds == Rect{100, 0, 100, 100});
}

TEST_CASE("separators are cut out of the surface, never painted over a panel")
{
    const auto root = split(LayoutNode::Split::horizontal, {leaf("a", 1.0), leaf("b", 1.0)});

    LayoutOptions options{};
    options.separator = 2;

    const auto panels = layoutPanels(root, Rect{0, 0, 102, 50}, options);
    const auto rules = layoutSeparators(root, Rect{0, 0, 102, 50}, options);

    CHECK(panels[0].bounds == Rect{0, 0, 50, 50});
    CHECK(panels[1].bounds == Rect{52, 0, 50, 50});

    REQUIRE(rules.size() == 1);
    CHECK(rules[0] == Rect{50, 0, 2, 50});

    // No panel and no rule overlap: the sum is the surface.
    CHECK(panels[0].bounds.width + rules[0].width + panels[1].bounds.width == 102);
}

TEST_CASE("a surface too small for its separators yields nothing, never a negative size")
{
    const auto root = split(LayoutNode::Split::horizontal, {leaf("a", 1.0), leaf("b", 1.0)});

    LayoutOptions options{};
    options.separator = 8;

    const auto panels = layoutPanels(root, Rect{0, 0, 4, 20}, options);
    REQUIRE(panels.size() == 2);
    for (const auto& panel : panels)
    {
        CHECK(panel.bounds.width >= 0);
        CHECK(panel.bounds.isEmpty());
    }
}

TEST_CASE("the nested manifest lands where its weights say")
{
    auto manifest = WorkspaceManifest::parse(simpleManifest);
    REQUIRE(manifest.ok());

    const auto panels = layoutPanels(manifest.value().layout, Rect{0, 0, 800, 400});
    REQUIRE(panels.size() == 3);

    // transport takes a quarter of the height, and the whole width.
    CHECK(panels[0].bounds == Rect{0, 0, 800, 100});

    // tracks and piano_roll share the rest, one to three.
    CHECK(panels[1].bounds == Rect{0, 100, 200, 300});
    CHECK(panels[2].bounds == Rect{200, 100, 600, 300});
}

TEST_CASE("a windowed manifest reads its bar and its pages, in that order")
{
    constexpr const char* windowed = R"({
      "schemaVersion": 1, "id": "test", "label": "Test",
      "panels": ["transport", "playlist", "copilot"],
      "layout": {
        "bar": ["transport"],
        "pages": [
          { "panel": "playlist", "title": "Playlist", "shortcut": "F5", "x": 0, "y": 0, "width": 0.6, "height": 1 },
          { "panel": "copilot", "title": "Copilote", "open": false, "x": 0.6, "y": 0, "width": 0.4, "height": 1 }
        ]
      }
    })";

    auto manifest = WorkspaceManifest::parse(windowed);
    REQUIRE(manifest.ok());
    REQUIRE(manifest.value().windows.has_value());

    const auto& layout = *manifest.value().windows;
    REQUIRE(layout.pages.size() == 2);
    CHECK(layout.pages[0].shortcut == "F5");
    CHECK(layout.pages[0].open);
    CHECK_FALSE(layout.pages[1].open);
    CHECK(layout.pages[1].x == doctest::Approx(0.6));

    const auto placed = manifest.value().placedPanels();
    REQUIRE(placed.size() == 3);
    CHECK(placed[0] == "transport");
    CHECK(placed[1] == "playlist");
    CHECK(placed[2] == "copilot");
}

TEST_CASE("a page has a tab unless its manifest says it is reached from a menu only")
{
    const auto manifest = WorkspaceManifest::parse(
        std::string{R"({"schemaVersion":1,"id":"t","label":"T","panels":["playlist","about"],)"} +
        R"("layout":{"pages":[{"panel":"playlist","title":"A"},{"panel":"about","title":"B","tab":false}]}})");
    REQUIRE(manifest.ok());
    const auto& pages = manifest.value().windows->pages;
    REQUIRE(pages.size() == 2);
    CHECK(pages[0].tab);
    CHECK_FALSE(pages[1].tab);

    const auto notAFlag = std::string{R"({"schemaVersion":1,"id":"t","label":"T","panels":["about"],)"} +
                          R"("layout":{"pages":[{"panel":"about","title":"B","tab":"non"}]}})";
    CHECK_FALSE(WorkspaceManifest::parse(notAFlag).ok());
}

TEST_CASE("a page's place on a small screen: what its compact says, the page's for the rest")
{
    const auto manifest = WorkspaceManifest::parse(
        std::string{R"({"schemaVersion":1,"id":"t","label":"T","panels":["playlist","about"],)"} +
        R"("layout":{"pages":[{"panel":"playlist","title":"A","x":0.2,"width":0.3,)" +
        R"("compact":{"width":0.4,"open":false}},{"panel":"about","title":"B"}]}})");
    REQUIRE(manifest.ok());
    const auto& pages = manifest.value().windows->pages;
    REQUIRE(pages[0].compact.has_value());
    CHECK(pages[0].compact->width == doctest::Approx(0.4));
    CHECK(pages[0].compact->x == doctest::Approx(0.2)); // not said: the page's
    CHECK_FALSE(pages[0].compact->open);
    CHECK_FALSE(pages[1].compact.has_value());

    const auto outside = std::string{R"({"schemaVersion":1,"id":"t","label":"T","panels":["playlist"],)"} +
                         R"("layout":{"pages":[{"panel":"playlist","title":"A","compact":{"x":1.5}}]}})";
    CHECK(WorkspaceManifest::parse(outside).code() == ErrorCode::invalidPayload);
}

TEST_CASE("a windowed manifest refuses a panel on two pages, and a page outside the desktop")
{
    const auto twice =
        std::string{R"({"schemaVersion":1,"id":"t","label":"T","panels":["playlist"],)"} +
        R"("layout":{"pages":[{"panel":"playlist","title":"A"},{"panel":"playlist","title":"B"}]}})";
    CHECK(WorkspaceManifest::parse(twice).code() == ErrorCode::invalidPayload);

    const auto outside = std::string{R"({"schemaVersion":1,"id":"t","label":"T","panels":["playlist"],)"} +
                         R"("layout":{"pages":[{"panel":"playlist","title":"A","x":1.5}]}})";
    CHECK(WorkspaceManifest::parse(outside).code() == ErrorCode::invalidPayload);
}

TEST_CASE("a page opens where its fractions say, and is pushed back inside a small desktop")
{
    const Rect desktop{0, 100, 1000, 600};

    const auto page = pageBounds(0.5, 0.5, 0.4, 0.4, desktop, PageLimits{200, 150});
    CHECK(page == Rect{500, 400, 400, 240});

    // Too far right and too small: the minimum size wins, and the window is
    // moved back so that all of it, title bar included, stays on the desktop.
    const auto pushed = pageBounds(0.95, 0.95, 0.05, 0.05, desktop, PageLimits{200, 150});
    CHECK(pushed == Rect{800, 550, 200, 150});

    // And the way back: a moved window is stored as fractions, and reopens in
    // the same place.
    const auto fractions = pageFractions(page, desktop);
    CHECK(pageBounds(fractions.x, fractions.y, fractions.width, fractions.height, desktop, PageLimits{}) ==
          page);
}

TEST_CASE("a rectangle near an edge is moved back whole, and centred where it cannot fit")
{
    const Rect view{0, 40, 1000, 600};
    // The page wheel, 300 across, asked for in the top left corner and at the right edge.
    CHECK(keptInside(Rect{-140, -100, 300, 300}, view) == Rect{0, 40, 300, 300});
    CHECK(keptInside(Rect{900, 200, 300, 300}, view) == Rect{700, 200, 300, 300});
    CHECK(keptInside(Rect{350, 200, 300, 300}, view) == Rect{350, 200, 300, 300});
    // Wider than the view: centred across, kept down.
    CHECK(keptInside(Rect{10, 700, 1200, 100}, view) == Rect{-100, 540, 1200, 100});
}

TEST_CASE("the guide's card goes under its target, over it, beside it, and never off the surface")
{
    const Rect view{10, 10, 980, 580};
    const auto whole = [&view](Rect card)
    {
        return card.x >= view.x && card.y >= view.y && card.right() <= view.right() &&
               card.bottom() <= view.bottom();
    };
    CHECK(cardBeside(Rect{100, 100, 80, 20}, 340, 120, view, 12) == Rect{100, 132, 340, 120});
    // At the bottom: over it. At the right edge: pulled back inside.
    CHECK(cardBeside(Rect{100, 540, 80, 20}, 340, 120, view, 12) == Rect{100, 408, 340, 120});
    CHECK(cardBeside(Rect{900, 100, 80, 20}, 340, 120, view, 12) == Rect{650, 132, 340, 120});
    // A tall target against the left edge: on its right.
    CHECK(cardBeside(Rect{10, 10, 300, 580}, 340, 120, view, 12) == Rect{322, 10, 340, 120});
    // A page that fills the surface (a step out of view rings its whole page): the card was laid at a
    // negative x, cut off by the window's edge. It lies over the page, whole.
    const auto over = cardBeside(Rect{10, 10, 980, 580}, 340, 120, view, 12);
    CHECK(whole(over));
    const auto wide = cardBeside(Rect{200, 10, 790, 580}, 340, 120, view, 12);
    CHECK(whole(wide));
}

TEST_CASE("the beatmaker manifest shipped with the application is windowed and parses")
{
    std::ifstream file{std::string{DAW_WORKSPACES_DIR} + "/beatmaker.json", std::ios::binary};
    REQUIRE(file.good());
    const std::string text{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};

    auto manifest = WorkspaceManifest::parse(text);
    REQUIRE(manifest.ok());
    REQUIRE(manifest.value().windows.has_value());
    CHECK(manifest.value().windows->bar == std::vector<std::string>{"transport"});
    // The audio window (F12), the flux (F3), the kit, the buses;
    // « À propos », without a tab; the playlist and the piano roll gone,
    // the canvas alone; the buses and the flux in the Mixer;
    // the terminal (F4), without a tab, in the Proof panel.
    CHECK(manifest.value().windows->pages.size() == 12);
}

TEST_CASE("the beatmaker is the only shipped workspace a normal launch offers")
{
    std::vector<std::string> offered;
    for (const auto& entry : std::filesystem::directory_iterator{DAW_WORKSPACES_DIR})
    {
        if (entry.path().extension() != ".json")
            continue;
        std::ifstream file{entry.path(), std::ios::binary};
        const std::string text{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
        auto manifest = WorkspaceManifest::parse(text);
        REQUIRE(manifest.ok());
        if (!manifest.value().workshop)
            offered.push_back(manifest.value().id);
    }
    CHECK(offered == std::vector<std::string>{"beatmaker"});

    // Absent means offered: the manifests written before the field still open.
    auto plain = WorkspaceManifest::parse(simpleManifest);
    REQUIRE(plain.ok());
    CHECK_FALSE(plain.value().workshop);
}
