// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/DawLookAndFeel.h"
#include "daw/ui/FrameTicker.h"
#include "daw/ui/Glass.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/model/Motion.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace daw::ui
{

// The page wheel, as Blender's pie menu. It was added to the
// tabs and the function keys; the tab row is hidden by
// default and the wheel, opened by Tab or by the page badge, is the way in.
//
// Tab held opens it under the pointer; moving towards a sector lights it; Tab
// released opens that page, or nothing from the centre. A brief press leaves
// it open, and a click chooses; Escape, or a click in the centre or outside,
// closes it. The direction is read from the pointer, not from what is drawn: a
// quick move towards a sector chooses it before the wheel has finished
// appearing.
//
// Its eight sectors never move (the hand remembers where a page is), the
// first at the top, clockwise. It covers the view that holds it, transparent
// outside its ring; that view gives it its bounds and its centre.
class RadialMenu final : public juce::Component
{
public:
    struct Sector
    {
        std::string panel; // the page it opens
        juce::String name; // under its icon
        juce::String key;  // "F5", or empty
        bool front{false}; // the page in front now: marked
        bool exists{true}; // a workspace without this page: greyed, inert
    };

    RadialMenu(const Tokens& tokens, DawLookAndFeel& lookAndFeel);
    ~RadialMenu() override;

    // Shown around `centre`, in this component's coordinates.
    void open(std::vector<Sector> sectors, juce::Point<int> centre);
    void close();
    [[nodiscard]] bool isOpen() const noexcept { return isVisible(); }

    // The sector a point is in, by its direction from the centre; none in the
    // centre. Pure geometry: the sector a quick hand points at is chosen
    // whatever has been drawn yet.
    [[nodiscard]] std::optional<std::size_t> sectorAt(juce::Point<int> point) const;
    [[nodiscard]] const std::vector<Sector>& sectors() const noexcept { return sectors_; }
    [[nodiscard]] juce::Point<int> centre() const noexcept { return centre_; }
    [[nodiscard]] std::optional<std::size_t> lit() const noexcept { return lit_; }
    // Where a sector's icon is drawn: what a check aims at.
    [[nodiscard]] juce::Point<int> sectorCentre(std::size_t index) const;

    // Lights the sector under `point`, as the pointer moves.
    void follow(juce::Point<int> point);

    // A sector chosen: by a click, or by the release of a held key.
    std::function<void(const std::string& panel)> onChoose;

    void paint(juce::Graphics& g) override;
    bool hitTest(int x, int y) override;
    void mouseMove(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;
    void mouseDown(const juce::MouseEvent& event) override;

    // Chooses the sector under `point`, or closes from the centre.
    void chooseAt(juce::Point<int> point);

private:
    [[nodiscard]] float radius() const;
    [[nodiscard]] float progress() const;

    const Tokens& tokens_;
    DawLookAndFeel& lookAndFeel_;
    std::vector<Sector> sectors_;
    juce::Point<int> centre_;
    std::optional<std::size_t> lit_;
    double openedAtMs_{0.0};
    FrozenGlass glass_;
    Spring swell_;
    FrameTicker ticker_;
};

} // namespace daw::ui
