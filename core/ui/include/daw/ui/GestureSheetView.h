// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"
#include "daw/ui/DawLookAndFeel.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/model/Gestures.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

namespace daw::ui
{

// Shown by a page (PageWindow) and, by the sample's window and the big roll's: one sheet.
// The gestures of the page, over its panel: what the hand does and what follows,
// every row of the page, none cut. A row is as tall as its
// text needs, wrapped; they are laid in one column, two where the page is wide
// enough, and what is taller than the window scrolls. It takes the clicks it
// covers, so the first click closes it and does nothing under it.
class GestureSheet final : public juce::Component
{
public:
    GestureSheet(const Tokens& tokens,
                 DawLookAndFeel& lookAndFeel,
                 std::vector<gestures::Gesture> shown,
                 std::function<void()> close)
        : tokens_(tokens)
        , lookAndFeel_(lookAndFeel)
        , rows_(tokens, lookAndFeel, std::move(shown), close)
        , close_(std::move(close))
    {
        setWantsKeyboardFocus(true);
        viewport_.setViewedComponent(&rows_, false);
        viewport_.setScrollBarsShown(true, false);
        viewport_.onMove = [this] { repaint(); };
        addAndMakeVisible(viewport_);
    }

    // How many rows the sheet has laid, for the verification: every gesture of the page.
    [[nodiscard]] std::size_t rowsLaid() const noexcept { return rows_.laid(); }
    // What the rows say, painted: --verify-anglais reads it here.
    [[nodiscard]] juce::StringArray said() const { return rows_.said(); }
    // The height the rows need at this width, and the room they have: more than the room scrolls.
    [[nodiscard]] int rowsHeight() const noexcept { return rows_.getHeight(); }
    [[nodiscard]] int roomHeight() const noexcept { return viewport_.getHeight(); }
    [[nodiscard]] int scrolled() const noexcept { return viewport_.getViewPositionY(); }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(tokens_.colour("color.surface.raised"));
        auto area = getLocalBounds().reduced(tokens_.integer("space.lg"));

        g.setColour(tokens_.colour("color.text.primary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.label", "font.weight.semibold"));
        g.drawText(tr("Gestes de la page"),
                   area.removeFromTop(tokens_.integer("metric.page.titleHeight")),
                   juce::Justification::centredLeft,
                   false);

        if (rows_.laid() == 0)
        {
            g.setColour(tokens_.colour("color.text.tertiary"));
            g.setFont(lookAndFeel_.typography().sans("font.size.body", "font.weight.regular"));
            g.drawText(tr("Rien de plus que ce que la page montre."),
                       area.removeFromTop(tokens_.integer("metric.page.titleHeight")),
                       juce::Justification::centredLeft,
                       false);
        }

