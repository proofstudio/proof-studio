// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/Value.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/model/TokenTable.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

using daw::ui::TokenTable;
using Kind = TokenTable::Entry::Kind;

namespace
{

std::string shippedTokens()
{
    std::ifstream file{DAW_TOKENS_FILE};
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

// What Tokens::colour answered in earlier versions, written again the way it was
// written then: "ff" put in front of six digits, the last two of eight moved
// to the front, the whole read as one hexadecimal number.
std::uint32_t colourAsBefore(std::string value)
{
    const auto hex = value.substr(1);
    const auto argb = hex.size() == 6 ? "ff" + hex : hex.substr(6) + hex.substr(0, 6);
    return static_cast<std::uint32_t>(std::stoul(argb, nullptr, 16));
}

// A colour laid over another, as the screen paints it.
std::uint32_t over(std::uint32_t top, std::uint32_t under)
{
    const auto alpha = static_cast<double>((top >> 24) & 0xffU) / 255.0;
    const auto mix = [&](int shift)
    {
        const auto a = static_cast<double>((top >> shift) & 0xffU);
        const auto b = static_cast<double>((under >> shift) & 0xffU);
        return static_cast<std::uint32_t>(std::lround(a * alpha + b * (1.0 - alpha)));
    };
    return 0xff000000U | (mix(16) << 16) | (mix(8) << 8) | mix(0);
}

} // namespace

TEST_CASE("every token of tokens.json gives the value it gave before")
{
    const auto text = shippedTokens();
    REQUIRE(!text.empty());

    const auto table = TokenTable::fromJson(text);
    REQUIRE(table.valid());

    const auto root = daw::domain::json::read(text);
    REQUIRE(root.ok());

    int colours = 0;
    int numbers = 0;
    std::function<void(const daw::domain::Value&, const std::string&)> walk =
        [&](const daw::domain::Value& node, const std::string& path)
    {
        const auto* entry = path.empty() ? nullptr : table.find(path);
        if (!path.empty())
            REQUIRE_MESSAGE(entry != nullptr, path);

        if (const auto* members = node.asObject(); members != nullptr)
        {
            if (entry != nullptr)
                CHECK_MESSAGE(entry->kind == Kind::group, path);
            for (const auto& [key, child] : *members)
                walk(child, path.empty() ? key : path + "." + key);
            return;
        }

        if (node.isInt() || node.isNumber())
        {
            ++numbers;
            CHECK_MESSAGE(entry->kind == Kind::number, path);
            CHECK_MESSAGE(static_cast<float>(entry->number) == static_cast<float>(node.asDouble().value()),
                          path);
            return;
        }

        const auto value = node.asString().value();
        if (value.starts_with('#'))
        {
            ++colours;
            CHECK_MESSAGE(entry->kind == Kind::colour, path);
            CHECK_MESSAGE(entry->argb == colourAsBefore(value), path);
        }
        else
        {
            CHECK_MESSAGE(entry->kind == Kind::text, path);
        }
    };
    walk(root.value(), {});

    // The file as shipped: a table that found nothing would pass the walk.
    CHECK(colours > 30);
    CHECK(numbers > 60);
}

TEST_CASE("a token is decoded once, alpha last in the file and first in the value")
{
    const auto table = TokenTable::fromJson(R"({"a": {"opaque": "#0B0B0C", "veiled": " #18181BF2 ",
                                                      "size": 12, "tracking": -0.005, "family": "Inter",
                                                      "broken": "#12345"}})");
    REQUIRE(table.valid());

    CHECK(table.find("a.opaque")->argb == 0xff0b0b0cU);
    CHECK(table.find("a.veiled")->argb == 0xf218181bU);
    CHECK(table.find("a.size")->number == 12.0);
    CHECK(table.find("a.tracking")->number == -0.005);
    CHECK(table.find("a.family")->kind == Kind::text);
    CHECK(table.find("a.broken")->kind == Kind::invalid);
    CHECK(table.find("a")->kind == Kind::group);
}

TEST_CASE("an unknown token is not found, and malformed tokens are not a table")
{
    const auto table = TokenTable::fromJson(R"({"space": {"md": 12}})");
    CHECK(table.find("space.mdd") == nullptr);
    CHECK(table.find("space.md.x") == nullptr);
    CHECK(table.find("") == nullptr);

    CHECK(!TokenTable::fromJson("[1, 2]").valid());
    CHECK(!TokenTable::fromJson("{ not json").valid());
}

