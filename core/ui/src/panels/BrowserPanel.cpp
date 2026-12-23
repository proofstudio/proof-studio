// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/BrowserPanel.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/kit/Choice.h"
#include "daw/domain/kit/Replace.h"
#include "daw/ui/EffectPickerView.h"
#include "daw/ui/Icons.h"
#include "daw/ui/Skeleton.h"
#include "daw/ui/model/NewProject.h"
#include "daw/ui/model/SampleTuning.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <unordered_map>

namespace daw::ui
{
namespace
{

// How long the scope holds the message thread, kept when it is the longest.
class HoldTimer
{
public:
    explicit HoldTimer(double& longest)
        : longest_(longest)
        , from_(juce::Time::getMillisecondCounterHiRes())
    {
    }
    ~HoldTimer() { longest_ = std::max(longest_, juce::Time::getMillisecondCounterHiRes() - from_); }
    HoldTimer(const HoldTimer&) = delete;
    HoldTimer& operator=(const HoldTimer&) = delete;

private:
    double& longest_;
    double from_;
};

enum Column
{
    star = 1,
    shape,
    name,
    role,
    pitch,
    seconds,
    brightness,
    tempo,
};

juce::String utf8(std::string_view text)
{
    return juce::String::fromUTF8(text.data(), static_cast<int>(text.size()));
}

// « 140 ms », « 6,86 s »: how a French person says a length.
juce::String lengthText(double value)
{
    if (value < 1.0)
        return juce::String(juce::roundToInt(value * 1000.0)) + " ms";
    return juce::String{domain::written(value, 2)} + " s";
}

juce::String keyText(const domain::generation::Key& key, bool shortly)
{
    const auto minor = key.mode == domain::generation::Mode::minor;
    const juce::String mode =
        shortly ? (minor ? tr(" min") : tr(" maj")) : (minor ? tr(" mineur") : tr(" majeur"));
    return utf8(domain::kit::noteName(key.tonic)) + mode;
}

// What the « Hauteur » column says: a loop's key, a sound's note, a kick's low peak.
juce::String pitchText(const SoundFacts& facts)
{
    if (facts.loop.key.has_value())
        return keyText(*facts.loop.key, true);
    if (facts.features.pitched)
        return utf8(domain::kit::noteName(facts.features.pitchClass));
    if (facts.role == domain::kit::Role::kick && facts.features.lowPeakHz > 0.0)
        return juce::String(juce::roundToInt(facts.features.lowPeakHz)) + " Hz";
    return {};
}

juce::String brightnessText(const SoundFacts& facts)
{
    return tr(facts.bright < 0 ? "sombre##recherche" : facts.bright > 0 ? "clair##recherche" : "moyen");
}

juce::String roleText(const SoundFacts& facts)
{
    if (facts.loop.loop)
        return tr("boucle##recherche");
    return facts.role.has_value() ? utf8(domain::kit::nameOf(*facts.role)) : juce::String{};
}

// A loop is heard at the project's tempo, or at twice or half of it when that
// stays nearer its own groove: 85 in a 170 project plays as it is.
double foldedBpm(double sampleBpm, double projectBpm)
{
    auto folded = sampleBpm;
    while (projectBpm / folded > std::sqrt(2.0))
        folded *= 2.0;
    while (folded / projectBpm > std::sqrt(2.0))
        folded /= 2.0;
    return folded;
}

void paintStar(juce::Graphics& g, juce::Rectangle<float> area, bool filled, juce::Colour colour)
{
    paintIcon(g, filled ? Icon::starFilled : Icon::star, area, colour);
}

// The words each menu writes, by the family they belong to.
const juce::StringArray& wordsOf(int chip)
{
    static const std::array<juce::StringArray, 6> words{
        juce::StringArray{"kick",
                          "kicks",
                          "snare",
                          "snares",
                          "clap",
                          "claps",
                          "charley",
                          "charleys",
                          "hat",
                          "hats",
                          "ouvert",
                          "open",
                          "hi-hat",
                          "perc",
                          "percs",
                          "percussion",
                          "percussions",
                          "808",
                          "808s"},
        juce::StringArray{}, // the pitch: « en la », « la# », read apart
        juce::StringArray{"court", "short", "long"},
        juce::StringArray{"sombre", "dark", "clair", "bright"},
        juce::StringArray{}, // the tempo: a number, read apart
        juce::StringArray{"boucle", "boucles", "loop", "loops"}};
    return words[static_cast<std::size_t>(chip)];
}

} // namespace

// The head of the table, in the tokens: its own look, so the shared one stays
// as it is.
class BrowserPanel::HeaderLook final : public juce::LookAndFeel_V4
{
public:
    HeaderLook(const Tokens& tokens, DawLookAndFeel& shared)
        : tokens_(tokens)
        , shared_(shared)
    {
    }

    void drawTableHeaderBackground(juce::Graphics& g, juce::TableHeaderComponent& header) override
    {
        g.fillAll(tokens_.colour("color.surface.panel"));
        g.setColour(tokens_.colour("color.border.hairline"));
        g.fillRect(header.getLocalBounds().removeFromBottom(tokens_.integer("stroke.hairline")));
    }

    void drawTableHeaderColumn(juce::Graphics& g,
                               juce::TableHeaderComponent&,
                               const juce::String& columnName,
                               int,
                               int width,
                               int height,
                               bool isMouseOver,
                               bool isMouseDown,
                               int columnFlags) override
    {
        if (isMouseOver || isMouseDown)
        {
            g.setColour(tokens_.colour(isMouseDown ? "color.state.pressed" : "color.state.hover"));
            g.fillRect(0, 0, width, height);
        }
        const auto sorted = (columnFlags & (juce::TableHeaderComponent::sortedForwards |
                                            juce::TableHeaderComponent::sortedBackwards)) != 0;
        g.setColour(tokens_.colour(sorted ? "color.text.primary" : "color.text.tertiary"));
        g.setFont(shared_.typography().sans("font.size.caption", "font.weight.regular"));
        auto area = juce::Rectangle<int>{0, 0, width, height}.reduced(tokens_.integer("space.xs"), 0);
        if (sorted)
        {
            const auto side = tokens_.integer("space.md");
            const auto forwards = (columnFlags & juce::TableHeaderComponent::sortedForwards) != 0;
            paintIcon(g,
                      forwards ? Icon::chevronUp : Icon::chevronDown,
                      area.removeFromRight(side).withSizeKeepingCentre(side, side).toFloat(),
                      tokens_.colour("color.text.primary"));
        }
        // Never cut (« Hauteu » on a small screen): its short form when the word does not hold.
        auto said = columnName;
        if (juce::GlyphArrangement::getStringWidthInt(g.getCurrentFont(), said) > area.getWidth())
        {
            static const std::map<juce::String, juce::String> shortForms{
                {tr("Hauteur"), tr("Haut.")},
                {tr("Brillance"), tr("Brill.")},
                {tr("Durée"), tr("Dur.")},
                {tr("Tempo"), "BPM"},
            };
            if (const auto found = shortForms.find(said); found != shortForms.end())
                said = found->second;
        }
        g.drawText(said, area, juce::Justification::centredLeft, true);
    }

private:
    const Tokens& tokens_;
    DawLookAndFeel& shared_;
};

// The table. A row is painted, never a component: ten thousand cost what the
// few on screen cost.
class BrowserPanel::Table final : public juce::TableListBox, private juce::TableListBoxModel
{
public:
    explicit Table(BrowserPanel& owner)
        : juce::TableListBox({}, nullptr)
        , owner_(owner)
        , skeleton_(*this, owner.tokens_)
    {
        setModel(this);
    }

    ~Table() override { setModel(nullptr); }

    [[nodiscard]] juce::var dragOf(const juce::SparseSet<int>& rows)
    {
        return getDragSourceDescription(rows);
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key.getModifiers().isShiftDown() && key.isKeyCode(juce::KeyPress::upKey))
        {
            owner_.sendNeighbour(-1);
            return true;
        }
        if (key.getModifiers().isShiftDown() && key.isKeyCode(juce::KeyPress::downKey))
        {
            owner_.sendNeighbour(1);
            return true;
        }
        return juce::TableListBox::keyPressed(key);
    }

