// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/TerminalPanel.h"

#include "daw/domain/Tr.h"
#include "daw/ui/DialogLayout.h"
#include "daw/ui/Typing.h"
#include "daw/ui/model/Assistants.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <utility>

namespace daw::ui
{
namespace
{

// The sixteen colours of a terminal, by their number, in the tokens of the theme.
constexpr std::array<const char*, 16> ansiTokens{"color.terminal.black",
                                                 "color.terminal.red",
                                                 "color.terminal.green",
                                                 "color.terminal.yellow",
                                                 "color.terminal.blue",
                                                 "color.terminal.magenta",
                                                 "color.terminal.cyan",
                                                 "color.terminal.white",
                                                 "color.terminal.brightBlack",
                                                 "color.terminal.brightRed",
                                                 "color.terminal.brightGreen",
                                                 "color.terminal.brightYellow",
                                                 "color.terminal.brightBlue",
                                                 "color.terminal.brightMagenta",
                                                 "color.terminal.brightCyan",
                                                 "color.terminal.brightWhite"};

// The lines one notch of the wheel moves, as Windows Terminal does.
constexpr int wheelLines = 3;

// The 6 × 6 × 6 cube and the 24 greys of the 256 colours: a formula every terminal shares, not a palette.
juce::Colour numbered(int index)
{
    if (index < 232)
    {
        const auto step = [](int level)
        { return static_cast<juce::uint8>(level == 0 ? 0 : 55 + level * 40); };
        const auto cube = index - 16;
        return juce::Colour::fromRGB(step(cube / 36), step((cube / 6) % 6), step(cube % 6));
    }
    const auto grey = static_cast<juce::uint8>(8 + (index - 232) * 10);
    return juce::Colour::fromRGB(grey, grey, grey);
}

bool printable(const TerminalScreen::Cell& cell)
{
    return cell.chars[0] >= U' ' && cell.chars[0] < 0x7F && cell.chars[1] == 0 && cell.width == 1;
}

juce::String charsOf(const TerminalScreen::Cell& cell)
{
    std::string utf8;
    for (const auto point : cell.chars)
        if (point != 0)
            appendUtf8(utf8, point);
    return juce::String::fromUTF8(utf8.c_str());
}

} // namespace

// The rows kept for what is said when no AI is there.
constexpr int lackingLines = 3;

TerminalPanel::TerminalPanel(const PanelContext& context)
    : tokens_(context.tokens)
    , lookAndFeel_(context.lookAndFeel)
    , host_(context.terminal)
    , font_(context.lookAndFeel.typography().mono("font.size.body", "font.weight.regular"))
{
    setOpaque(true);
    setWantsKeyboardFocus(true);
    setMouseCursor(juce::MouseCursor::IBeamCursor);
    // Its keys write: no note from the computer's keyboard, no wheel on Tab (Typing.h).
    getProperties().set(typingProperty, true);

    // JetBrains Mono's advance: ten letters measured, so a run of text lands on its cells.
    cellWidth_ = std::max(1.0f, juce::GlyphArrangement::getStringWidth(font_, "MMMMMMMMMM") / 10.0f);
    cellHeight_ = std::max(1, static_cast<int>(std::ceil(font_.getHeight())));

    for (auto* button : {&choice_, &relaunch_})
    {
        addChildComponent(*button);
        button->setWantsKeyboardFocus(false);
        button->setMouseCursor(juce::MouseCursor::NormalCursor);
        DawLookAndFeel::makeGhost(*button);
    }
    choice_.setVisible(true);
    choice_.setTooltip(tr("Choisir ton IA, ou PowerShell seul"));
    choice_.onClick = [this] { showChoices(); };
    relaunch_.onClick = [this] { restart(); };

    host_.listen([this] { followShell(); });
    followShell();
}

TerminalPanel::~TerminalPanel()
{
    host_.listen({});
}

void TerminalPanel::openShell()
{
    asked_ = true;
    start();
    grabKeyboardFocus();
}

void TerminalPanel::lay(const juce::String& phrase)
{
    if (!host_.lay(phrase.toStdString()) && !lacksAssistant())
    {
        showChoices(); // PowerShell alone: no field to write in
        unlaid_ = phrase;
        return;
    }
    // A shell that stopped, or that failed, is opened again. An AI that left the door is not: it may still
    // be there with its conversation; « Relancer » is the person's.
    if (!host_.running() && (host_.screen() != nullptr || !host_.failure().empty()))
        restart();
    else
        openShell();
    followShell();
}

void TerminalPanel::restart()
{
    host_.end();
    openShell();
}

int TerminalPanel::heightFor(int rows) const
{
    return tokens_.integer("metric.row.medium") + rows * cellHeight_ + 2 * tokens_.integer("space.xs");
}

int TerminalPanel::leastHeight() const
{
    if (!asked_ && host_.screen() == nullptr && host_.failure().empty())
        return tokens_.integer("metric.row.medium");
    return offers_.empty() ? heightFor(tokens_.integer("metric.terminal.leastRows")) : lackingHeight();
}

int TerminalPanel::lackingHeight() const
{
    const auto gap = tokens_.integer("space.sm");
    const auto rows = offers_.size() > 3 ? 3 : 2;
    return noticeArea().getHeight() + 2 * tokens_.integer("space.xs") +
           tokens_.integer("metric.history.rowHeight") * lackingLines +
           rows * (tokens_.integer("metric.row.medium") + gap);
}

juce::String TerminalPanel::notice() const
{
    if (host_.screen() == nullptr && !host_.failure().empty())
        return tr("{1} Entrée pour réessayer.", host_.failure());
    if (host_.screen() != nullptr && !host_.running())
        return tr("Le terminal s'est arrêté. Entrée en ouvre un autre.");
    const auto name = juce::String::fromUTF8(host_.assistantName().c_str());
    using State = TerminalHost::Assistant;
    switch (host_.assistant())
    {
    case State::none:
        return host_.screen() == nullptr ? tr("Clique ici pour ouvrir PowerShell (F4).") : juce::String{};
    case State::own:
        if (host_.screen() == nullptr)
            return tr("Clique ici pour lancer ton IA (F4).");
        return host_.phraseWaits() ? tr("Ta phrase attend que ton IA ouvre son champ.") : juce::String{};
    case State::ready: // nothing starts before the hand asks
        return tr("Clique ici pour lancer {1} (F4).", name);
    case State::starting:
        return host_.phraseWaits()
                   ? tr("Ta phrase attend que {1} soit branché à Proof.", name)
                   : tr("{1} démarre. La première fois : accepte ce dossier, puis connecte-toi à ton compte.",
                        name);
    case State::plugged:
        return tr("{1} est branché à Proof.", name);
    case State::ended:
        return tr(host_.phraseWaits() ? "{1} n'est plus branché : « Relancer », ta phrase l'attend."
                                      : "{1} n'est plus branché à Proof.",
                  name);
    case State::noServices: // said in the terminal's place, once it has the room
        return offersShown() ? juce::String{} : tr("Installation incomplète : clique ici (F4).");
    case State::missing:
        return offersShown() ? juce::String{} : tr("Il manque une IA : clique ici (F4).");
    }
    return {};
}

// --- the AI of the terminal --------------------------------------------

bool TerminalPanel::lacksAssistant() const
{
    const auto state = host_.assistant();
    return host_.screen() == nullptr && host_.failure().empty() &&
           (state == TerminalHost::Assistant::missing || state == TerminalHost::Assistant::noServices);
}

juce::String TerminalPanel::lacking() const
{
    if (host_.assistant() == TerminalHost::Assistant::noServices)
        return tr("Proof ne trouve pas une partie de son installation : ton IA ne peut pas "
                  "voir ton projet. Réinstalle Proof.");
    const juce::String phrase = tr(host_.phraseWaits() ? " Ta phrase l'attend." : "");
    if (host_.assistantName() == terminal::assistants().front().name)
        return tr("Il manque une IA pour discuter. Installe Claude Code : il s'ouvrira ici, sur ton compte, "
                  "déjà branché. Il demande un abonnement Pro ou plus, ou un compte payé à l'usage.{1}",
                  phrase);
    return tr("Il manque une IA pour discuter. Installe la tienne : elle s'ouvrira ici, sur ton compte, déjà "
              "branchée.{1}",
              phrase);
}

bool TerminalPanel::offersShown() const
{
    return !offers_.empty() && getHeight() >= lackingHeight();
}

juce::Button* TerminalPanel::offer(const juce::String& words)
{
    for (auto& button : offers_)
        if (button->getButtonText() == words)
            return button.get();
    return nullptr;
}

void TerminalPanel::makeOffers()
{
    offers_.clear();
    if (!lacksAssistant())
        return;
    const auto add = [this](const juce::String& words, std::function<void()> action, bool primary)
    {
        auto button = std::make_unique<juce::TextButton>(words);
        button->setWantsKeyboardFocus(false);
        button->setMouseCursor(juce::MouseCursor::NormalCursor);
        DawLookAndFeel::makePrimary(*button, primary);
        // The page may take its buttons away under the click.
        button->onClick = [action = std::move(action)] { juce::MessageManager::callAsync(action); };
        addAndMakeVisible(*button);
        offers_.push_back(std::move(button));
    };
    const juce::Component::SafePointer<TerminalPanel> safe{this};
    if (host_.assistant() == TerminalHost::Assistant::missing)
    {
        for (const auto& choice : host_.choices())
        {
            const auto name = juce::String::fromUTF8(choice.name.c_str());
            if (choice.found)
                add(
                    tr("Lancer {1}", name),
                    [safe, choice]
                    {
                        if (safe != nullptr)
                            safe->pick(choice);
                    },
                    true);
            else if (choice.chosen)
                add(
                    tr("Installer {1}…", name),
                    [page = choice.page] { juce::URL{juce::String{page}}.launchInDefaultBrowser(); },
                    true);
        }
        add(
            tr("Je l'ai installé"),
            [safe]
            {
                if (safe != nullptr)
                    safe->openShell();
            },
            false);
        add(
            tr("Une autre IA…"),
            [safe]
            {
                if (safe != nullptr)
                    safe->showChoices(); // the others of the table, a command, PowerShell
            },
            false);
        return;
    }
    add(
        tr("Juste PowerShell"),
        [safe]
        {
            if (safe != nullptr)
                safe->useChoice(std::string{terminal::shellOnly});
        },
        false);
}

void TerminalPanel::layOffers()
{
    for (auto& button : offers_)
        button->setVisible(offersShown());
    if (!offersShown())
        return;
    auto area = gridArea();
    const auto gap = tokens_.integer("space.sm");
    const auto height = tokens_.integer("metric.row.medium");
    area.removeFromTop(tokens_.integer("metric.history.rowHeight") * lackingLines + gap);
    const auto font = lookAndFeel_.typography().sans("font.size.body", "font.weight.semibold");
    auto row = area.removeFromTop(height);
    for (auto& button : offers_)
    {
        const auto width = juce::GlyphArrangement::getStringWidthInt(font, button->getButtonText()) +
                           2 * tokens_.integer("space.md");
        if (width > row.getWidth() && row.getX() > area.getX())
        {
            area.removeFromTop(gap);
            row = area.removeFromTop(height);
        }
        button->setBounds(row.removeFromLeft(std::min(width, row.getWidth())));
        row.removeFromLeft(gap);
    }
}

void TerminalPanel::showChoices()
{
    unlaid_.clear();
    const auto rows = host_.choices();
    const auto state = host_.assistant();
    juce::PopupMenu menu;
    int item = 0;
    for (const auto& row : rows)
        if (const auto* known = terminal::assistant(row.id); known != nullptr)
            menu.addItem(++item,
                         juce::String::fromUTF8(terminal::menuLine(*known, row.found).c_str()),
                         true,
                         row.chosen);
    const auto own = ++item;
    menu.addItem(own, tr("Une autre IA, par sa commande…"), true, state == TerminalHost::Assistant::own);
    const auto shell = ++item;
    menu.addItem(shell, tr("Juste PowerShell"), true, state == TerminalHost::Assistant::none);
    menu.addSeparator();
    const auto again = ++item;
    menu.addItem(again, tr("Relancer"), host_.screen() != nullptr);
    juce::Component::SafePointer<TerminalPanel> safe{this};
    menu.showMenuAsync(juce::PopupMenu::Options{}.withTargetComponent(&choice_),
                       [safe, rows, own, shell, again](int chosen)
                       {
                           if (safe == nullptr || chosen <= 0)
                               return;
                           if (chosen <= static_cast<int>(rows.size()))
                               safe->pick(rows[static_cast<std::size_t>(chosen - 1)]);
                           else if (chosen == own)
                               safe->askOwnCommand();
                           else if (chosen == shell)
                               safe->useChoice(std::string{terminal::shellOnly});
                           else if (chosen == again)
                               safe->restart();
                       });
}

void TerminalPanel::pick(const TerminalHost::Choice& choice)
{
    // The first of the table is held to Proof's tools; the others keep more, said before they are chosen,
    // there or not yet, so none ever starts without it (5A).
    if (choice.id == terminal::assistants().front().id)
    {
        useChoice(choice.id);
        return;
    }
    const auto name = juce::String::fromUTF8(choice.name.c_str());
    auto* box = new juce::AlertWindow(tr("Lancer {1}", name),
                                      tr("Il s'ouvre dans le terminal, sur ton compte, branché à "
                                         "Proof.\n\nCe qu'il peut faire en plus : {1}",
                                         choice.limits),
                                      juce::MessageBoxIconType::NoIcon);
    box->addButton(tr("Lancer"), 1, juce::KeyPress{juce::KeyPress::returnKey});
    box->addButton(tr("Annuler"), 0, juce::KeyPress{juce::KeyPress::escapeKey});
    juce::Component::SafePointer<TerminalPanel> safe{this};
    dialogs::show(box,
                  this,
                  [safe, id = choice.id](int answered)
                  {
                      if (safe != nullptr && answered == 1)
                          safe->useChoice(id);
                  });
}

void TerminalPanel::askOwnCommand()
{
    auto* box = new juce::AlertWindow(
        tr("Une autre IA"),
        tr("La ligne qui la lance, comme tu la taperais. Branche-la à Proof par Fichier > Brancher une "
           "IA…\n\n{1}",
           juce::String::fromUTF8(terminal::ownCommandLimits().data(),
                                  static_cast<int>(terminal::ownCommandLimits().size()))),
        juce::MessageBoxIconType::NoIcon);
    box->addTextEditor("commande", juce::String::fromUTF8(host_.ownCommand().c_str()));
    box->addButton(tr("Lancer"), 1, juce::KeyPress{juce::KeyPress::returnKey});
    box->addButton(tr("Annuler"), 0, juce::KeyPress{juce::KeyPress::escapeKey});
    juce::Component::SafePointer<TerminalPanel> safe{this};
    dialogs::show(box,
                  this,
                  [safe, box](int answered)
                  {
                      const auto line = box->getTextEditorContents("commande").trim();
                      if (safe != nullptr && answered == 1 && line.isNotEmpty())
                          safe->useChoice(std::string{terminal::ownCommand}, line.toStdString());
                  });
}

void TerminalPanel::useChoice(const std::string& id, const std::string& command)
{
    host_.choose(id, command);
    if (const auto phrase = std::exchange(unlaid_, {}); phrase.isNotEmpty() && id != terminal::shellOnly)
    {
        lay(phrase);
        return;
    }
    openShell();
    followShell();
}

juce::Rectangle<int> TerminalPanel::noticeArea() const
{
    // Kept when the line is gone: a grid that grew at
    // the first key resized the console while PSReadLine 2.0 drew it, and PowerShell fell over.
    auto area = getLocalBounds();
    return area.removeFromTop(tokens_.integer("metric.row.medium"));
}

juce::Rectangle<int> TerminalPanel::gridArea() const
{
    auto area = getLocalBounds();
    area.removeFromTop(noticeArea().getHeight());
    return area.reduced(tokens_.integer("space.sm"), tokens_.integer("space.xs"));
}

void TerminalPanel::resized()
{
    // The line over the terminal: its words, « Relancer » when the AI left, then the menu.
    auto band = noticeArea().reduced(tokens_.integer("space.xs"), tokens_.integer("space.xxs"));
    const auto words = lookAndFeel_.typography().sans("font.size.body", "font.weight.semibold");
    for (auto* button : {&choice_, &relaunch_})
        button->setBounds(
            band.removeFromRight(juce::GlyphArrangement::getStringWidthInt(words, button->getButtonText()) +
                                 2 * tokens_.integer("space.md")));
    layOffers();

    const auto grid = gridArea();
    const auto rows = std::max(1, grid.getHeight() / cellHeight_);
    const auto columns = std::max(1, static_cast<int>(static_cast<float>(grid.getWidth()) / cellWidth_));
    const auto changed = rows != rows_ || columns != columns_;
    rows_ = rows;
    columns_ = columns;
    // The console told only of a true change: each resize makes it draw again, which would come back here.
    if (host_.running() && changed)
        host_.resize(rows_, columns_);
}

void TerminalPanel::start()
{
    // The shell starts at a click in the terminal or at F4, never before.
    if (!isShowing() || getWidth() <= 0 || host_.running() || !host_.failure().empty() ||
        host_.screen() != nullptr)
        return;
    // Its room first, then the console: one opened tall and cut at once would draw over itself. The offers
    // are made again if the AI is still not there.
    offers_.clear();
    if (onHeightChanged)
        onHeightChanged();
    static_cast<void>(host_.open(rows_, columns_));
    scroll_ = 0;
    followShell();
}

void TerminalPanel::followShell()
{
    // The line over the terminal may have come or gone: its room stays, so the grid changes only with the
    // panel.
    const auto rowsBefore = rows_;
    const auto name = juce::String::fromUTF8(host_.assistantName().c_str());
    choice_.setButtonText((name.isEmpty()         ? juce::String{"PowerShell"}
                           : name == tr("ton IA") ? tr("Ton IA")
                                                  : name) +
                          juce::String::fromUTF8(" ▾"));
    // While it starts too: an AI that left before the door (« No, exit » at its folder) looks the same.
    const auto state = host_.assistant();
    relaunch_.setVisible(state == TerminalHost::Assistant::ended ||
                         state == TerminalHost::Assistant::starting);
    if (lacksAssistant() == offers_.empty())
    {
        makeOffers();
        if (onHeightChanged)
            onHeightChanged();
    }
    resized();
    const auto most = host_.screen() != nullptr ? host_.screen()->scrollback() : 0;
    scroll_ = rows_ != rowsBefore ? 0 : std::min(scroll_, most);
    repaint();
}

TerminalPanel::Place TerminalPanel::placeAt(juce::Point<int> point) const
{
    const auto grid = gridArea();
    const auto row = std::clamp((point.y - grid.getY()) / cellHeight_, 0, rows_ - 1);
    const auto column = std::clamp(
        static_cast<int>(std::floor(static_cast<float>(point.x - grid.getX()) / cellWidth_ + 0.5f)),
        0,
        columns_);
    return {row - scroll_, column};
}

juce::Colour TerminalPanel::colourOf(const TerminalScreen::Colour& colour, bool foreground) const
{
    switch (colour.kind)
    {
    case TerminalScreen::Colour::Kind::standard:
        break;
    case TerminalScreen::Colour::Kind::indexed:
        if (colour.index < ansiTokens.size())
            return tokens_.colour(ansiTokens[colour.index]);
        return numbered(colour.index);
    case TerminalScreen::Colour::Kind::rgb:
        return juce::Colour::fromRGB(colour.red, colour.green, colour.blue);
    }
    return tokens_.colour(foreground ? "color.text.primary" : "color.surface.panel");
}

bool TerminalPanel::selected(int line, int column) const
{
    if (!anchor_ || !reach_)
        return false;
    auto from = *anchor_;
    auto to = *reach_;
    if (to.line < from.line || (to.line == from.line && to.column < from.column))
        std::swap(from, to);
    if (line < from.line || line > to.line)
        return false;
    if (line == from.line && column < from.column)
        return false;
    return line != to.line || column < to.column;
}

juce::String TerminalPanel::selectedText() const
{
    auto* screen = host_.screen();
    if (screen == nullptr || !anchor_ || !reach_)
        return {};
    auto from = *anchor_;
    auto to = *reach_;
    if (to.line < from.line || (to.line == from.line && to.column < from.column))
        std::swap(from, to);
    if (from.line == to.line && from.column == to.column)
        return {};
    return juce::String::fromUTF8(screen->text(from.line, from.column, to.line, to.column).c_str());
}

void TerminalPanel::paint(juce::Graphics& g)
{
    g.fillAll(tokens_.colour("color.surface.panel"));

    if (const auto said = notice(); said.isNotEmpty())
    {
        auto band = noticeArea().reduced(tokens_.integer("space.sm"), 0);
        band.setRight((relaunch_.isVisible() ? relaunch_ : choice_).getX());
        g.setColour(tokens_.colour("color.text.secondary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.body", "font.weight.regular"));
        g.drawFittedText(said, band, juce::Justification::centredLeft, 1);
    }

    if (offersShown())
    {
        g.setColour(tokens_.colour("color.text.primary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.body", "font.weight.regular"));
        g.drawFittedText(lacking(),
                         gridArea().removeFromTop(tokens_.integer("metric.history.rowHeight") * lackingLines),
                         juce::Justification::topLeft,
                         lackingLines + 1,
                         1.0f);
    }

    auto* screen = host_.screen();
    if (screen == nullptr)
        return;
    const auto grid = gridArea();
    const auto panel = tokens_.colour("color.surface.panel");
    const auto selection = tokens_.colour("color.state.selected");
    const auto bold = lookAndFeel_.typography().mono("font.size.body", "font.weight.semibold");
    const auto ascent = font_.getAscent();
    const auto xOf = [&grid, this](int column)
    { return static_cast<float>(grid.getX()) + static_cast<float>(column) * cellWidth_; };

    for (int row = 0; row < rows_; ++row)
    {
        const auto line = row - scroll_;
        const auto top = grid.getY() + row * cellHeight_;
        const auto baseline = static_cast<float>(top) + ascent;
        int column = 0;
        while (column < columns_)
        {
            const auto cell = screen->cell(line, column);
            const auto chosen = selected(line, column);
            auto ink = colourOf(cell.foreground, true);
            auto paper = colourOf(cell.background, false);
            if (cell.reverse)
                std::swap(ink, paper);

            // A run: the cells after this one with the same pen and the same choice.
            int end = column + std::max(1, static_cast<int>(cell.width));
            juce::String run;
            if (printable(cell) || cell.blank())
            {
                end = column + 1;
                run = cell.blank() ? juce::String{" "} : charsOf(cell);
                while (end < columns_)
                {
                    const auto next = screen->cell(line, end);
                    if (!(printable(next) || next.blank()) || !next.samePen(cell) ||
                        selected(line, end) != chosen)
                        break;
                    run += next.blank() ? juce::String{" "} : charsOf(next);
                    ++end;
                }
            }
            else
                run = charsOf(cell);

            const auto left = xOf(column);
            const auto width = xOf(end) - left;
            if (paper != panel)
            {
                g.setColour(paper);
                g.fillRect(left, static_cast<float>(top), width, static_cast<float>(cellHeight_));
            }
            if (chosen)
            {
                g.setColour(selection);
                g.fillRect(left, static_cast<float>(top), width, static_cast<float>(cellHeight_));
            }
            if (run.trim().isNotEmpty())
            {
                g.setColour(ink);
                g.setFont(cell.bold ? bold : font_);
                g.drawSingleLineText(run, juce::roundToInt(left), juce::roundToInt(baseline));
                if (cell.underline)
                    g.fillRect(left,
                               baseline + font_.getDescent() * 0.5f,
                               width,
                               static_cast<float>(tokens_.integer("stroke.hairline")));
            }
            column = end;
        }
    }

    // The cursor, steady: filled while the page has the keys, drawn round when it has not.
    const auto caret = screen->cursor();
    if (scroll_ == 0 && caret.visible && host_.running() && caret.row < rows_ && caret.column < columns_)
    {
        const juce::Rectangle<float> box{xOf(caret.column),
                                         static_cast<float>(grid.getY() + caret.row * cellHeight_),
                                         cellWidth_,
                                         static_cast<float>(cellHeight_)};
        g.setColour(tokens_.colour("color.text.primary"));
        if (hasKeyboardFocus(true))
        {
            g.fillRect(box);
            const auto under = screen->cell(caret.row, caret.column);
            if (!under.blank())
            {
                g.setColour(tokens_.colour("color.surface.panel"));
                g.setFont(under.bold ? bold : font_);
                g.drawSingleLineText(
                    charsOf(under), juce::roundToInt(box.getX()), juce::roundToInt(box.getY() + ascent));
            }
        }
        else
            g.drawRect(box, static_cast<float>(tokens_.integer("stroke.hairline")));
    }
}

void TerminalPanel::copySelection()
{
    if (const auto text = selectedText(); text.isNotEmpty())
        juce::SystemClipboard::copyTextToClipboard(text);
    anchor_.reset();
    reach_.reset();
    repaint();
}

void TerminalPanel::pasteClipboard()
{
    auto* screen = host_.screen();
    if (screen == nullptr || !host_.running())
        return;
    const auto text = juce::SystemClipboard::getTextFromClipboard();
    if (text.isEmpty())
        return;
    host_.markTyped();
    scroll_ = 0;
    screen->paste(text.toStdString());
}

void TerminalPanel::scrollBy(int lines)
{
    const auto most = host_.screen() != nullptr ? host_.screen()->scrollback() : 0;
    const auto now = std::clamp(scroll_ + lines, 0, most);
    if (now != scroll_)
    {
        scroll_ = now;
        repaint();
    }
}

bool TerminalPanel::keyPressed(const juce::KeyPress& key)
{
    const auto code = key.getKeyCode();
    const auto modifiers = key.getModifiers();
    const auto control = modifiers.isCtrlDown();
    const auto alt = modifiers.isAltDown();
    const auto letter = juce::CharacterFunctions::toLowerCase(static_cast<juce::juce_wchar>(code));

    // Proof's: the pages, F1, and undoing what an AI asked without leaving the terminal.
    if (code >= juce::KeyPress::F1Key && code <= juce::KeyPress::F12Key)
        return false;
    if (control && !alt && (letter == 'z' || letter == 'y'))
        return false;

    auto* screen = host_.screen();
    const auto running = host_.running();
    if (screen == nullptr || !running)
    {
        // A shell that stopped, or never started: Entrée opens another.
        if (code == juce::KeyPress::returnKey)
        {
            if (screen != nullptr || !host_.failure().empty())
                static_cast<void>(host_.open(rows_, columns_));
            followShell();
        }
        return true;
    }

    // Copy and paste, as in Windows Terminal.
    if (control && !alt && letter == 'c' && (modifiers.isShiftDown() || selectedText().isNotEmpty()))
    {
        copySelection();
        return true;
    }
    if ((control && !alt && letter == 'v') || (modifiers.isShiftDown() && code == juce::KeyPress::insertKey))
    {
        pasteClipboard();
        return true;
    }

    const auto before = host_.typed();
    host_.markTyped();
    scroll_ = 0;
    anchor_.reset();
    reach_.reset();

    const TerminalScreen::Modifiers held{modifiers.isShiftDown(), alt && !control, control && !alt};
    using Key = TerminalScreen::Key;
    const std::array<std::pair<int, Key>, 14> keys{{{juce::KeyPress::returnKey, Key::enter},
                                                    {juce::KeyPress::tabKey, Key::tab},
                                                    {juce::KeyPress::backspaceKey, Key::backspace},
                                                    {juce::KeyPress::escapeKey, Key::escape},
                                                    {juce::KeyPress::upKey, Key::up},
                                                    {juce::KeyPress::downKey, Key::down},
                                                    {juce::KeyPress::leftKey, Key::left},
                                                    {juce::KeyPress::rightKey, Key::right},
                                                    {juce::KeyPress::insertKey, Key::insert},
                                                    {juce::KeyPress::deleteKey, Key::remove},
                                                    {juce::KeyPress::homeKey, Key::home},
                                                    {juce::KeyPress::endKey, Key::end},
                                                    {juce::KeyPress::pageUpKey, Key::pageUp},
                                                    {juce::KeyPress::pageDownKey, Key::pageDown}}};
    const auto special =
        std::find_if(keys.begin(), keys.end(), [code](const auto& pair) { return pair.first == code; });
    if (special != keys.end())
        screen->key(special->second, held);
    else
    {
        const auto typed = key.getTextCharacter();
        if (control && alt && typed >= ' ')
            screen->character(static_cast<char32_t>(typed), {}); // AltGr: @ # { [ | on a French keyboard
        else if (control && letter >= 'a' && letter <= 'z')
            screen->character(static_cast<char32_t>(letter), held);
        else if (alt && letter >= 'a' && letter <= 'z')
            screen->character(static_cast<char32_t>(typed >= ' ' ? typed : letter),
                              held); // Alt+Maj keeps its capital
        else if (typed >= ' ' || (control && typed != 0))
            screen->character(static_cast<char32_t>(typed), held);
    }

    if (before != host_.typed())
        followShell();
    else
        repaint();
    return true;
}

void TerminalPanel::mouseDown(const juce::MouseEvent& event)
{
    if (host_.screen() == nullptr && host_.failure().empty())
    {
        // Asked for already, in a panel too short for the page of the AIs: their menu.
        if (asked_ && lacksAssistant() && !offersShown())
            showChoices();
        else if (!offersShown()) // on the page of the AIs, its buttons only
            openShell();
        return;
    }
    grabKeyboardFocus();
    if (event.mods.isPopupMenu())
    {
        if (selectedText().isNotEmpty())
            copySelection();
        else
            pasteClipboard();
        return;
    }
    anchor_ = placeAt(event.getPosition());
    reach_ = anchor_;
    repaint();
}

void TerminalPanel::mouseDrag(const juce::MouseEvent& event)
{
    if (event.mods.isPopupMenu() || !anchor_)
        return;
    reach_ = placeAt(event.getPosition());
    repaint();
}

void TerminalPanel::mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel)
{
    if (wheel.deltaY != 0.0f)
        scrollBy(wheel.deltaY > 0.0f ? wheelLines : -wheelLines);
}

} // namespace daw::ui