TEST_CASE("a theme lays its colours over the default ones, and leaves the rest")
{
    const auto table = TokenTable::fromJson(R"({"color": {"surface": "#FFFFFF", "text": "#000000"},
                                                "space": {"md": 12},
                                                "themes": {"sombre": {"color": {"surface": "#101010"}}}})");
    REQUIRE(table.valid());

    const auto dark = table.withTheme("sombre");
    CHECK(dark.find("color.surface")->argb == 0xff101010U);
    CHECK(dark.find("color.text")->argb == 0xff000000U);
    CHECK(dark.find("space.md")->number == 12.0);

    CHECK(table.find("color.surface")->argb == 0xffffffffU);
    CHECK(table.withTheme("").find("color.surface")->argb == 0xffffffffU);
    CHECK(table.withTheme("inconnu").find("color.surface")->argb == 0xffffffffU);
}

TEST_CASE("every theme of tokens.json carries every colour of the default one, and no other")
{
    const auto root = daw::domain::json::read(shippedTokens());
    REQUIRE(root.ok());

    std::function<void(const daw::domain::Value&, const std::string&, std::vector<std::string>&)> paths =
        [&](const daw::domain::Value& node, const std::string& path, std::vector<std::string>& into)
    {
        if (const auto* members = node.asObject(); members != nullptr)
        {
            for (const auto& [key, child] : *members)
                paths(child, path.empty() ? key : path + "." + key, into);
            return;
        }
        into.push_back(path);
    };

    const auto* colourRoot = root.value().find("color");
    REQUIRE(colourRoot != nullptr);
    std::vector<std::string> colours;
    paths(*colourRoot, "", colours);
    std::sort(colours.begin(), colours.end());
    CHECK(colours.size() > 60);

    const auto* themesRoot = root.value().find("themes");
    REQUIRE(themesRoot != nullptr);
    const auto* themes = themesRoot->asObject();
    REQUIRE(themes != nullptr);
    CHECK(!themes->empty());
    for (const auto& [name, theme] : *themes)
    {
        const auto* members = theme.asObject();
        REQUIRE_MESSAGE(members != nullptr, name);
        CHECK_MESSAGE(members->size() == 1, name); // colours only: sizes are the same in every theme
        std::vector<std::string> themed;
        const auto* themedRoot = theme.find("color");
        REQUIRE_MESSAGE(themedRoot != nullptr, name);
        paths(*themedRoot, "", themed);
        std::sort(themed.begin(), themed.end());
        CHECK_MESSAGE(themed == colours, name);
    }
}

TEST_CASE("the piano roll keyboard has a white and a black key in each theme, the black the darker")
{
    const auto table = TokenTable::fromJson(shippedTokens());
    REQUIRE(table.valid());

    // The luminance of an opaque colour, what the eye reads: black keys must
    // look like black keys in both themes.
    const auto luminance = [](std::uint32_t argb)
    {
        return 0.299 * static_cast<double>((argb >> 16) & 0xffU) +
               0.587 * static_cast<double>((argb >> 8) & 0xffU) + 0.114 * static_cast<double>(argb & 0xffU);
    };

    for (const auto* theme : {"", "sombre"})
    {
        CAPTURE(theme);
        const auto shown = table.withTheme(theme);
        const auto* white = shown.find("color.roll.keyWhite");
        const auto* black = shown.find("color.roll.keyBlack");
        REQUIRE(white != nullptr);
        REQUIRE(black != nullptr);
        CHECK(luminance(black->argb) < luminance(white->argb));
    }
}

TEST_CASE(
    "the lines of the piano roll read alike on every row, a step under a beat under a bar, in each theme")
{
    const auto table = TokenTable::fromJson(shippedTokens());
    REQUIRE(table.valid());

    // The luma of a colour.
    const auto luma = [](std::uint32_t argb)
    {
        return 0.2126 * static_cast<double>((argb >> 16) & 0xffU) +
               0.7152 * static_cast<double>((argb >> 8) & 0xffU) + 0.0722 * static_cast<double>(argb & 0xffU);
    };

    for (const auto* theme : {"", "sombre"})
    {
        CAPTURE(theme);
        const auto shown = table.withTheme(theme);
        const auto argb = [&shown](const char* path)
        {
            const auto* found = shown.find(path);
            REQUIRE_MESSAGE(found != nullptr, path);
            return found->argb;
        };
        // The rows a line crosses: white and black, in the scale and out of it (an
        // opaque step line the colour of the white rows showed on the dark ones only, in
        // dashes).
        std::vector<std::uint32_t> rows;
        for (const auto* row : {"color.grid.rowWhite", "color.grid.rowBlack"})
        {
            rows.push_back(argb(row));
            rows.push_back(over(argb("color.grid.outOfKey"), argb(row)));
        }
        const auto contrasts = [&](const char* line)
        {
            std::vector<double> each;
            for (const auto row : rows)
                each.push_back(std::abs(luma(over(argb(line), row)) - luma(row)));
            return std::pair{*std::min_element(each.begin(), each.end()),
                             *std::max_element(each.begin(), each.end())};
        };
        const auto step = contrasts("color.roll.gridStep");
        const auto beat = contrasts("color.roll.gridBeat");
        const auto bar = contrasts("color.roll.gridBar");
        CAPTURE(step.first);
        CAPTURE(step.second);
        CAPTURE(beat.first);
        CAPTURE(bar.first);
        CHECK(step.second - step.first <= 3.0); // no dashes
        CHECK(step.second <= 10.0);             // the steps fade
        CHECK(beat.first >= step.second + 6.0); // the beats read
        CHECK(bar.first >= beat.second + 6.0);  // the bars read more
        // The veil out of the scale is felt, not read: under a beat's line on every row
        // (it read as grey bars, stronger than the notes).
        for (const auto* row : {"color.grid.rowWhite", "color.grid.rowBlack"})
        {
            const auto under = argb(row);
            const auto veil = std::abs(luma(over(argb("color.grid.outOfKey"), under)) - luma(under));
            CAPTURE(row);
            CAPTURE(veil);
            CHECK(veil < beat.first);
        }
    }
}