        g.setColour(tokens_.colour("color.text.tertiary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
        g.drawText(DawLookAndFeel::keysSaid(tr("F1, Échap ou un clic pour fermer")),
                   footerArea(),
                   juce::Justification::centredRight,
                   false);
    }

    void paintOverChildren(juce::Graphics& g) override
    {
        // More below than the room shows: the last rows fade, the foot says it.
        if (scrolled() + roomHeight() >= rowsHeight())
            return;
        auto view = viewport_.getBounds().withTrimmedRight(viewport_.getScrollBarThickness());
        const auto fade = view.removeFromBottom(tokens_.integer("space.xl")).toFloat();
        const auto raised = tokens_.colour("color.surface.raised");
        g.setGradientFill(
            juce::ColourGradient::vertical(raised.withAlpha(0.0f), fade.getY(), raised, fade.getBottom()));
        g.fillRect(fade);
        g.setColour(tokens_.colour("color.text.tertiary"));
        const auto font = lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular");
        g.setFont(font);
        // Beside the way to close, never over it: a narrow page cuts it with « … ».
        const auto close = juce::GlyphArrangement::getStringWidthInt(
            font, DawLookAndFeel::keysSaid(tr("F1, Échap ou un clic pour fermer")));
        g.drawText(tr("La suite plus bas : la molette ou les flèches"),
                   footerArea().withTrimmedRight(close + tokens_.integer("space.sm")),
                   juce::Justification::centredLeft,
                   true);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(tokens_.integer("space.lg"));
        area.removeFromTop(tokens_.integer("metric.page.titleHeight"));
        area.removeFromBottom(footerArea().getHeight());
        viewport_.setBounds(area);
        rows_.layoutFor(viewport_.getMaximumVisibleWidth());
    }

    void mouseDown(const juce::MouseEvent&) override { close_(); }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::escapeKey)
        {
            close_();
            return true;
        }
        // The sheet holds the keyboard: the keys that scroll go on to its view.
        for (const auto code : {juce::KeyPress::upKey,
                                juce::KeyPress::downKey,
                                juce::KeyPress::pageUpKey,
                                juce::KeyPress::pageDownKey,
                                juce::KeyPress::homeKey,
                                juce::KeyPress::endKey})
            if (key.isKeyCode(code))
                return viewport_.keyPressed(key);
        return false;
    }

private:
    // The line that says how to close: a row of text and a little air.
    [[nodiscard]] juce::Rectangle<int> footerArea() const
    {
        const auto bodyFont = lookAndFeel_.typography().sans("font.size.body", "font.weight.regular");
        const auto row = static_cast<int>(std::ceil(bodyFont.getHeight())) + tokens_.integer("space.sm");
        return getLocalBounds().reduced(tokens_.integer("space.lg")).removeFromBottom(row);
    }

    // The rows, as tall as the width gives them: the gesture on the left, what it does on the right.
    class Rows final : public juce::Component
    {
    public:
        Rows(const Tokens& tokens,
             DawLookAndFeel& lookAndFeel,
             std::vector<gestures::Gesture> shown,
             std::function<void()> close)
            : tokens_(tokens)
            , lookAndFeel_(lookAndFeel)
            , shown_(std::move(shown))
            , close_(std::move(close))
        {
        }

        [[nodiscard]] std::size_t laid() const noexcept { return placed_.size(); }
        [[nodiscard]] const juce::StringArray& said() const noexcept { return said_; }

        void layoutFor(int width)
        {
            placed_.clear();
            said_.clear();
            const auto air = tokens_.integer("space.sm");
            const auto pad = tokens_.integer("space.xs");
            // Two columns where the page is wide enough for each to read, else one.
            const auto columns = width >= 3 * tokens_.integer("metric.page.minWidth") ? 2 : 1;
            const auto columnWidth = std::max(1, width / columns);
            const auto left = columnWidth * 9 / 20;
            const auto semibold = lookAndFeel_.typography().sans("font.size.body", "font.weight.semibold");
            const auto regular = lookAndFeel_.typography().sans("font.size.body", "font.weight.regular");

            std::vector<Placed> all;
            auto total = 0;
            for (const auto& gesture : shown_)
            {
                Placed row;
                row.gesture = wrap(gesture.gesture, semibold, std::max(1, left - pad), "color.text.primary");
                row.effect = wrap(gesture.effect,
                                  regular,
                                  std::max(1, columnWidth - left - air - pad * 2),
                                  "color.text.secondary");
                row.height =
                    static_cast<int>(std::ceil(std::max(row.gesture.getHeight(), row.effect.getHeight()))) +
                    air;
                total += row.height;
                all.push_back(std::move(row));
            }

            // The first column takes rows down to half the height, the second the rest.
            auto filled = 0;
            auto column = 0;
            auto tallest = 0;
            auto used = 0;
            for (auto& row : all)
            {
                if (columns == 2 && column == 0 && filled > 0 && filled + row.height / 2 > total / 2)
                {
                    tallest = std::max(tallest, used);
                    column = 1;
                    used = 0;
                }
                row.x = column * columnWidth;
                row.y = used;
                used += row.height;
                filled += row.height;
                placed_.push_back(std::move(row));
            }
            tallest = std::max(tallest, used);
            columnWidth_ = columnWidth;
            left_ = left;
            setSize(width, std::max(1, tallest));
            repaint();
        }

