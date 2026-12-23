// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace daw::ui
{

// The screen of the « Terminal » page: what a shell wrote, read by libvterm into a grid of
// cells, with the lines that left its top kept above it. No JUCE, no process: bytes in, cells out, and the
// bytes the keys make sent through `onOutput`. The page draws it; the application feeds it from ConPTY.
//
// Generic by construction: it knows no program. Nothing in Proof writes to the shell but the person's keys,
// a paste, and the replies the terminal owes the shell (where the cursor is, what it is).
class TerminalScreen
{
public:
    // The colour of a cell: the terminal's own (the token of the page), one of the 256 numbered, or 24 bits.
    struct Colour
    {
        enum class Kind : std::uint8_t
        {
            standard,
            indexed,
            rgb
        };
        Kind kind{Kind::standard};
        std::uint8_t index{0};
        std::uint8_t red{0};
        std::uint8_t green{0};
        std::uint8_t blue{0};

        [[nodiscard]] bool operator==(const Colour&) const = default;
    };

    struct Cell
    {
        // Up to six code points (a letter and its accents); empty for a blank and for the right half of a
        // wide character (which libvterm marks with -1, read here as empty).
        std::array<char32_t, 6> chars{};
        std::uint8_t width{1};
        Colour foreground;
        Colour background;
        bool bold{false};
        bool italic{false};
        bool underline{false};
        bool reverse{false};
        bool strike{false};

        [[nodiscard]] bool blank() const { return chars[0] == 0; }
        // The same pen: one run of text can draw both.
        [[nodiscard]] bool samePen(const Cell& other) const;
    };

    struct Cursor
    {
        int row{0};
        int column{0};
        bool visible{true};
    };

    enum class Key : std::uint8_t
    {
        enter,
        tab,
        backspace,
        escape,
        up,
        down,
        left,
        right,
        insert,
        remove,
        home,
        end,
        pageUp,
        pageDown,
        function // with its number, 1 to 12
    };

    struct Modifiers
    {
        bool shift{false};
        bool alt{false};
        bool control{false};
    };

    // The lines kept above the screen, at most.
    static constexpr int scrollbackLines = 10000;

    TerminalScreen(int rows, int columns);
    ~TerminalScreen();
    TerminalScreen(const TerminalScreen&) = delete;
    TerminalScreen& operator=(const TerminalScreen&) = delete;
    TerminalScreen(TerminalScreen&&) = delete;
    TerminalScreen& operator=(TerminalScreen&&) = delete;

    // What the shell wrote. Any split of a sequence or a character between two calls reads the same.
    void feed(std::string_view bytes);
    // The size in cells; at least one of each.
    void resize(int rows, int columns);

    [[nodiscard]] int rows() const { return rows_; }
    [[nodiscard]] int columns() const { return columns_; }
    // The lines above the screen, oldest first: line -1 is the one just above row 0.
    [[nodiscard]] int scrollback() const { return static_cast<int>(scrollback_.size()); }
    // A cell of the screen (row 0 to rows() - 1) or of the lines above it (row -1 to -scrollback()). A cell
    // out of the grid is blank.
    [[nodiscard]] Cell cell(int row, int column) const;
    [[nodiscard]] Cursor cursor() const { return cursor_; }
    // The other screen of the programs that draw the whole window (an editor, a full-screen program).
    [[nodiscard]] bool alternate() const { return alternate_; }
    // Grows at each change of what is shown: the page repaints when it moved.
    [[nodiscard]] std::uint64_t generation() const { return generation_; }

    // The text of rows `from` to `to` (both inclusive, from column `fromColumn` on the first and up to
    // `toColumn` excluded on the last), a line per row, trailing blanks cut, in UTF-8.
    [[nodiscard]] std::string text(int from, int fromColumn, int to, int toColumn) const;
    // The text of one row, whole, trailing blanks cut.
    [[nodiscard]] std::string line(int row) const;

    // A key, a character typed, a paste: their bytes go to `onOutput`.
    void key(Key pressed, Modifiers modifiers, int functionNumber = 0);
    void character(char32_t typed, Modifiers modifiers);
    // A paste, bracketed when the program asked for it; its line ends become carriage returns.
    void paste(std::string_view utf8);

    // Whether the program asked for bracketed pastes: its field is there to receive a phrase.
    [[nodiscard]] bool bracketedPaste();

    // The bytes for the shell: the keys, a paste, and the terminal's replies. Called on the thread that
    // calls the methods above.
    std::function<void(std::string_view)> onOutput;

private:
    struct Native;
    friend struct Native;

    void send(std::string_view bytes) const;

    std::unique_ptr<Native> native_;
    int rows_;
    int columns_;
    std::deque<std::vector<Cell>> scrollback_;
    Cursor cursor_;
    bool alternate_{false};
    std::uint64_t generation_{0};
};

// UTF-8 of one code point; nothing for an invalid one.
void appendUtf8(std::string& to, char32_t point);

} // namespace daw::ui
