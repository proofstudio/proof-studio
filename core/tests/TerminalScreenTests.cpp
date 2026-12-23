// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/TerminalScreen.h"

#include <string>

#include <doctest/doctest.h>

using daw::ui::TerminalScreen;

namespace
{

// The screen, with what it sends to the shell gathered.
struct Wired
{
    TerminalScreen screen;
    std::string sent;

    Wired(int rows, int columns)
        : screen(rows, columns)
    {
        screen.onOutput = [this](std::string_view bytes) { sent.append(bytes); };
    }
};

} // namespace

TEST_CASE("terminal: text written lands in the grid with its colour")
{
    Wired wired{4, 20};
    wired.screen.feed("\x1b[32mvert\x1b[0m et rien");
    CHECK(wired.screen.line(0) == "vert et rien");
    const auto green = wired.screen.cell(0, 0);
    CHECK(green.foreground.kind == TerminalScreen::Colour::Kind::indexed);
    CHECK(green.foreground.index == 2);
    CHECK(wired.screen.cell(0, 5).foreground.kind == TerminalScreen::Colour::Kind::standard);
    CHECK(wired.screen.cursor().column == 12);
}

TEST_CASE("terminal: a line reads without the spaces the shell wrote at its end")
{
    Wired wired{4, 20};
    wired.screen.feed("a b   \r\n  c");
    CHECK(wired.screen.line(0) == "a b");
    CHECK(wired.screen.line(1) == "  c");
}

TEST_CASE("terminal: 24-bit colour and a character split between two reads")
{
    Wired wired{2, 10};
    wired.screen.feed("\x1b[38;2;10;20;30m\xC3");
    wired.screen.feed("\xA9t\xC3\xA9");
    const auto first = wired.screen.cell(0, 0);
    CHECK(first.chars[0] == U'é');
    CHECK(first.foreground.kind == TerminalScreen::Colour::Kind::rgb);
    CHECK(first.foreground.red == 10);
    CHECK(first.foreground.blue == 30);
    CHECK(wired.screen.line(0) == "\xC3\xA9t\xC3\xA9");
}

TEST_CASE("terminal: a wide character takes two cells and reads once")
{
    Wired wired{1, 10};
    wired.screen.feed("a\xE6\xBC\xA2"
                      "b"); // a, 漢, b
    CHECK(wired.screen.cell(0, 1).width == 2);
    CHECK(wired.screen.cell(0, 2).blank());
    CHECK(wired.screen.cell(0, 3).chars[0] == U'b');
    CHECK(wired.screen.line(0) == "a\xE6\xBC\xA2"
                                  "b");
}

TEST_CASE("terminal: lines that leave the top are kept above it, bounded")
{
    Wired wired{2, 10};
    wired.screen.feed("un\r\ndeux\r\ntrois\r\nquatre");
    CHECK(wired.screen.scrollback() == 2);
    CHECK(wired.screen.line(-2) == "un");
    CHECK(wired.screen.line(-1) == "deux");
    CHECK(wired.screen.line(0) == "trois");
    CHECK(wired.screen.text(-1, 2, 0, 3) == "ux\ntro");

    std::string many;
    for (int index = 0; index < TerminalScreen::scrollbackLines + 50; ++index)
        many += "x\r\n";
    wired.screen.feed(many);
    CHECK(wired.screen.scrollback() == TerminalScreen::scrollbackLines);
}

TEST_CASE("terminal: the other screen keeps nothing above, and gives the first one back")
{
    Wired wired{2, 10};
    wired.screen.feed("avant");
    wired.screen.feed("\x1b[?1049h");
    CHECK(wired.screen.alternate());
    wired.screen.feed("a\r\nb\r\nc\r\nd");
    CHECK(wired.screen.scrollback() == 0);
    wired.screen.feed("\x1b[?1049l");
    CHECK_FALSE(wired.screen.alternate());
    CHECK(wired.screen.line(0) == "avant");
}

TEST_CASE("terminal: the shell asks where the cursor is, and is answered")
{
    Wired wired{5, 20};
    wired.screen.feed("\x1b[3;7H\x1b[6n");
    CHECK(wired.sent == "\x1b[3;7R");
}

TEST_CASE("terminal: a resize changes the grid the shell is told about")
{
    Wired wired{5, 20};
    const auto before = wired.screen.generation();
    wired.screen.resize(8, 33);
    CHECK(wired.screen.rows() == 8);
    CHECK(wired.screen.columns() == 33);
    CHECK(wired.screen.generation() > before);
    // The grid libvterm writes into grew too: 30 characters stay on one line.
    const std::string wide(30, 'x');
    wired.screen.feed(wide);
    CHECK(wired.screen.line(0) == wide);
    wired.screen.resize(0, -3);
    CHECK(wired.screen.rows() == 1);
    CHECK(wired.screen.columns() == 1);
}

TEST_CASE("terminal: keys become the bytes a console reads")
{
    Wired wired{2, 10};
    using Key = TerminalScreen::Key;
    wired.screen.key(Key::enter, {});
    wired.screen.key(Key::backspace, {});
    wired.screen.key(Key::up, {});
    CHECK(wired.sent == "\r\x7f\x1b[A");

    wired.sent.clear();
    wired.screen.feed("\x1b[?1h"); // the cursor keys of an application
    wired.screen.key(Key::up, {});
    CHECK(wired.sent == "\x1bOA");

    wired.sent.clear();
    wired.screen.character(U'c', {.control = true});
    wired.screen.character(U'[', {.control = true});
    wired.screen.character(U'x', {.alt = true});
    wired.screen.character(U'é', {});
    wired.screen.character(U'1', {.control = true}); // nothing a terminal sends
    CHECK(wired.sent == std::string{"\x03\x1b\x1bx\xC3\xA9"});

    // Held with Ctrl or Shift, never the « CSI u » the console of Windows does not read.
    wired.sent.clear();
    wired.screen.key(Key::backspace, {.control = true});
    wired.screen.key(Key::enter, {.shift = true});
    wired.screen.key(Key::enter, {.control = true});
    wired.screen.key(Key::tab, {.control = true});
    CHECK(wired.sent == "\x08\r\r\t");
}

TEST_CASE("terminal: whether a field waits for a paste is read without a byte for the shell")
{
    Wired wired{2, 10};
    CHECK(!wired.screen.bracketedPaste());
    wired.screen.feed("\x1b[?2004h");
    CHECK(wired.screen.bracketedPaste());
    CHECK(wired.sent.empty());
    wired.screen.feed("\x1b[?2004l");
    CHECK(!wired.screen.bracketedPaste());
    wired.screen.character(U'a', {}); // the keys still go to the shell
    CHECK(wired.sent == "a");
}

TEST_CASE("terminal: a paste ends its lines with carriage returns, bracketed when asked")
{
    Wired wired{2, 10};
    wired.screen.paste("a\r\nb\nc");
    CHECK(wired.sent == "a\rb\rc");

    wired.sent.clear();
    wired.screen.feed("\x1b[?2004h");
    wired.screen.paste("x");
    CHECK(wired.sent == "\x1b[200~x\x1b[201~");

    // Pasted text cannot end the paste nor type a key.
    wired.sent.clear();
    wired.screen.paste("a\x1b[201~\x03"
                       "b");
    CHECK(wired.sent == "\x1b[200~a[201~b\x1b[201~");
}
