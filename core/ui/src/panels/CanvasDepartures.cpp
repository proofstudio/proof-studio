// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

// The three departures of an empty project:
// « Partir d'un morceau que j'aime »,
// « Partir d'un kit », « Page blanche », « Ton premier beat », « Fais-moi un beat », at the top of the
// canvas.
//
// Offered by the base host once a launch, on a project opened empty; shown
// while the project holds no music (no note, no block, no audio clip); gone at
// the first gesture in the canvas, or when one of them is taken. A song
// dropped on the canvas while they are shown is read as the song to start
// from; a one-shot is laid as a sample, as anywhere.

#include "daw/domain/Tr.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/project/PatternNames.h"
#include "daw/ui/DialogLayout.h"
#include "daw/ui/panels/CanvasPanel.h"

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

namespace daw::ui
{

void CanvasPanel::makeDepartures()
{
    departures_[0].setButtonText(tr("Partir d'un morceau que j'aime"));
    departures_[1].setButtonText(tr("Partir d'un kit"));
    departures_[2].setButtonText(tr("Page blanche"));
    departures_[0].onClick = [this]
    {
        if (songForCheck_ != juce::File{})
        {
            departFromSong(std::exchange(songForCheck_, juce::File{}));
            return;
        }
        songChooser_ = std::make_unique<juce::FileChooser>(
            tr("Un morceau que tu aimes"), juce::File{}, "*.wav;*.mp3;*.flac;*.aif;*.aiff;*.ogg");
        songChooser_->launchAsync(juce::FileBrowserComponent::openMode |
                                      juce::FileBrowserComponent::canSelectFiles,
                                  [this](const juce::FileChooser& chosen)
                                  {
                                      if (const auto file = chosen.getResult(); file.existsAsFile())
                                          departFromSong(file);
                                  });
    };
    // The kit page: the samples measured if they are not yet,
    // the kit chosen if they are; « Poser kit et batterie » writes it with
    // the starting drums of the tempo.
    departures_[1].onClick = [this]
    {
        endDepartures();
        kit_.startFromKit(true);
        if (kit_.stage() == KitHost::Stage::ready)
            kit_.choose(kit_.directionAxes());
        else
            kit_.index();
        proof_.showPage("kit");
    };
    departures_[2].onClick = [this] { endDepartures(); };
    // The fourth: Montre-moi's route for a beginner, written by hand, the model never asked.
    // The project opens ready: the guide starts
    // on the kick's steps.
    departures_[3].setButtonText(tr("Ton premier beat"));
    departures_[3].onClick = [this] { startFirstBeat(); };
    // The fifth: a whole song from Proof's rules, a group a
    // step, its card in the Proof panel; from the sentence typed beside it.
    departures_[4].setButtonText(tr("Fais-moi un beat"));
    departures_[4].onClick = [this] { makeBeat(); };
    lookAndFeel_.styleField(beatField_, tr("trap à 140…"));
    beatField_.setTitle(tr("Décris ton beat"));
    beatField_.onReturnKey = [this] { makeBeat(); };
    beatField_.onEscapeKey = [this] { grabKeyboardFocus(); };
    addChildComponent(beatField_);
    // « Rien n'indique comment créer un nouveau projet »: the card says it is
    // one, and opens another the way Fichier > Ouvrir does.
    openProject_.setButtonText(tr("Ouvrir un projet…"));
    DawLookAndFeel::makeGhost(openProject_);
    openProject_.onClick = [this]
    {
        // Owned by Proof's window, as the export's: unowned, Windows' dialog can go behind Proof.
        const auto projects = samples_.projects();
        songChooser_ = std::make_unique<juce::FileChooser>(
            tr("Ouvrir un projet"),
            projects.empty() ? juce::File{} : projects.front().getParentDirectory(),
            juce::String{},
            true,
            false,
            dialogs::windowOf(this));
        songChooser_->launchAsync(juce::FileBrowserComponent::openMode |
                                      juce::FileBrowserComponent::canSelectDirectories,
                                  [this](const juce::FileChooser& chosen)
                                  {
                                      if (const auto folder = chosen.getResult(); folder != juce::File{})
                                          samples_.openProject(folder);
                                  });
    };
    addChildComponent(openProject_);
    for (auto& button : departures_)
        addChildComponent(button);
    updateDepartures();
}

// « Fais-moi un beat »: the sentence goes to the copilot as if it were typed there (read by its model with a
// key, by Proof's rules without); an empty field, Proof chooses.
void CanvasPanel::makeBeat()
{
    const auto sentence = beatField_.getText().trim().toStdString();
    if (sentence.empty())
    {
        if (const auto why = base_.beat(domain::beat::readSentence(tr("Fais-moi un beat"))); !why.empty())
        {
            juce::Logger::writeToLog(juce::String::fromUTF8(("beat: " + why).c_str()));
            return;
        }
        endDepartures();
        proof_.showPage("copilot"); // the card is in the Proof panel
        return;
    }
    proof_.showPage("copilot");
    if (copilot_.status() == CopilotHost::Status::working)
        return; // the page shows what it is busy with; the sentence stays in its field
    endDepartures();
    beatField_.clear();
    copilot_.ask(domain::beat::asksForBeat(sentence) ? sentence : tr("Fais-moi un beat : {1}", sentence));
}

// « Ton premier beat », from the departures or from the card of the Proof panel.
void CanvasPanel::startFirstBeat()
{
    endDepartures();
    layFirstBeat();
    static_cast<void>(copilot_.showWritten(tr("ton premier beat")));
}

bool CanvasPanel::departuresShown() const
{
    return !inWindow_ && base_.departures() && proof::noMusic(state_);
}

void CanvasPanel::endDepartures()
{
    if (!base_.departures())
        return;
    juce::Logger::writeToLog(juce::String::fromUTF8("toile : les trois départs partent"));
    base_.offerDepartures(false);
    updateDepartures();
    repaint();
}

// The shipped sounds, a channel each named after its file (« Kick », « Caisse claire »: the names the guide
// asks for), and a pattern of one bar with a row per channel, chosen and shown in PAT: the rack has its
// steps. One group, one Ctrl+Z. Without the shipped sounds (a build that is not installed), the pattern
// alone.
void CanvasPanel::layFirstBeat()
{
    std::vector<juce::File> sounds;
    if (const auto folder = samples_.proofSounds(); folder.isDirectory())
        for (const auto& entry : juce::RangedDirectoryIterator(folder, false, "*.wav"))
            sounds.push_back(entry.getFile());
    // The kick first, as the guide plays them; then by name.
    std::sort(sounds.begin(),
              sounds.end(),
              [](const juce::File& a, const juce::File& b)
              {
                  const auto kickA = a.getFileNameWithoutExtension() == "Kick";
                  const auto kickB = b.getFileNameWithoutExtension() == "Kick";
                  return kickA != kickB ? kickA : a.getFileName() < b.getFileName();
              });

    std::vector<std::unique_ptr<domain::Command>> commands;
    std::vector<domain::TrackId> channels;
    for (const auto& file : sounds)
    {
        auto sample = samples_.import(file);
        if (!sample.ok())
            continue;
        const auto track = domain::TrackId::generate();
        commands.push_back(std::make_unique<domain::AddTrack>(
            track, samples_.titleOf(file).toStdString(), 0.0, domain::TrackId::generate()));
        commands.push_back(std::make_unique<domain::SetTrackSample>(track, std::move(sample).value()));
        channels.push_back(track);
    }
    const auto pattern = domain::PatternId::generate();
    commands.push_back(std::make_unique<domain::CreatePattern>(
        pattern, domain::freePatternName(domain::shownNames(state_)), state_.beatsPerBar(), true));
    for (const auto& track : channels)
        commands.push_back(
            std::make_unique<domain::AddPatternTrack>(pattern, domain::ClipId::generate(), track));

    domain::GroupOptions group{};
    group.label = tr("ton premier beat");
    if (!bus_.executeGroup(std::move(commands), group).ok())
        return;
    selection_.selectPattern(pattern);
    static_cast<void>(
        bus_.execute(std::make_unique<domain::TransportSetMode>(domain::PlayMode::pattern, pattern)));
}

void CanvasPanel::departFromSong(const juce::File& song)
{
    endDepartures();
    base_.read(song.getFullPathName().toStdString());
    proof_.showPage("copilot"); // the card is in the Proof panel
}

namespace
{
// The departures' button rows folded on two columns: « Ton premier beat » and « Partir d'un morceau »,
// « Fais-moi un beat » and its sentence, « Partir d'un kit » and « Page blanche ».
constexpr int foldedRows = 3;
} // namespace

bool CanvasPanel::departuresFolded() const
{
    const auto row = tokens_.integer("metric.history.rowHeight");
    const auto slot = tokens_.integer("metric.plugin.slotHeight");
    const auto gap = tokens_.integer("space.md");
    const auto count = static_cast<int>(departures_.size());
    // The card in one column, its air, and space.md under it, where its edge is drawn.
    const auto whole = toolRowHeight() + tokens_.integer("space.xl") + 2 * row + gap + count * slot +
                       count * gap + row + gap;
    return getHeight() < whole;
}

int CanvasPanel::departuresGap() const
{
    return tokens_.integer(departuresFolded() ? "space.xs" : "space.md");
}

juce::Rectangle<int> CanvasPanel::departuresArea() const
{
    const auto row = tokens_.integer("metric.history.rowHeight");
    const auto slot = tokens_.integer("metric.plugin.slotHeight");
    const auto margin = tokens_.integer("space.md");
    const auto gap = departuresGap();
    // Its card (space.md around it) stays inside a narrow canvas.
    const auto width = std::min(tokens_.integer("space.xxl") * 12, getWidth() - 4 * margin);
    const auto count = static_cast<int>(departures_.size());
    // Its title and the drop line, the buttons, then « Ouvrir un projet… »; folded, the title
    // alone and three rows of buttons.
    const auto folded = departuresFolded();
    const auto height = folded ? 2 * row + foldedRows * slot + (foldedRows + 1) * gap
                               : 2 * row + gap + count * slot + count * gap + row;
    // At the top of the canvas, under its tool row: a page laid over the canvas's lower part, the
    // Rack above all, hid « Ton premier beat » when the card was centred.
    return getLocalBounds()
        .withTrimmedTop(toolRowHeight() + tokens_.integer(folded ? "space.md" : "space.xl"))
        .withHeight(height)
        .withSizeKeepingCentre(width, height);
}

void CanvasPanel::paintDepartures(juce::Graphics& g) const
{
    if (!departuresShown())
        return;
    const auto area = departuresArea().expanded(tokens_.integer("space.md"));
    g.setColour(tokens_.colour("color.surface.panel"));
    g.fillRoundedRectangle(area.toFloat(), tokens_.number("radius.sm"));
    g.setColour(tokens_.colour("color.border.hairline"));
    g.drawRoundedRectangle(
        area.toFloat(), tokens_.number("radius.sm"), static_cast<float>(tokens_.integer("stroke.hairline")));
    auto top = departuresArea();
    const auto row = tokens_.integer("metric.history.rowHeight");
    g.setColour(tokens_.colour("color.text.primary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.label", "font.weight.semibold"));
    g.drawText(tr("Nouveau projet. Par quoi tu commences ?"),
               top.removeFromTop(row),
               juce::Justification::centredLeft,
               true);
    if (departuresFolded())
        return; // a song dropped on the card is still read
    g.setColour(tokens_.colour("color.text.secondary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    g.drawText(tr("Dépose ici un morceau que tu aimes, ou :"),
               top.removeFromTop(row),
               juce::Justification::centredLeft,
               true);
}

} // namespace daw::ui
