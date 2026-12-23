// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/MixProposalView.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"

#include <algorithm>
#include <string>

namespace daw::ui
{
namespace
{

[[nodiscard]] juce::String text(const std::string& value)
{
    return juce::String::fromUTF8(value.c_str());
}

[[nodiscard]] bool busy(MixHost::Stage stage)
{
    return stage == MixHost::Stage::measuring || stage == MixHost::Stage::deciding ||
           stage == MixHost::Stage::verifying;
}

void axis(juce::Slider& slider, juce::Label& label, const juce::String& words)
{
    label.setText(words, juce::dontSendNotification);
    slider.setSliderStyle(juce::Slider::LinearHorizontal);
    slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    slider.setRange(-1.0, 1.0);
    slider.setDoubleClickReturnValue(true, 0.0);
}

} // namespace

// --- the rows: one per strip the proposal changes -------------------------------

class MixProposalView::Rows final : public juce::Component
{
public:
    struct Row
    {
        std::vector<domain::TrackId> tracks; // a group's: its tick refuses them all
        std::unique_ptr<juce::TextButton> keep;
        std::unique_ptr<juce::Label> title;
        std::unique_ptr<juce::Label> sentences;
        juce::String plain;
    };

    Rows(const Tokens& tokens, DawLookAndFeel& lookAndFeel)
        : tokens_(tokens)
        , lookAndFeel_(lookAndFeel)
    {
    }

    void add(const std::vector<domain::TrackId>& tracks,
             const juce::String& name,
             const juce::String& sentences,
             MixHost& mix)
    {
        Row row;
        row.tracks = tracks;
        // Lit: kept. A click leaves its strips out, another takes them back.
        row.keep = std::make_unique<juce::TextButton>(tr("Garder"));
        row.keep->setClickingTogglesState(true);
        row.keep->setToggleState(kept(row, mix), juce::dontSendNotification);
        row.keep->onClick = [&mix, tracks, toggle = row.keep.get()]
        {
            for (const auto track : tracks)
                mix.refuseTrack(track, !toggle->getToggleState());
        };
        addAndMakeVisible(*row.keep);
        row.title = std::make_unique<juce::Label>();
        row.title->setText(name, juce::dontSendNotification);
        addAndMakeVisible(*row.title);
        row.sentences = std::make_unique<juce::Label>();
        row.sentences->setText(sentences, juce::dontSendNotification);
        row.sentences->setJustificationType(juce::Justification::topLeft);
        row.sentences->setColour(juce::Label::textColourId, tokens_.colour("color.text.secondary"));
        row.sentences->setMinimumHorizontalScale(1.0f);
        addAndMakeVisible(*row.sentences);
        row.plain = sentences;
        rows_.push_back(std::move(row));
    }

    void clear()
    {
        rows_.clear();
        removeAllChildren();
    }

    void sync(const MixHost& mix)
    {
        for (auto& row : rows_)
            row.keep->setToggleState(kept(row, mix), juce::dontSendNotification);
    }

    // Kept while none of its strips is refused.
    [[nodiscard]] static bool kept(const Row& row, const MixHost& mix)
    {
        return std::none_of(row.tracks.begin(),
                            row.tracks.end(),
                            [&mix](domain::TrackId track) { return mix.isRefused(track); });
    }

    // Lays the rows out at `width` and says how tall they are.
    int place(int width)
    {
        const auto line = tokens_.integer("metric.mixer.rowHeight");
        const auto gap = tokens_.integer("space.sm");
        const auto indent = tokens_.integer("space.lg");
        const auto font = lookAndFeel_.typography().sans("font.size.body", "font.weight.regular");
        int y = 0;
        for (auto& row : rows_)
        {
            auto head = juce::Rectangle<int>{0, y, width, line};
            row.keep->setBounds(head.removeFromLeft(tokens_.integer("metric.generation.buttonWidth")));
            head.removeFromLeft(gap);
            row.title->setBounds(head);
            y += line;
            juce::AttributedString attributed;
            attributed.append(row.plain, font);
            attributed.setWordWrap(juce::AttributedString::byWord);
            juce::TextLayout layout;
            layout.createLayout(attributed, static_cast<float>(std::max(1, width - indent)));
            const auto height = static_cast<int>(std::ceil(layout.getHeight())) + gap;
            row.sentences->setFont(font);
            row.sentences->setBounds(indent, y, std::max(1, width - indent), height);
            y += height + gap;
        }
        return y;
    }

