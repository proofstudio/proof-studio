// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/ReplaceView.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/direction/Direction.h"
#include "daw/ui/DialogLayout.h"
#include "daw/ui/model/NewProject.h"
#include "daw/ui/model/SampleTuning.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace daw::ui
{
namespace
{

using domain::kit::Word;

constexpr std::array allWords{Word::brighter,
                              Word::darker,
                              Word::shorter,
                              Word::longer,
                              Word::lower,
                              Word::higher,
                              Word::softer,
                              Word::drier,
                              Word::alike};

juce::String utf8(const std::string& text)
{
    return juce::String::fromUTF8(text.c_str());
}

std::string fileName(const std::string& path)
{
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// What a phrase said that is not measured: refused words, then the ones ignored; a space after.
std::string unmeasured(const std::vector<std::string>& refused, const std::vector<std::string>& ignored)
{
    const auto quoted = [](const std::vector<std::string>& words)
    {
        std::string out;
        for (const auto& word : words)
            out += (out.empty() ? "" : ", ") + domain::quoted(word);
        return out;
    };
    std::string out;
    if (!refused.empty())
        out += tr("Je ne sais pas mesurer {1}. ", quoted(refused));
    if (!ignored.empty())
        out += tr("{1} : ignoré{2<2|. |s. }", quoted(ignored), ignored.size());
    return out;
}

// « Kick généré », « Caisse claire générée »: what the channel's sample is called once kept.
std::string generatedName(domain::kit::Role role)
{
    auto name = std::string{domain::kit::nameOf(role)};
    if (!name.empty() && name[0] >= 'a' && name[0] <= 'z')
        name[0] = static_cast<char>(name[0] - 'a' + 'A');
    const auto feminine = role == domain::kit::Role::snare || role == domain::kit::Role::bass808;
    return tr(feminine ? "{1} générée" : "{1} généré", name);
}

std::string words(const std::vector<Word>& asked)
{
    std::string out;
    for (const auto word : asked)
        out += (out.empty() ? "" : ", ") + domain::quoted(domain::kit::nameOf(word));
    return out;
}

std::string described(const domain::kit::Features& features, domain::kit::Role role)
{
    std::string text{domain::kit::nameOf(role)};
    text += " · " + std::to_string(static_cast<int>(std::lround(features.lengthSeconds * 1000.0))) + " ms";
    text += tr(" · brillance {1} kHz", domain::written(features.centroidHz / 1000.0, 1));
    if (features.pitched)
        text += " · " + describePitch(features.pitchClass, features.cents);
    return text;
}

} // namespace

// --- a proposal -----------------------------------------------------------------------

ReplaceView::ProposalButton::ProposalButton(ReplaceView& owner)
    : juce::Button({})
    , owner_(owner)
{
    setClickingTogglesState(false);
}

void ReplaceView::ProposalButton::paintButton(juce::Graphics& g, bool highlighted, bool down)
{
    const auto& tokens = owner_.tokens_;
    auto box = getLocalBounds();
    g.setColour(tokens.colour(getToggleState()      ? "color.state.selected"
                              : down || highlighted ? "color.state.hover"
                                                    : "color.surface.raised"));
    g.fillRect(
        box.withTrimmedTop(tokens.integer("space.xxs")).withTrimmedBottom(tokens.integer("space.xxs")));
    box.removeFromLeft(tokens.integer("space.sm"));
    auto top = box.removeFromTop(box.getHeight() / 2);
    g.setColour(tokens.colour("color.text.primary"));
    g.setFont(owner_.lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
    g.drawText(name, top, juce::Justification::bottomLeft, true);
    g.setColour(tokens.colour("color.text.secondary"));
    g.setFont(owner_.lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    g.drawText(why, box, juce::Justification::topLeft, true);
}

// --- what scrolls -----------------------------------------------------------------------

ReplaceView::Content::Content(ReplaceView& owner)
    : owner_(owner)
{
}

void ReplaceView::Content::paint(juce::Graphics& g)
{
    const auto& tokens = owner_.tokens_;
    if (owner_.hasGenerateRow())
    {
        // Under « Générer », the whole width: what it asks, does or did; then the words it leaves out and
        // why.
        const auto row = tokens.integer("metric.history.rowHeight");
        auto line = juce::Rectangle<int>{0, owner_.generate_.getBottom(), getWidth(), row};
        if (owner_.generating())
        {
            // The ring, then the line, then the time since « Générer ».
            if (!owner_.ring_.running())
                owner_.ring_.start();
            const auto side = tokens.integer("metric.wait.ringRow");
            const auto loaded = owner_.sounds_.stage() == SoundHost::Stage::ready;
            owner_.ring_.paint(g,
                               line.removeFromLeft(side).withSizeKeepingCentre(side, side),
                               loaded ? owner_.sounds_.doneOf(*owner_.batch_->asked) : std::nullopt);
            line.removeFromLeft(tokens.integer("space.xs"));
            const auto clock =
                owner_.lookAndFeel_.typography().mono("font.size.caption", "font.weight.regular");
            owner_.ring_.paintElapsed(
                g,
                line.removeFromRight(juce::GlyphArrangement::getStringWidthInt(clock, "0 min 00 s")),
                clock,
                juce::Justification::centredRight);
        }
        else if (owner_.ring_.running())
            owner_.ring_.stop();
        g.setColour(tokens.colour("color.text.secondary"));
        g.setFont(owner_.lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
        g.drawFittedText(owner_.generationLine(), line, juce::Justification::centredLeft, 1);
        const auto refused = owner_.generationRefused();
        if (refused.isNotEmpty())
            g.drawFittedText(refused,
                             juce::Rectangle<int>{0, owner_.generate_.getBottom() + row, getWidth(), row},
                             juce::Justification::centredLeft,
                             1);
        // The sounds to come, under a skeleton, one place each.
        if (owner_.generating())
        {
            const auto pick = tokens.integer("metric.kit.pickHeight");
            const auto waiting = static_cast<int>(domain::kit::generated::shown - owner_.batch_->found);
            const auto top =
                owner_.generate_.getBottom() + row * 2 + static_cast<int>(owner_.generated_.size()) * pick;
            const auto inset = tokens.integer("space.xs");
            for (int place = 0; place < waiting; ++place)
                owner_.skeleton_.paintBar(g,
                                          juce::Rectangle<int>{0, top + place * pick, getWidth(), pick}
                                              .withTrimmedTop(inset)
                                              .withTrimmedBottom(inset));
        }
    }
    if (owner_.said_.isEmpty())
        return;
    // Under the field: why nothing is proposed, what was refused, how the new sound was tuned.
    auto area = getLocalBounds()
                    .withTop(owner_.phrase_.getBottom())
                    .removeFromTop(tokens.integer("metric.history.rowHeight") * 2);
    g.setColour(tokens.colour("color.text.secondary"));
    g.setFont(owner_.lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    g.drawFittedText(owner_.said_, area, juce::Justification::centredLeft, 2);
}

// --- the card ---------------------------------------------------------------------------

ReplaceView::ReplaceView(const PanelServices& services)
    : tokens_(services.tokens)
    , lookAndFeel_(services.lookAndFeel)
    , state_(services.state)
    , bus_(services.bus)
    , selection_(services.selection)
    , samples_(services.samples)
    , kit_(services.kit)
    , base_(services.base)
    , copilot_(services.copilot)
    , proof_(services.proof)
    , sounds_(services.sounds)
    , skeleton_(content_, services.tokens)
    , ring_(content_, services.tokens)
{
    for (std::size_t index = 0; index < allWords.size(); ++index)
    {
        auto& button = words_[index];
        button = std::make_unique<juce::TextButton>(utf8(std::string{domain::kit::nameOf(allWords[index])}));
        button->setClickingTogglesState(false);
        button->onClick = [this, word = allWords[index]] { toggleWord(word); };
        content_.addAndMakeVisible(*button);
    }
    for (std::size_t index = 0; index < proposals_.size(); ++index)
    {
        proposals_[index] = std::make_unique<ProposalButton>(*this);
        proposals_[index]->onClick = [this, index] { tryProposal(index); };
        content_.addChildComponent(*proposals_[index]);
    }

    phrase_.setMultiLine(false);
    phrase_.setReturnKeyStartsNewLine(false);
    lookAndFeel_.styleField(phrase_, tr("ou dis-le : un clap plus sec"));
    phrase_.onReturnKey = [this] { readPhrase(); };
    content_.addAndMakeVisible(phrase_);
    ask_.onClick = [this] { askProof(); };
    content_.addAndMakeVisible(ask_);

    kitPage_.onClick = [this] { proof_.showPage("kit"); };
    proofSounds_.onClick = [this]
    {
        if (!opened_.has_value())
            return;
        opened_->proofSounds = true;
        search();
        changed();
    };
    content_.addChildComponent(kitPage_);
    content_.addChildComponent(proofSounds_);
    generate_.onClick = [this] { generate(false); };
    again_.onClick = [this] { generate(true); };
    content_.addChildComponent(generate_);
    content_.addChildComponent(again_);
    // A short panel scrolls the card rather than cut what it proposes.
    viewport_.setViewedComponent(&content_, false);
    viewport_.setScrollBarsShown(true, false);
    addAndMakeVisible(viewport_);

    // The person measures their samples on the Kit page while the card waits: it looks again.
    kit_.addChangeListener(this);
    // The model loading, ready, failed; the setting turned on or off.
    sounds_.addChangeListener(this);
}

ReplaceView::~ReplaceView()
{
    sounds_.removeChangeListener(this);
    kit_.removeChangeListener(this);
    stopGenerating();
    sounds_.close();
}

std::string ReplaceView::open(const proof::Focus& focus)
{
    close();
    const auto* track = state_.findTrack(focus.track);
    if (track == nullptr || !track->sample.has_value())
        return tr("Ce canal ne joue pas de sample : rien à remplacer.");
    const auto bpm = state_.tempoAt(0.0);
    const auto played = samples_.measurePlayed(*track->sample, bpm);
    if (!played.has_value())
        return tr("Le son du sample n'a pas pu être lu.");
    // A sample of the project keeps no path: its name and its measure, else the channel's name.
    auto role = domain::kit::roleOf(track->sample->name, *played);
    if (!role.has_value())
        role = domain::kit::roleOf(track->name, *played);
    if (!role.has_value())
        return tr("Je ne sais pas ce que joue ce son : rien à proposer.");

    // Tuned to a note by its page: its pitch set, and heard within 5 cents of a note.
    const auto tunedClass = tunedClassOf(
        *track->sample,
        [this, &track]() -> std::optional<domain::kit::Features>
        {
            const auto kept = samples_.measureKept(*track->sample);
            return kept ? std::optional{kept->features} : std::nullopt;
        },
        bpm);

    const auto target = proof::targetOf(state_, focus);
    opened_ = Opened{track->id,
                     target.has_value() ? target->pattern : domain::PatternId{},
                     *track->sample,
                     *played,
                     *role,
                     tunedClass,
                     false};
    transportBefore_ = state_.transport();
    viewport_.setViewPosition(0, 0);
    // The model loads while the card is open: the first sound comes a render after « Générer », not a load.
    if (sounds_.enabled())
        sounds_.open();
    search();
    changed();
    return {};
}

void ReplaceView::follow()
{
    if (!opened_.has_value())
        return;
    const auto* track = state_.findTrack(opened_->track);
    // A trial undone or done again by Ctrl+Z, Ctrl+Y: « Avant » / « Après » follow; anyone else's entry
    // since leaves it where it is, no longer the card's to move.
    if (trial_.has_value() && trial_->group.has_value())
    {
        if (bus_.undoGroup() == trial_->group)
            trial_->after = true;
        else if (bus_.redoGroup() == trial_->group)
            trial_->after = false;
        else
        {
            trial_.reset();
            changed();
        }
    }
    const auto ours =
        track != nullptr && track->sample.has_value() &&
        (*track->sample == opened_->sample || (trial_.has_value() && *track->sample == trial_->sample));
    if (!ours)
    {
        stopListening();
        trial_.reset();
        stopGenerating();
        batch_.reset();
        generated_.clear();
        sounds_.close();
        opened_.reset();
        changed();
    }
}

juce::String ReplaceView::title() const
{
    const auto* track = opened_.has_value() ? state_.findTrack(opened_->track) : nullptr;
    // Short: « Remplacer le son de « Kick sec » · sur ta machine » was cut in the
    // panel.
    return tr("Remplacer « {1} »", utf8(track != nullptr ? track->name : ""));
}

juce::String ReplaceView::sentence() const
{
    if (!opened_.has_value())
        return {};
    auto text = utf8(opened_->sample.name + domain::colon() + described(opened_->features, opened_->role));
    if (opened_->tunedClass.has_value())
        text += juce::String{tr(" · accordé en {1}", utf8(domain::kit::noteName(*opened_->tunedClass)))};
    return text;
}

void ReplaceView::showAfter(bool after)
{
    if (!trial_.has_value() || trial_->after == after)
        return;
    const auto current = (trial_->after ? bus_.undoGroup() : bus_.redoGroup()) == trial_->group;
    if (current && (after ? bus_.redo().ok() : bus_.undo().ok()))
        trial_->after = after;
    changed();
}

void ReplaceView::keep()
{
    if (trial_.has_value())
    {
        if (!trial_->after && bus_.redoGroup() == trial_->group)
            static_cast<void>(bus_.redo());
        // What is kept orders the Proof panel's doors.
        proof_.count(proof::key(proof::Action::replace));
    }
    trial_.reset();
    close();
    changed();
}

void ReplaceView::refuse()
{
    close();
    changed();
}

juce::Button& ReplaceView::wordButton(Word word)
{
    return *words_[static_cast<std::size_t>(word)];
}

juce::Button* ReplaceView::proposalButton(std::size_t index)
{
    return index < proposals_.size() && proposals_[index]->isVisible() ? proposals_[index].get() : nullptr;
}

std::optional<std::size_t> ReplaceView::triedIndex() const
{
    return trial_.has_value() && !trial_->generated ? std::optional{trial_->index} : std::nullopt;
}

std::optional<std::size_t> ReplaceView::triedGenerated() const
{
    return trial_.has_value() && trial_->generated ? std::optional{trial_->index} : std::nullopt;
}

juce::Button* ReplaceView::generatedButton(std::size_t index)
{
    return index < generated_.size() && index < generatedButtons_.size() ? generatedButtons_[index].get()
                                                                         : nullptr;
}

std::string ReplaceView::generatedSaid(std::size_t index) const
{
    return index < generated_.size() ? generated_[index].said : std::string{};
}

const SoundHost::Sound* ReplaceView::generatedSound(std::size_t index) const
{
    return index < generated_.size() ? &generated_[index].sound : nullptr;
}

bool ReplaceView::hasGenerateRow() const
{
    return opened_.has_value() && sounds_.enabled();
}

bool ReplaceView::keyPressed(const juce::KeyPress& key)
{
    if (key != juce::KeyPress::escapeKey || !generating())
        return false;
    stopGenerating();
    changed();
    return true;
}

// --- looking ------------------------------------------------------------------------------

const std::vector<domain::kit::Sample>& ReplaceView::library() const
{
    return opened_.has_value() && opened_->proofSounds ? base_.proofLibrary() : kit_.library();
}

bool ReplaceView::libraryHasRole() const
{
    const auto& samples = library();
    return opened_.has_value() &&
           std::any_of(samples.begin(),
                       samples.end(),
                       [this](const domain::kit::Sample& sample) { return sample.role == opened_->role; });
}

void ReplaceView::search()
{
    found_ = {};
    said_ = {};
    librarySeen_ = library().size();
    if (!opened_.has_value())
        return;
    if (!libraryHasRole())
    {
        const auto role = std::string{domain::kit::nameOf(opened_->role)};
        said_ = utf8(opened_->proofSounds     ? tr("Aucun son de Proof ne joue « {1} ».", role)
                     : kit_.library().empty() ? tr("Tes samples ne sont pas encore mesurés.")
                                              : tr("Aucun « {1} » dans tes samples mesurés.", role));
        revealAnswer_ = true;
        return;
    }
    if (asked_.empty())
        return;
    found_ = domain::kit::replacements(opened_->features, opened_->role, library(), asked_);
    said_ = utf8(found_.said);
    revealAnswer_ = true;
}

void ReplaceView::toggleWord(Word word)
{
    // Two words at once: both steps; a word clicked again is dropped.
    if (const auto found = std::find(asked_.begin(), asked_.end(), word); found != asked_.end())
        asked_.erase(found);
    else
        asked_.push_back(word);
    dropGenerated();
    takeBack();
    search();
    changed();
}

void ReplaceView::readPhrase()
{
    // Without a model: the safe words only; what cannot be measured is said, never guessed.
    const auto reading = domain::kit::read(phrase_.getText().toStdString());
    asked_ = reading.words;
    dropGenerated();
    takeBack();
    search();
    if (reading.refused.empty() && reading.words.empty())
        said_ = tr("Je n'ai reconnu aucun mot que je sache mesurer.");
    said_ = (utf8(unmeasured(reading.refused, reading.unknown)) + said_).trimEnd();
    changed();
}

void ReplaceView::askProof()
{
    const auto phrase = phrase_.getText().trim().toStdString();
    if (phrase.empty() || !opened_.has_value())
        return;
    juce::Component::SafePointer<ReplaceView> safe{this};
    const auto sent = copilot_.readWords(
        phrase,
        [safe, track = opened_->track](CopilotHost::WordsRead read)
        {
            if (safe == nullptr || !safe->opened_.has_value() || safe->opened_->track != track)
                return;
            if (!read.failure.empty())
            {
                safe->readPhrase();
                safe->said_ =
                    utf8(tr("Proof n'a pas lu la phrase ({1}) : lue par les mots sûrs. ", read.failure)) +
                    safe->said_;
                safe->changed();
                return;
            }
            // Read back by the DAW: a token that is not one of its words is never asked.
            safe->asked_.clear();
            for (const auto& token : read.words)
                if (const auto word = domain::kit::wordFromToken(token); word.has_value())
                    safe->asked_.push_back(*word);
            safe->dropGenerated();
            safe->takeBack();
            safe->search();
            if (read.refused.empty() && safe->asked_.empty())
                safe->said_ = tr("Proof n'a reconnu aucun mot que je sache mesurer.");
            safe->said_ = (utf8(unmeasured(read.refused, {})) + safe->said_).trimEnd();
            safe->changed();
        });
    if (!sent)
    {
        readPhrase();
        said_ = tr("Sans clé, la phrase est lue par les mots sûrs. {1}", said_);
    }
    else
        said_ = tr("Proof lit la phrase…");
    changed();
}

// --- trying -------------------------------------------------------------------------------

void ReplaceView::tryProposal(std::size_t index)
{
    if (!opened_.has_value() || index >= found_.proposals.size())
        return;
    // The same one again: it stops, the trial stays.
    if (trial_.has_value() && trial_->index == index)
    {
        stopListening();
        changed();
        return;
    }
    takeBack();

    const auto& proposal = found_.proposals[index];
    const auto* track = state_.findTrack(opened_->track);
    auto imported = samples_.import(juce::File{utf8(proposal.path)});
    if (track == nullptr || !imported.ok())
    {
        said_ = utf8(tr("Le sample « {1} » n'a pas pu être lu.", fileName(proposal.path)));
        changed();
        return;
    }
    auto sample = std::move(imported).value();

    // The third way: everything from zero, but on the note the old sound was tuned to.
    const auto& samples = library();
    const auto entry =
        std::find_if(samples.begin(),
                     samples.end(),
                     [&proposal](const domain::kit::Sample& one) { return one.path == proposal.path; });
    std::string tuned;
    if (opened_->tunedClass.has_value() && entry != samples.end())
        tuned = tuneOnto(sample, entry->features, state_.tempoAt(0.0), *opened_->tunedClass);

    domain::GroupOptions group{};
    group.label = tr("remplacer le son de « {1} »", track->name);
    writeTrial(Trial{index, false, proposal.path, std::move(sample), std::nullopt, true, tuned},
               std::move(group),
               entry != samples.end() ? entry->features.seconds : 0.0);
}

void ReplaceView::writeTrial(Trial trial, const domain::GroupOptions& group, double seconds)
{
    const auto* track = state_.findTrack(opened_->track);
    if (track == nullptr)
        return;
    auto commands = newProject::sampleOn(*track, trial.sample);
    // Known before it is written: the project's news of it finds the card's trial, not a stranger's sample.
    trial_ = std::move(trial);
    if (const auto result = bus_.executeGroup(std::move(commands), group); !result.ok())
    {
        trial_.reset();
        said_ = tr("Refusé : {1}", utf8(result.error().message));
        changed();
        return;
    }
    trial_->group = bus_.undoGroup();
    said_ = utf8(trial_->tuned);
    listen(trial_->path, seconds);
    changed();
}

void ReplaceView::tryGenerated(std::size_t index)
{
    if (!opened_.has_value() || index >= generated_.size())
        return;
    if (trial_.has_value() && trial_->generated && trial_->index == index)
    {
        stopListening();
        changed();
        return;
    }
    takeBack();
    const auto& made = generated_[index];
    auto imported = samples_.import(juce::File{utf8(made.sound.file)});
    const auto* track = state_.findTrack(opened_->track);
    if (track == nullptr || !imported.ok())
    {
        said_ = tr("Le son généré n'a pas pu être lu.");
        changed();
        return;
    }
    auto sample = std::move(imported).value();
    sample.name = generatedName(opened_->role);
    domain::GroupOptions group{};
    group.label = tr("remplacer le son de « {1} » par un son généré", track->name);
    // Who made it and from what, by digest: it says where it comes from, not how to make it
    // again.
    group.origin.actor = domain::Actor::generator;
    group.origin.context = sounds_.provenance(made.sound);
    writeTrial(Trial{index, true, made.sound.file, std::move(sample), std::nullopt, true, {}},
               group,
               made.sound.features.seconds);
}

// --- generating --------------------------------------------------------------------------

int ReplaceView::noteOfCurrent() const
{
    const auto combined = domain::direction::combine(state_.direction());
    const auto tonic = combined.key.has_value() ? std::optional<int>{combined.key->tonic} : std::nullopt;
    return domain::kit::generated::noteOf(opened_->features, tonic);
}

void ReplaceView::generate(bool again)
{
    if (!opened_.has_value() || !hasGenerateRow() || !sounds_.refusal().empty())
        return;
    if (sounds_.remoteOffered() && !sounds_.remoteChosen().has_value())
    {
        askRemote(again);
        return;
    }
    if (sounds_.stage() == SoundHost::Stage::failed || sounds_.stage() == SoundHost::Stage::closed)
        sounds_.open(); // a failure is said again, or the model loads anew
    const auto role = opened_->role;
    const auto note = domain::kit::generated::askedNote(noteOfCurrent(), asked_);
    // « Encore » adds a word in turn to the phrase; the batch is judged on the words asked only.
    // « Générer » takes up the last draw of these words (3.5: a card reopened shows the same sounds until
    // « Encore »), kept beside the seeds under a key of its own, the draw plus one.
    const auto drawKey = "encore " + domain::kit::generated::phrase(role, asked_, note);
    draw_ = again ? draw_ + 1 : static_cast<std::size_t>(std::max(sounds_.firstSeed(drawKey) - 1, 0));
    if (again)
        sounds_.setFirstSeed(drawKey, static_cast<int>(draw_) + 1);
    auto drawn = asked_;
    const auto added = domain::kit::generated::varied(role, asked_, draw_);
    drawn.insert(drawn.end(), added.begin(), added.end());
    const auto phrase = domain::kit::generated::phrase(role, drawn, note);
    // « Encore » goes on from the last seed this phrase tried, or past the last batch it showed (a draw comes
    // back after eight: never the same seeds again); « Générer » from where this phrase's last batch began
    // (3.5).
    if (!again)
        nextSeeds_.clear();
    else if (batch_.has_value())
        nextSeeds_[batch_->phrase] = batch_->nextSeed;
    const auto known = nextSeeds_.find(phrase);
    const auto start =
        known != nextSeeds_.end()
            ? known->second
            : sounds_.firstSeed(phrase) + (again ? static_cast<int>(domain::kit::generated::triesAtMost) : 0);
    stopGenerating();
    if (!again)
    {
        if (trial_.has_value() && trial_->generated)
            takeBack();
        generated_.clear();
    }
    sounds_.setFirstSeed(phrase, start);
    batch_ = Batch{};
    batch_->phrase = phrase;
    batch_->words = asked_;
    batch_->note = note;
    batch_->nextSeed = start;
    askNext();
    changed();
    // The places of the sounds to come, in view: in a short panel they are under the card's edge.
    reveal(juce::Rectangle<int>{0,
                                generate_.getY(),
                                1,
                                generate_.getHeight() + tokens_.integer("metric.history.rowHeight") * 2 +
                                    tokens_.integer("metric.kit.pickHeight") *
                                        static_cast<int>(generated_.size() + domain::kit::generated::shown)});
}

void ReplaceView::askRemote(bool again)
{
    const auto phrase = domain::kit::generated::phrase(
        opened_->role, asked_, domain::kit::generated::askedNote(noteOfCurrent(), asked_));
    remoteBoxSaid_ =
        utf8(tr("Proof envoie à un ordinateur loué (RunPod) la phrase (« {1} »), la durée et la "
                "graine. Jamais un son, jamais ton projet. Les quatre sons arrivent en quelques secondes au "
                "lieu d'une minute.\n\nFichier > Génération > Générer sur un ordinateur loué le change.",
                phrase));
    auto* box = new juce::AlertWindow(
        tr("Faire les sons sur un ordinateur loué ?"), remoteBoxSaid_, juce::MessageBoxIconType::NoIcon);
    box->addButton(tr("Envoyer"), 1, juce::KeyPress{juce::KeyPress::returnKey});
    // Without a model here (the installed application), « non » is no sound at all, and says so.
    box->addButton(utf8(sounds_.remoteOnly() ? tr("Ne rien envoyer") : tr("Faire sur ma machine")), 2);
    juce::Component::SafePointer<ReplaceView> safe{this};
    dialogs::show(box,
                  this,
                  [safe, again](int result)
                  {
                      // Échap answers nothing: the box comes again at the next « Générer ».
                      if (safe == nullptr || result == 0)
                          return;
                      safe->sounds_.chooseRemote(result == 1);
                      safe->generate(again);
                  });
}

void ReplaceView::askNext()
{
    if (!batch_.has_value() || !opened_.has_value())
        return;
    batch_->asked.reset();
    if (batch_->found >= domain::kit::generated::shown ||
        batch_->tried >= domain::kit::generated::triesAtMost || !batch_->failure.empty())
        return;
    const auto seed = batch_->nextSeed++;
    ++batch_->tried;
    juce::Component::SafePointer<ReplaceView> safe{this};
    auto asked = std::make_shared<std::uint64_t>(0); // known once ask() returns, before any answer comes
    batch_->asked = sounds_.ask(batch_->phrase,
                                domain::kit::generated::secondsOf(opened_->role),
                                seed,
                                [safe, asked](domain::Result<SoundHost::Sound> result)
                                {
                                    if (safe != nullptr)
                                        safe->arrived(*asked, std::move(result));
                                });
    *asked = *batch_->asked;
}

void ReplaceView::arrived(std::uint64_t asked, domain::Result<SoundHost::Sound> result)
{
    if (!batch_.has_value() || !opened_.has_value() || batch_->asked != asked)
        return;
    if (!result.ok())
    {
        batch_->failure = result.error().message;
        batch_->asked.reset();
        changed();
        return;
    }
    const auto& sound = result.value();
    const auto role = opened_->role;
    if (auto said = domain::kit::generated::judged(
            opened_->features, role, sound.features, batch_->words, batch_->note);
        said.has_value())
    {
        // Shown only when heard apart from each sound already shown.
        if (std::all_of(generated_.begin(),
                        generated_.end(),
                        [&sound](const Generated& shown)
                        { return domain::kit::heardApart(shown.sound.features, sound.features); }))
        {
            generated_.push_back({sound, std::move(*said)});
            ++batch_->found;
        }
        else
            ++batch_->alike;
    }
    else if (domain::kit::roleOf(domain::kit::generated::nameFor(role), sound.features) != role)
        ++batch_->notRole;
    else if (role == domain::kit::Role::bass808 &&
             (!sound.features.pitched || sound.features.pitchClass != batch_->note))
        ++batch_->offNote;
    else
        ++batch_->offWords;
    askNext();
    changed();
}

void ReplaceView::stopGenerating()
{
    if (batch_.has_value() && batch_->asked.has_value())
        sounds_.cancel(*std::exchange(batch_->asked, std::nullopt));
}

void ReplaceView::dropGenerated()
{
    // Judged against other words: they go, and the trial of one of them with them.
    stopGenerating();
    if (trial_.has_value() && trial_->generated)
        takeBack();
    batch_.reset();
    generated_.clear();
}

juce::String ReplaceView::generationLine() const
{
    if (!hasGenerateRow())
        return {};
    if (const auto refused = sounds_.refusal(); !refused.empty())
        return utf8(refused);
    if (sounds_.stage() == SoundHost::Stage::failed)
        return utf8(sounds_.status());
    const auto role = opened_->role;
    const auto followed = domain::kit::generated::followed(role, asked_);
    if (!batch_.has_value())
    {
        juce::String line = tr("Générer : {1}", std::string{domain::kit::nameOf(role)});
        if (role == domain::kit::Role::bass808)
            line += juce::String{
                tr(" en {1}",
                   domain::kit::noteName(domain::kit::generated::askedNote(noteOfCurrent(), asked_)))};
        if (!followed.empty())
            line += juce::String{", " + words(followed)};
        // On the rented GPU when this card goes to it (chosen, and not fallen back to this machine).
        const auto remote = sounds_.remoteOffered() && sounds_.remoteChosen() == true &&
                            (sounds_.remoteNow() || sounds_.stage() == SoundHost::Stage::closed);
        return utf8(tr(remote ? "{1} · quatre sons, faits sur un ordinateur loué."
                              : "{1} · quatre sons, faits sur ta machine.",
                       line));
    }
    if (!batch_->failure.empty())
        return utf8(tr("Le son a échoué : {1}", batch_->failure));
    const auto found = std::to_string(batch_->found);
    if (batch_->asked.has_value())
    {
        if (sounds_.stage() != SoundHost::Stage::ready)
            return utf8(sounds_.status());
        return utf8(tr(
            "Un son se fait (graine {1}) : {2} sur 4 gardés, Échap l'arrête.", batch_->nextSeed - 1, found));
    }
    if (batch_->found >= domain::kit::generated::shown)
        return utf8(tr("Quatre sons gardés sur {1} tirés.", batch_->tried));
    if (batch_->tried < domain::kit::generated::triesAtMost)
        return utf8(tr("Arrêté : {1} sur 4 gardés.", found));
    // Why some are missing: what the rules refused, by kind.
    std::vector<std::string> why;
    if (batch_->notRole > 0)
        why.push_back(
            tr("{1} ne jouaient pas « {2} »", batch_->notRole, std::string{domain::kit::nameOf(role)}));
    if (batch_->offNote > 0)
        why.push_back(tr("{1} n'étaient pas en {2}", batch_->offNote, domain::kit::noteName(batch_->note)));
    if (batch_->offWords > 0)
        why.push_back(tr("{1} ne tenaient pas {2}", batch_->offWords, words(followed)));
    if (batch_->alike > 0)
        why.push_back(tr("{1} ressemblaient à un son déjà montré", batch_->alike));
    std::string said;
    for (const auto& part : why)
        said += (said.empty() ? "" : ", ") + part;
    const auto missing = domain::kit::generated::shown - batch_->found;
    return utf8(tr("Il en manque {1} : sur huit graines, {2}.", missing, said));
}

juce::String ReplaceView::generationRefused() const
{
    if (!hasGenerateRow())
        return {};
    std::string said;
    for (const auto word : asked_)
        if (const auto why = domain::kit::generated::notFollowed(word, opened_->role); why.has_value())
            said += tr(said.empty() ? "Sans « {1} » : {2}" : " ; sans « {1} » : {2}",
                       std::string{domain::kit::nameOf(word)},
                       *why);
    return utf8(said);
}

void ReplaceView::takeBack()
{
    if (trial_.has_value() && trial_->after && bus_.undoGroup() == trial_->group)
        static_cast<void>(bus_.undo());
    trial_.reset();
}

void ReplaceView::listen(const std::string& path, double seconds)
{
    // Alone first, then the channel's pattern in a loop with it.
    stopTimer();
    samples_.audition(juce::File{utf8(path)});
    if (!opened_->pattern.isNil() && seconds > 0.0)
        startTimer(std::max(1, static_cast<int>(std::lround(seconds * 1000.0))));
}

void ReplaceView::timerCallback()
{
    stopTimer();
    if (!trial_.has_value() || !opened_.has_value())
        return;
    // Pattern mode plays the pattern on screen and follows it: the channel's is shown for the loop.
    if (!looping_)
        shownBefore_ = selection_.pattern();
    selection_.selectPattern(opened_->pattern);
    static_cast<void>(bus_.execute(
        std::make_unique<domain::TransportSetMode>(domain::PlayMode::pattern, opened_->pattern)));
    if (!state_.transport().playing)
        static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
    looping_ = true;
}

void ReplaceView::stopListening()
{
    stopTimer();
    samples_.stopAudition();
    if (std::exchange(looping_, false))
    {
        static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
        selection_.selectPattern(shownBefore_);
        if (transportBefore_.has_value())
        {
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetMode>(
                transportBefore_->mode, transportBefore_->auditionedPattern)));
            if (transportBefore_->playing)
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
        }
    }
}

void ReplaceView::close()
{
    // A trial not kept is taken back, whatever closes the card (another channel's card opening too).
    stopListening();
    takeBack();
    // The model goes with the card, the sound in flight with it, and its memory.
    stopGenerating();
    batch_.reset();
    generated_.clear();
    draw_ = 0;
    nextSeeds_.clear();
    sounds_.close();
    opened_.reset();
    asked_.clear();
    found_ = {};
    said_ = {};
    phrase_.clear();
    transportBefore_.reset();
}

void ReplaceView::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    if (source == &sounds_)
    {
        if (opened_.has_value() && sounds_.enabled() && sounds_.stage() == SoundHost::Stage::closed)
            sounds_.open(); // the setting turned on while the card is open
        if (opened_.has_value() && !sounds_.enabled())
            dropGenerated();
        changed();
        return;
    }
    if (opened_.has_value() && !opened_->proofSounds && kit_.library().size() != librarySeen_)
    {
        takeBack();
        search();
        changed();
    }
}

void ReplaceView::changed()
{
    for (std::size_t index = 0; index < allWords.size(); ++index)
        words_[index]->setToggleState(std::find(asked_.begin(), asked_.end(), allWords[index]) !=
                                          asked_.end(),
                                      juce::dontSendNotification);
    for (std::size_t index = 0; index < proposals_.size(); ++index)
    {
        auto& button = *proposals_[index];
        const auto shown = index < found_.proposals.size();
        button.setVisible(shown);
        if (!shown)
            continue;
        button.name = utf8(fileName(found_.proposals[index].path));
        button.why = utf8(found_.proposals[index].said);
        button.setToggleState(trial_.has_value() && !trial_->generated && trial_->index == index,
                              juce::dontSendNotification);
    }
    const auto row = hasGenerateRow();
    generate_.setVisible(row);
    // Pressed again while a sound is made, it starts again: kept enabled, so the focus stays in the card.
    generate_.setEnabled(row && sounds_.refusal().empty());
    again_.setVisible(row && batch_.has_value() && !generating() && batch_->failure.empty());
    while (generatedButtons_.size() < generated_.size())
    {
        auto button = std::make_unique<ProposalButton>(*this);
        button->onClick = [this, index = generatedButtons_.size()] { tryGenerated(index); };
        content_.addChildComponent(*button);
        generatedButtons_.push_back(std::move(button));
    }
    for (std::size_t index = 0; index < generatedButtons_.size(); ++index)
    {
        auto& button = *generatedButtons_[index];
        const auto shown = row && index < generated_.size();
        button.setVisible(shown);
        if (!shown)
            continue;
        button.name = utf8(generatedName(opened_->role) + " " + std::to_string(index + 1));
        button.why = utf8(generated_[index].said);
        button.setToggleState(trial_.has_value() && trial_->generated && trial_->index == index,
                              juce::dontSendNotification);
    }
    const auto none = opened_.has_value() && !opened_->proofSounds && !libraryHasRole();
    kitPage_.setVisible(none);
    proofSounds_.setVisible(none);
    resized();
    if (std::exchange(revealAnswer_, false))
    {
        const auto bottom = none ? proofSounds_.getBottom()
                            : proposals_[0]->isVisible()
                                ? proposals_[0]->getBottom()
                                : phrase_.getBottom() + tokens_.integer("metric.history.rowHeight") * 2;
        reveal(juce::Rectangle<int>{0, phrase_.getBottom(), 1, bottom - phrase_.getBottom()});
    }
    content_.repaint();
    if (onChange)
        onChange();
}

void ReplaceView::reveal(const juce::Component& child)
{
    reveal(child.getBounds());
}

void ReplaceView::reveal(juce::Rectangle<int> area)
{
    // Its top in view, and as much of it as the card shows.
    const auto view = viewport_.getViewArea();
    auto top = std::max(view.getY(), area.getBottom() - view.getHeight());
    top = std::min(top, area.getY());
    viewport_.setViewPosition(0, std::max(0, top));
}

void ReplaceView::resized()
{
    const auto slot = tokens_.integer("metric.plugin.slotHeight");
    const auto gap = tokens_.integer("space.xs");
    const auto row = tokens_.integer("metric.history.rowHeight");
    const auto pick = tokens_.integer("metric.kit.pickHeight");

    // The words in rows of three, the field, what is said, then the two buttons or the proposals.
    constexpr int columns = 3;
    const auto lines = static_cast<int>((words_.size() + columns - 1) / columns);
    const auto shownProposals = static_cast<int>(std::count_if(
        proposals_.begin(), proposals_.end(), [](const auto& one) { return one->isVisible(); }));
    const auto generatedRows = generating() ? domain::kit::generated::shown - batch_->found : std::size_t{0};
    const auto generation =
        hasGenerateRow() ? gap + slot + row * 2 + static_cast<int>(generated_.size() + generatedRows) * pick
                         : 0;
    const auto height = lines * (slot + gap) + slot + row * 2 +
                        (kitPage_.isVisible() ? slot * 2 + gap : shownProposals * pick) + generation;
    viewport_.setBounds(getLocalBounds());
    const auto scrolls = height > getHeight();
    content_.setSize(getWidth() - (scrolls ? viewport_.getScrollBarThickness() : 0), height);

    auto area = content_.getLocalBounds();
    const auto width = (area.getWidth() - gap * (columns - 1)) / columns;
    // A button as wide as its words, at least.
    const auto font = lookAndFeel_.typography().sans("font.size.body", "font.weight.regular");
    const auto fit = [this, &font](const juce::Button& button)
    {
        return juce::GlyphArrangement::getStringWidthInt(font, button.getButtonText()) +
               tokens_.integer("space.md") * 2;
    };
    for (std::size_t index = 0; index < words_.size(); index += columns)
    {
        auto line = area.removeFromTop(slot);
        for (std::size_t column = 0; column < columns && index + column < words_.size(); ++column)
        {
            words_[index + column]->setBounds(line.removeFromLeft(width));
            line.removeFromLeft(gap);
        }
        area.removeFromTop(gap);
    }

    auto field = area.removeFromTop(slot);
    ask_.setBounds(field.removeFromRight(
        std::min(field.getWidth() / 2, std::max(tokens_.integer("space.xxl") * 3, fit(ask_)))));
    field.removeFromRight(gap);
    phrase_.setBounds(field);
    area.removeFromTop(row * 2); // what is said, painted

    if (kitPage_.isVisible())
    {
        kitPage_.setBounds(area.removeFromTop(slot));
        area.removeFromTop(gap);
        proofSounds_.setBounds(area.removeFromTop(slot));
    }
    else
        for (auto& proposal : proposals_)
            if (proposal->isVisible())
                proposal->setBounds(area.removeFromTop(pick));

    if (!hasGenerateRow())
        return;
    area.removeFromTop(gap);
    auto buttons = area.removeFromTop(slot);
    const auto half = (buttons.getWidth() - gap) / 2;
    generate_.setBounds(buttons.removeFromLeft(std::min(half, std::max(width, fit(generate_)))));
    buttons.removeFromLeft(gap);
    if (again_.isVisible())
        again_.setBounds(buttons.removeFromLeft(std::min(half, std::max(width, fit(again_)))));
    area.removeFromTop(row * 2); // what the row says, the words left out: painted
    for (std::size_t index = 0; index < generated_.size() && index < generatedButtons_.size(); ++index)
        generatedButtons_[index]->setBounds(area.removeFromTop(pick));
}

} // namespace daw::ui
