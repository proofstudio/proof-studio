// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/TitleBarView.h"

#include "daw/domain/Tr.h"

#include <utility>

namespace daw::ui
{
namespace
{

constexpr int statusFadeMs = 3000;

void call(const std::function<void()>& action)
{
    if (action)
        action();
}

} // namespace

// Clears a good-news status after a few seconds: "enregistré" is worth
// reading once, not forever.
class TitleBarView::StatusFade final : public juce::Timer
{
public:
    explicit StatusFade(TitleBarView& owner)
        : owner_(owner)
    {
    }

    void timerCallback() override
    {
        stopTimer();
        owner_.status_.clear();
        owner_.statusAction_ = {};
        if (owner_.onStatusChanged)
            owner_.onStatusChanged();
    }

private:
    TitleBarView& owner_;
};

TitleBarView::TitleBarView(const Tokens& tokens,
                           DawLookAndFeel& lookAndFeel,
                           WorkspaceHost& workspaces,
                           Actions actions)
    : tokens_(tokens)
    , lookAndFeel_(lookAndFeel)
    , workspaces_(workspaces)
    , actions_(std::move(actions))
    , fade_(std::make_unique<StatusFade>(*this))
{
    setLookAndFeel(&lookAndFeel_);
    // Its left corners are round, and show what is behind.
    setOpaque(false);

    // The menus and the window's buttons, ghosts: the title bar and the
    // transport read as one band.
    for (auto* button : {&file_, &windows_})
        DawLookAndFeel::makeGhost(*button);

    file_.setWantsKeyboardFocus(false);
    file_.onClick = [this] { showFileMenu(); };
    addAndMakeVisible(file_);

    windows_.setWantsKeyboardFocus(false);
    windows_.onClick = [this]
    {
        if (actions_.showWindows)
            actions_.showWindows(windows_);
    };
    addAndMakeVisible(windows_);

    // The beatmaker alone: a switch with one entry would be
    // a dead control. A workshop launch (--atelier) offers several.
    if (const auto offered = workspaces_.available(); offered.size() > 1)
    {
        workspacesOffered_ = static_cast<int>(offered.size());
        for (const auto& entry : offered)
        {
            auto button = std::make_unique<juce::TextButton>(juce::String::fromUTF8(entry.label.c_str()));
            const auto id = entry.id;

            button->setWantsKeyboardFocus(false);
            button->onClick = [this, id] { workspaces_.request(id); };

            addAndMakeVisible(*button);
            workspaceButtons_.push_back(std::move(button));
        }
    }

    windowButtons_ = std::make_unique<WindowButtonsView>(
        tokens_,
        lookAndFeel_,
        [this] { call(actions_.minimise); },
        [this] { call(actions_.toggleMaximise); },
        [this] { call(actions_.close); });

    refresh();
}

TitleBarView::~TitleBarView()
{
    setLookAndFeel(nullptr);
}

void TitleBarView::setProjectName(const juce::String& name)
{
    projectName_ = name;
    repaint();
}

void TitleBarView::setLiveLine(const juce::String& line)
{
    if (line == liveLine_)
        return;
    liveLine_ = line;
    repaint();
}

void TitleBarView::setStatus(const juce::String& status, bool lasting, StatusAction action)
{
    status_ = status;
    statusAction_ = std::move(action);
    fade_->stopTimer();
    if (!lasting)
        fade_->startTimer(statusFadeMs);
    if (onStatusChanged)
        onStatusChanged();
}

juce::Font TitleBarView::statusFont() const
{
    return lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular");
}

void TitleBarView::refresh()
{
    windows_.setVisible(actions_.hasWindows && actions_.hasWindows());

    const auto current = workspaces_.current();
    const auto entries = workspaces_.available();

    for (std::size_t index = 0; index < workspaceButtons_.size() && index < entries.size(); ++index)
        workspaceButtons_[index]->setToggleState(entries[index].id == current, juce::dontSendNotification);
}

void TitleBarView::showFileMenu()
{
    juce::PopupMenu menu;
    // The keys of the shell (AppShellView), at the right of their line.
    const auto withKeys = [&menu](int id, juce::String text, const juce::String& keys)
    {
        juce::PopupMenu::Item item{std::move(text)};
        item.itemID = id;
        item.shortcutKeyDescription = keys;
        menu.addItem(std::move(item));
    };
    withKeys(newItem, tr("Nouveau projet..."), "Ctrl+N");
    withKeys(openItem, tr("Ouvrir..."), "Ctrl+O");
    menu.addSeparator();
    withKeys(saveItem, tr("Enregistrer"), "Ctrl+S");
    withKeys(saveAsItem, tr("Enregistrer sous..."), tr("Ctrl+Maj+S"));
    menu.addSeparator();
    menu.addItem(exportItem, tr("Exporter..."));
    menu.addItem(tidyItem, tr("Ranger le projet..."));

    // What the generator learns from, said and undone here, and nowhere else
    // than on this machine.
    const auto ask = [](const std::function<bool()>& question) { return question ? question() : false; };
    juce::PopupMenu generation;
    generation.addItem(learnItem, tr("Apprendre de mes projets"), true, ask(actions_.learning));
    generation.addItem(projectLearnItem,
                       tr("Apprendre de ce projet"),
                       ask(actions_.learning),
                       ask(actions_.projectLearning));
    generation.addSeparator();
    generation.addItem(forgetItem, tr("Oublier ce qui a été appris..."));
    if (actions_.setRemarks)
    {
        generation.addSeparator();
        generation.addItem(remarksItem, tr("Proof parle le premier"), true, ask(actions_.remarks));
    }
    // The best separation and the drums in notes: weights given for research or for
    // non-commercial use, taken only on the person's yes.
    if (actions_.setResearch)
    {
        generation.addSeparator();
        generation.addItem(researchItem, tr("Modèles de recherche..."), true, ask(actions_.research));
    }
    // The sounds made by Proof in « Remplacer ce son »: off until the listeners have spoken.
    // Absent where the application does not offer it (the installed one: nothing of the model is
    // distributed).
    generation.addSeparator();
    if (actions_.setSoundGeneration)
        generation.addItem(soundsItem, tr("Générer des sons"), true, ask(actions_.soundGeneration));
    if (actions_.setRemoteSounds)
        generation.addItem(remoteSoundsItem,
                           // An expert's option: Proof works whole on the machine without it.
                           tr("Générer sur un ordinateur loué (expert)"),
                           ask(actions_.remoteSoundsOffered),
                           ask(actions_.remoteSounds));
    // The door « Chanter » of the Proof panel: off until the listeners have spoken.
    generation.addItem(singingItem, tr("Chanter les mélodies"), true, ask(actions_.singing));
    generation.addItem(singerKeyItem, tr("Clé de RunPod…"));
    menu.addSeparator();
    menu.addSubMenu(tr("Génération"), generation);

    // How the screen moves, on this machine: in step with the display, or
    // lighter, for graphics that struggle.
    const auto light = ask(actions_.lightDisplay);
    juce::PopupMenu display;
    display.addItem(tabRowItem, tr("Rangée des pages"), true, ask(actions_.tabRow));
    display.addItem(mixerStripsItem, tr("Vue Tranches du Mixer"), true, ask(actions_.mixerStrips));
    display.addSeparator();
    display.addItem(fluidDisplayItem, tr("Fluide"), true, !light);
    display.addItem(lightDisplayItem, tr("Léger (PC modeste)"), true, light);
    display.addItem(reduceMotionItem, tr("Réduire les animations"), true, ask(actions_.reducedMotion));
    // Never in glass on the light pace: greyed there, as it is.
    display.addItem(glassItem, tr("Verre"), !light, ask(actions_.glass));
    const auto dark = ask(actions_.darkTheme);
    display.addSeparator();
    display.addItem(lightThemeItem, tr("Thème clair"), true, !dark);
    display.addItem(darkThemeItem, tr("Thème sombre"), true, dark);
    // Each language by its own name: who does not read the other finds it.
    juce::PopupMenu languages;
    languages.addItem(frenchItem, juce::String::fromUTF8("Français"), true, language() == Language::french);
    languages.addItem(englishItem, "English", true, language() == Language::english);
    display.addSeparator();
    display.addSubMenu(language() == Language::french ? "Langue (Language)" : "Language (Langue)", languages);
    menu.addSubMenu(tr("Affichage"), display);
    menu.addSeparator();
    // F1 had no other way in: the gestures of the page in front.
    withKeys(gesturesItem, tr("Les gestes"), "F1");
    menu.addItem(connectClaudeItem, tr("Brancher une IA..."));
    menu.addItem(apiKeyItem, tr("Clé d'API..."));
    menu.addItem(reportItem, tr("Signaler…"));
    menu.addItem(aboutItem, tr("À propos de Proof Studio…"));

    juce::Component::SafePointer<TitleBarView> self{this};
    menu.showMenuAsync(juce::PopupMenu::Options{}.withTargetComponent(&file_),
                       [self](int chosen)
                       {
                           if (self != nullptr)
                               self->runMenuItem(chosen);
                       });
}

void TitleBarView::runMenuItem(int item)
{
    switch (item)
    {
    case newItem:
        call(actions_.newProject);
        break;
    case openItem:
        call(actions_.openProject);
        break;
    case saveItem:
        call(actions_.save);
        break;
    case saveAsItem:
        call(actions_.saveAs);
        break;
    case exportItem:
        call(actions_.exportSong);
        break;
    case tidyItem:
        call(actions_.tidyProject);
        break;
    case learnItem:
        call(actions_.toggleLearning);
        break;
    case projectLearnItem:
        call(actions_.toggleProjectLearning);
        break;
    case forgetItem:
        call(actions_.forgetLearning);
        break;
    case fluidDisplayItem:
    case lightDisplayItem:
        if (actions_.setLightDisplay)
            actions_.setLightDisplay(item == lightDisplayItem);
        break;
    case reduceMotionItem:
        if (actions_.setReducedMotion)
            actions_.setReducedMotion(!(actions_.reducedMotion && actions_.reducedMotion()));
        break;
    case glassItem:
        if (actions_.setGlass)
            actions_.setGlass(!(actions_.glass && actions_.glass()));
        break;
    case frenchItem:
    case englishItem:
        if (actions_.setEnglish)
            actions_.setEnglish(item == englishItem);
        break;
    case lightThemeItem:
    case darkThemeItem:
        if (actions_.setDarkTheme)
            actions_.setDarkTheme(item == darkThemeItem);
        break;
    case tabRowItem:
        if (actions_.setTabRow)
            actions_.setTabRow(!(actions_.tabRow && actions_.tabRow()));
        break;
    case mixerStripsItem:
        if (actions_.setMixerStrips)
            actions_.setMixerStrips(!(actions_.mixerStrips && actions_.mixerStrips()));
        break;
    case researchItem:
        if (actions_.setResearch)
            actions_.setResearch(!(actions_.research && actions_.research()));
        break;
    case remarksItem:
        if (actions_.setRemarks)
            actions_.setRemarks(!(actions_.remarks && actions_.remarks()));
        break;
    case singingItem:
        if (actions_.setSinging)
            actions_.setSinging(!(actions_.singing && actions_.singing()));
        break;
    case singerKeyItem:
        call(actions_.singerKey);
        break;
    case soundsItem:
        if (actions_.setSoundGeneration)
            actions_.setSoundGeneration(!(actions_.soundGeneration && actions_.soundGeneration()));
        break;
    case remoteSoundsItem:
        if (actions_.setRemoteSounds)
            actions_.setRemoteSounds(!(actions_.remoteSounds && actions_.remoteSounds()));
        break;
    case apiKeyItem:
        call(actions_.apiKey);
        break;
    case connectClaudeItem:
        call(actions_.connectClaude);
        break;
    case gesturesItem:
        call(actions_.gestures);
        break;
    case aboutItem:
        call(actions_.about);
        break;
    case reportItem:
        call(actions_.report);
        break;
    default:
        break;
    }
}

void TitleBarView::paint(juce::Graphics& g)
{
    // Unfilled: the band's glass is the workspace's, under it.
    const auto name = projectName_.isEmpty() ? juce::String{"Proof Studio"} : projectName_;
    // While the keys play and the transport has no room to say it, the line takes the name's place.
    const auto live = liveLine_.isNotEmpty();
    g.setColour(tokens_.colour(live ? "color.text.secondary" : "color.text.tertiary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    g.drawText(live ? liveLine_ : name, textArea_, juce::Justification::centredLeft, true);
}

void TitleBarView::resized()
{
    const auto row = tokens_.integer("metric.row.medium");
    auto inner = getLocalBounds().withSizeKeepingCentre(getWidth(), row);
    const auto gap = tokens_.integer("space.xs");
    inner.removeFromLeft(tokens_.integer("space.sm"));
    file_.setBounds(inner.removeFromLeft(tokens_.integer("metric.titleBar.fileWidth")));
    inner.removeFromLeft(gap);
    windows_.setBounds(inner.removeFromLeft(tokens_.integer("metric.titleBar.windowsWidth")));
    inner.removeFromLeft(gap);

    const auto switchWidth = tokens_.integer("metric.titleBar.switchWidth");
    for (auto& button : workspaceButtons_)
    {
        button->setBounds(inner.removeFromLeft(switchWidth));
        inner.removeFromLeft(gap);
    }

    textArea_ = inner;
}

// Only rectangles are compared here: asking a component whether it contains a
// point may ask the system, which is asking this.
auto TitleBarView::findControlAtPoint(juce::Point<float> point) const -> WindowControlKind
{
    if (file_.getBounds().toFloat().contains(point) ||
        (windows_.isVisible() && windows_.getBounds().toFloat().contains(point)))
        return WindowControlKind::client;
    for (const auto& button : workspaceButtons_)
    {
        if (button->getBounds().toFloat().contains(point))
            return WindowControlKind::client;
    }

    return WindowControlKind::caption;
}

WindowButtonsView::WindowButtonsView(const Tokens& tokens,
                                     DawLookAndFeel& lookAndFeel,
                                     std::function<void()> minimise,
                                     std::function<void()> toggleMaximise,
                                     std::function<void()> close)
    : tokens_(tokens)
{
    setLookAndFeel(&lookAndFeel);
    setOpaque(false);

    minimise_.setButtonText(juce::String::fromUTF8("\xe2\x80\x93")); // –
    minimise_.setTooltip(tr("Réduire"));
    minimise_.onClick = std::move(minimise);

    maximise_.setButtonText(juce::String::fromUTF8("\xe2\x96\xa1")); // □
    maximise_.setTooltip(tr("Agrandir"));
    maximise_.onClick = std::move(toggleMaximise);

    close_.setButtonText(juce::String::fromUTF8("\xc3\x97")); // ×
    close_.setTooltip(tr("Fermer"));
    close_.onClick = std::move(close);

    for (auto* button : {&minimise_, &maximise_, &close_})
    {
        DawLookAndFeel::makeGhost(*button);
        button->setWantsKeyboardFocus(false);
        addAndMakeVisible(*button);
    }
}

WindowButtonsView::~WindowButtonsView()
{
    setLookAndFeel(nullptr);
}

void WindowButtonsView::paint(juce::Graphics&)
{
    // Unfilled: the band's glass is the workspace's, under it.
}

void WindowButtonsView::resized()
{
    auto area = getLocalBounds();
    const auto width = tokens_.integer("metric.titleBar.buttonWidth");
    close_.setBounds(area.removeFromRight(width));
    maximise_.setBounds(area.removeFromRight(width));
    minimise_.setBounds(area.removeFromRight(width));
}

auto WindowButtonsView::findControlAtPoint(juce::Point<float> point) const -> WindowControlKind
{
    // Only rectangles: asking a component whether it contains a point may ask the system, which is asking
    // this.
    if (minimise_.getBounds().toFloat().contains(point))
        return WindowControlKind::minimise;
    if (maximise_.getBounds().toFloat().contains(point))
        return WindowControlKind::maximise;
    if (close_.getBounds().toFloat().contains(point))
        return WindowControlKind::close;
    return WindowControlKind::caption;
}

} // namespace daw::ui
