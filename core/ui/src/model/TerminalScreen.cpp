// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/TerminalScreen.h"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <vterm.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <algorithm>
#include <utility>

namespace daw::ui
{
namespace
{

TerminalScreen::Colour colourOf(const VTermColor& colour)
{
    TerminalScreen::Colour made;
    if (VTERM_COLOR_IS_DEFAULT_FG(&colour) || VTERM_COLOR_IS_DEFAULT_BG(&colour))
        return made;
    if (VTERM_COLOR_IS_INDEXED(&colour))
    {
        made.kind = TerminalScreen::Colour::Kind::indexed;
        made.index = colour.indexed.idx;
        return made;
    }
    made.kind = TerminalScreen::Colour::Kind::rgb;
    made.red = colour.rgb.red;
    made.green = colour.rgb.green;
    made.blue = colour.rgb.blue;
    return made;
}

TerminalScreen::Cell cellOf(const VTermScreenCell& from)
{
    TerminalScreen::Cell made;
    // The right half of a wide character: libvterm marks it with -1, and it holds nothing of its own.
    if (from.chars[0] == static_cast<std::uint32_t>(-1))
        return made;
    for (std::size_t index = 0; index < made.chars.size() && index < VTERM_MAX_CHARS_PER_CELL; ++index)
    {
        if (from.chars[index] == 0)
            break;
        made.chars[index] = static_cast<char32_t>(from.chars[index]);
    }
    made.width = static_cast<std::uint8_t>(std::max(1, static_cast<int>(from.width)));
    made.foreground = colourOf(from.fg);
    made.background = colourOf(from.bg);
    made.bold = from.attrs.bold != 0;
    made.italic = from.attrs.italic != 0;
    made.underline = from.attrs.underline != 0;
    made.reverse = from.attrs.reverse != 0;
    made.strike = from.attrs.strike != 0;
    return made;
}

VTermModifier modifierOf(TerminalScreen::Modifiers modifiers)
{
    int bits = VTERM_MOD_NONE;
    if (modifiers.shift)
        bits |= VTERM_MOD_SHIFT;
    if (modifiers.alt)
        bits |= VTERM_MOD_ALT;
    if (modifiers.control)
        bits |= VTERM_MOD_CTRL;
    return static_cast<VTermModifier>(bits);
}

} // namespace

struct TerminalScreen::Native
{
    VTerm* terminal{nullptr};
    VTermScreen* screen{nullptr};
    VTermScreenCallbacks callbacks{};

    static TerminalScreen& owner(void* user) { return *static_cast<TerminalScreen*>(user); }

    static int damage(VTermRect, void* user)
    {
        ++owner(user).generation_;
        return 1;
    }

    static int moveCursor(VTermPos position, VTermPos, int visible, void* user)
    {
        auto& self = owner(user);
        self.cursor_.row = position.row;
        self.cursor_.column = position.col;
        self.cursor_.visible = visible != 0;
        ++self.generation_;
        return 1;
    }

    static int setProperty(VTermProp property, VTermValue* value, void* user)
    {
        auto& self = owner(user);
        if (property == VTERM_PROP_ALTSCREEN)
            self.alternate_ = value->boolean;
        else if (property == VTERM_PROP_CURSORVISIBLE)
            self.cursor_.visible = value->boolean;
        ++self.generation_;
        return 1;
    }

    static int pushLine(int columns, const VTermScreenCell* cells, void* user)
    {
        auto& self = owner(user);
        std::vector<Cell> line;
        line.reserve(static_cast<std::size_t>(columns));
        for (int column = 0; column < columns; ++column)
            line.push_back(cellOf(cells[column]));
        // Kept without its plain blanks at the end: a missing cell reads as one (cell()).
        const Cell plain;
        while (!line.empty() && line.back().blank() && line.back().samePen(plain))
            line.pop_back();
        line.shrink_to_fit();
        self.scrollback_.push_back(std::move(line));
        while (self.scrollback_.size() > static_cast<std::size_t>(scrollbackLines))
            self.scrollback_.pop_front();
        ++self.generation_;
        return 1;
    }

    // A screen that grows takes nothing back from above: the lines stay where they were scrolled to.
    static int popLine(int, VTermScreenCell*, void*) { return 0; }

    static int clearScrollback(void* user)
    {
        auto& self = owner(user);
        self.scrollback_.clear();
        ++self.generation_;
        return 1;
    }

