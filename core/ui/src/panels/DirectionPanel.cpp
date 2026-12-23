// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/DirectionPanel.h"

#include "daw/domain/Tr.h"
#include "daw/domain/direction/Direction.h"
#include "daw/domain/generation/Harmony.h"
#include "daw/ui/DawLookAndFeel.h"
#include "daw/ui/model/ProjectObserver.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace daw::ui
{
namespace
{

juce::String text(const std::string& value)
{
    return juce::String::fromUTF8(value.c_str());
}

// The key menu: item 1 gives the key back to the references, items 2 to 25
// are the 24 keys, tonic by tonic, major then minor.
constexpr int fromReferencesItem = 1;

int itemOf(domain::generation::Key key)
{
    return 2 + key.tonic * 2 + (key.mode == domain::generation::Mode::minor ? 1 : 0);
}

domain::generation::Key keyOf(int item)
{
    const auto index = item - 2;
    return domain::generation::Key{
        index / 2, index % 2 == 1 ? domain::generation::Mode::minor : domain::generation::Mode::major};
}

// The intensity in three steps: what each sets, and where a value
// in between is shown.
constexpr std::array<double, 3> levelAmounts{0.25, 0.5, 0.85};
constexpr std::array<const char*, 3> levelNames{trKey("Légère"), trKey("Moyenne"), trKey("Forte")};

int levelOf(double amount)
{
    return amount < 1.0 / 3.0 ? 0 : (amount < 2.0 / 3.0 ? 1 : 2);
}

bool isAudio(const juce::String& path)
{
    return juce::File{path}.hasFileExtension("wav;aif;aiff;flac;mp3;ogg");
}

} // namespace

// One reference: its name and its length, a cross to take it out.
// Its weight stays in the project, off the screen.
class DirectionPanel::Row final : public juce::Component
{
public:
    Row(DirectionPanel& panel, const domain::direction::Reference& reference)
        : panel_{panel}
        , digest_{reference.reading.digest}
    {
        const auto seconds = static_cast<int>(std::lround(reference.reading.seconds));
        const auto rest = seconds % 60;
        name_.setText(text(reference.reading.name + " · " + std::to_string(seconds / 60) + ":" +
                           (rest < 10 ? "0" : "") + std::to_string(rest)),
                      juce::dontSendNotification);
        name_.setColour(juce::Label::textColourId, panel.tokens_.colour("color.text.primary"));
        addAndMakeVisible(name_);

        remove_.setButtonText(juce::String::fromUTF8(u8"×"));
        remove_.setTooltip(tr("Retirer cette référence"));
        remove_.onClick = [this] { panel_.direction_.removeReference(digest_); };
        addAndMakeVisible(remove_);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        remove_.setBounds(area.removeFromRight(area.getHeight()));
        name_.setBounds(area);
    }

private:
    DirectionPanel& panel_;
    std::string digest_;
    juce::Label name_;
    juce::TextButton remove_;
};

DirectionPanel::DirectionPanel(const PanelContext& context)
    : tokens_(context.tokens)
    , lookAndFeel_(context.lookAndFeel)
    , state_(context.state)
    , project_(context.project)
    , direction_(context.direction)
    , titled_(context.titled)
{
    setLookAndFeel(&lookAndFeel_);
    setOpaque(true); // paint() fills the whole rectangle

    choose_.setButtonText(tr("Choisir un fichier…"));
    choose_.onClick = [this] { chooseReference(); };
    addAnother_.setButtonText(tr("Ajouter une référence"));
    addAnother_.onClick = [this] { chooseReference(); };
    cancel_.setButtonText(tr("Annuler"));
    cancel_.onClick = [this] { direction_.cancel(); };
    clear_.setButtonText(tr("Tout retirer"));
    clear_.onClick = [this] { direction_.clear(); };
    status_.setColour(juce::Label::textColourId, tokens_.colour("color.text.tertiary"));

    follow_.setText(tr("Suivre la référence pour :"), juce::dontSendNotification);
    follow_.setColour(juce::Label::textColourId, tokens_.colour("color.text.secondary"));
    tempoSwitch_.setButtonText(tr("Tempo"));
    keySwitch_.setButtonText(tr("Tonalité"));
    soundSwitch_.setButtonText(tr("Son"));
    // Lit when the reference is followed; a click turns it off or on.
    for (auto* button : {&tempoSwitch_, &keySwitch_, &soundSwitch_})
        button->setClickingTogglesState(true);
    tempoSwitch_.onClick = [this] { switched(Switch::tempo); };
    keySwitch_.onClick = [this] { switched(Switch::key); };
    soundSwitch_.onClick = [this] { switched(Switch::sound); };
    for (auto* label : {&tempo_, &key_, &sound_})
        label->setColour(juce::Label::textColourId, tokens_.colour("color.text.primary"));

    keyChoice_.addItem(tr("La référence"), fromReferencesItem);
    for (int tonic = 0; tonic < 12; ++tonic)
        for (const auto mode : {domain::generation::Mode::major, domain::generation::Mode::minor})
        {
            const domain::generation::Key key{tonic, mode};
            keyChoice_.addItem(text(domain::generation::describe(key)), itemOf(key));
        }
    keyChoice_.onChange = [this] { chooseKey(keyChoice_.getSelectedId()); };

    levelLabel_.setText(tr("Intensité"), juce::dontSendNotification);
    levelLabel_.setColour(juce::Label::textColourId, tokens_.colour("color.text.secondary"));
    for (std::size_t step = 0; step < levels_.size(); ++step)
    {
        auto& button = levels_[step];
        button.setButtonText(tr(levelNames[step]));
        button.setClickingTogglesState(false);
        button.onClick = [this, step] { direction_.setAmount(levelAmounts[step]); };
    }
    contradictions_.setColour(juce::Label::textColourId, tokens_.colour("color.accent.danger"));

    for (auto* component : std::initializer_list<juce::Component*>{&choose_,
                                                                   &addAnother_,
                                                                   &cancel_,
                                                                   &clear_,
                                                                   &status_,
                                                                   &follow_,
                                                                   &tempoSwitch_,
                                                                   &tempo_,
                                                                   &keySwitch_,
                                                                   &key_,
                                                                   &keyChoice_,
                                                                   &soundSwitch_,
                                                                   &sound_,
                                                                   &levelLabel_,
                                                                   &contradictions_})
        addAndMakeVisible(*component);
    for (auto& button : levels_)
        addAndMakeVisible(button);

    project_.addChangeListener(this);
    direction_.addChangeListener(this);
    refresh();
}

DirectionPanel::~DirectionPanel()
{
    direction_.removeChangeListener(this);
    project_.removeChangeListener(this);
    setLookAndFeel(nullptr);
}

void DirectionPanel::changeListenerCallback(juce::ChangeBroadcaster*)
{
    refresh();
}

juce::Button& DirectionPanel::toggle(Switch which)
{
    return which == Switch::tempo ? tempoSwitch_ : which == Switch::key ? keySwitch_ : soundSwitch_;
}

juce::String DirectionPanel::amountLine() const
{
    return tr("Intensité : {1}",
              juce::String{tr(levelNames[static_cast<std::size_t>(levelOf(state_.direction().amount))])}
                  .toLowerCase());
}

bool DirectionPanel::isInterestedInFileDrag(const juce::StringArray& files)
{
    return std::any_of(files.begin(), files.end(), [](const juce::String& path) { return isAudio(path); });
}

void DirectionPanel::fileDragEnter(const juce::StringArray&, int, int)
{
    dragOver_ = true;
    repaint();
}

void DirectionPanel::fileDragExit(const juce::StringArray&)
{
    dragOver_ = false;
    repaint();
}

void DirectionPanel::filesDropped(const juce::StringArray& files, int, int)
{
    dragOver_ = false;
    for (const auto& path : files)
    {
        if (isAudio(path) && direction_.stage() != DirectionHost::Stage::reading)
        {
            direction_.addReference(path.toStdString());
            break;
        }
    }
    repaint();
}

void DirectionPanel::chooseReference()
{
    chooser_ =
        std::make_unique<juce::FileChooser>(tr("Un morceau de référence"),
                                            juce::File::getSpecialLocation(juce::File::userMusicDirectory),
                                            "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this](const juce::FileChooser& chooser)
                          {
                              const auto file = chooser.getResult();
                              if (file.existsAsFile())
                                  direction_.addReference(file.getFullPathName().toStdString());
                          });
}

void DirectionPanel::typeTempo(const juce::String& typed)
{
    const auto bpm = typed.replaceCharacter(',', '.').getDoubleValue();
    if (bpm >= 20.0 && bpm <= 400.0)
        direction_.correctTempo(bpm);
}

void DirectionPanel::chooseKey(int itemId)
{
    if (itemId == fromReferencesItem)
    {
        if (state_.direction().corrections.key.has_value())
            direction_.correctKey(std::nullopt);
        return;
    }
    if (itemId >= 2 && itemId <= 25)
    {
        const auto key = keyOf(itemId);
        if (state_.direction().corrections.key != key)
            direction_.correctKey(key);
    }
}

std::optional<domain::generation::Key> DirectionPanel::projectKey() const
{
    // The project's own key: what its pitched notes say, weighted by length.
    std::vector<domain::generation::TimedPitch> pitches;
    for (const auto& pattern : state_.patterns())
        for (const auto& clip : pattern.clips)
        {
            const auto* track = state_.findTrack(clip.trackId);
            if (track == nullptr || track->sample.has_value())
                continue;
            for (const auto& note : clip.notes)
                pitches.push_back({note.pitch, note.startBeats, note.lengthBeats});
        }
    return domain::generation::detectKey(pitches, state_.beatsPerBar());
}

void DirectionPanel::switched(Switch which)
{
    const auto& direction = state_.direction();
    if (which == Switch::tempo)
    {
        // Off keeps the project's tempo (« garder le mien »); on gives it back.
        if (tempoSwitch_.getToggleState())
            direction_.correctTempo(std::nullopt);
        else
            direction_.correctTempo(state_.tempoAt(0.0));
    }
    else if (which == Switch::key)
    {
        // Off keeps the project's own key, read from its notes.
        if (keySwitch_.getToggleState())
            direction_.correctKey(std::nullopt);
        else if (const auto own = projectKey(); own.has_value())
            direction_.correctKey(*own);
    }
    else
    {
        // Off: the sound of the reference is not aimed at; on: a medium step.
        direction_.setAmount(soundSwitch_.getToggleState() ? (direction.amount > 0.0 ? direction.amount : 0.5)
                                                           : 0.0);
    }
    refresh();
}

void DirectionPanel::refresh()
{
    const auto& direction = state_.direction();
    const auto combined = domain::direction::combine(direction);
    const auto reading = direction_.stage() == DirectionHost::Stage::reading;
    const auto any = !direction.references.empty();

    status_.setText(text(direction_.status()), juce::dontSendNotification);
    progress_ = direction_.progress();
    repaint(ringArea_);
    cancel_.setVisible(reading);
    for (auto* value : {&tempo_, &key_, &sound_})
        value->setVisible(!reading);
    choose_.setVisible(!any);
    choose_.setEnabled(!reading);
    addAnother_.setVisible(any);
    addAnother_.setEnabled(!reading);
    clear_.setVisible(!direction.empty());

    // The references: rebuilt when their list changed.
    if (rows_.size() != direction.references.size())
    {
        rows_.clear();
        for (const auto& reference : direction.references)
        {
            rows_.push_back(std::make_unique<Row>(*this, reference));
            addAndMakeVisible(*rows_.back());
        }
    }

    // Where a value comes from, by the name of the reference.
    const auto unsettled = [&direction](Said found)
    {
        return direction.references.size() == 1
                   ? tr("{1} dans « {2} »", found, direction.references.front().reading.name)
                   : tr("les références ne s'accordent pas");
    };
    const auto from = direction.references.size() == 1
                          ? tr("d'après « {1} »", direction.references.front().reading.name)
                          : tr("d'après les {1} références", direction.references.size());

    std::string tempo = "— ";
    if (combined.bpm)
        tempo += std::to_string(static_cast<int>(std::lround(*combined.bpm))) + " BPM, " +
                 (combined.bpmCorrected ? tr("à la main") : from);
    else
        tempo += any ? unsettled(tr("non détecté")) : tr("celui du projet");
    tempo_.setText(text(tempo), juce::dontSendNotification);
    tempoSwitch_.setToggleState(any && !combined.bpmCorrected, juce::dontSendNotification);
    tempoSwitch_.setEnabled(any && (combined.bpmCorrected || combined.bpm.has_value()));

    std::string key = "— ";
    if (combined.key)
        key += domain::direction::describeKey(*combined.key, combined) + ", " +
               (combined.keyCorrected ? tr("à la main") : from);
    else if (!combined.keyCandidates.empty())
    {
        key += tr("incertaine :");
        for (std::size_t index = 0; index < combined.keyCandidates.size(); ++index)
            key += tr(index == 0 ? " {1}" : " ou {1}",
                      domain::direction::describeKey(combined.keyCandidates[index], combined));
    }
    else
        key += any ? unsettled(tr("non détectée")) : tr("celle du projet");
    key_.setText(text(key), juce::dontSendNotification);
    keySwitch_.setToggleState(any && !combined.keyCorrected, juce::dontSendNotification);
    keySwitch_.setEnabled(any && (combined.keyCorrected || projectKey().has_value()));
    keyChoice_.setSelectedId(direction.corrections.key ? itemOf(*direction.corrections.key)
                                                       : fromReferencesItem,
                             juce::dontSendNotification);
    keyChoice_.setEnabled(any);

    sound_.setText(tr(any ? "— équilibre et timbre visés par le mixage" : "— sans référence"),
                   juce::dontSendNotification);
    soundSwitch_.setToggleState(any && direction.amount > 0.0, juce::dontSendNotification);
    soundSwitch_.setEnabled(any);

    const auto lit = levelOf(direction.amount);
    for (std::size_t step = 0; step < levels_.size(); ++step)
    {
        levels_[step].setToggleState(any && direction.amount > 0.0 && static_cast<int>(step) == lit,
                                     juce::dontSendNotification);
        levels_[step].setEnabled(any && direction.amount > 0.0);
    }

    std::string said;
    for (const auto& sentence : combined.contradictions)
        said += (said.empty() ? "" : " ") + sentence;
    contradictions_.setText(text(said), juce::dontSendNotification);

    resized();
    repaint();
}

std::string DirectionPanel::sectionLetters() const
{
    std::string letters;
    for (const auto& section : domain::direction::combine(state_.direction()).sections)
        letters.push_back(section.label);
    return letters;
}

namespace
{

// "A 1–8": the letter, and the bars of the project the section covers.
std::string onGridText(const domain::direction::GridSection& section, double beatsPerBar)
{
    return std::string(1, section.label) + " " +
           std::to_string(domain::direction::firstBar(section, beatsPerBar)) + "–" +
           std::to_string(domain::direction::lastBar(section, beatsPerBar));
}

} // namespace

std::string DirectionPanel::sectionBars() const
{
    std::string bars;
    for (const auto& section : domain::direction::onGrid(domain::direction::combine(state_.direction())))
        bars += (bars.empty() ? "" : ", ") + onGridText(section, state_.beatsPerBar());
    return bars;
}

juce::Rectangle<int> DirectionPanel::dropZone() const
{
    if (!state_.direction().references.empty())
        return {};
    auto area = getLocalBounds().reduced(tokens_.integer("space.md"));
    area.removeFromTop(tokens_.integer("metric.panel.headerHeight"));
    return area.removeFromTop(tokens_.integer("metric.direction.dropHeight"));
}

void DirectionPanel::paint(juce::Graphics& g)
{
    g.fillAll(tokens_.colour("color.surface.sunken"));
    // Read, the values come where they are said; until then, their shape.
    if (direction_.stage() != DirectionHost::Stage::reading)
    {
        if (ring_.running())
            ring_.stop();
    }
    else
    {
        if (!ring_.running())
        {
            ring_.start();
            ++ringsShown_;
        }
        auto area = ringArea_;
        const auto side = tokens_.integer("metric.wait.ringRow");
        ring_.paint(g, area.removeFromLeft(side).withSizeKeepingCentre(side, side), progress_);
        area.removeFromLeft(tokens_.integer("space.xs"));
        ring_.paintElapsed(g,
                           area,
                           lookAndFeel_.typography().mono("font.size.caption", "font.weight.regular"),
                           juce::Justification::centredLeft);
        for (const auto* value : {&tempo_, &key_, &sound_})
            skeleton_.paint(g, value->getBounds(), 1);
    }

    auto header = getLocalBounds().removeFromTop(tokens_.integer("metric.panel.headerHeight"));
    g.setColour(tokens_.colour("color.surface.panel"));
    g.fillRect(header);
    g.setColour(tokens_.colour("color.border.hairline"));
    g.fillRect(header.removeFromBottom(tokens_.integer("stroke.hairline")));
    if (!titled_)
    {
        header.removeFromLeft(tokens_.integer("space.md"));
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.setFont(lookAndFeel_.typography().caps("font.size.micro"));
        g.drawText(tr("RÉFÉRENCE"), header, juce::Justification::centredLeft, false);
    }

    // The frame a song is dropped into, before any reference.
    if (const auto zone = dropZone(); !zone.isEmpty())
    {
        const auto radius = tokens_.number("radius.md");
        g.setColour(tokens_.colour(dragOver_ ? "color.state.selected" : "color.surface.panel"));
        g.fillRoundedRectangle(zone.toFloat(), radius);
        g.setColour(tokens_.colour(dragOver_ ? "color.accent.primary" : "color.border.strong"));
        juce::Path frame;
        frame.addRoundedRectangle(
            zone.toFloat().reduced(static_cast<float>(tokens_.integer("stroke.hairline")) / 2.0f), radius);
        const float dashes[] = {static_cast<float>(tokens_.integer("metric.flux.dash")),
                                static_cast<float>(tokens_.integer("metric.flux.dash"))};
        juce::Path dashed;
        juce::PathStrokeType{static_cast<float>(tokens_.integer("stroke.hairline"))}.createDashedStroke(
            dashed, frame, dashes, 2);
        g.fillPath(dashed);
        auto words = zone.reduced(tokens_.integer("space.md"));
        g.setColour(tokens_.colour("color.text.primary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.body", "font.weight.semibold"));
        g.drawText(tr("Dépose un morceau de référence"),
                   words.removeFromTop(tokens_.integer("metric.direction.rowHeight")),
                   juce::Justification::centred,
                   false);
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
        g.drawText(tr("WAV, AIFF, FLAC, MP3 ou OGG"),
                   words.removeFromTop(tokens_.integer("metric.direction.rowHeight")),
                   juce::Justification::centred,
                   true);
    }
}

void DirectionPanel::resized()
{
    const auto row = tokens_.integer("metric.direction.rowHeight");
    const auto gap = tokens_.integer("space.xs");
    const auto label = tokens_.integer("metric.direction.labelWidth");

    auto area = getLocalBounds().reduced(tokens_.integer("space.md"), 0);
    area.removeFromTop(tokens_.integer("metric.panel.headerHeight") + tokens_.integer("space.md"));

    if (const auto zone = dropZone(); !zone.isEmpty())
    {
        area.removeFromTop(zone.getHeight() + gap);
        choose_.setBounds(zone.withSizeKeepingCentre(label * 2, row).translated(0, zone.getHeight() / 4));
    }
    for (auto& reference : rows_)
        reference->setBounds(area.removeFromTop(row));
    if (!rows_.empty())
    {
        auto actions = area.removeFromTop(row);
        addAnother_.setBounds(actions.removeFromLeft(label * 2));
        clear_.setBounds(actions.removeFromRight(label));
    }
    auto statusRow = area.removeFromTop(row);
    cancel_.setBounds(statusRow.removeFromRight(label));
    ringArea_ = statusRow.removeFromRight(label);
    status_.setBounds(statusRow);
    area.removeFromTop(gap);

    follow_.setBounds(area.removeFromTop(row));
    const auto line = [&](juce::Button& toggle, juce::Label& value, juce::Component* end)
    {
        auto at = area.removeFromTop(row);
        toggle.setBounds(at.removeFromLeft(label));
        // The key's list takes half the line at most: what was read stays legible.
        if (end != nullptr)
            end->setBounds(at.removeFromRight(std::min(label * 2, at.getWidth() / 2)));
        value.setBounds(at);
        area.removeFromTop(gap);
    };
    line(tempoSwitch_, tempo_, nullptr);
    line(keySwitch_, key_, &keyChoice_);
    line(soundSwitch_, sound_, nullptr);

    // The label and the three steps share the line when it is narrow.
    auto levels = area.removeFromTop(row);
    const auto step = std::min(label, (levels.getWidth() - 3 * gap) / 4);
    levelLabel_.setBounds(levels.removeFromLeft(step));
    for (auto& button : levels_)
    {
        levels.removeFromLeft(gap);
        button.setBounds(levels.removeFromLeft(step));
    }
    area.removeFromTop(gap);
    contradictions_.setBounds(area.removeFromTop(row * 2));
}

} // namespace daw::ui