        void paint(juce::Graphics& g) override
        {
            const auto air = tokens_.integer("space.sm");
            const auto pad = tokens_.integer("space.xs");
            for (const auto& row : placed_)
            {
                row.gesture.draw(g,
                                 juce::Rectangle<float>{static_cast<float>(row.x + pad),
                                                        static_cast<float>(row.y),
                                                        static_cast<float>(left_ - pad),
                                                        static_cast<float>(row.height)});
                row.effect.draw(
                    g,
                    juce::Rectangle<float>{static_cast<float>(row.x + left_ + air),
                                           static_cast<float>(row.y),
                                           static_cast<float>(columnWidth_ - left_ - air - pad * 2),
                                           static_cast<float>(row.height)});
            }
        }

        void mouseDown(const juce::MouseEvent&) override { close_(); }

    private:
        struct Placed
        {
            juce::TextLayout gesture;
            juce::TextLayout effect;
            int x{0};
            int y{0};
            int height{0};
        };

        [[nodiscard]] juce::TextLayout
        wrap(const std::string& text, const juce::Font& font, int width, const char* colour)
        {
            said_.add(DawLookAndFeel::keysSaid(tr(text)));
            juce::AttributedString attributed;
            attributed.append(said_[said_.size() - 1], font, tokens_.colour(colour));
            juce::TextLayout layout;
            layout.createLayout(attributed, static_cast<float>(width));
            return layout;
        }

        const Tokens& tokens_;
        DawLookAndFeel& lookAndFeel_;
        std::vector<gestures::Gesture> shown_;
        std::function<void()> close_;
        std::vector<Placed> placed_;
        juce::StringArray said_;
        int columnWidth_{1};
        int left_{0};
    };

    const Tokens& tokens_;
    DawLookAndFeel& lookAndFeel_;
    Rows rows_;
    // A view that says when it scrolls, so the sheet repaints its fade.
    struct View final : juce::Viewport
    {
        std::function<void()> onMove;
        void visibleAreaChanged(const juce::Rectangle<int>&) override
        {
            if (onMove)
                onMove();
        }
    };
    View viewport_;
    std::function<void()> close_;
};

// F1 in a window that is not a page (the sample's, the big roll's): the sheet of `shown` over
// `over`, or closed when it is open. The window's resized() lays it with `over`'s bounds (layOver).
inline void toggleSheet(std::unique_ptr<GestureSheet>& sheet,
                        juce::Component& over,
                        const Tokens& tokens,
                        DawLookAndFeel& lookAndFeel,
                        std::vector<gestures::Gesture> shown)
{
    if (sheet != nullptr)
    {
        sheet.reset();
        over.grabKeyboardFocus();
        return;
    }
    juce::Component::SafePointer<juce::Component> safe{&over};
    auto* held = &sheet;
    sheet = std::make_unique<GestureSheet>(tokens,
                                           lookAndFeel,
                                           std::move(shown),
                                           [safe, held]
                                           {
                                               // Closed from inside its own click: after it.
                                               juce::MessageManager::callAsync(
                                                   [safe, held]
                                                   {
                                                       if (safe == nullptr)
                                                           return;
                                                       held->reset();
                                                       safe->grabKeyboardFocus();
                                                   });
                                           });
    if (auto* parent = over.getParentComponent(); parent != nullptr)
        parent->addAndMakeVisible(*sheet);
    sheet->setBounds(over.getBounds());
    sheet->grabKeyboardFocus();
}

inline void layOver(const std::unique_ptr<GestureSheet>& sheet, const juce::Component& over)
{
    if (sheet != nullptr)
        sheet->setBounds(over.getBounds());
}

} // namespace daw::ui