    static void output(const char* bytes, std::size_t length, void* user)
    {
        owner(user).send(std::string_view{bytes, length});
    }
};

bool TerminalScreen::Cell::samePen(const Cell& other) const
{
    return foreground == other.foreground && background == other.background && bold == other.bold &&
           italic == other.italic && underline == other.underline && reverse == other.reverse &&
           strike == other.strike;
}

TerminalScreen::TerminalScreen(int rows, int columns)
    : native_(std::make_unique<Native>())
    , rows_(std::max(1, rows))
    , columns_(std::max(1, columns))
{
    native_->terminal = vterm_new(rows_, columns_);
    vterm_set_utf8(native_->terminal, 1);
    vterm_output_set_callback(native_->terminal, &Native::output, this);
    native_->screen = vterm_obtain_screen(native_->terminal);
    native_->callbacks.damage = &Native::damage;
    native_->callbacks.movecursor = &Native::moveCursor;
    native_->callbacks.settermprop = &Native::setProperty;
    native_->callbacks.sb_pushline = &Native::pushLine;
    native_->callbacks.sb_popline = &Native::popLine;
    native_->callbacks.sb_clear = &Native::clearScrollback;
    vterm_screen_set_callbacks(native_->screen, &native_->callbacks, this);
    vterm_screen_set_damage_merge(native_->screen, VTERM_DAMAGE_SCROLL);
    vterm_screen_enable_altscreen(native_->screen, 1);
    vterm_screen_reset(native_->screen, 1);
}

TerminalScreen::~TerminalScreen()
{
    vterm_free(native_->terminal);
}

void TerminalScreen::send(std::string_view bytes) const
{
    if (onOutput && !bytes.empty())
        onOutput(bytes);
}

void TerminalScreen::feed(std::string_view bytes)
{
    if (bytes.empty())
        return;
    vterm_input_write(native_->terminal, bytes.data(), bytes.size());
    vterm_screen_flush_damage(native_->screen);
    ++generation_;
}

void TerminalScreen::resize(int rows, int columns)
{
    rows = std::max(1, rows);
    columns = std::max(1, columns);
    if (rows == rows_ && columns == columns_)
        return;
    rows_ = rows;
    columns_ = columns;
    vterm_set_size(native_->terminal, rows_, columns_);
    vterm_screen_flush_damage(native_->screen);
    ++generation_;
}

TerminalScreen::Cell TerminalScreen::cell(int row, int column) const
{
    if (column < 0)
        return {};
    if (row < 0)
    {
        const auto index = static_cast<int>(scrollback_.size()) + row;
        if (index < 0)
            return {};
        const auto& kept = scrollback_[static_cast<std::size_t>(index)];
        return column < static_cast<int>(kept.size()) ? kept[static_cast<std::size_t>(column)] : Cell{};
    }
    if (row >= rows_ || column >= columns_)
        return {};
    VTermScreenCell read{};
    if (vterm_screen_get_cell(native_->screen, VTermPos{row, column}, &read) == 0)
        return {};
    return cellOf(read);
}

std::string TerminalScreen::text(int from, int fromColumn, int to, int toColumn) const
{
    std::string made;
    for (int row = from; row <= to; ++row)
    {
        const auto first = row == from ? std::max(0, fromColumn) : 0;
        const auto last = row == to ? std::min(columns_, toColumn) : columns_;
        std::string piece;
        std::size_t kept = 0; // the length without the trailing blanks and spaces
        for (int column = first; column < last; ++column)
        {
            const auto read = cell(row, column);
            if (read.blank())
            {
                // The right half of a wide character is blank and says nothing; a true blank is a space.
                if (column == 0 || cell(row, column - 1).width < 2)
                    piece += ' ';
                continue;
            }
            for (const auto point : read.chars)
                if (point != 0)
                    appendUtf8(piece, point);
            // Spaces the shell wrote at the end of a line are dropped too, as Windows Terminal copies.
            if (read.chars[0] != U' ' || read.chars[1] != 0)
                kept = piece.size();
        }
        piece.resize(kept);
        made += piece;
        if (row != to)
            made += '\n';
    }
    return made;
}

std::string TerminalScreen::line(int row) const
{
    return text(row, 0, row, columns_);
}

void TerminalScreen::key(Key pressed, Modifiers modifiers, int functionNumber)
{
    // Enter, Tab and Backspace held with Ctrl or Alt: libvterm would write « CSI u », which the console of
    // Windows does not read; they are written here as Windows Terminal writes them.
    const auto held = modifiers.control || modifiers.alt;
    if (held && (pressed == Key::enter || pressed == Key::tab || pressed == Key::backspace))
    {
        std::string bytes;
        if (modifiers.alt)
            bytes += '\x1b';
        bytes += pressed == Key::enter ? '\r'
                 : pressed == Key::tab ? '\t'
                 : modifiers.control   ? '\x08'
                                       : '\x7f';
        send(bytes);
        return;
    }
    if (pressed == Key::enter)
    {
        send("\r"); // Shift+Entrée too
        return;
    }

    VTermKey chosen = VTERM_KEY_NONE;
    switch (pressed)
    {
    case Key::enter:
        chosen = VTERM_KEY_ENTER;
        break;
    case Key::tab:
        chosen = VTERM_KEY_TAB;
        break;
    case Key::backspace:
        chosen = VTERM_KEY_BACKSPACE;
        break;
    case Key::escape:
        chosen = VTERM_KEY_ESCAPE;
        break;
    case Key::up:
        chosen = VTERM_KEY_UP;
        break;
    case Key::down:
        chosen = VTERM_KEY_DOWN;
        break;
    case Key::left:
        chosen = VTERM_KEY_LEFT;
        break;
    case Key::right:
        chosen = VTERM_KEY_RIGHT;
        break;
    case Key::insert:
        chosen = VTERM_KEY_INS;
        break;
    case Key::remove:
        chosen = VTERM_KEY_DEL;
        break;
    case Key::home:
        chosen = VTERM_KEY_HOME;
        break;
    case Key::end:
        chosen = VTERM_KEY_END;
        break;
    case Key::pageUp:
        chosen = VTERM_KEY_PAGEUP;
        break;
    case Key::pageDown:
        chosen = VTERM_KEY_PAGEDOWN;
        break;
    case Key::function:
        if (functionNumber < 1 || functionNumber > 12)
            return;
        chosen = static_cast<VTermKey>(VTERM_KEY_FUNCTION(functionNumber));
        break;
    }
    vterm_keyboard_key(native_->terminal, chosen, modifierOf(modifiers));
}

void TerminalScreen::character(char32_t typed, Modifiers modifiers)
{
    // Written here rather than by libvterm, whose « CSI u » for Ctrl and Alt the console of Windows does not
    // read: Ctrl with a letter or @ [ \ ] ^ _ is its control byte, Alt puts Escape before an ASCII character.
    std::string bytes;
    if (modifiers.alt && typed < 0x80)
        bytes += '\x1b';
    if (modifiers.control)
    {
        if (typed == U' ' || typed == U'@')
            bytes += '\0';
        else if ((typed >= U'a' && typed <= U'z') || (typed >= U'A' && typed <= U'_'))
            bytes += static_cast<char>(typed & 0x1f);
        else
            return; // nothing a terminal sends for it
        send(bytes);
        return;
    }
    appendUtf8(bytes, typed);
    send(bytes);
}

void TerminalScreen::paste(std::string_view utf8)
{
    std::string sent;
    sent.reserve(utf8.size());
    for (std::size_t index = 0; index < utf8.size(); ++index)
    {
        const auto byte = static_cast<unsigned char>(utf8[index]);
        if (byte == '\r' && index + 1 < utf8.size() && utf8[index + 1] == '\n')
            continue; // the \n after it makes the one carriage return
        if (byte == '\n' || byte == '\r')
            sent += '\r';
        else if (byte == '\t' || (byte >= 0x20 && byte != 0x7f))
            sent += utf8[index];
        // Escape and the other control bytes are dropped: pasted text never ends the paste nor types keys.
    }
    vterm_keyboard_start_paste(native_->terminal);
    send(sent);
    vterm_keyboard_end_paste(native_->terminal);
}

bool TerminalScreen::bracketedPaste()
{
    // libvterm keeps the mode to itself: the start of a paste is written only when it is on. Asked with the
    // output taken away, nothing reaches the shell.
    bool asked = false;
    vterm_output_set_callback(
        native_->terminal,
        [](const char*, std::size_t length, void* user) { *static_cast<bool*>(user) = length > 0; },
        &asked);
    vterm_keyboard_start_paste(native_->terminal);
    vterm_output_set_callback(native_->terminal, &Native::output, this);
    return asked;
}

void appendUtf8(std::string& to, char32_t point)
{
    if (point < 0x80)
        to += static_cast<char>(point);
    else if (point < 0x800)
    {
        to += static_cast<char>(0xC0 | (point >> 6));
        to += static_cast<char>(0x80 | (point & 0x3F));
    }
    else if (point < 0x10000)
    {
        if (point >= 0xD800 && point < 0xE000)
            return;
        to += static_cast<char>(0xE0 | (point >> 12));
        to += static_cast<char>(0x80 | ((point >> 6) & 0x3F));
        to += static_cast<char>(0x80 | (point & 0x3F));
    }
    else if (point < 0x110000)
    {
        to += static_cast<char>(0xF0 | (point >> 18));
        to += static_cast<char>(0x80 | ((point >> 12) & 0x3F));
        to += static_cast<char>(0x80 | ((point >> 6) & 0x3F));
        to += static_cast<char>(0x80 | (point & 0x3F));
    }
}

} // namespace daw::ui