    [[nodiscard]] const std::vector<Row>& rows() const { return rows_; }

private:
    const Tokens& tokens_;
    DawLookAndFeel& lookAndFeel_;
    std::vector<Row> rows_;
};

// --- the view -----------------------------------------------------------------

MixProposalView::MixProposalView(MixHost& mix,
                                 const domain::ProjectState& state,
                                 const Tokens& tokens,
                                 DawLookAndFeel& lookAndFeel)
    : mix_(mix)
    , state_(state)
    , tokens_(tokens)
    , lookAndFeel_(lookAndFeel)
    , rows_(std::make_unique<Rows>(tokens, lookAndFeel))
{
    setOpaque(true); // paint() fills the whole rectangle

    addAndMakeVisible(status_);
    status_.setJustificationType(juce::Justification::centredLeft);

    for (auto* button : {&before_, &after_, &keep_, &reject_})
        addAndMakeVisible(*button);
    before_.setButtonText(tr("Avant"));
    after_.setButtonText(tr("Après"));
    keep_.setButtonText(tr("Garder"));
    reject_.setButtonText(tr("Refuser"));
    before_.setClickingTogglesState(false);
    after_.setClickingTogglesState(false);
    before_.onClick = [this] { mix_.listen(false); };
    after_.onClick = [this] { mix_.listen(true); };
    keep_.onClick = [this] { mix_.accept(); };
    reject_.onClick = [this] { mix_.reject(); };

    axis(punch_, punchLabel_, tr("doux ↔ percutant"));
    axis(focus_, focusLabel_, tr("voix devant ↔ instru devant"));
    axis(width_, widthLabel_, tr("serré ↔ large"));
    for (auto* slider : {&punch_, &focus_, &width_})
    {
        addAndMakeVisible(*slider);
        // Deciding again on release, not on every pixel: one decision per gesture.
        slider->onDragEnd = [this] { mix_.setAxes(axesShown()); };
    }
    for (auto* label : {&punchLabel_, &focusLabel_, &widthLabel_})
        addAndMakeVisible(*label);

    addAndMakeVisible(reference_);
    reference_.onClick = [this]
    {
        if (!mix_.reference().empty())
            mix_.clearReference();
        else
            chooseReference();
    };
    addAndMakeVisible(referenceName_);
    addAndMakeVisible(referenceAmount_);
    referenceAmount_.setSliderStyle(juce::Slider::LinearHorizontal);
    referenceAmount_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    referenceAmount_.setRange(0.0, 1.0);
    referenceAmount_.onDragEnd = [this] { mix_.setReferenceAmount(referenceAmount_.getValue()); };

    addChildComponent(detail_);
    DawLookAndFeel::makeGhost(detail_);
    detail_.onClick = [this]
    {
        detailOpen_ = !detailOpen_;
        resized();
        repaint();
    };

    addChildComponent(viewport_);
    viewport_.setViewedComponent(rows_.get(), false);
    viewport_.setScrollBarsShown(true, false);
    viewport_.setScrollBarThickness(tokens_.integer("metric.scrollbar.thickness"));

    mix_.addChangeListener(this);
    refresh();
}

MixProposalView::~MixProposalView()
{
    mix_.removeChangeListener(this);
}

domain::mix::Axes MixProposalView::axesShown() const
{
    domain::mix::Axes axes;
    axes.punch = punch_.getValue();
    axes.focus = focus_.getValue();
    axes.width = width_.getValue();
    return axes;
}

void MixProposalView::chooseReference()
{
    chooser_ =
        std::make_unique<juce::FileChooser>(tr("Mixer comme ce morceau"),
                                            juce::File::getSpecialLocation(juce::File::userMusicDirectory),
                                            "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this](const juce::FileChooser& chooser)
                          {
                              const auto file = chooser.getResult();
                              if (file.existsAsFile())
                                  mix_.setReference(file.getFullPathName().toStdString());
                          });
}

void MixProposalView::changeListenerCallback(juce::ChangeBroadcaster*)
{
    refresh();
}

void MixProposalView::refresh()
{
    const auto stage = mix_.stage();
    status_.setText(text(mix_.status()), juce::dontSendNotification);
    progress_ = mix_.progress();
    repaint(ringArea_);

    const auto ready = stage == MixHost::Stage::ready;
    for (auto* button : {&before_, &after_, &keep_, &reject_})
        button->setEnabled(ready);
    before_.setToggleState(ready && mix_.listening() && !mix_.listeningAfter(), juce::dontSendNotification);
    after_.setToggleState(ready && mix_.listeningAfter(), juce::dontSendNotification);

    const auto axes = mix_.axes();
    for (auto [slider, value] :
         {std::pair{&punch_, axes.punch}, std::pair{&focus_, axes.focus}, std::pair{&width_, axes.width}})
    {
        slider->setEnabled(!busy(stage));
        if (!slider->isMouseButtonDown())
            slider->setValue(value, juce::dontSendNotification);
    }

    const auto reference = mix_.reference();
    reference_.setButtonText(reference.empty() ? tr("Référence…") : tr("Sans référence"));
    reference_.setEnabled(!busy(stage));
    referenceName_.setText(reference.empty() ? juce::String{} : text(tr("vers « {1} »", reference)),
                           juce::dontSendNotification);
    referenceAmount_.setVisible(!reference.empty());
    if (!referenceAmount_.isMouseButtonDown())
        referenceAmount_.setValue(mix_.referenceAmount(), juce::dontSendNotification);

    const auto* proposal = mix_.proposal();
    if (proposal != shownProposal_ || (proposal != nullptr && proposal->changes.size() != shownChanges_))
        rebuildRows();
    else
        rows_->sync(mix_);
    repaint();
}

void MixProposalView::rebuildRows()
{
    rows_->clear();
    shownProposal_ = mix_.proposal();
    shownChanges_ = shownProposal_ != nullptr ? shownProposal_->changes.size() : 0;
    summary_ = shownProposal_ != nullptr
                   ? mixsummary::of(*shownProposal_, mix_.brief(), mix_.masterSentence())
                   : mixsummary::Summary{};
    for (const auto& group : summary_.groups)
    {
        std::string said;
        for (const auto& sentence : group.said)
            said += (said.empty() ? "" : "\n") + sentence;
        rows_->add(group.tracks, text(group.title), text(said), mix_);
    }
    const auto sentences = summary_.sentences();
    detail_.setButtonText(text(tr("Le détail ({1}{1<2| phrase)| phrases)}", sentences)));
    resized();
}

int MixProposalView::rowCount() const
{
    return static_cast<int>(rows_->rows().size());
}

juce::Button* MixProposalView::rowToggle(domain::TrackId track) const
{
    for (const auto& row : rows_->rows())
    {
        if (std::find(row.tracks.begin(), row.tracks.end(), track) != row.tracks.end())
            return row.keep.get();
    }
    return nullptr;
}

int MixProposalView::stripCount() const
{
    std::size_t count = 0;
    for (const auto& row : rows_->rows())
        count += row.tracks.size();
    return static_cast<int>(count);
}

juce::String MixProposalView::shownSummary() const
{
    juce::StringArray all;
    for (const auto& line : lines_)
        all.add(line.title + domain::colon() + line.said);
    return all.joinIntoString("\n");
}

juce::String MixProposalView::shownSentences() const
{
    juce::StringArray all;
    if (!detailOpen_)
        return {};
    for (const auto& row : rows_->rows())
        all.add(row.sentences->getText());
    return all.joinIntoString("\n");
}

void MixProposalView::paint(juce::Graphics& g)
{
    g.fillAll(tokens_.colour("color.surface.sunken"));
    if (const auto stage = mix_.stage(); busy(stage))
    {
        if (!ring_.running())
            ring_.start();
        auto area = ringArea_;
        const auto side = tokens_.integer("metric.wait.ringRow");
        ring_.paint(g,
                    area.removeFromLeft(side).withSizeKeepingCentre(side, side),
                    stage == MixHost::Stage::deciding ? std::nullopt : std::optional<double>{progress_});
        area.removeFromLeft(tokens_.integer("space.xs"));
        ring_.paintElapsed(g,
                           area,
                           lookAndFeel_.typography().mono("font.size.caption", "font.weight.regular"),
                           juce::Justification::centredLeft);
    }
    else if (ring_.running())
        ring_.stop();
    for (const auto& line : lines_)
    {
        auto area = line.area;
        g.setColour(tokens_.colour("color.text.primary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.body", "font.weight.semibold"));
        g.drawText(line.title,
                   area.removeFromLeft(tokens_.integer("metric.mixer.headerButtonWidth")),
                   juce::Justification::topLeft,
                   false);
        line.layout.draw(g, area.toFloat());
    }
    // Measured, then decided: its rows come where they will be read.
    if (busy(mix_.stage()) && mix_.proposal() == nullptr)
    {
        constexpr int rows = 4;
        const auto area = viewport_.getBounds();
        skeleton_.paint(
            g,
            area.withHeight(std::min(area.getHeight(), rows * tokens_.integer("metric.mixer.rowHeight"))),
            rows);
    }
}

void MixProposalView::resized()
{
    auto area = getLocalBounds().reduced(tokens_.integer("space.sm"));
    const auto line = tokens_.integer("metric.mixer.rowHeight");
    const auto gap = tokens_.integer("space.xs");
    const auto buttonWidth = tokens_.integer("metric.generation.buttonWidth");
    const auto labelWidth = tokens_.integer("metric.mixer.headerButtonWidth");

    auto top = area.removeFromTop(line);
    ringArea_ = top.removeFromRight(labelWidth);
    status_.setBounds(top);
    area.removeFromTop(gap);

    auto buttons = area.removeFromTop(line);
    for (auto* button : {&before_, &after_, &keep_, &reject_})
    {
        button->setBounds(buttons.removeFromLeft(buttonWidth));
        buttons.removeFromLeft(gap);
    }
    area.removeFromTop(gap);

    for (auto [label, slider] : {std::pair{&punchLabel_, &punch_},
                                 std::pair{&focusLabel_, &focus_},
                                 std::pair{&widthLabel_, &width_}})
    {
        auto row = area.removeFromTop(line);
        label->setBounds(row.removeFromLeft(labelWidth * 2));
        slider->setBounds(row);
    }
    area.removeFromTop(gap);

    auto reference = area.removeFromTop(line);
    reference_.setBounds(reference.removeFromLeft(labelWidth));
    reference.removeFromLeft(gap);
    referenceName_.setBounds(reference.removeFromLeft(labelWidth * 2));
    referenceAmount_.setBounds(reference);
    area.removeFromTop(gap);

    area.removeFromTop(placeSummary(area.getX(), area.getY(), area.getWidth()));
    const auto some = !summary_.groups.empty();
    detail_.setVisible(some);
    viewport_.setVisible(some && detailOpen_);
    if (some)
    {
        detail_.setBounds(area.removeFromTop(line).removeFromLeft(labelWidth * 2));
        area.removeFromTop(gap);
    }
    viewport_.setBounds(area);
    const auto width = std::max(1, area.getWidth() - tokens_.integer("metric.scrollbar.thickness"));
    rows_->setSize(width, std::max(1, rows_->place(width)));
}

int MixProposalView::placeSummary(int left, int top, int width)
{
    lines_.clear();
    const auto titleWidth = tokens_.integer("metric.mixer.headerButtonWidth");
    const auto gap = tokens_.integer("space.xs");
    const auto font = lookAndFeel_.typography().sans("font.size.body", "font.weight.regular");
    int y = top;
    for (const auto& [title, said] : {std::pair{tr("Niveaux"), &summary_.levels},
                                      std::pair{tr("Couleur"), &summary_.colour},
                                      std::pair{tr("Master"), &summary_.master}})
    {
        if (said->empty())
            continue;
        Line line;
        line.title = title;
        line.said = text(*said);
        juce::AttributedString attributed;
        attributed.append(line.said, font, tokens_.colour("color.text.secondary"));
        attributed.setWordWrap(juce::AttributedString::byWord);
        line.layout.createLayout(attributed, static_cast<float>(std::max(1, width - titleWidth)));
        const auto height = std::max(tokens_.integer("metric.mixer.rowHeight"),
                                     static_cast<int>(std::ceil(line.layout.getHeight())));
        line.area = {left, y, width, height};
        y += height + gap;
        lines_.push_back(std::move(line));
    }
    return y - top;
}

} // namespace daw::ui
