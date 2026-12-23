// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

// The canvas and the Proof panel.
//
// The canvas says what is chosen in it after every click and every key: one
// block, an audio clip, several blocks, the notes picked in one row, or
// nothing. And it tries what the panel asks where the notes are: a rework of
// the block, or chords under it, drawn in grey in the band by the path,
// without the generation window. Tab, Escape and Alt + wheel keep working on
// it; the panel's card says the same proposal and keeps or refuses it.
//
// The chords go in the block's pattern, on the project's chords channel, so
// that the generator hears the block (it reads the other rows of the
// pattern). With none, a channel « Accords » is made at once to be heard and
// drawn, undone with a refusal, and written again in the group kept: one
// Ctrl+Z takes everything back.

#include "daw/domain/Tr.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/generation/Phrase.h"
#include "daw/domain/rights/Rights.h"
#include "daw/ui/model/StyleLearning.h"
#include "daw/ui/model/StyleSource.h"
#include "daw/ui/panels/CanvasPanel.h"

#include <algorithm>
#include <cctype>
#include <limits>
#include <utility>

namespace daw::ui
{

void CanvasPanel::mouseDown(const juce::MouseEvent& event)
{
    endDepartures(); // the first gesture here: the canvas is the person's
    heldTimeline_.reset();
    // The suite in grey first (CanvasSuite.cpp): a click erases it, and still does what it does.
    if (!suiteMouseDown(event.getPosition()))
        mouseDownHere(event);
    publishFocus();
}

void CanvasPanel::mouseUp(const juce::MouseEvent& event)
{
    if (const auto sounding = std::exchange(soundingNote_, std::nullopt); sounding.has_value())
        live_.playKey(*sounding, false);
    mouseUpHere(event);
    // The timeline follows the song again, once the hand is up.
    heldTimeline_.reset();
    updateScrollBars();
    repaint();
    suiteMouseUp();
    publishFocus();
}

bool CanvasPanel::keyPressed(const juce::KeyPress& key)
{
    endDepartures();
    const auto used = suiteKey(key) || keyPressedHere(key);
    publishFocus();
    return used;
}

proof::Focus CanvasPanel::canvasFocus() const
{
    proof::Focus focus;

    // The notes picked, when they are all in one row: their range.
    if (!pickedNotes_.empty())
    {
        const auto row = pickedNotes_.front().clip;
        const auto* clip = state_.findClip(row);
        const auto sameRow = std::all_of(pickedNotes_.begin(),
                                         pickedNotes_.end(),
                                         [row](const PickedNote& one) { return one.clip == row; });
        if (sameRow && clip != nullptr)
        {
            focus.kind = proof::Focus::Kind::notes;
            focus.placement = pickedNotes_.front().placement;
            focus.track = clip->trackId;
            focus.fromBeats = std::numeric_limits<double>::max();
            for (const auto& note : clip->notes)
            {
                if (!isPickedNote(note.id))
                    continue;
                focus.fromBeats = std::min(focus.fromBeats, note.startBeats);
                focus.toBeats = std::max(focus.toBeats, note.startBeats + note.lengthBeats);
                ++focus.count;
            }
            if (focus.count > 0)
                return focus;
        }
        return proof::Focus{};
    }

    if (selected_.size() > 1)
    {
        focus.kind = proof::Focus::Kind::several;
        focus.count = static_cast<int>(selected_.size());
    }
    else if (selected_.size() == 1)
    {
        const auto& item = selected_.front();
        if (item.audio)
        {
            if (const auto id = domain::AudioClipId::parse(item.id); id.ok())
            {
                focus.kind = proof::Focus::Kind::audioClip;
                focus.audio = id.value();
            }
        }
        else if (const auto id = domain::PlacementId::parse(item.id); id.ok())
        {
            focus.kind = proof::Focus::Kind::block;
            focus.placement = id.value();
        }
    }
    return focus;
}

void CanvasPanel::publishFocus()
{
    proof_.setFocus(canvasFocus());
}

void CanvasPanel::publishTrial()
{
    if (inWindow_)
        return;
    // « La suite »: its card says what is proposed; « Garder » is Tab.
    if (suiteShown() && suite_->fromProof)
    {
        ProofDesk::Trial trial;
        trial.open = true;
        trial.action = proof::Action::suite;
        trial.sentence = suiteSentence();
        // Espace refused by the listening: said on the card, not only in daw.log.
        if (!suiteRefusal_.empty())
            trial.sentence += " " + suiteRefusal_;
        trial.rank = suite_->rank;
        trial.drawn = static_cast<int>(suite_->drawn.size());
        trial.listening = listeningSuite_;
        proof_.setTrial(trial);
        return;
    }
    if (humanize_.has_value() && humanize_->fromProof)
    {
        ProofDesk::Trial trial;
        trial.open = true;
        trial.action = proof::Action::humanize;
        trial.sentence = tr("{1} ; le rôle et l'ampleur se règlent en haut de la toile.", humanizeLine());
        trial.after = humanize_->after;
        proof_.setTrial(trial);
        return;
    }
    if (!bandProposing() || !bandGen_->fromProof.has_value())
    {
        if (proof_.trial().open)
            proof_.setTrial({});
        return;
    }
    const auto& gen = *bandGen_;
    ProofDesk::Trial trial;
    trial.open = true;
    trial.action = *gen.fromProof;
    auto sentence = proposalSentence().toStdString();
    const auto count = static_cast<int>(gen.ghosts.size());
    if (gen.rework.has_value())
        sentence += tr(" : {1}{1| note| notes} pour {2}.", count, gen.rework->source().size());
    else if (gen.made.has_value())
        sentence += tr(" ({1} notes), sur « Accords », un canal neuf à « Garder ».", count);
    else if (const auto* track = state_.findTrack(gen.where.track); track != nullptr)
        sentence += tr(" ({1} notes), sur « {2} ».", count, track->name);
    trial.sentence = sentence;
    trial.rank = variantRank();
    trial.drawn = gen.proposal.has_value() ? gen.proposal->drawn() : gen.rework->drawn();
    trial.listening = listeningHere_;
    proof_.setTrial(trial);
}

std::string CanvasPanel::tryOut(proof::Action action)
{
    // « Humaniser » is the trial of Ctrl+H: rules, no generation.
    const auto humanizing = action == proof::Action::humanize;
    if (!humanizing && !domain::rights::allows(domain::rights::Feature::generation))
        return domain::rights::refusal(domain::rights::Feature::generation);

    const auto& focus = proof_.focus();
    const auto target = proof::targetOf(state_, focus);
    if (!target.has_value())
        return tr("Rien à retoucher ici.");

    auto placement = focus.placement;
    if (focus.kind == proof::Focus::Kind::channel)
    {
        const auto laid = state_.placementsOf(target->pattern);
        placement = laid.empty() ? domain::PlacementId{} : laid.front()->id;
    }

    closeBand();
    closeZone();
    bandRange_.reset();

    // « La suite »: the same suite in grey as after a pause, on the row of the block.
    if (action == proof::Action::suite)
    {
        const auto* pattern = state_.findPattern(target->pattern);
        const auto* row = pattern != nullptr ? pattern->findClipForTrack(target->track) : nullptr;
        // The suite a pause shows on this row is the one the door shows, counted once.
        if (row != nullptr && suiteShown() && suite_->row == row->id && suite_->placement == placement)
        {
            suite_->fromProof = true;
            grabKeyboardFocus();
            publishTrial();
            return {};
        }
        eraseSuite();
        if (row == nullptr)
            return tr("Rien à continuer ici.");
        auto why = openSuite(placement, row->id, true);
        if (why.empty() && !suiteShown())
            return {}; // a source that answers later: the card comes with its answer
        if (!why.empty())
            why[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(why[0])));
        return why;
    }
    eraseSuite();

