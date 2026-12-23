// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

// Generation in a band of the canvas: the piano roll's gesture,
// where the notes are.
//
// The zone is a range of one pattern, for one track:
//   Shift + drag in a band       draws it, in the block under the hand
//   or, without one              the range of the picked notes, when they are
//                                all in one row
//   or, without either           the whole pattern, in the band under the hand
// Then Ctrl+G opens the generation window docked under the canvas, Enter
// reads the prompt, the proposal is drawn in grey in the band of that track,
// in every block of the pattern (it is the pattern that will change),
// Alt + wheel over it or the arrows of the window walk through the variants,
// Ctrl+Space listens, Tab writes it as one group from the generator, Escape
// drops it. Notes already in the zone are reworked rather than written over,
// as in the piano roll.
//
// What changes from the piano roll: the zone is drawn in the band, not on a
// ruler the song shares; it stops at the edge of the block it starts in; the
// band grows to show the proposal while it is shown; and there is no header
// with a « Générer » button: Ctrl+G only.
//
// Nothing here writes the project but acceptBand(), which sends one group.

#include "daw/domain/Tr.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/generation/Phrase.h"
#include "daw/domain/rights/Rights.h"
#include "daw/ui/model/Assistants.h"
#include "daw/ui/model/NewProject.h"
#include "daw/ui/model/PatternEditing.h"
#include "daw/ui/model/StyleLearning.h"
#include "daw/ui/model/StyleSource.h"
#include "daw/ui/panels/CanvasPanel.h"

#include <algorithm>
#include <cmath>

