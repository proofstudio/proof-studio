// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"
#include "daw/ui/PanelRegistry.h"
#include "daw/ui/model/TerminalHost.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace daw::ui
{

// The terminal, at the foot of the Proof panel,
// the one place where the person writes to an AI:
// the shell of the person, their AI started in it, drawn in Proof's
// colours. It starts at a click in it, at F4 or at a card that talks to the AI, never on its own.
// Over it, one line: where the AI is, and a menu of the AIs Proof knows, of the person's own line, and of
// PowerShell alone. No AI on this machine: in its place, where each maker gives it.
//
// Its keys go to the shell, except F1 to F12, Ctrl+Z and Ctrl+Y, which stay Proof's. Ctrl+C copies
// the selection, else interrupts; Ctrl+V and a right click paste (a right click copies a selection). The
// wheel goes up the lines kept above. The cursor does not blink: nothing is drawn while nothing changes.
class TerminalPanel final : public juce::Component
{
public:
    explicit TerminalPanel(const PanelContext& context);
    ~TerminalPanel() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

    // F4: the shell started if none was, and the keys given to it.
    void openShell();
    // A phrase of Proof's (a card, the voice) laid in the AI's field, started if it was not, and the keys
    // given to it: the person presses Entrée.
    void lay(const juce::String& phrase);
    // The height that shows `rows` lines, the line over them included.
    [[nodiscard]] int heightFor(int rows) const;
    // The room it asks for: one line until the hand opens it, so the cards keep theirs on a small screen;
    // then its least rows, or, with no AI on the machine, its words and their buttons.
    [[nodiscard]] int leastHeight() const;
    // Told when leastHeight() changed: its host lays it out again.
    std::function<void()> onHeightChanged;

    bool keyPressed(const juce::KeyPress& key) override;
    void mouseDown(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;

    // The grid's size in cells, from the page's size: what the shell is told.
    [[nodiscard]] int rows() const noexcept { return rows_; }
    [[nodiscard]] int columns() const noexcept { return columns_; }
    // The line over the terminal: the invitation before the first key, the end of the shell, or why it did
    // not start. Empty when none is shown.
    [[nodiscard]] juce::String notice() const;
    // The text selected, as Ctrl+C would copy it.
    [[nodiscard]] juce::String selectedText() const;
    // For a check: the menu's button, « Relancer », and a button of the page shown when no AI is there.
    [[nodiscard]] juce::Button& choiceButton() noexcept { return choice_; }
    [[nodiscard]] juce::Button& relaunchButton() noexcept { return relaunch_; }
    [[nodiscard]] juce::Button* offer(const juce::String& words);
    // One of the menu taken, once what it may do is said; a phrase that found PowerShell alone goes to it.
    void useChoice(const std::string& id, const std::string& command = {});
    [[nodiscard]] bool offersShown() const;
    // How many lines the view is scrolled up from the bottom.
    [[nodiscard]] int scrolledUp() const noexcept { return scroll_; }

private:
    struct Place
    {
        int line{0}; // of the screen: 0 is its first row, negative above it
        int column{0};
    };

    void start();
    void restart();
    void followShell();
    // The AIs: the menu, one chosen (what it may do said first, when Proof cannot hold it to its tools), the
    // person's own line asked.
    void showChoices();
    void pick(const TerminalHost::Choice& choice);
    void askOwnCommand();
    // No AI, or no services: the page in the terminal's place.
    [[nodiscard]] bool lacksAssistant() const;
    [[nodiscard]] juce::String lacking() const;
    [[nodiscard]] int lackingHeight() const;
    void makeOffers();
    void layOffers();
    [[nodiscard]] juce::Rectangle<int> noticeArea() const;
    [[nodiscard]] juce::Rectangle<int> gridArea() const;
    [[nodiscard]] Place placeAt(juce::Point<int> point) const;
    [[nodiscard]] juce::Colour colourOf(const TerminalScreen::Colour& colour, bool foreground) const;
    [[nodiscard]] bool selected(int line, int column) const;
    void copySelection();
    void pasteClipboard();
    void scrollBy(int lines);

    const Tokens& tokens_;
    DawLookAndFeel& lookAndFeel_;
    TerminalHost& host_;
    juce::Font font_;
    float cellWidth_{1.0f};
    int cellHeight_{1};
    int rows_{1};
    int columns_{1};
    int scroll_{0};
    bool asked_{false};   // opened by the hand, a card or a phrase
    juce::String unlaid_; // the phrase that opened the menu, PowerShell being alone
    juce::TextButton choice_;
    juce::TextButton relaunch_{tr("Relancer")};
    std::vector<std::unique_ptr<juce::TextButton>> offers_;
    std::optional<Place> anchor_;
    std::optional<Place> reach_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TerminalPanel)
};

} // namespace daw::ui