TEST_CASE(
    "the edge of the tonic on a white key and on the do keeps a contrast of 3 to 1 with it, in each theme")
{
    const auto table = TokenTable::fromJson(shippedTokens());
    REQUIRE(table.valid());

    // WCAG 2.x: the relative luminance of an opaque colour, and the ratio of two. A
    // graphical sign needs 3:1.
    const auto relative = [](std::uint32_t argb)
    {
        const auto channel = [](std::uint32_t value)
        {
            const auto c = static_cast<double>(value) / 255.0;
            return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * channel((argb >> 16) & 0xffU) + 0.7152 * channel((argb >> 8) & 0xffU) +
               0.0722 * channel(argb & 0xffU);
    };

    for (const auto* theme : {"", "sombre"})
    {
        CAPTURE(theme);
        const auto shown = table.withTheme(theme);
        const auto* tonic = shown.find("color.roll.tonic");
        REQUIRE(tonic != nullptr);
        // The dots gone, the tonic's edge lies on a white key or on the do's grey.
        for (const auto* key : {"color.roll.keyWhite", "color.roll.keyOctave"})
        {
            CAPTURE(key);
            const auto* under = shown.find(key);
            REQUIRE(under != nullptr);
            const auto a = relative(under->argb);
            const auto b = relative(tonic->argb);
            const auto ratio = (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
            CHECK_MESSAGE(ratio >= 3.0, "contraste ", ratio);
        }
    }
}

TEST_CASE("five sizes of type that tell apart, 12, 14, 16, 20 and 28")
{
    const auto table = TokenTable::fromJson(shippedTokens());
    REQUIRE(table.valid());
    const auto size = [&table](const char* name)
    {
        const auto* found = table.find(std::string{"font.size."} + name);
        REQUIRE_MESSAGE(found != nullptr, name);
        return found->number;
    };
    // (the scale chosen): 14 and 15, 12 and 13 did not tell
    // apart, and nothing lay between 17 and 26.
    // The running small text at 14, as the body;
    // 12 is left to the legends in capitals (micro), and check_hygiene.py rule 9 keeps it theirs.
    CHECK(size("micro") == 12.0);
    CHECK(size("caption") == 14.0);
    CHECK(size("body") == 14.0);
    CHECK(size("label") == 16.0);
    CHECK(size("title") == 20.0);
    CHECK(size("display") == 28.0);
}

TEST_CASE("two weights of type, regular and semibold")
{
    const auto table = TokenTable::fromJson(shippedTokens());
    REQUIRE(table.valid());
    // The medium weight read as a third face.
    CHECK(table.find("font.weight.regular") != nullptr);
    CHECK(table.find("font.weight.semibold") != nullptr);
    CHECK(table.find("font.weight.medium") == nullptr);
}

TEST_CASE("a row, a field or a button is one of three heights, whatever the page")
{
    const auto table = TokenTable::fromJson(shippedTokens());
    REQUIRE(table.valid());
    const auto root = daw::domain::json::read(shippedTokens());
    REQUIRE(root.ok());
    const auto* metric = root.value().find("metric");
    REQUIRE(metric != nullptr);

    std::vector<double> heights;
    for (const auto* name : {"metric.row.small", "metric.row.medium", "metric.row.large"})
    {
        const auto* found = table.find(name);
        REQUIRE_MESSAGE(found != nullptr, name);
        heights.push_back(found->number);
    }
    // From 22 to 34 by page. A track's row holds its fader under its name, and a
    // node of the flux its wave: neither is a row of text.
    const std::vector<std::string> notRows{"metric.track.rowHeight", "metric.flux.rowHeight"};
    const std::vector<std::string> kinds{
        "rowHeight", "fieldHeight", "searchHeight", "resultHeight", "buttonHeight", "buttonSize"};
    int seen = 0;
    for (const auto& [group, members] : *metric->asObject())
    {
        const auto* entries = members.asObject();
        if (entries == nullptr)
            continue;
        for (const auto& [key, value] : *entries)
        {
            const auto path = "metric." + group + "." + key;
            if (std::find(kinds.begin(), kinds.end(), key) == kinds.end() ||
                std::find(notRows.begin(), notRows.end(), path) != notRows.end())
                continue;
            ++seen;
            CAPTURE(path);
            CHECK(std::find(heights.begin(), heights.end(), value.asDouble().value()) != heights.end());
        }
    }
    CHECK(seen > 10);
}

TEST_CASE("a control, its edge and its state keep 3 to 1 on every surface, and one blue, in each theme")
{
    const auto table = TokenTable::fromJson(shippedTokens());
    REQUIRE(table.valid());

    // WCAG 2.x, as for the tonic's edge: 3:1 for a control and its state (the
    // disabled text at 2.5:1 and the meter at 2.4:1 in the light theme, a hairline at
    // 1.2:1 where it is a field's only edge).
    const auto relative = [](std::uint32_t argb)
    {
        const auto channel = [](std::uint32_t value)
        {
            const auto c = static_cast<double>(value) / 255.0;
            return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * channel((argb >> 16) & 0xffU) + 0.7152 * channel((argb >> 8) & 0xffU) +
               0.0722 * channel(argb & 0xffU);
    };

    for (const auto* theme : {"", "sombre"})
    {
        CAPTURE(theme);
        const auto shown = table.withTheme(theme);
        const auto argb = [&shown](const char* path)
        {
            const auto* found = shown.find(path);
            REQUIRE_MESSAGE(found != nullptr, path);
            return found->argb;
        };
        // A translucent front is measured where it is seen, laid over its back.
        const auto ratio = [&](const char* front, const char* back)
        {
            const auto a = relative(over(argb(front), argb(back)));
            const auto b = relative(argb(back));
            return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
        };
        for (const auto* surface :
             {"color.surface.base", "color.surface.panel", "color.surface.raised", "color.surface.sunken"})
        {
            CAPTURE(surface);
            CHECK(ratio("color.text.disabled", surface) >= 3.0);
            CHECK(ratio("color.border.control", surface) >= 3.0);
        }
        CHECK(ratio("color.meter.levelActive", "color.meter.track") >= 3.0);
        // The copilot spoke in a blue of its own, beside the accent's; it speaks in the
        // accent's text colour, which holds 4.5:1 for text.
        CHECK(argb("color.actor.copilot") == argb("color.accent.text"));
        for (const auto* surface : {"color.surface.base", "color.surface.panel"})
        {
            CAPTURE(surface);
            CHECK(ratio("color.actor.copilot", surface) >= 4.5);
        }
    }
}

TEST_CASE(
    "text on the fullest glass veil keeps 4.5 to 1 over pure black and pure white beneath, in each theme")
{
    // (« Le contraste »): the veil starts light and rises as far as
    // what lies beneath asks; at its fullest it holds the text over both extremes, and has the
    // lightest one's colour.
    const auto table = TokenTable::fromJson(shippedTokens());
    REQUIRE(table.valid());
    const auto relative = [](std::uint32_t argb)
    {
        const auto channel = [](std::uint32_t value)
        {
            const auto c = static_cast<double>(value) / 255.0;
            return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * channel((argb >> 16) & 0xffU) + 0.7152 * channel((argb >> 8) & 0xffU) +
               0.0722 * channel(argb & 0xffU);
    };
    for (const auto* theme : {"", "sombre"})
    {
        CAPTURE(theme);
        const auto shown = table.withTheme(theme);
        const auto* veil = shown.find("color.glass.veilFull");
        const auto* lightest = shown.find("color.glass.veil");
        REQUIRE(veil != nullptr);
        REQUIRE(lightest != nullptr);
        CHECK((veil->argb & 0xffffffU) == (lightest->argb & 0xffffffU));
        CHECK((veil->argb >> 24) > (lightest->argb >> 24));
        for (const auto beneath : {0xff000000U, 0xffffffffU})
        {
            CAPTURE(beneath);
            const auto ground = relative(over(veil->argb, beneath));
            for (const auto* text : {"color.text.primary", "color.text.secondary"})
            {
                CAPTURE(text);
                const auto* found = shown.find(text);
                REQUIRE(found != nullptr);
                const auto ink = relative(found->argb);
                CHECK((std::max(ink, ground) + 0.05) / (std::min(ink, ground) + 0.05) >= 4.5);
            }
        }
    }
}