namespace daw::ui
{
namespace
{

constexpr double stepBeats = 0.25;

} // namespace

// --- the zone ----------------------------------------------------------------------

std::optional<CanvasPanel::BandTarget> CanvasPanel::bandTarget() const
{
    if (bandRange_.has_value())
        return bandRange_;

    // The picked notes, when they are all in one row.
    if (!pickedNotes_.empty())
    {
        const auto row = pickedNotes_.front().clip;
        const auto sameRow = std::all_of(pickedNotes_.begin(),
                                         pickedNotes_.end(),
                                         [row](const PickedNote& one) { return one.clip == row; });
        const auto placement = shownPlacement(pickedNotes_.front().placement);
        const auto* pattern = placement.has_value() ? state_.findPattern(placement->patternId) : nullptr;
        const auto* clip = pattern != nullptr
                               ? pattern->findClipForTrack(
                                     [&]
                                     {
                                         const auto* found = state_.findClip(row);
                                         return found != nullptr ? found->trackId : domain::TrackId{};
                                     }())
                               : nullptr;
        if (clip != nullptr && clip->id != row)
            clip = nullptr;
        if (sameRow && clip != nullptr)
        {
            auto from = pattern->lengthBeats;
            auto to = 0.0;
            for (const auto& note : clip->notes)
            {
                if (!isPickedNote(note.id))
                    continue;
                from = std::min(from, note.startBeats);
                to = std::max(to, note.startBeats + note.lengthBeats);
            }
            from = std::floor(from / stepBeats + 1e-9) * stepBeats;
            to = std::min(pattern->lengthBeats, std::ceil(to / stepBeats - 1e-9) * stepBeats);
            if (to > from)
                return BandTarget{placement->id, pattern->id, clip->trackId, from, to};
        }
    }

    // The band under the hand: the whole pattern.
    if (const auto spot = spotAt(pointer_); spot.has_value())
        return BandTarget{spot->placement, spot->pattern, spot->band.band.track, 0.0, spot->patternLength};
    return std::nullopt;
}

bool CanvasPanel::bandRangeMouseDown(const juce::MouseEvent& event)
{
    if (!event.mods.isShiftDown() || event.mods.isCtrlDown() || event.mods.isRightButtonDown())
        return false;
    // On a note, Maj duplicates it, as FL: the zone starts beside the notes.
    const auto spot = spotAt(event.getPosition());
    if (!spot.has_value() || spot->edge != 0 || spot->note.has_value())
        return false;

    const auto anchor = std::clamp(
        std::floor(spot->beats / stepBeats) * stepBeats, 0.0, std::max(0.0, spot->patternLength - stepBeats));
    rangeAnchor_ = anchor;
    bandRange_ =
        BandTarget{spot->placement, spot->pattern, spot->band.band.track, anchor, anchor + stepBeats};
    repaint();
    return true;
}

bool CanvasPanel::bandRangeMouseDrag(const juce::MouseEvent& event)
{
    if (!rangeAnchor_.has_value() || !bandRange_.has_value())
        return false;
    const auto placement = shownPlacement(bandRange_->placement);
    const auto* pattern = placement.has_value() ? state_.findPattern(placement->patternId) : nullptr;
    if (pattern == nullptr)
        return true;

    // Whole sixteenths, inside the block the zone started in.
    const auto beats =
        std::clamp(beatAtX(event.getPosition().getX()) - placement->startBeats, 0.0, pattern->lengthBeats);
    const auto here = std::floor(beats / stepBeats) * stepBeats;
    bandRange_->fromBeats = std::min(*rangeAnchor_, here);
    bandRange_->toBeats = std::min(pattern->lengthBeats, std::max(*rangeAnchor_, here) + stepBeats);
    repaint();
    return true;
}

bool CanvasPanel::bandRangeMouseUp()
{
    if (!rangeAnchor_.has_value())
        return false;
    rangeAnchor_.reset();
    return true;
}

// --- keys --------------------------------------------------------------------------

bool CanvasPanel::bandGenKey(const juce::KeyPress& key)
{
    if (key == juce::KeyPress{'g', juce::ModifierKeys::ctrlModifier, 0} && !zone_.has_value())
    {
        openBandPrompt();
        return true;
    }

    if (key == juce::KeyPress::escapeKey)
    {
        if (bandGen_.has_value())
            closeBand();
        else if (bandRange_.has_value())
            bandRange_.reset();
        else
            return false;
        repaint();
        return true;
    }

    if (!bandGen_.has_value())
        return false;

    if (key == juce::KeyPress::tabKey)
    {
        acceptBand();
        return true;
    }
    if (key == juce::KeyPress{juce::KeyPress::spaceKey, juce::ModifierKeys::ctrlModifier, 0})
    {
        toggleBandListening();
        return true;
    }
    if (key == juce::KeyPress::returnKey)
    {
        generateInBand();
        return true;
    }
    return false;
}

// --- the window --------------------------------------------------------------------

void CanvasPanel::openBandPrompt()
{
    const auto where = bandTarget();
    if (!where.has_value())
        return;

    closeBand();
    closeZone();
    eraseSuite(); // Tab and Escape go to what the window proposes
    bandGen_ = BandGeneration{};
    bandGen_->where = *where;
    bandRange_ = where;

    bar_.open(tr(bandZoneHasNotes() ? "par ex. : une basse sombre en croches"
                                    : "par ex. : des accords tristes en la mineur"));
    bar_.setVisible(true);
    resized();
    bar_.field().grabKeyboardFocus();
    repaint();
}

void CanvasPanel::askAssistant()
{
    const auto words = bar_.field().getText().trim().toStdString();
    if (words.empty())
    {
        bar_.showMessage(tr("Écris d'abord ce que tu veux entendre."));
        return;
    }

    std::string phrase;
    if (bandGen_.has_value())
    {
        const auto& where = bandGen_->where;
        const auto* track = state_.findTrack(where.track);
        const auto* pattern = state_.findPattern(where.pattern);
        if (track == nullptr || pattern == nullptr)
            return closeBand();
        phrase = terminal::rangePhrase(words,
                                       track->name,
                                       patternEditing::displayName(state_, *pattern),
                                       where.fromBeats,
                                       where.toBeats,
                                       state_.beatsPerBar());
        closeBand();
    }
    else if (zone_.has_value())
    {
        std::vector<std::string> lines;
        for (int lane = zone_->firstLane; lane <= zone_->lastLane && lane < freeLaneCount(); ++lane)
            lines.push_back(laneLabel(state_.lanes()[static_cast<std::size_t>(lane)], lane).toStdString());
        if (lines.empty())
            return closeZone(); // an undo took its lines away
        phrase = terminal::linesPhrase(words, lines, zone_->fromBeats, zone_->toBeats, state_.beatsPerBar());
        closeZone();
    }
    if (phrase.empty())
        return;
    // The big window of the roll stays over the main one: it would hide the terminal the phrase goes to.
    if (inWindow_)
        rollWindow_.attach();
    // Last: the panel gives the keys to the terminal, whose Entrée is the person's. The words stay in this
    // window's field.
    proof_.lay(std::move(phrase));
}

bool CanvasPanel::bandZoneHasNotes() const
{
    if (!bandGen_.has_value())
        return false;
    const auto& where = bandGen_->where;
    const auto* pattern = state_.findPattern(where.pattern);
    const auto* row = pattern != nullptr ? pattern->findClipForTrack(where.track) : nullptr;
    return row != nullptr &&
           std::any_of(row->notes.begin(),
                       row->notes.end(),
                       [&where](const domain::Note& note)
                       { return note.startBeats < where.toBeats && note.startBeats >= where.fromBeats; });
}

void CanvasPanel::generateInBand()
{
    // A try of the Proof panel's cards has no window: its Entrée never answers the words left in the field.
    if (!bandGen_.has_value() || !bar_.isVisible())
        return;
    const auto text = bar_.field().getText().trim();
    if (text.isEmpty())
    {
        bar_.showMessage(tr("Écris d'abord ce que tu veux entendre."));
        return;
    }
    if (!domain::rights::allows(domain::rights::Feature::generation))
    {
        bar_.showMessage(
            juce::String::fromUTF8(domain::rights::refusal(domain::rights::Feature::generation).c_str()));
        return;
    }

    // Enter on the same words asks for another answer.
    if (bandProposing() && text == bandGen_->prompted)
    {
        showBandVariant(+1);
        return;
    }
    const auto where = bandGen_->where;
    if (state_.findTrack(where.track) == nullptr)
        return;
    const auto hasNotes = bandZoneHasNotes();

    // The grey notes of an older prompt leave: they answer another question.
    // Listening goes on, and takes the new ones when they come.
    bandGen_->proposal.reset();
    bandGen_->rework.reset();
    setGhosts({});
    bandGen_->prompted = text;
    proposeInBand(where, PromptReader::parse(text.toStdString(), hasNotes));
}

void CanvasPanel::proposeInBand(const BandTarget& where, const PromptReader::Reading& reading)
{
    // « humanise » is the trial of Ctrl+H on the notes of the zone.
    if (auto notes = reading.humanize ? zoneNotes(where) : std::vector<PickedNote>{}; !notes.empty())
    {
        closeBand();
        bandRange_.reset(); // Échap refuses the trial, as after Ctrl+H
        beginHumanize(std::move(notes), false);
        return;
    }

    const auto& base = styleModel();
    auto* learning = styleLearning();
    const auto started = juce::Time::getMillisecondCounterHiRes();
    auto model = learning != nullptr ? learning->model(state_, base)
                                     : std::shared_ptr<const domain::generation::StyleModel>{
                                           std::shared_ptr<const domain::generation::StyleModel>{}, &base};
    lastStyleMs_ = juce::Time::getMillisecondCounterHiRes() - started;

    domain::generation::Role role{};
    if (bandZoneHasNotes())
    {
        const auto how = reading.transform.value_or(domain::generation::Transform::keepRhythm);
        auto opened = TransformProposal::open(state_,
                                              where.pattern,
                                              where.track,
                                              where.fromBeats,
                                              where.toBeats,
                                              reading.interpretation,
                                              how,
                                              std::move(model),
                                              stems_.unkeptTracks());
        if (!opened)
        {
            bar_.showMessage(tr("Rien à retoucher dans cette zone."));
            return;
        }
        bandGen_->rework = std::move(opened).value();
        role = bandGen_->rework->constraints().role.value;
    }
    else
    {
        auto opened = GhostProposal::open(state_,
                                          where.pattern,
                                          where.track,
                                          where.fromBeats,
                                          where.toBeats,
                                          reading.interpretation,
                                          std::move(model),
                                          stems_.unkeptTracks());
        if (!opened)
        {
            bar_.showMessage(
                tr("Rien à proposer dans cette zone : élargis-la, ou écris quelques notes dedans."));
            return;
        }
        bandGen_->proposal = std::move(opened).value();
        role = bandGen_->proposal->constraints().role.value;
    }
    bandGen_->styleShare = learning != nullptr ? learning->share(role) : 0.0;
    bandGen_->styleLine =
        juce::String::fromUTF8((learning != nullptr ? learning->describe(role) : base.origin()).c_str());
    setGhosts(bandGen_->proposal.has_value() ? bandGen_->proposal->notes() : bandGen_->rework->notes());
    showBandProposal();
    listenBandAgain();
    juce::Logger::writeToLog("generation (canvas): " + proposalLine() + juce::String::fromUTF8(" · ") +
                             juce::String(bandGen_->ghosts.size()) + juce::String::fromUTF8(" notes · ") +
                             juce::String(lastGenerationMs(), 2) + juce::String::fromUTF8(" ms · style en ") +
                             juce::String(lastStyleMs_, 2) + " ms");
}

bool CanvasPanel::bandProposing() const
{
    return bandGen_.has_value() && (bandGen_->proposal.has_value() || bandGen_->rework.has_value());
}

void CanvasPanel::showBandProposal()
{
    if (!bandProposing())
        return;
    auto& gen = *bandGen_;

    GenerationPanel::Shown shown;
    shown.sentence = proposalSentence();
    if (const auto& read = *bandInterpretation(); !read.ignored.empty())
    {
        shown.unused = tr("Je n'ai pas utilisé :");
        for (const auto& word : read.ignored)
            shown.unused << " " << juce::String::fromUTF8(word.c_str());
    }
    shown.details = proposalLine();
    shown.rank = variantRank();
    shown.drawn = gen.proposal.has_value() ? gen.proposal->drawn() : gen.rework->drawn();
    bar_.showProposal(shown);
    publishTrial();
    repaint();
}

int CanvasPanel::variantRank() const noexcept
{
    if (!bandGen_.has_value())
        return -1;
    if (bandGen_->proposal.has_value())
        return bandGen_->proposal->rank();
    return bandGen_->rework.has_value() ? bandGen_->rework->rank() : -1;
}

// What was read in the words.
const domain::generation::Interpretation* CanvasPanel::bandInterpretation() const
{
    if (!bandGen_.has_value())
        return nullptr;
    if (bandGen_->proposal.has_value())
        return &bandGen_->proposal->interpretation();
    return bandGen_->rework.has_value() ? &bandGen_->rework->interpretation() : nullptr;
}

double CanvasPanel::lastGenerationMs() const noexcept
{
    return bandGen_.has_value() && bandGen_->proposal.has_value() ? bandGen_->proposal->lastDrawMs() : 0.0;
}

juce::String CanvasPanel::proposalSentence() const
{
    if (!bandProposing())
        return {};
    const auto& gen = *bandGen_;
    // A rework says what it did to the notes, in a musician's words.
    if (gen.rework.has_value())
        return juce::String::fromUTF8(
            std::string{domain::generation::describe(gen.rework->transform())}.c_str());

    const domain::generation::PhraseInput input{gen.proposal->constraints(),
                                                gen.proposal->toBeats() - gen.proposal->fromBeats(),
                                                state_.beatsPerBar(),
                                                gen.styleShare};
    return juce::String::fromUTF8(domain::generation::phrase(input).c_str());
}

juce::String CanvasPanel::proposalLine() const
{
    if (!bandProposing())
        return {};
    const auto& gen = *bandGen_;

    const auto& constraints =
        gen.proposal.has_value() ? gen.proposal->constraints() : gen.rework->constraints();
    auto line = juce::String::fromUTF8(domain::generation::describe(constraints).c_str());
    if (gen.rework.has_value())
        line << tr(" · retouche : {1} ({2} notes)",
                   domain::generation::nameOf(gen.rework->transform()),
                   gen.rework->source().size());
    line << tr(" · variante {1}/{2}",
               (variantRank() + 1),
               (gen.proposal.has_value() ? gen.proposal->drawn() : gen.rework->drawn()));
    line << tr(" · style : {1}", gen.styleLine);

    const auto& read = *bandInterpretation();
    if (!read.ignored.empty())
    {
        line << juce::String{tr(" · ignoré :")};
        for (const auto& word : read.ignored)
            line << " " << juce::String::fromUTF8(word.c_str());
    }
    for (const auto& conflict : read.conflicts)
        line << " · " << juce::String::fromUTF8(conflict.c_str());
    return line;
}

void CanvasPanel::showBandVariant(int delta)
{
    if (!bandProposing())
        return;
    auto& gen = *bandGen_;
    const auto before = gen.proposal.has_value() ? gen.proposal->rank() : gen.rework->rank();
    const auto after = gen.proposal.has_value() ? gen.proposal->shift(delta) : gen.rework->shift(delta);
    if (after == before)
        return;
    setGhosts(gen.proposal.has_value() ? gen.proposal->notes() : gen.rework->notes());
    showBandProposal();
    listenBandAgain();
}

// The ghosts can reach rows the band does not show: the band grows while
// they are on screen, and the lines under it move.
void CanvasPanel::setGhosts(std::vector<domain::generation::GhostNote> ghosts)
{
    if (!bandGen_.has_value())
        return;
    bandGen_->ghosts = std::move(ghosts);
    ++version_;
    updateScrollBars();
    repaint();
}

void CanvasPanel::acceptBand()
{
    if (!bandProposing())
        return;
    auto gen = std::move(*bandGen_);
    // Nothing left to propose, and the channel made is kept, not refused:
    // closeBand must neither read the moved proposal nor undo the channel.
    bandGen_ = BandGeneration{};
    closeBand();
    bandRange_.reset();

    const auto& where = gen.where;
    const auto* pattern = state_.findPattern(where.pattern);
    if (pattern == nullptr)
        return;

    std::vector<std::unique_ptr<domain::Command>> commands;
    domain::ClipId row{};
    if (const auto* clip = pattern->findClipForTrack(where.track); clip != nullptr)
        row = clip->id;
    else
    {
        auto opening = patternEditing::rowFor(state_, where.pattern, where.track);
        row = opening.clipId;
        commands = std::move(opening.opening);
    }

    auto acceptance =
        gen.proposal.has_value() ? gen.proposal->accept(state_, row) : gen.rework->accept(state_, row);
    for (auto& command : acceptance.commands)
        commands.push_back(std::move(command));
    if (commands.empty())
        return;

    // The channel for the chords is created here, in the group kept: one Ctrl+Z
    // takes both, and a refusal leaves nothing to undo.
    if (gen.made.has_value())
    {
        // On the piano of Proof, as it was heard during the trial.
        commands.insert(
            commands.begin(),
            std::make_unique<domain::InsertPlugin>(gen.made->track, newProject::pianoInstance(), 0));
        commands.insert(
            commands.begin(),
            std::make_unique<domain::AddTrack>(gen.made->track, tr("Accords"), 0.0, gen.made->insert));
    }

    const auto added = acceptance.added;
    if (!bus_.executeGroup(std::move(commands), acceptance.group).ok())
        return;

    // What is kept orders the Proof panel's reworks, wherever it came from.
    if (gen.rework.has_value())
        proof_.count(domain::generation::nameOf(gen.rework->transform()));
    else if (gen.fromProof.has_value())
        proof_.count(proof::key(*gen.fromProof));

    pickedNotes_.clear();
    selected_.clear();
    for (const auto id : added)
        pickedNotes_.push_back({where.placement, row, id});
    juce::Logger::writeToLog("generation (canvas): accepted " + juce::String(static_cast<int>(added.size())) +
                             " notes");
    repaint();
}

void CanvasPanel::closeBand()
{
    if (!bandGen_.has_value())
        return;
    stopListening();
    bandGen_.reset();
    publishTrial();
    ++version_;
    updateScrollBars();
    if (bar_.isVisible())
    {
        bar_.setVisible(false);
        resized();
    }
    grabKeyboardFocus();
    repaint();
}

// The project changed under the proposal: the rules, kept in the
// proposal itself.
void CanvasPanel::refreshBand()
{
    if (!bandProposing())
        return;
    auto& gen = *bandGen_;
    // The chords' channel is not in the project during the trial: read with it.
    const auto withChords = gen.made.has_value() ? withChordsChannel(*gen.made) : std::nullopt;
    const auto& read = withChords.has_value() ? *withChords : state_;
    switch (gen.proposal.has_value() ? gen.proposal->refresh(read) : gen.rework->refresh(read))
    {
    case GhostProposal::Refresh::closed:
        closeBand();
        return;
    case GhostProposal::Refresh::regenerated:
        setGhosts(gen.proposal.has_value() ? gen.proposal->notes() : gen.rework->notes());
        showBandProposal();
        listenBandAgain();
        break;
    case GhostProposal::Refresh::unchanged:
        break;
    }
}

// Alt + wheel over the proposal: its variants (the grammar: Alt + wheel
// tunes what is under the hand).
bool CanvasPanel::bandGenWheel(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    if (!bandProposing() || !event.mods.isAltDown() || wheel.deltaY == 0.0f)
        return false;
    const auto spot = spotAt(event.getPosition());
    const auto& where = bandGen_->where;
    if (!spot.has_value() || spot->pattern != where.pattern || spot->band.band.track != where.track ||
        spot->beats < where.fromBeats || spot->beats >= where.toBeats)
        return false;
    showBandVariant(wheel.deltaY > 0.0f ? -1 : +1);
    return true;
}

// --- listening ---------------------------------------------------------------------

void CanvasPanel::toggleBandListening()
{
    if (listeningHere_)
    {
        stopListening();
        return;
    }
    if (!bandProposing())
        return;
    const auto& where = bandGen_->where;
    ListeningHost::Line line{where.track, where.pattern, where.fromBeats, where.toBeats, bandGen_->ghosts};
    if (bandGen_->made.has_value())
        line.newChannel = tr("Accords");
    const auto refused = listening_.listen({line});
    if (!refused.empty())
    {
        bar_.showMessage(juce::String::fromUTF8(refused.c_str()));
        return;
    }
    listeningHere_ = true;
    listening_.onEnded = [this]
    {
        listeningHere_ = false;
        listening_.onEnded = nullptr;
        bar_.setListening(false);
        publishTrial();
    };
    bar_.setListening(true);
    publishTrial();
}

void CanvasPanel::listenBandAgain()
{
    if (!listeningHere_ || !bandProposing())
        return;
    const auto& where = bandGen_->where;
    ListeningHost::Line line{where.track, where.pattern, where.fromBeats, where.toBeats, bandGen_->ghosts};
    if (bandGen_->made.has_value())
        line.newChannel = tr("Accords");
    if (!listening_.listen({line}).empty())
        stopListening();
}

void CanvasPanel::stopListening()
{
    stopZoneListening();
    publishTrial();
}

// --- painting ----------------------------------------------------------------------

void CanvasPanel::paintBandGeneration(juce::Graphics& g,
                                      const domain::Placement& placement,
                                      const domain::Pattern& pattern,
                                      const std::vector<BandArea>& areas,
                                      juce::Rectangle<int> content) const
{
    const auto range = bandGen_.has_value() ? std::optional<BandTarget>{bandGen_->where} : bandRange_;
    if (!range.has_value() || range->pattern != pattern.id)
        return;

    g.saveState();
    g.reduceClipRegion(content);
    for (const auto& area : areas)
    {
        if (area.band.track != range->track)
            continue;
        const auto left = xForBeat(placement.startBeats + range->fromBeats);
        const auto right = xForBeat(placement.startBeats + range->toBeats);
        g.setColour(tokens_.colour("color.note.range"));
        g.fillRect(
            juce::Rectangle<int>{left, area.area.getY(), std::max(1, right - left), area.area.getHeight()});

        if (!bandGen_.has_value())
            continue;
        for (const auto& ghost : bandGen_->ghosts)
        {
            domain::Note shown{};
            shown.pitch = ghost.pitch;
            shown.startBeats = ghost.startBeats;
            shown.lengthBeats = ghost.lengthBeats;
            if (shown.pitch < area.band.low || shown.pitch > area.band.high)
                continue;
            const auto rect = noteRect(area, placement.startBeats, pattern.lengthBeats, shown);
            g.setColour(tokens_.colour("color.note.ghost"));
            g.fillRect(rect);
            g.setColour(tokens_.colour("color.note.ghostOutline"));
            g.drawRect(rect, tokens_.integer("stroke.hairline"));
        }
    }
    g.restoreState();
}

} // namespace daw::ui