    if (humanizing)
    {
        // The notes picked, as Ctrl+H takes them; else those the block or the channel shows.
        beginHumanize(
            focus.kind == proof::Focus::Kind::notes
                ? pickedNotes_
                : zoneNotes({placement, target->pattern, target->track, target->fromBeats, target->toBeats}),
            true);
        if (!humanize_.has_value())
            return tr("Rien à humaniser ici.");
        grabKeyboardFocus();
        return {};
    }

    const auto& base = styleModel();
    auto* learning = styleLearning();
    auto model = learning != nullptr ? learning->model(state_, base)
                                     : std::shared_ptr<const domain::generation::StyleModel>{
                                           std::shared_ptr<const domain::generation::StyleModel>{}, &base};

    BandGeneration gen;
    gen.where = BandTarget{placement, target->pattern, target->track, target->fromBeats, target->toBeats};
    gen.fromProof = action;
    domain::generation::Role role{};

    if (const auto transform = proof::transformOf(action); transform.has_value())
    {
        // The rework is known: no prompt, no reader, nothing leaves the machine.
        auto opened = TransformProposal::open(state_,
                                              target->pattern,
                                              target->track,
                                              target->fromBeats,
                                              target->toBeats,
                                              domain::generation::Interpretation{},
                                              *transform,
                                              std::move(model),
                                              stems_.unkeptTracks());
        if (!opened)
            return tr("Rien à retoucher ici.");
        gen.rework = std::move(opened).value();
        role = gen.rework->constraints().role.value;
    }
    else if (action == proof::Action::chordsBelow)
    {
        auto chords = proof::chordsChannel(state_, target->track);
        // No chords channel: its identifiers drawn now, the channel written by « Garder » only; the
        // proposal reads a copy of the project that has it.
        std::optional<domain::ProjectState> withChords;
        if (chords == domain::TrackId{})
        {
            gen.made = BandGeneration::Made{domain::TrackId::generate(), domain::TrackId::generate()};
            chords = gen.made->track;
            withChords = withChordsChannel(*gen.made);
            if (!withChords.has_value())
                return tr("Le canal « Accords » n'a pas pu être préparé.");
        }
        domain::generation::Interpretation chordal;
        chordal.constraints.role = domain::generation::Role::chords;
        auto opened = GhostProposal::open(withChords.has_value() ? *withChords : state_,
                                          target->pattern,
                                          chords,
                                          target->fromBeats,
                                          target->toBeats,
                                          chordal,
                                          std::move(model),
                                          stems_.unkeptTracks());
        if (!opened)
            return tr("Aucun accord sous ces notes : écris-en quelques-unes de plus.");
        gen.where.track = chords;
        gen.proposal = std::move(opened).value();
        role = domain::generation::Role::chords;
    }
    else
    {
        return tr("Cette action ne se fait pas dans la toile.");
    }