    void paintOverChildren(juce::Graphics& g) override
    {
        if (owner_.rowCount() > 0)
            return;

        auto area = getLocalBounds().withTrimmedTop(getHeaderHeight());
        if (owner_.place_ != Place::instruments && owner_.place_ != Place::effects &&
            owner_.place_ != Place::projects && owner_.samples_.searchIndex() == nullptr)
        {
            skeleton_.paint(g, area.reduced(owner_.tokens_.integer("space.sm")), 6);
            return;
        }

        juce::String said;
        if (owner_.search_.getText().trim().isNotEmpty())
            said = tr("Aucun son ne répond : essaie avec moins de mots.");
        else if (owner_.place_ == Place::favourites)
            said = tr("Aucun favori : clique ★ sur un son.");
        else if (owner_.place_ == Place::projects)
            said = tr("Aucun projet : Fichier > Enregistrer sous.");
        else if (owner_.place_ == Place::instruments || owner_.place_ == Place::effects)
            said = tr("Aucun plugin installé trouvé.");
        else
            said = tr("« + Dossier » pour donner accès à un drumkit ou un sample pack.");

        g.setColour(owner_.tokens_.colour("color.text.tertiary"));
        g.setFont(owner_.lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
        g.drawFittedText(
            said, area.reduced(owner_.tokens_.integer("space.md")), juce::Justification::centredTop, 3, 1.0f);
    }

private:
    int getNumRows() override { return owner_.rowCount(); }

    void paintRowBackground(juce::Graphics& g, int, int width, int height, bool isChosen) override
    {
        if (isChosen)
        {
            g.setColour(owner_.tokens_.colour("color.state.selected"));
            g.fillRect(0, 0, width, height);
        }
    }

    void paintCell(juce::Graphics& g, int row, int column, int width, int height, bool) override
    {
        const auto& tokens = owner_.tokens_;
        const auto inset = tokens.integer("space.xs");

        if (const auto* sound = owner_.soundAt(row); sound != nullptr)
        {
            const auto* facts = sound->facts.has_value() ? &*sound->facts : nullptr;
            if (column == star)
            {
                const auto marked = owner_.favourites_.count(sound->path) != 0;
                paintStar(g,
                          juce::Rectangle<int>{0, 0, width, height}
                              .withSizeKeepingCentre(tokens.integer("metric.browser.star"),
                                                     tokens.integer("metric.browser.star"))
                              .toFloat(),
                          marked,
                          tokens.colour(marked ? "color.accent.primary" : "color.text.tertiary"));
                return;
            }
            if (column == shape)
            {
                if (facts == nullptr)
                {
                    Skeleton::paintAtRest(
                        g, tokens, juce::Rectangle<int>{0, height / 2, width - inset, 1}.toFloat());
                    return;
                }
                g.setColour(tokens.colour("color.text.tertiary"));
                const auto mid = static_cast<float>(height) * 0.5f;
                const auto high = mid - static_cast<float>(inset) * 0.5f;
                const auto parts = static_cast<int>(facts->shape.size());
                const auto wide = width - inset;
                for (int x = 0; x < wide; ++x)
                {
                    const auto level = facts->shape[static_cast<std::size_t>(x * parts / wide)];
                    const auto half = std::max(0.5f, high * static_cast<float>(level) / 255.0f);
                    g.fillRect(static_cast<float>(x), mid - half, 1.0f, half * 2.0f);
                }
                return;
            }

            juce::String text;
            if (column == name)
                text = owner_.samples_.titleOf(juce::File{juce::String::fromUTF8(sound->path.c_str())});
            else if (facts != nullptr && column == role)
                text = roleText(*facts);
            else if (facts != nullptr && column == pitch)
                text = pitchText(*facts);
            else if (facts != nullptr && column == seconds)
                text = lengthText(facts->seconds);
            else if (facts != nullptr && column == brightness)
                text = brightnessText(*facts);
            else if (facts != nullptr && column == tempo && facts->loop.bpm.has_value())
                text = juce::String(juce::roundToInt(*facts->loop.bpm));

            g.setColour(tokens.colour(column == name ? "color.text.primary" : "color.text.secondary"));
            g.setFont(owner_.lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
            g.drawText(text, inset, 0, width - inset * 2, height, juce::Justification::centredLeft, true);
            return;
        }

        juce::String text;
        const auto at = static_cast<std::size_t>(row);
        if (owner_.place_ == Place::projects && at < owner_.projectRows_.size())
        {
            if (column == name)
                text = owner_.projectRows_[at].getFileNameWithoutExtension();
        }
        else if (at < owner_.pluginRows_.size())
        {
            if (column == name)
                text = utf8(owner_.pluginRows_[at].name);
            else if (column == role)
                text = utf8(effectChoices::nameOf(owner_.plugins_.familyOf(owner_.pluginRows_[at])));
        }
        g.setColour(tokens.colour(column == name ? "color.text.primary" : "color.text.secondary"));
        g.setFont(owner_.lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
        g.drawText(text, inset, 0, width - inset * 2, height, juce::Justification::centredLeft, true);
    }

    void cellClicked(int row, int column, const juce::MouseEvent& event) override
    {
        if (event.mods.isRightButtonDown())
            return;
        if (column == star)
        {
            if (owner_.soundAt(row) != nullptr)
                owner_.toggleFavourite(owner_.fileAt(row));
            return;
        }
        // A second click on the sound chosen plays it again: the first one played
        // it as it chose it.
        if (!justChosen_ && owner_.soundAt(row) != nullptr)
            owner_.hear();
        justChosen_ = false;
    }

    void cellDoubleClicked(int row, int, const juce::MouseEvent&) override { owner_.openProjectRow(row); }

    void selectedRowsChanged(int last) override
    {
        justChosen_ = juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown();
        owner_.rowChosen(last, true);
    }

    void returnKeyPressed(int row) override
    {
        if (owner_.soundAt(row) != nullptr)
            owner_.replaceOnChannel();
        else
            owner_.openProjectRow(row);
    }

    void sortOrderChanged(int column, bool forwards) override
    {
        static const std::map<int, SoundColumn> columns{{name, SoundColumn::name},
                                                        {role, SoundColumn::role},
                                                        {pitch, SoundColumn::pitch},
                                                        {seconds, SoundColumn::seconds},
                                                        {brightness, SoundColumn::brightness},
                                                        {tempo, SoundColumn::tempo}};
        const auto found = columns.find(column);
        owner_.sortColumn_ = found != columns.end() ? found->second : SoundColumn::relevance;
        owner_.sortAscending_ = forwards;
        owner_.ask();
    }

    // A row is taken by the hand: Proof's grab, through DawLookAndFeel::getMouseCursorFor.
    juce::MouseCursor getMouseCursorForRow(int) override { return juce::MouseCursor::DraggingHandCursor; }

    // Dragged exactly as the tree's were: the page it lands on imports it.
    juce::var getDragSourceDescription(const juce::SparseSet<int>& rows) override
    {
        if (rows.isEmpty())
            return {};
        const auto at = static_cast<std::size_t>(rows[0]);
        if (owner_.soundAt(rows[0]) != nullptr)
            return juce::var{"sample:" + owner_.fileAt(rows[0]).getFullPathName()};
        if (owner_.place_ != Place::projects && at < owner_.pluginRows_.size())
            return EffectPickerView::dragDescription(owner_.pluginRows_[at]);
        return {};
    }

    BrowserPanel& owner_;
    Skeleton skeleton_;
    bool justChosen_{false};
};

// The card of the sound chosen: its shape, what is read of it, what to do with it.
class BrowserPanel::Card final : public juce::Component, private juce::Timer
{
public:
    explicit Card(BrowserPanel& owner)
        : owner_(owner)
        , skeleton_(*this, owner.tokens_)
    {
        for (juce::TextButton* button :
             std::initializer_list<juce::TextButton*>{&play_, &tempo_, &tune_, &near_, &replace_})
        {
            button->setWantsKeyboardFocus(false);
            addAndMakeVisible(*button);
        }
        tempo_.setClickingTogglesState(true);
        tune_.setClickingTogglesState(true);
        tempo_.setToggleState(owner_.atTempo_, juce::dontSendNotification);

        tempo_.setTooltip(tr("Joue une boucle au tempo du projet ; posée, elle y reste"));
        tune_.setTooltip(tr("Joue un son accordé en do ; posé, il le reste"));
        near_.setTooltip(tr("Les sons voisins de celui-ci, d'après leurs mesures"));

        play_.onClick = [this]
        {
            if (owner_.samples_.auditionFraction() >= 0.0)
                owner_.samples_.stopAudition();
            else
                owner_.hear();
        };
        tempo_.onClick = [this]
        {
            owner_.atTempo_ = tempo_.getToggleState();
            owner_.updateImportEdit();
            owner_.hear();
        };
        tune_.onClick = [this]
        {
            owner_.inC_ = tune_.getToggleState();
            owner_.updateImportEdit();
            owner_.hear();
        };
        near_.onClick = [this] { owner_.openNear(); };
        replace_.onClick = [this] { owner_.replaceOnChannel(); };
    }

    void update()
    {
        const auto file = owner_.chosen();
        const auto* facts = owner_.chosenFacts();
        const auto sound = facts != nullptr || file != juce::File{};
        const auto loop = facts != nullptr && facts->loop.loop && facts->loop.bpm.has_value();

        play_.setEnabled(sound);
        tempo_.setEnabled(loop);
        tune_.setEnabled(owner_.canTune());
        tempo_.setToggleState(loop && owner_.atTempo_, juce::dontSendNotification);
        tune_.setToggleState(owner_.canTune() && owner_.inC_, juce::dontSendNotification);
        near_.setEnabled(facts != nullptr);
        const auto* channel = owner_.samplerChosen();
        replace_.setEnabled(sound && channel != nullptr);
        replace_.setTooltip(
            channel != nullptr ? tr("Met ce son à la place de celui de « {1} » (Entrée)", utf8(channel->name))
                               : tr("Choisis d'abord un canal sampler dans le rack"));
        quietTicks_ = 0;
        startTimerHz(owner_.tokens_.integer("metric.browser.playheadHz"));
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        const auto& tokens = owner_.tokens_;
        g.setColour(tokens.colour("color.border.hairline"));
        g.fillRect(getLocalBounds().removeFromTop(tokens.integer("stroke.hairline")));

        const auto file = owner_.chosen();
        if (file == juce::File{})
        {
            g.setColour(tokens.colour("color.text.tertiary"));
            g.setFont(owner_.lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
            g.drawText(tr("Clique un son : il joue, et il se lit ici."),
                       textArea_,
                       juce::Justification::topLeft,
                       true);
            return;
        }

        paintWave(g, file);

        auto text = textArea_;
        auto line = text.removeFromTop(tokens.integer("metric.row.small"));
        starArea_ = line.removeFromRight(tokens.integer("metric.browser.star") + tokens.integer("space.xs"));
        const auto marked = owner_.favourites_.count(file.getFullPathName().toStdString()) != 0;
        paintStar(g,
                  starArea_
                      .withSizeKeepingCentre(tokens.integer("metric.browser.star"),
                                             tokens.integer("metric.browser.star"))
                      .toFloat(),
                  marked,
                  tokens.colour(marked ? "color.accent.primary" : "color.text.tertiary"));

        g.setColour(tokens.colour("color.text.primary"));
        g.setFont(owner_.lookAndFeel_.typography().sans("font.size.body", "font.weight.semibold"));
        g.drawText(owner_.samples_.titleOf(file), line, juce::Justification::centredLeft, true);

        g.setColour(tokens.colour("color.text.secondary"));
        g.setFont(owner_.lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
        g.drawText(facts(),
                   text.removeFromTop(tokens.integer("metric.row.small")),
                   juce::Justification::centredLeft,
                   true);
    }

    void resized() override
    {
        const auto& tokens = owner_.tokens_;
        auto area = getLocalBounds().reduced(tokens.integer("space.sm"));
        const auto gap = tokens.integer("space.xs");
        const auto buttons = tokens.integer("metric.browser.cardButton");

        // Wide: the shape on the left, the words and the buttons beside it.
        // Narrow: one above the other.
        if (getWidth() >= tokens.integer("metric.browser.cardWideFrom"))
        {
            waveArea_ = area.removeFromLeft(tokens.integer("metric.browser.cardWave"));
            area.removeFromLeft(tokens.integer("space.sm"));
        }
        else
        {
            waveArea_ = area.removeFromTop(tokens.integer("metric.browser.cardWaveHeight"));
            area.removeFromTop(gap);
        }
        const auto rowOfButtons = [&](std::initializer_list<juce::TextButton*> list)
        {
            auto row = area.removeFromBottom(buttons);
            for (auto* button : list)
            {
                // ▶ an icon, square: its word is for its bubble, not for its width
                button->setBounds(
                    row.removeFromLeft(button == &play_ ? buttons : button->getBestWidthForHeight(buttons)));
                row.removeFromLeft(gap);
            }
        };
        if (area.getWidth() >= tokens.integer("metric.browser.cardOneRowFrom"))
            rowOfButtons({&play_, &tempo_, &tune_, &near_, &replace_});
        else
        {
            rowOfButtons({&near_, &replace_});
            area.removeFromBottom(gap);
            rowOfButtons({&play_, &tempo_, &tune_});
        }
        textArea_ = area;
    }

    void mouseUp(const juce::MouseEvent& event) override
    {
        if (starArea_.contains(event.getPosition()) && owner_.chosen() != juce::File{})
            owner_.toggleFavourite(owner_.chosen());
    }

    [[nodiscard]] static int heightFor(const Tokens& tokens, int width)
    {
        return tokens.integer(width >= tokens.integer("metric.browser.cardWideFrom")
                                  ? "metric.browser.cardHeight"
                                  : "metric.browser.cardTall");
    }

private:
    void timerCallback() override
    {
        // Only the shape moves, and only while a sound plays.
        const auto fraction = owner_.samples_.auditionFraction();
        if (fraction >= 0.0 || shownFraction_ >= 0.0)
            repaint(waveArea_);
        shownFraction_ = fraction;
        play_.setIcon(fraction < 0.0 ? Icon::play : Icon::stop);
        quietTicks_ = fraction < 0.0 ? quietTicks_ + 1 : 0;
        if (quietTicks_ >= owner_.tokens_.integer("metric.browser.playheadHz"))
            stopTimer();
    }

    void paintWave(juce::Graphics& g, const juce::File& file)
    {
        const auto& tokens = owner_.tokens_;
        const auto peaks = owner_.samples_.waveformOf(file);
        if (peaks == nullptr)
        {
            skeleton_.paintBar(g, waveArea_);
            return;
        }
        const auto fraction = owner_.samples_.auditionFraction();
        const auto columns = peaks->columns(0.0, peaks->seconds, waveArea_.getWidth());
        const auto mid = static_cast<float>(waveArea_.getCentreY());
        const auto half = static_cast<float>(waveArea_.getHeight()) * 0.5f;
        for (std::size_t x = 0; x < columns.size(); ++x)
        {
            const auto heard =
                fraction >= 0.0 && static_cast<double>(x) < fraction * static_cast<double>(columns.size());
            g.setColour(tokens.colour(heard ? "color.accent.primary" : "color.text.tertiary"));
            const auto top = mid - std::max(0.5f, columns[x].maximum * half);
            const auto bottom = mid - std::min(-0.5f, columns[x].minimum * half);
            g.fillRect(static_cast<float>(waveArea_.getX()) + static_cast<float>(x), top, 1.0f, bottom - top);
        }
    }

    [[nodiscard]] juce::String facts() const
    {
        const auto* read = owner_.chosenFacts();
        if (read == nullptr)
            return tr("pas encore mesuré");

        juce::StringArray said;
        said.add(lengthText(read->seconds));
        if (read->loop.loop)
        {
            if (read->loop.bpm.has_value())
            {
                const auto bars = juce::roundToInt(read->seconds * *read->loop.bpm / 240.0);
                said.add(tr("{1}{1<2| mesure| mesures}", bars));
                said.add(juce::String(juce::roundToInt(*read->loop.bpm)) + " BPM");
            }
            else
                said.add(tr("tempo non lu"));
            if (read->loop.key.has_value())
                said.add(keyText(*read->loop.key, false));
        }
        else
        {
            if (read->role.has_value())
                said.add(utf8(domain::kit::nameOf(*read->role)));
            if (read->features.pitched)
                said.add(utf8(describePitch(read->features.pitchClass, read->features.cents)));
            else if (read->role == domain::kit::Role::kick && read->features.lowPeakHz > 0.0)
                said.add(pitchText(*read));
            said.add(brightnessText(*read));
        }
        return said.joinIntoString(juce::String::fromUTF8(u8" · "));
    }

    BrowserPanel& owner_;
    Skeleton skeleton_;
    GlyphButton play_{owner_.tokens_, Icon::play, tr("Écouter")};
    juce::TextButton tempo_{tr("Au tempo")};
    juce::TextButton tune_{tr("En do")};
    juce::TextButton near_{tr("Proches")};
    juce::TextButton replace_{tr("Remplacer")};
    juce::Rectangle<int> waveArea_;
    juce::Rectangle<int> textArea_;
    juce::Rectangle<int> starArea_;
    double shownFraction_{-1.0};
    int quietTicks_{0};
};

// A place on the left. A folder lists its children the first time it opens, from
// the list the host built: the disk is never asked here.
class BrowserPanel::RailItem final : public juce::TreeViewItem
{
public:
    RailItem(BrowserPanel& owner, Place kind, juce::String title, juce::File folder, int count, bool root)
        : owner_(owner)
        , kind_(kind)
        , title_(std::move(title))
        , folder_(std::move(folder))
        , count_(count)
        , root_(root)
    {
    }

    bool mightContainSubItems() override
    {
        // « Mes dossiers » closes like the folders it holds.
        if (kind_ == Place::all)
            return getNumSubItems() > 0;
        return kind_ == Place::folder &&
               owner_.childrenOf_.count(folder_.getFullPathName().toStdString()) != 0;
    }

    juce::String getUniqueName() const override
    {
        return juce::String(static_cast<int>(kind_)) + ":" + title_ + ":" + folder_.getFullPathName();
    }

    void itemOpennessChanged(bool isNowOpen) override
    {
        if (!isNowOpen || getNumSubItems() > 0 || kind_ != Place::folder)
            return;
        const auto found = owner_.childrenOf_.find(folder_.getFullPathName().toStdString());
        if (found == owner_.childrenOf_.end())
            return;
        for (const auto& child : found->second)
        {
            const auto file = juce::File{juce::String::fromUTF8(child.c_str())};
            const auto counted = owner_.shownFolders_->find(child);
            addSubItem(new RailItem(owner_,
                                    Place::folder,
                                    file.getFileName(),
                                    file,
                                    counted != owner_.shownFolders_->end() ? counted->second : 0,
                                    false));
        }
    }

    void itemSelectionChanged(bool isNowSelected) override
    {
        if (isNowSelected)
            owner_.place(kind_, folder_);
    }

    void paintItem(juce::Graphics& g, int width, int height) override
    {
        const auto& tokens = owner_.tokens_;
        if (isSelected())
        {
            g.setColour(tokens.colour("color.state.selected"));
            g.fillRect(0, 0, width, height);
        }

        auto area = juce::Rectangle<int>{0, 0, width, height}.reduced(tokens.integer("space.xxs"), 0);
        if (kind_ == Place::favourites)
        {
            paintStar(g,
                      area.removeFromLeft(tokens.integer("metric.browser.star"))
                          .withSizeKeepingCentre(tokens.integer("metric.browser.star"),
                                                 tokens.integer("metric.browser.star"))
                          .toFloat(),
                      true,
                      tokens.colour("color.accent.primary"));
            area.removeFromLeft(tokens.integer("space.xs"));
        }
        const auto shownCount =
            kind_ == Place::favourites ? static_cast<int>(owner_.favourites_.size()) : count_;
        if (shownCount > 0)
        {
            g.setColour(tokens.colour("color.text.tertiary"));
            g.setFont(owner_.lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
            const juce::String said{shownCount};
            g.drawText(said,
                       area.removeFromRight(tokens.integer("metric.browser.railCount")),
                       juce::Justification::centredRight,
                       false);
        }
        g.setColour(tokens.colour(getParentItem() == getOwnerView()->getRootItem() ? "color.text.primary"
                                                                                   : "color.text.secondary"));
        g.setFont(getParentItem() == getOwnerView()->getRootItem()
                      ? owner_.lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold")
                      : owner_.lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
        g.drawText(title_, area, juce::Justification::centredLeft, true);
    }

    // The click already opened or closed the folder: a double click would undo it.
    void itemDoubleClicked(const juce::MouseEvent&) override {}

    void itemClicked(const juce::MouseEvent& event) override
    {
        if (!event.mods.isRightButtonDown())
        {
            // A click on what is already shown shows it again after a search.
            if (isSelected())
                owner_.place(kind_, folder_);
            if (mightContainSubItems())
                setOpen(!isOpen());
            return;
        }
        if (!root_)
            return;

        juce::PopupMenu menu;
        menu.addItem(1, tr("Retirer ce dossier du navigateur"));
        auto* owner = &owner_;
        const auto folder = folder_;
        menu.showMenuAsync(juce::PopupMenu::Options{},
                           [owner, folder](int chosen)
                           {
                               if (chosen != 1)
                                   return;
                               owner->samples_.removeFolder(folder);
                               owner->refresh();
                           });
    }

    [[nodiscard]] const juce::File& folder() const noexcept { return folder_; }
    [[nodiscard]] Place kind() const noexcept { return kind_; }

private:
    BrowserPanel& owner_;
    Place kind_;
    juce::String title_;
    juce::File folder_;
    int count_{0};
    bool root_{false};
};

// The invisible root: one child per place.
class BrowserPanel::RootItem final : public juce::TreeViewItem
{
public:
    bool mightContainSubItems() override { return true; }
    void paintItem(juce::Graphics&, int, int) override {}
};

BrowserPanel::BrowserPanel(const PanelContext& context)
    : tokens_(context.tokens)
    , lookAndFeel_(context.lookAndFeel)
    , bus_(context.bus)
    , state_(context.state)
    , selection_(context.selection)
    , clock_(context.clock)
    , samples_(context.samples)
    , plugins_(context.plugins)
    , kit_(context.kit)
{
    titled_ = context.titled;
    setLookAndFeel(&lookAndFeel_);
    setOpaque(true); // paint() fills the whole rectangle: what is behind is never painted

    rail_.setRootItemVisible(false);
    rail_.setDefaultOpenness(false);
    rail_.setIndentSize(tokens_.integer("space.md"));
    addAndMakeVisible(rail_);

    addFolder_.setWantsKeyboardFocus(false);
    addFolder_.onClick = [this] { chooseFolder(); };
    addAndMakeVisible(addFolder_);

    search_.setMultiLine(false);
    search_.setReturnKeyStartsNewLine(false);
    lookAndFeel_.styleField(search_, tr("Chercher : kick sombre court, boucle 140…"));
    search_.onTextChange = [this]
    {
        // A search that starts lists the folders again: files copied into a pack
        // since the last listing are found once it comes back.
        const auto searching = search_.getText().trim().isNotEmpty();
        if (searching && !wasSearching_)
            samples_.indexSamples();
        wasSearching_ = searching;
        nearSaid_.clear();
        ask();
    };
    search_.onEscapeKey = [this] { stopOrBack(); };
    search_.addKeyListener(this);
    addAndMakeVisible(search_);

    const auto addChip = [this](Chip chip, const juce::String& label)
    {
        auto button = std::make_unique<juce::TextButton>(label);
        button->setWantsKeyboardFocus(false);
        button->onClick = [this, chip] { openChip(chip); };
        addAndMakeVisible(*button);
        chips_.emplace(chip, std::move(button));
    };
    addChip(Chip::role, tr("Rôle"));
    addChip(Chip::pitch, tr("Hauteur"));
    addChip(Chip::length, tr("Durée"));
    addChip(Chip::brightness, tr("Brillance"));
    addChip(Chip::tempo, tr("Tempo"));
    addChip(Chip::loop, tr("Boucle"));

    headerLook_ = std::make_unique<HeaderLook>(tokens_, lookAndFeel_);
    table_ = std::make_unique<Table>(*this);
    middleDrag_ = std::make_unique<MiddleDragScroll>(*table_->getViewport());
    table_->setRowHeight(tokens_.integer("metric.row.medium"));
    table_->setHeaderHeight(tokens_.integer("metric.row.small"));
    table_->setOutlineThickness(0);
    table_->setColour(juce::ListBox::backgroundColourId, tokens_.colour("color.surface.panel"));
    table_->setWantsKeyboardFocus(true);
    auto& header = table_->getHeader();
    header.setLookAndFeel(headerLook_.get());
    const auto fixed = juce::TableHeaderComponent::visible;
    const auto sortable = fixed | juce::TableHeaderComponent::sortable;
    header.addColumn({}, star, tokens_.integer("metric.browser.columnStar"), 1, -1, fixed);
    header.addColumn(tr("Onde"), shape, tokens_.integer("metric.browser.columnShape"), 1, -1, fixed);
    header.addColumn(tr("Nom"), name, tokens_.integer("metric.browser.columnNameLeast"), 1, -1, sortable);
    header.addColumn(tr("Rôle"), role, tokens_.integer("metric.browser.columnRole"), 1, -1, sortable);
    header.addColumn(tr("Hauteur"), pitch, tokens_.integer("metric.browser.columnPitch"), 1, -1, sortable);
    header.addColumn(tr("Durée"), seconds, tokens_.integer("metric.browser.columnSeconds"), 1, -1, sortable);
    header.addColumn(
        tr("Brillance"), brightness, tokens_.integer("metric.browser.columnBrightness"), 1, -1, sortable);
    header.addColumn(tr("Tempo"), tempo, tokens_.integer("metric.browser.columnTempo"), 1, -1, sortable);
    addAndMakeVisible(*table_);

    card_ = std::make_unique<Card>(*this);
    addAndMakeVisible(*card_);

    samples_.addChangeListener(this);
    kit_.addChangeListener(this);
    selection_.addChangeListener(this);
    favourites_ = samples_.favourites();
    refresh();
    card_->update();
}

BrowserPanel::~BrowserPanel()
{
    selection_.removeChangeListener(this);
    kit_.removeChangeListener(this);
    samples_.removeChangeListener(this);
    search_.removeKeyListener(this);
    searching_.removeAllJobs(true, 2000);
    table_->getHeader().setLookAndFeel(nullptr);
    // The table before the card, its selection change unheard: letting go of its model told one, which
    // updated a card already freed (at the close, under the debug heap).
    restoring_ = true;
    middleDrag_.reset();
    table_.reset();
    rail_.setRootItem(nullptr);
    setLookAndFeel(nullptr);
}

void BrowserPanel::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    if (source == &kit_)
    {
        updateStatus();
        return;
    }
    if (source == &selection_)
    {
        card_->update();
        return;
    }

    // A listing came back, with what is measured so far: the places and the table
    // read the new one. A waveform ready or a favourite marked changes nothing there.
    const auto marked = samples_.favourites();
    const auto markedChanged = marked != favourites_;
    favourites_ = marked;
    if (samples_.searchFolders() != shownFolders_ &&
        (samples_.searchFolders() == nullptr || shownFolders_ == nullptr ||
         *samples_.searchFolders() != *shownFolders_))
        refresh();
    else if (samples_.searchIndex() != searched_ || (markedChanged && place_ == Place::favourites))
        ask();
    if (markedChanged)
    {
        table_->repaint();
        rail_.repaint();
    }
    card_->update();
}

bool BrowserPanel::keyPressed(const juce::KeyPress& key, juce::Component* origin)
{
    // From the search, down goes to the first sound, and plays it.
    if (origin == &search_ &&
        (key.isKeyCode(juce::KeyPress::downKey) || key.isKeyCode(juce::KeyPress::returnKey)))
    {
        table_->grabKeyboardFocus();
        if (rowCount() > 0)
            table_->selectRow(0);
        return true;
    }
    return false;
}

bool BrowserPanel::keyPressed(const juce::KeyPress& key)
{
    if (key.isKeyCode(juce::KeyPress::escapeKey))
    {
        stopOrBack();
        return true;
    }
    return false;
}

void BrowserPanel::stopOrBack()
{
    if (samples_.auditionFraction() >= 0.0)
    {
        samples_.stopAudition();
        return;
    }
    if (nearSaid_.isNotEmpty())
    {
        nearSaid_.clear();
        ask();
        return;
    }
    search_.clear();
}

void BrowserPanel::place(Place kind, const juce::File& folder)
{
    place_ = kind;
    placeFolder_ = folder;
    nearSaid_.clear();
    if (search_.getText().isNotEmpty())
        search_.setText({}, juce::dontSendNotification);
    wasSearching_ = false;
    ask();
}

void BrowserPanel::ask()
{
    const HoldTimer hold{longestHoldMs_};
    askedAtMs_ = juce::Time::getMillisecondCounterHiRes();
    const auto text = search_.getText().trim();
    auto query = readQuery(text.toStdString());

    chips_[Chip::role]->setToggleState(!query.roles.empty(), juce::dontSendNotification);
    chips_[Chip::pitch]->setToggleState(query.pitchClass.has_value(), juce::dontSendNotification);
    chips_[Chip::length]->setToggleState(query.length != 0, juce::dontSendNotification);
    chips_[Chip::brightness]->setToggleState(query.bright != 0, juce::dontSendNotification);
    chips_[Chip::tempo]->setToggleState(query.bpm.has_value(), juce::dontSendNotification);
    chips_[Chip::loop]->setToggleState(query.loop, juce::dontSendNotification);

    const auto typed = !query.empty();
    if (!typed && (place_ == Place::instruments || place_ == Place::effects || place_ == Place::projects))
    {
        showOthers();
        return;
    }

    pluginRows_.clear();
    projectRows_.clear();
    const auto entries = samples_.searchIndex();
    const auto asked = ++asked_;
    if (entries == nullptr)
    {
        show(asked, nullptr, std::make_shared<std::vector<std::size_t>>(), 0.0);
        return;
    }

    // A search reaches every folder; what a place keeps counts when nothing is typed.
    std::function<bool(const SearchEntry&)> within;
    if (!typed && place_ == Place::folder)
    {
        within = [prefix = placeFolder_.getFullPathName().toStdString() +
                           juce::String{juce::File::getSeparatorString()}.toStdString()](
                     const SearchEntry& entry) { return entry.path.starts_with(prefix); };
    }
    else if (!typed && place_ == Place::favourites)
    {
        within = [marked = favourites_](const SearchEntry& entry) { return marked.count(entry.path) != 0; };
    }
    else if (samples_.proofSounds() != juce::File{})
    {
        // Proof's sounds are a place of their own: they answer no search and no
        // « every folder », or the person's library would hide among them.
        within = [prefix = samples_.proofSounds().getFullPathName().toStdString()](const SearchEntry& entry)
        { return !entry.path.starts_with(prefix); };
    }

    searching_.removeAllJobs(false, 0);
    searching_.addJob(
        [safe = juce::Component::SafePointer<BrowserPanel>(this),
         asked,
         entries,
         query = std::move(query),
         within = std::move(within),
         column = sortColumn_,
         ascending = sortAscending_]
        {
            const auto started = juce::Time::getMillisecondCounterHiRes();
            auto found = std::make_shared<std::vector<std::size_t>>(searchSounds(*entries, query, within));
            sortSounds(*entries, *found, column, ascending);
            const auto milliseconds = juce::Time::getMillisecondCounterHiRes() - started;
            juce::MessageManager::callAsync(
                [safe, asked, entries, found, milliseconds]
                {
                    if (safe != nullptr)
                        safe->show(asked, entries, found, milliseconds);
                });
        });
}

void BrowserPanel::show(std::uint64_t asked,
                        std::shared_ptr<const std::vector<SearchEntry>> entries,
                        std::shared_ptr<std::vector<std::size_t>> found,
                        double milliseconds)
{
    // Typed on since: the next answer is on its way.
    if (asked != asked_)
        return;

    const auto chosenPath = chosen_.has_value() && searched_ != nullptr && *chosen_ < searched_->size()
                                ? (*searched_)[*chosen_].path
                                : std::string{};

    const HoldTimer hold{longestHoldMs_};
    const juce::ScopedValueSetter<bool> quiet{restoring_, true};
    lastSearchMs_ = milliseconds;
    lastAnswerMs_ = juce::Time::getMillisecondCounterHiRes() - askedAtMs_;
    // The index this one replaces, if nothing else holds it, is freed on the search's
    // thread: 44 000 sounds take 20 ms to free, a frame of the screen and more.
    if (searched_ != nullptr && searched_ != entries)
        searching_.addJob([old = std::move(searched_)]() mutable { old.reset(); });
    searched_ = std::move(entries);
    sounds_ = std::move(*found);
    chosen_.reset();

    table_->updateContent();

    // The sound chosen stays chosen, wherever it now is; it does not play again.
    auto row = -1;
    if (!chosenPath.empty() && searched_ != nullptr)
    {
        for (std::size_t at = 0; at < searched_->size() && !chosen_.has_value(); ++at)
            if ((*searched_)[at].path == chosenPath)
                chosen_ = at;
        if (chosen_.has_value())
            if (const auto where = std::find(sounds_.begin(), sounds_.end(), *chosen_);
                where != sounds_.end())
                row = static_cast<int>(where - sounds_.begin());
    }
    if (row >= 0)
        table_->selectRow(row, true, true);
    else
        table_->deselectAllRows();
    table_->repaint();
    updateStatus();
    card_->update();
}

void BrowserPanel::showOthers()
{
    const juce::ScopedValueSetter<bool> quiet{restoring_, true};
    ++asked_;
    sounds_.clear();
    pluginRows_.clear();
    projectRows_.clear();

    if (place_ == Place::projects)
    {
        projectRows_ = samples_.projects();
    }
    else
    {
        for (const auto& ref : plugins_.available())
            if (plugins_.isInstalled(ref) && plugins_.isInstrument(ref) == (place_ == Place::instruments))
                pluginRows_.push_back(ref);
        std::sort(pluginRows_.begin(),
                  pluginRows_.end(),
                  [](const domain::PluginRef& lhs, const domain::PluginRef& rhs)
                  { return lhs.name < rhs.name; });
    }
    table_->updateContent();
    table_->deselectAllRows();
    table_->repaint();
    updateStatus();
    card_->update();
}

int BrowserPanel::rowCount() const noexcept
{
    if (!projectRows_.empty())
        return static_cast<int>(projectRows_.size());
    if (!pluginRows_.empty())
        return static_cast<int>(pluginRows_.size());
    return static_cast<int>(sounds_.size());
}

const SearchEntry* BrowserPanel::soundAt(int row) const
{
    if (row < 0 || searched_ == nullptr || static_cast<std::size_t>(row) >= sounds_.size())
        return nullptr;
    return &(*searched_)[sounds_[static_cast<std::size_t>(row)]];
}

juce::File BrowserPanel::fileAt(int row) const
{
    if (const auto* sound = soundAt(row); sound != nullptr)
        return juce::File{juce::String::fromUTF8(sound->path.c_str())};
    if (row >= 0 && static_cast<std::size_t>(row) < projectRows_.size())
        return projectRows_[static_cast<std::size_t>(row)];
    return {};
}

juce::File BrowserPanel::chosen() const
{
    if (chosen_.has_value() && searched_ != nullptr && *chosen_ < searched_->size())
        return juce::File{juce::String::fromUTF8((*searched_)[*chosen_].path.c_str())};
    return {};
}

const SoundFacts* BrowserPanel::chosenFacts() const
{
    if (!chosen_.has_value() || searched_ == nullptr || *chosen_ >= searched_->size())
        return nullptr;
    const auto& facts = (*searched_)[*chosen_].facts;
    return facts.has_value() ? &*facts : nullptr;
}

void BrowserPanel::rowChosen(int row, bool heard)
{
    if (restoring_)
        return;
    if (row < 0 || soundAt(row) == nullptr)
    {
        chosen_.reset();
        card_->update();
        return;
    }
    chosen_ = sounds_[static_cast<std::size_t>(row)];
    updateImportEdit();
    if (heard)
        hear();
    card_->update();
}

double BrowserPanel::projectBpm() const
{
    return state_.tempoAt(clock_.positionBeats());
}

std::optional<double> BrowserPanel::foldedSampleBpm() const
{
    const auto* facts = chosenFacts();
    if (facts == nullptr || !facts->loop.loop || !facts->loop.bpm.has_value() || !atTempo_)
        return std::nullopt;
    return foldedBpm(*facts->loop.bpm, projectBpm());
}

bool BrowserPanel::canTune() const
{
    const auto* facts = chosenFacts();
    return facts != nullptr && !facts->loop.loop && facts->features.pitched;
}

void BrowserPanel::hear()
{
    const auto file = chosen();
    if (file == juce::File{})
        return;

    SampleHost::Hearing hearing;
    const auto bpm = projectBpm();
    if (const auto own = foldedSampleBpm(); own.has_value())
    {
        hearing.speed = bpm / *own;
        // Beside a song that plays, from its next beat.
        if (clock_.isPlaying())
        {
            const auto beats = clock_.positionBeats();
            hearing.afterSeconds = (std::ceil(beats) - beats) * 60.0 / bpm;
        }
    }
    if (inC_ && canTune())
        if (const auto tuned = tuningOf(chosenFacts()->features, {}, bpm, 0); tuned.proposed.has_value())
            hearing.cents = tuned.proposed->pitchCents;

    samples_.audition(file, hearing);
    card_->update();
}

void BrowserPanel::updateImportEdit()
{
    const auto file = chosen();
    if (file == juce::File{})
        return;

    domain::sample::SampleEdit edit;
    if (const auto own = foldedSampleBpm(); own.has_value())
    {
        edit.stretch = domain::sample::SampleEdit::Stretch::tempo;
        edit.sampleBpm = *own;
        edit.resample = false;
    }
    if (inC_ && canTune())
        if (const auto tuned = tuningOf(chosenFacts()->features, {}, projectBpm(), 0);
            tuned.proposed.has_value())
            edit.pitchCents = tuned.proposed->pitchCents;
    samples_.editOnImport(file, edit);
}

const domain::Track* BrowserPanel::samplerChosen() const
{
    const auto* track = state_.findTrack(selection_.track());
    return track != nullptr && track->sample.has_value() ? track : nullptr;
}

void BrowserPanel::replaceOnChannel()
{
    const auto* track = samplerChosen();
    const auto file = chosen();
    if (track == nullptr || file == juce::File{})
        return;
    auto sample = samples_.import(file);
    if (!sample)
        return;
    // One command as before when the channel keeps its name; with its rename, one entry all the same.
    auto commands = newProject::sampleOn(*track, sample.value());
    if (commands.size() == 1)
        static_cast<void>(bus_.execute(std::move(commands.front())));
    else
        static_cast<void>(bus_.executeGroup(
            std::move(commands), domain::GroupOptions{tr("changer le son : {1}", sample.value().name)}));
}

void BrowserPanel::sendNeighbour(int step)
{
    const auto* track = samplerChosen();
    const auto row = table_->getSelectedRow() + step;
    if (track == nullptr || soundAt(row) == nullptr)
        return;
    const auto channel = track->id;

    table_->selectRow(row, false, true);
    // selectRow told rowChosen, which plays the sound: with the song playing the
    // channel is what is heard.
    if (clock_.isPlaying())
        samples_.stopAudition();

    auto sample = samples_.import(fileAt(row));
    if (!sample)
        return;

    // The whole walk is one entry of the history: the last step is undone before
    // the next one, while it is still on top and nothing was undone after it.
    if (sentGroup_.has_value() && sentChannel_ == channel && bus_.undoGroup() == sentGroup_ &&
        !bus_.canRedo())
        static_cast<void>(bus_.undo());
    // Read again: the undo above gave the channel back the name and the sound it had.
    const auto* now = state_.findTrack(channel);
    if (now == nullptr)
        return;
    auto commands = newProject::sampleOn(*now, sample.value());
    domain::GroupOptions group{};
    group.label = tr("changer le son : {1}", sample.value().name);
    if (bus_.executeGroup(std::move(commands), group).ok())
    {
        sentGroup_ = bus_.undoGroup();
        sentChannel_ = channel;
    }
}

void BrowserPanel::openProjectRow(int row)
{
    if (place_ == Place::projects && row >= 0 && static_cast<std::size_t>(row) < projectRows_.size())
        samples_.openProject(projectRows_[static_cast<std::size_t>(row)]);
}

void BrowserPanel::toggleFavourite(const juce::File& file)
{
    samples_.setFavourite(file, favourites_.count(file.getFullPathName().toStdString()) == 0);
}

void BrowserPanel::writeWord(Chip chip, const juce::String& word)
{
    // The words of that family out, this one in: the field stays the one truth.
    juce::StringArray words;
    words.addTokens(search_.getText().trim(), " ", "");
    words.removeEmptyStrings();
    const auto& family = wordsOf(static_cast<int>(chip));
    juce::StringArray kept;
    for (int at = 0; at < words.size(); ++at)
    {
        const auto said = words[at].toLowerCase();
        // On a French screen the English words are those of a pack's name (readQuery).
        if (language() == Language::french &&
            juce::StringArray{"short", "dark", "bright", "open", "hi-hat", "in"}.contains(said))
        {
            kept.add(words[at]);
            continue;
        }
        if (chip == Chip::pitch && (said == "en" || said == "in"))
        {
            ++at;
            continue;
        }
        if (chip == Chip::pitch && said.endsWithChar('#'))
            continue;
        if (chip == Chip::tempo && said.containsOnly("0123456789") && said != "808")
            continue;
        if (family.contains(said))
            continue;
        kept.add(words[at]);
    }
    if (word.isNotEmpty())
        kept.add(word);
    search_.setText(kept.joinIntoString(" "), true);
}

void BrowserPanel::openChip(Chip chip)
{
    juce::PopupMenu menu;
    std::vector<juce::String> words;
    const auto add = [&](const juce::String& label, const juce::String& word)
    {
        words.push_back(word);
        menu.addItem(static_cast<int>(words.size()), label);
    };

    if (chip == Chip::loop)
    {
        writeWord(chip,
                  chips_[chip]->getToggleState() ? juce::String{} : juce::String{tr("boucle##recherche")});
        return;
    }
    if (chip == Chip::role)
    {
        add("Kick", "kick");
        add("Snare", "snare");
        add("Clap", "clap");
        add(tr("Charley"), tr("charley##recherche"));
        add(tr("Charley ouvert"), tr("charley ouvert##recherche"));
        add("808", "808");
        add("Perc", "perc");
    }
    else if (chip == Chip::pitch)
    {
        for (int note = 0; note < 12; ++note)
        {
            const auto said = utf8(domain::kit::noteName(note));
            add(said, tr("en {1}", said));
        }
    }
    else if (chip == Chip::length)
    {
        add(tr("Court"), tr("court##recherche"));
        add(tr("Long"), "long");
    }
    else if (chip == Chip::brightness)
    {
        add(tr("Sombre"), tr("sombre##recherche"));
        add(tr("Clair"), tr("clair##recherche"));
    }
    else if (chip == Chip::tempo)
    {
        const auto bpm = juce::roundToInt(projectBpm());
        add(tr("{1} (le projet)", bpm), juce::String(bpm));

        // The tempos the library has, the most frequent first.
        std::map<int, int> count;
        if (searched_ != nullptr)
            for (const auto& entry : *searched_)
                if (entry.facts.has_value() && entry.facts->loop.bpm.has_value())
                    ++count[juce::roundToInt(*entry.facts->loop.bpm)];
        std::vector<std::pair<int, int>> ranked(count.begin(), count.end());
        std::sort(ranked.begin(),
                  ranked.end(),
                  [](const auto& lhs, const auto& rhs) { return lhs.second > rhs.second; });
        for (std::size_t at = 0; at < ranked.size() && at < 12; ++at)
            if (ranked[at].first != bpm)
                add(juce::String(ranked[at].first), juce::String(ranked[at].first));
    }
    if (chips_[chip]->getToggleState())
    {
        menu.addSeparator();
        add(tr("Retirer ce filtre"), {});
    }

    menu.showMenuAsync(juce::PopupMenu::Options{}.withTargetComponent(*chips_[chip]),
                       [safe = juce::Component::SafePointer<BrowserPanel>(this), chip, words](int picked)
                       {
                           if (safe != nullptr && picked > 0)
                               safe->writeWord(chip, words[static_cast<std::size_t>(picked - 1)]);
                       });
}

void BrowserPanel::openNear()
{
    using domain::kit::Word;
    static const std::array<Word, 7> words{
        Word::alike, Word::brighter, Word::darker, Word::shorter, Word::longer, Word::lower, Word::higher};
    juce::PopupMenu menu;
    for (std::size_t at = 0; at < words.size(); ++at)
        menu.addItem(static_cast<int>(at) + 1, utf8(domain::kit::nameOf(words[at])));
    menu.showMenuAsync(juce::PopupMenu::Options{}.withTargetComponent(*card_),
                       [safe = juce::Component::SafePointer<BrowserPanel>(this)](int picked)
                       {
                           if (safe != nullptr && picked > 0)
                               safe->showNear(words[static_cast<std::size_t>(picked - 1)]);
                       });
}

void BrowserPanel::showNear(domain::kit::Word word)
{
    const HoldTimer hold{longestHoldMs_};
    const auto* chosen = chosenFacts();
    if (chosen == nullptr || searched_ == nullptr || !chosen_.has_value())
        return;
    const auto sound = (*searched_)[*chosen_].path;

    // On the search's thread: through 44 000 sounds, 57 to 71 ms held the screen. The answer
    // comes back by the same ticket as a search: typed on since, or the index built again, it is dropped.
    const auto asked = ++asked_;
    searching_.addJob(
        [safe = juce::Component::SafePointer<BrowserPanel>(this),
         asked,
         word,
         facts = *chosen,
         entries = searched_,
         sound]
        {
            // Without a role: every sound of its kind, a loop with the loops, by the measures alone.
            const auto counts = [&facts](const SoundFacts& other)
            { return facts.role.has_value() ? other.role.has_value() : other.loop.loop == facts.loop.loop; };
            std::vector<domain::kit::Sample> library;
            std::unordered_map<std::string, std::size_t> rowOf;
            for (std::size_t at = 0; at < entries->size(); ++at)
            {
                const auto& entry = (*entries)[at];
                if (!entry.facts.has_value() || !counts(*entry.facts))
                    continue;
                library.push_back(
                    {entry.path, entry.facts->role.value_or(domain::kit::Role::kick), entry.facts->features});
                rowOf.emplace(entry.path, at);
            }
            auto answer = domain::kit::replacements(facts.features, facts.role, library, {word});
            auto rows = std::make_shared<std::vector<std::size_t>>();
            for (const auto& proposal : answer.proposals)
                if (const auto found = rowOf.find(proposal.path); found != rowOf.end())
                    rows->push_back(found->second);
            const auto said =
                answer.proposals.empty()
                    ? utf8(answer.said)
                    : utf8(domain::kit::nameOf(word)) +
                          (word == domain::kit::Word::alike ? juce::String{} : tr(" que ce son")) +
                          (facts.role.has_value() ? juce::String{} : tr(", tous rôles")) +
                          juce::String{tr(" · Échap revient")};
            juce::MessageManager::callAsync(
                [safe, asked, entries, rows, said, sound]
                {
                    // Typed on since, the index built again, or another sound chosen: not for it.
                    if (safe != nullptr && asked == safe->asked_ && entries == safe->searched_ &&
                        safe->chosen_.has_value() && (*entries)[*safe->chosen_].path == sound)
                        safe->showNearRows(std::move(*rows), said);
                });
        });
}

void BrowserPanel::showNearRows(std::vector<std::size_t> rows, const juce::String& said)
{
    const HoldTimer hold{longestHoldMs_};
    const juce::ScopedValueSetter<bool> quiet{restoring_, true};
    nearSaid_ = said;
    sounds_ = std::move(rows);
    table_->updateContent();
    table_->deselectAllRows();
    table_->repaint();
    updateStatus();
}

void BrowserPanel::updateStatus()
{
    juce::StringArray said;
    if (nearSaid_.isNotEmpty())
        said.add(nearSaid_);
    else if (place_ == Place::instruments || place_ == Place::effects)
        said.add(tr("{1}{1<2| plugin| plugins}", rowCount()));
    else if (place_ == Place::projects)
        said.add(tr("{1}{1<2| projet| projets}", rowCount()));
    else if (samples_.searchIndex() != nullptr)
        said.add(tr("{1}{1<2| son| sons}", rowCount()));

    if (kit_.stage() == KitHost::Stage::indexing)
    {
        const auto [done, total] = kit_.indexCount();
        said.add(tr("Tes sons se mesurent : {1} sur {2}",
                    static_cast<juce::int64>(done),
                    static_cast<juce::int64>(total)));
    }
    const auto text = said.joinIntoString(juce::String::fromUTF8(u8" · "));
    if (text != status_)
    {
        status_ = text;
        repaint(statusArea_);
    }
}

juce::Component* BrowserPanel::resultRow(int row)
{
    // The row as the mouse finds it: getComponentForRowNumber() only answers
    // for a row drawn by a custom component, and these are painted.
    if (row < 0 || row >= rowCount())
        return nullptr;
    return table_->getComponentAt(table_->getRowPosition(row, true).getCentre());
}

juce::TableListBox& BrowserPanel::table()
{
    return *table_;
}

bool BrowserPanel::selectSound(const juce::File& file)
{
    const auto entries = samples_.searchIndex();
    if (entries == nullptr)
        return false;

    place_ = Place::folder;
    placeFolder_ = file.getParentDirectory();
    nearSaid_.clear();
    search_.setText({}, juce::dontSendNotification);
    wasSearching_ = false;
    const auto prefix = placeFolder_.getFullPathName().toStdString();
    auto found = std::make_shared<std::vector<std::size_t>>(searchSounds(
        *entries, {}, [&prefix](const SearchEntry& entry) { return entry.path.starts_with(prefix); }));
    sortSounds(*entries, *found, sortColumn_, sortAscending_);
    pluginRows_.clear();
    projectRows_.clear();
    show(++asked_, entries, found, 0.0);

    auto row = -1;
    for (int at = 0; at < rowCount() && row < 0; ++at)
        if (fileAt(at) == file)
            row = at;
    if (row < 0)
        return false;

    const auto same = table_->getSelectedRow() == row;
    table_->selectRow(row);
    if (same)
        hear();
    return true;
}

juce::var BrowserPanel::dragOf(int row)
{
    juce::SparseSet<int> rows;
    rows.addRange({row, row + 1});
    return table_->dragOf(rows);
}

bool BrowserPanel::chipLit(int chip) const
{
    const auto found = chips_.find(static_cast<Chip>(chip));
    return found != chips_.end() && found->second->getToggleState();
}

std::vector<juce::File> BrowserPanel::results() const
{
    std::vector<juce::File> files;
    files.reserve(sounds_.size());
    for (int row = 0; row < static_cast<int>(sounds_.size()); ++row)
        files.push_back(fileAt(row));
    return files;
}

int BrowserPanel::rowNamed(const juce::String& shown) const
{
    for (int row = 0; row < rowCount(); ++row)
    {
        const auto at = static_cast<std::size_t>(row);
        if (at < pluginRows_.size() && utf8(pluginRows_[at].name) == shown)
            return row;
        if (samples_.titleOf(fileAt(row)) == shown)
            return row;
    }
    return -1;
}

bool BrowserPanel::showFolder(const juce::File& folder)
{
    if (shownFolders_ == nullptr || shownFolders_->count(folder.getFullPathName().toStdString()) == 0)
        return false;
    place(Place::folder, folder);
    return true;
}

void BrowserPanel::showPlace(int shown)
{
    static const std::array<Place, 5> places{
        Place::favourites, Place::all, Place::instruments, Place::effects, Place::projects};
    place(places[static_cast<std::size_t>(shown)], {});
}

void BrowserPanel::refresh()
{
    const auto openness = rail_.getOpennessState(true);
    rail_.setRootItem(nullptr);
    root_ = std::make_unique<RootItem>();

    // The folders and their children, from the list the host built.
    shownFolders_ = samples_.searchFolders();
    childrenOf_.clear();
    if (shownFolders_ != nullptr)
    {
        for (const auto& [path, count] : *shownFolders_)
        {
            juce::ignoreUnused(count);
            const auto folder = juce::File{juce::String::fromUTF8(path.c_str())};
            childrenOf_[folder.getParentDirectory().getFullPathName().toStdString()].push_back(path);
        }
        for (auto& [parent, children] : childrenOf_)
        {
            juce::ignoreUnused(parent);
            std::sort(children.begin(),
                      children.end(),
                      [](const std::string& lhs, const std::string& rhs) {
                          return juce::String::fromUTF8(lhs.c_str())
                                     .compareNatural(juce::String::fromUTF8(rhs.c_str())) < 0;
                      });
        }
    }
    const auto countOf = [this](const juce::File& folder)
    {
        if (shownFolders_ == nullptr)
            return 0;
        const auto found = shownFolders_->find(folder.getFullPathName().toStdString());
        return found != shownFolders_->end() ? found->second : 0;
    };

    root_->addSubItem(new RailItem(
        *this, Place::favourites, tr("Favoris"), {}, static_cast<int>(favourites_.size()), false));

    auto* mine = new RailItem(*this, Place::all, tr("Mes dossiers"), {}, 0, false);
    root_->addSubItem(mine);
    mine->setOpen(true);
    for (const auto& folder : samples_.folders())
        mine->addSubItem(
            new RailItem(*this, Place::folder, folder.getFileName(), folder, countOf(folder), true));

    // A place while the person has no folder of their own; gone once they have one.
    if (const auto proof = samples_.proofSounds(); proof.isDirectory() && samples_.folders().empty())
        root_->addSubItem(
            new RailItem(*this, Place::folder, tr("Les sons de Proof"), proof, countOf(proof), false));

    root_->addSubItem(new RailItem(*this, Place::instruments, "Instruments", {}, 0, false));
    root_->addSubItem(new RailItem(*this, Place::effects, tr("Effets"), {}, 0, false));
    root_->addSubItem(new RailItem(*this, Place::projects, tr("Projets"), {}, 0, false));

    rail_.setRootItem(root_.get());
    if (openness != nullptr)
        rail_.restoreOpennessState(*openness, false);

    ask();
}

bool BrowserPanel::railHas(const juce::String& title) const
{
    if (root_ == nullptr)
        return false;
    for (int index = 0; index < root_->getNumSubItems(); ++index)
        if (auto* item = root_->getSubItem(index);
            item != nullptr && item->getUniqueName().contains(":" + title + ":"))
            return true;
    return false;
}

void BrowserPanel::chooseFolder()
{
    chooser_ = std::make_unique<juce::FileChooser>(
        tr("Choisir un dossier de samples"), juce::File::getSpecialLocation(juce::File::userMusicDirectory));

    chooser_->launchAsync(juce::FileBrowserComponent::openMode |
                              juce::FileBrowserComponent::canSelectDirectories,
                          [this](const juce::FileChooser& chooser)
                          {
                              const auto folder = chooser.getResult();
                              if (folder.isDirectory())
                              {
                                  samples_.addFolder(folder);
                                  refresh();
                              }
                          });
}

void BrowserPanel::paint(juce::Graphics& g)
{
    g.fillAll(tokens_.colour("color.surface.panel"));

    g.setColour(tokens_.colour("color.text.tertiary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    g.drawText(status_, statusArea_, juce::Justification::centredLeft, true);

    if (!titled_)
    {
        auto header = getLocalBounds().removeFromTop(tokens_.integer("metric.panel.headerHeight"));
        header.removeFromLeft(tokens_.integer("space.md"));
        g.setFont(lookAndFeel_.typography().caps("font.size.micro"));
        g.drawText(tr("NAVIGATEUR"), header, juce::Justification::centredLeft, false);
    }

    // The line between the places and the table, when they stand side by side.
    if (rail_.getX() + rail_.getWidth() < getWidth() && rail_.getWidth() < getWidth() / 2)
    {
        g.setColour(tokens_.colour("color.border.hairline"));
        g.fillRect(
            rail_.getRight(), rail_.getY(), tokens_.integer("stroke.hairline"), getHeight() - rail_.getY());
    }
}

void BrowserPanel::resized()
{
    auto area = getLocalBounds();
    if (!titled_)
        area.removeFromTop(tokens_.integer("metric.panel.headerHeight"));

    const auto gap = tokens_.integer("space.xs");
    const auto margin = tokens_.integer("space.sm");
    const auto wide = getWidth() >= tokens_.integer("metric.browser.railFrom");

    // The search, and on its right, or under it, the menus that write in it.
    auto top = area.removeFromTop(tokens_.integer("metric.browser.searchHeight"))
                   .reduced(margin, tokens_.integer("space.xxs"));
    auto chipsRow = top;
    if (wide)
    {
        search_.setBounds(top.removeFromLeft(tokens_.integer("metric.browser.searchWidth")));
        top.removeFromLeft(margin);
        chipsRow = top;
    }
    else
    {
        addFolder_.setBounds(top.removeFromRight(addFolder_.getBestWidthForHeight(top.getHeight())));
        top.removeFromRight(gap);
        search_.setBounds(top);
        chipsRow = area.removeFromTop(tokens_.integer("metric.row.small") + gap).reduced(margin, 0);
    }
    for (auto& [chip, button] : chips_)
    {
        juce::ignoreUnused(chip);
        const auto width = button->getBestWidthForHeight(chipsRow.getHeight());
        button->setVisible(width <= chipsRow.getWidth());
        if (button->isVisible())
        {
            button->setBounds(chipsRow.removeFromLeft(width));
            chipsRow.removeFromLeft(gap);
        }
    }

    // The places: on the left when there is room, above the table when there is not.
    if (wide)
    {
        auto left = area.removeFromLeft(tokens_.integer("metric.browser.railWidth"));
        addFolder_.setBounds(
            left.removeFromBottom(tokens_.integer("metric.row.medium")).reduced(margin, gap));
        rail_.setBounds(left);
    }
    else
    {
        rail_.setBounds(area.removeFromTop(area.getHeight() / tokens_.integer("metric.browser.railShare")));
    }

    card_->setBounds(area.removeFromBottom(Card::heightFor(tokens_, area.getWidth())));
    statusArea_ = area.removeFromTop(tokens_.integer("metric.row.small")).reduced(margin, 0);
    table_->setBounds(area);

    // The columns that fit, the least needed going first; the name takes the rest.
    auto& header = table_->getHeader();
    static const std::array<std::pair<int, const char*>, 6> leaving{
        {{brightness, "metric.browser.columnBrightness"},
         {role, "metric.browser.columnRole"},
         {tempo, "metric.browser.columnTempo"},
         {seconds, "metric.browser.columnSeconds"},
         {shape, "metric.browser.columnShape"},
         {pitch, "metric.browser.columnPitch"}}};
    auto room = table_->getWidth() - table_->getViewport()->getScrollBarThickness() -
                tokens_.integer("metric.browser.columnStar") -
                tokens_.integer("metric.browser.columnNameLeast");
    auto taken = 0;
    for (const auto& [column, token] : leaving)
        taken += tokens_.integer(token);
    for (const auto& [column, token] : leaving)
    {
        const auto keep = taken <= room;
        header.setColumnVisible(column, keep);
        if (!keep)
            taken -= tokens_.integer(token);
    }
    header.setColumnWidth(name,
                          std::max(tokens_.integer("metric.browser.columnNameLeast"),
                                   tokens_.integer("metric.browser.columnNameLeast") + room - taken));
}

} // namespace daw::ui