    gen.styleShare = learning != nullptr ? learning->share(role) : 0.0;
    gen.styleLine =
        juce::String::fromUTF8((learning != nullptr ? learning->describe(role) : base.origin()).c_str());
    bandGen_ = std::move(gen);
    bandRange_ = bandGen_->where;
    setGhosts(bandGen_->proposal.has_value() ? bandGen_->proposal->notes() : bandGen_->rework->notes());
    showBandProposal();
    grabKeyboardFocus();
    juce::Logger::writeToLog("proof: " + juce::String{std::string{proof::key(action)}} +
                             juce::String::fromUTF8(" · ") +
                             juce::String(static_cast<int>(bandGen_->ghosts.size())) + " notes");
    return {};
}

std::optional<domain::ProjectState> CanvasPanel::withChordsChannel(const BandGeneration::Made& made) const
{
    // A copy of the project that has the channel « Garder » would create: what the proposal reads.
    auto copy = state_;
    if (!domain::AddTrack{made.track, tr("Accords"), 0.0, made.insert}.apply(copy).ok())
        return std::nullopt;
    return copy;
}

void CanvasPanel::shift(int delta)
{
    if (suiteShown())
        shiftSuite(delta);
    else
        showBandVariant(delta);
}

void CanvasPanel::listen()
{
    if (suiteShown())
        toggleSuiteListening();
    else
        toggleBandListening();
}

// The card is the trial of « Humaniser » only when the panel opened it (publishTrial).
void CanvasPanel::keep()
{
    if (suiteShown())
        keepSuite();
    else if (humanize_.has_value() && humanize_->fromProof)
        endHumanize(true);
    else
        acceptBand();
}

void CanvasPanel::refuse()
{
    if (suiteShown())
    {
        eraseSuite();
        return;
    }
    if (humanize_.has_value() && humanize_->fromProof)
    {
        endHumanize(false);
        return;
    }
    closeBand();
    bandRange_.reset();
}

void CanvasPanel::beforeAfter(bool after)
{
    if (humanize_.has_value() && humanize_->after != after)
        toggleHumanize();
}

std::vector<CanvasPanel::PickedNote> CanvasPanel::zoneNotes(const BandTarget& zone) const
{
    std::vector<PickedNote> out;
    const auto* pattern = state_.findPattern(zone.pattern);
    const auto* row = pattern != nullptr ? pattern->findClipForTrack(zone.track) : nullptr;
    if (row == nullptr)
        return out;
    constexpr double epsilon = 1e-6; // as the generation reads a zone (Transform.cpp)
    for (const auto& note : row->notes)
        if (note.startBeats >= zone.fromBeats - epsilon && note.startBeats < zone.toBeats - epsilon)
            out.push_back(PickedNote{zone.placement, row->id, note.id});
    return out;
}

} // namespace daw::ui
