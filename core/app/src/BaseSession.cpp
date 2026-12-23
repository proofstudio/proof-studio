// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "BaseSession.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/NoteCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/generation/Constraints.h"
#include "daw/domain/generation/Generator.h"
#include "daw/domain/kit/Generate.h"
#include "daw/domain/project/PatternNames.h"
#include "daw/domain/rights/Rights.h"
#include "daw/domain/serialization/Json.h"
#include "daw/engine/SampleIndex.h"
#include "daw/ui/model/NewProject.h"
#include "daw/ui/model/StyleLearning.h"
#include "daw/ui/model/StyleSource.h"

#include <juce_events/juce_events.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>
#include <utility>

namespace daw::app
{

namespace
{

juce::String toJuce(const std::string& text)
{
    return juce::String::fromUTF8(text.c_str());
}

// « La mineur » inside a sentence.
std::string lowered(std::string text)
{
    if (!text.empty())
        text.front() = static_cast<char>(std::tolower(static_cast<unsigned char>(text.front())));
    return text;
}

std::string signedCents(double cents)
{
    const auto rounded = static_cast<int>(std::lround(cents));
    return tr(rounded > 0 ? "+{1} cents" : "{1} cents", rounded);
}

} // namespace

BaseSession::BaseSession(Wiring wiring)
    : wiring_{std::move(wiring)}
    , alive_{std::make_shared<std::atomic<bool>>(true)}
{
    token_ = wiring_.bus.addObserver(*this);
    wiring_.stems.addChangeListener(this);
}

BaseSession::~BaseSession()
{
    alive_->store(false); // a sound or a voice that comes after finds it false and lays nothing
    wiring_.stems.removeChangeListener(this);
    wiring_.bus.removeObserver(token_);
}

void BaseSession::setStage(Stage stage, std::string status)
{
    stage_ = stage;
    status_ = std::move(status);
    if (stage == Stage::failed)
        juce::Logger::writeToLog(toJuce("base: " + status_));
    sendChangeMessage();
}

double BaseSession::progress() const
{
    return stage_ == Stage::reading ? wiring_.direction.progress() : 0.0;
}

std::string BaseSession::status() const
{
    return stage_ == Stage::reading ? wiring_.direction.status() : status_;
}

// --- reading --------------------------------------------------------------------

void BaseSession::read(const std::string& path)
{
    if (stage_ == Stage::reading)
        return;
    if (stage_ == Stage::tried)
        keep(); // a base on the card is kept: a new song does not undo it
    endBeat();
    if (!domain::rights::allows(domain::rights::Feature::direction))
    {
        setStage(Stage::failed, domain::rights::refusal(domain::rights::Feature::direction));
        return;
    }
    reading_.reset();
    undone_.reset(); // a Ctrl+Y on an older song's base leaves this card alone
    said_.clear();
    seed_ = 0;
    const auto generation = ++generation_;
    setStage(Stage::reading, {});

    // The person's samples measured while the song is: the kit of the base
    // takes them when the index is there in time.
    if (wiring_.kit.stage() == ui::KitHost::Stage::idle && !wiring_.samples.folders().empty())
        wiring_.kit.index();

    wiring_.direction.readOnly(
        path,
        [this, alive = alive_, generation](domain::Result<domain::direction::Reading> reading)
        {
            if (!alive->load() || generation != generation_)
                return;
            if (!reading)
            {
                setStage(Stage::failed, reading.error().message);
                return;
            }
            reading_ = std::move(reading).value();
            keyChosen_ = false;
            // Every box the reading has a value for, checked: the card's rule.
            const auto offered = offer();
            uses_ = {offered.tempoRead, offered.keyRead, true, offered.structureRead};
            juce::Logger::writeToLog(toJuce("base: « " + reading_->name + " » lu"));
            setStage(Stage::card, tr("Ce morceau me sert de modèle pour :"));
        });
}

void BaseSession::cancel()
{
    if (stage_ != Stage::reading)
        return;
    ++generation_;
    setStage(Stage::idle, tr("Lecture annulée."));
    wiring_.direction.cancel();
}

void BaseSession::setUses(const domain::base::Uses& uses)
{
    uses_ = uses;
    sendChangeMessage();
}

void BaseSession::swapTempo()
{
    // The reading itself: the base, its direction and its sections on bars
    // take the tempo chosen, the other kept beside it.
    if (stage_ != Stage::card || !reading_ || !reading_->bpmOther)
        return;
    std::swap(reading_->bpm, reading_->bpmOther);
    sendChangeMessage();
}

void BaseSession::chooseKey(domain::generation::Key key)
{
    if (stage_ != Stage::card || !reading_)
        return;
    reading_->key = key;
    // The tuning belongs to the key that was read: a key chosen by hand is named at A 440.
    reading_->tuningCents = 0.0;
    keyChosen_ = true;
    uses_.key = true;
    juce::Logger::writeToLog(
        toJuce("base: tonalité choisie à la main : " + lowered(domain::generation::describe(key))));
    sendChangeMessage();
}

BaseSession::Offer BaseSession::offer() const
{
    Offer out;
    if (!reading_)
        return out;
    const auto& read = *reading_;

    out.tempoRead = read.bpm.has_value();
    const auto bpm = [](double value)
    { return std::to_string(static_cast<int>(std::lround(value))) + " BPM"; };
    out.tempo = read.bpm ? bpm(*read.bpm) : tr("non lu");
    if (read.bpmOther)
        out.tempoOther = bpm(*read.bpmOther);

    out.keyRead = read.key.has_value() || !read.keyCandidates.empty();
    if (read.key)
    {
        out.key = lowered(domain::generation::describe(*read.key));
        if (keyChosen_)
            out.key += tr(", choisie par toi");
        else if (std::abs(read.tuningCents) >= 1.0)
            out.key += tr(", accordé {1}", signedCents(read.tuningCents));
    }
    else if (!read.keyCandidates.empty())
    {
        out.key = lowered(domain::generation::describe(read.keyCandidates.front()));
        if (read.keyCandidates.size() > 1)
            out.key += tr(", ou {1}", lowered(domain::generation::describe(read.keyCandidates[1])));
    }
    else
        out.key = tr("non lue");
    out.keyChosen = keyChosen_;
    out.keyChoices = !read.keyCandidates.empty() ? read.keyCandidates : read.keyNearest;
    if (out.keyChoices.size() > 2)
        out.keyChoices.resize(2);

    // Short: the card's box says it whole on one line.
    if (!wiring_.kit.library().empty())
        out.sound = tr("un kit pris dans tes samples");
    else if (wiring_.kit.stage() == ui::KitHost::Stage::indexing)
        out.sound = tr("les sons de Proof, tes samples en mesure");
    else
        out.sound = tr("les sons de Proof, aucun sample mesuré");

    // Sections are laid on bars: without a tempo, none can be.
    out.structureRead = read.sections.size() >= 2 && read.bpm.has_value();
    out.structure = out.structureRead ? domain::direction::structureOf(read.sections) : tr("non lue");
    return out;
}

// --- the base ---------------------------------------------------------------------

const std::vector<domain::kit::Sample>& BaseSession::proofLibrary()
{
    if (!proofLibrary_)
    {
        proofLibrary_.emplace();
        // A handful of one-shots, measured once a session.
        for (const auto& found : juce::RangedDirectoryIterator(wiring_.proofSounds, false, "*.wav"))
            if (const auto entry = engine::SampleIndex::measureFile(found.getFile()); entry && entry->role)
                proofLibrary_->push_back(
                    {found.getFile().getFullPathName().toStdString(), *entry->role, entry->features});
        std::sort(proofLibrary_->begin(),
                  proofLibrary_->end(),
                  [](const auto& a, const auto& b) { return a.path < b.path; });
        if (proofLibrary_->empty())
            juce::Logger::writeToLog(toJuce("base: aucun son de Proof dans " +
                                            wiring_.proofSounds.getFullPathName().toStdString()));
    }
    return *proofLibrary_;
}

std::vector<domain::base::Sound> BaseSession::importKit(const domain::kit::Kit& kit,
                                                        const std::vector<domain::kit::Sample>& library)
{
    std::vector<domain::base::Sound> out;
    for (const auto& pick : kit.picks)
    {
        auto sample = wiring_.samples.import(juce::File{toJuce(pick.path)});
        if (!sample)
        {
            juce::Logger::writeToLog(
                toJuce("base: " + pick.path + " ne s'importe pas : " + sample.error().message));
            continue;
        }
        domain::base::Sound sound{pick.role, std::move(sample).value(), -1};
        const auto measured = std::find_if(
            library.begin(), library.end(), [&pick](const auto& entry) { return entry.path == pick.path; });
        if (measured != library.end())
            sound.pitchClass = measured->features.pitchClass;
        out.push_back(std::move(sound));
    }
    return out;
}

domain::Value BaseSession::drums(std::uint64_t seed)
{
    const auto answer = [](bool made, std::string said) {
        return domain::Value::object(
            {{"made", domain::Value{made}}, {"said", domain::Value{std::move(said)}}});
    };
    if (!domain::rights::allows(domain::rights::Feature::generation))
        return answer(false, domain::rights::refusal(domain::rights::Feature::generation));

    // The sounds, as for a beat: the person's measured library, else Proof's own; a row their library has
    // no sound for takes Proof's (a library of kicks alone wrote a kick alone).
    const auto chosenIn = [this](const std::vector<domain::kit::Sample>& library)
    {
        auto kit = domain::kit::choose(library, std::nullopt, {});
        if (auto kick = domain::kit::kickAnyway(library, kit))
            kit.picks.push_back(std::move(*kick));
        return importKit(kit, library);
    };
    const auto& own = wiring_.kit.library();
    const auto chosen =
        domain::base::drumSounds(own.empty() ? std::vector<domain::base::Sound>{} : chosenIn(own),
                                 [&] { return chosenIn(proofLibrary()); });
    const auto& sounds = chosen.sounds;

    // The notes: the generator, a row at a time.
    const auto& model = ui::styleModel();
    std::vector<domain::base::DrumLine> lines;
    for (const auto role : {domain::kit::Role::kick, domain::kit::Role::snare, domain::kit::Role::closedHat})
    {
        const auto asked = domain::base::drumRequest(role, seed);
        lines.push_back(
            {role, domain::generation::generate(asked.context, asked.constraints, model, asked.variant)});
    }
    auto made = domain::base::drumsWritten(
        sounds, lines, domain::shownNames(wiring_.state), [] { return domain::Ulid::generate(); });
    if (made.commands.empty())
        return answer(
            false,
            tr("Pas fait : je n'ai trouvé aucun son de batterie, ni dans tes sons ni dans ceux de Proof."));

    domain::GroupOptions group{};
    group.label = tr("Fais-moi une batterie");
    group.origin.actor = domain::Actor::generator;
    if (auto* store = wiring_.store ? wiring_.store() : nullptr; store != nullptr)
    {
        const auto text = domain::json::write(made.provenance);
        if (auto blob = store->put(text.data(), text.size()); blob)
            group.origin.context = blob.value();
    }
    if (auto done = wiring_.bus.executeGroup(std::move(made.commands), group); !done)
        return answer(false, tr("Pas fait : la batterie n'a pas pu s'écrire ({1}).", done.error().message));
    juce::Logger::writeToLog(toJuce("batterie: " + made.said + " · graine " + std::to_string(seed)));
    // What was written, never what was meant.
    return answer(true,
                  tr("Ta batterie : {1}, écrite par Proof sur {2}. Une autre ? Redemande. Ctrl+Z l'enlève.",
                     made.said,
                     chosen.from));
}

std::string BaseSession::prepare()
{
    if (stage_ != Stage::card || !reading_)
        return {};
    if (!domain::rights::allows(domain::rights::Feature::generation))
        return domain::rights::refusal(domain::rights::Feature::generation);

    domain::base::Request request;
    request.reading = *reading_;
    request.uses = uses_;
    request.direction = wiring_.state.direction();
    request.projectBpm = wiring_.state.tempoAt(0.0);
    request.seed = seed_;
    const auto planned = domain::base::plan(request);

    // The kit: the rules, on the tonic of the base, the colour of
    // the song when its sound is the model, neutral otherwise.
    const auto& own = wiring_.kit.library();
    proofSoundsUsed_ = own.empty();
    const auto& library = proofSoundsUsed_ ? proofLibrary() : own;
    domain::kit::Axes axes;
    if (uses_.sound)
    {
        domain::direction::Direction alone;
        alone.references.push_back({*reading_, 1.0});
        alone.amount = 1.0;
        axes = KitSession::axesOf(domain::direction::combine(alone));
    }
    auto kit = domain::kit::choose(library, planned.key.tonic, axes);
    // A base has a kick, from Proof's sounds or the person's (all of Proof's
    // kicks sit near the 808's 55 Hz), said in the log.
    if (auto kick = domain::kit::kickAnyway(library, kit))
    {
        juce::Logger::writeToLog(toJuce("base: " + kick->reasons.front() + " : " + kick->path));
        kit.picks.push_back(std::move(*kick));
    }
    request.kit = importKit(kit, library);

    // The chords, asked of the suite's source of notes; the Markov chain when
    // that source fills no range.
    const auto& base = ui::styleModel();
    auto* learning = ui::styleLearning();
    auto model = learning != nullptr ? learning->model(wiring_.state, base)
                                     : std::shared_ptr<const domain::generation::StyleModel>{
                                           std::shared_ptr<const domain::generation::StyleModel>{}, &base};
    source_ = wiring_.suite.source(model);
    const auto generation = ++generation_;
    const auto asked = domain::base::chordsRequest(request);
    source_->range(
        asked,
        [this, alive = alive_, generation, request, asked, model](
            domain::Result<std::vector<domain::generation::GhostNote>> notes) mutable
        {
            auto answer =
                [this, alive, generation, request = std::move(request), asked, model, notes]() mutable
            {
                if (!alive->load() || generation != generation_ || stage_ != Stage::card)
                    return;
                std::string source{source_ != nullptr ? source_->name() : "markov"};
                std::vector<domain::generation::GhostNote> chords;
                if (notes)
                    chords = std::move(notes).value();
                else
                {
                    juce::Logger::writeToLog(toJuce("base: " + source + " : " + notes.error().message));
                    source = "markov";
                    chords =
                        domain::generation::generate(asked.context, asked.constraints, *model, asked.variant);
                }
                write(std::move(request), std::move(chords), source);
            };
            if (juce::MessageManager::existsAndIsCurrentThread())
                answer();
            else
                juce::MessageManager::callAsync(std::move(answer));
        });
    return stage_ == Stage::failed ? status_ : std::string{};
}

void BaseSession::write(domain::base::Request request,
                        std::vector<domain::generation::GhostNote> chords,
                        const std::string& source)
{
    request.patternNames = domain::shownNames(wiring_.state);
    auto made = domain::base::prepare(request, chords, source, [] { return domain::Ulid::generate(); });

    domain::GroupOptions group{};
    group.label = tr("partir de « {1} »", request.reading.name);
    group.origin.actor = domain::Actor::generator;
    // What the base was made from, by digest: the seed, the boxes, the
    // reading's name and digest, the kit's samples; never the song.
    if (auto* store = wiring_.store ? wiring_.store() : nullptr; store != nullptr)
    {
        const auto text = domain::json::write(made.provenance);
        if (auto blob = store->put(text.data(), text.size()); blob)
            group.origin.context = blob.value();
    }
    auto done = wiring_.bus.executeGroup(std::move(made.commands), group);
    if (!done)
    {
        setStage(Stage::failed, tr("La base n'a pas pu s'écrire : {1}", done.error().message));
        return;
    }
    if (!done.value().empty() && done.value().front().group.has_value())
        pending_ = done.value().front().group->id;

    // Heard as a song: the blocks are along the song's sections.
    if (wiring_.state.transport().mode != domain::PlayMode::song)
        static_cast<void>(wiring_.bus.execute(
            std::make_unique<domain::TransportSetMode>(domain::PlayMode::song, domain::PatternId{})));

    said_ = made.said;
    // No sound to lay: said on the card, or the drums are silent without a word.
    if (proofSoundsUsed_ && proofLibrary().empty())
        said_ += tr(" ; les sons de batterie de Proof manquent à côté du programme : la batterie se tait");
    std::string sections;
    for (const auto& line : made.sections)
        sections += " " + line;
    juce::Logger::writeToLog(toJuce("base: " + said_ + " (graine " + std::to_string(request.seed) + ", " +
                                    source + (proofSoundsUsed_ ? ", les sons de Proof)" : ", tes samples)") +
                                    sections));
    setStage(Stage::tried, said_);
}

void BaseSession::keep()
{
    // A voice still coming for a beat kept lands with its own card: it is no longer this one's.
    if (voice_ == Voice::adopt)
        voice_ = Voice::none;
    if (beat_ && soundAsked_)
        juce::Logger::writeToLog(toJuce("beat: gardé avant le son phare, la 808 reste celle d'avant"));
    endBeat();
    pending_.reset();
    undone_.reset();
    setStage(Stage::idle, {});
}

std::string BaseSession::undoBase()
{
    if (!pending_)
        return {};
    if (wiring_.bus.undoGroup() != pending_)
        return tr(
            "La base reste : d'autres changements sont venus après elle (Ctrl+Z les défait dans l'ordre).");
    undoing_ = true;
    const auto undone = wiring_.bus.undo();
    undoing_ = false;
    if (!undone)
        return tr("La base n'a pas pu être défaite : {1}", undone.error().message);
    pending_.reset();
    return {};
}

std::string BaseSession::refuse()
{
    if (beat_)
    {
        auto said = undoBeat();
        endBeat();
        setStage(Stage::idle, {});
        return said;
    }
    auto said = undoBase();
    pending_.reset();
    setStage(Stage::idle, {});
    return said;
}

std::string BaseSession::redo()
{
    if (stage_ != Stage::tried)
        return {};
    if (beat_)
    {
        if (auto said = undoBeat(); !said.empty())
            return said;
        ++seed_;
        return writeBeat();
    }
    if (auto said = undoBase(); !said.empty())
        return said;
    ++seed_;
    stage_ = Stage::card;
    return prepare();
}

void BaseSession::close()
{
    if (stage_ == Stage::reading)
        cancel();
    reading_.reset();
    undone_.reset();
    endBeat();
    setStage(Stage::idle, {});
}

// --- « Fais-moi un beat » ------------------------------------------------------------

namespace
{

// No music yet: the starter channel and an empty pattern are not music (as the canvas's departures).
bool noMusic(const domain::ProjectState& state)
{
    if (!state.arrangement().empty() || !state.audioClips().empty())
        return false;
    for (const auto& pattern : state.patterns())
        for (const auto& clip : pattern.clips)
            if (!clip.notes.empty())
                return false;
    return true;
}

std::vector<domain::kit::Word> soundWords(const std::vector<std::string>& words)
{
    std::vector<domain::kit::Word> out;
    for (const auto& word : words)
    {
        if (word == "dark")
            out.push_back(domain::kit::Word::darker);
        else if (word == "bright")
            out.push_back(domain::kit::Word::brighter);
        else if (word == "short")
            out.push_back(domain::kit::Word::shorter);
        else if (word == "long")
            out.push_back(domain::kit::Word::longer);
    }
    return out;
}

std::vector<std::unique_ptr<domain::Command>> alone(std::unique_ptr<domain::Command> command)
{
    std::vector<std::unique_ptr<domain::Command>> out;
    out.push_back(std::move(command));
    return out;
}

} // namespace

std::string BaseSession::beat(const domain::beat::Plan& plan)
{
    if (stage_ == Stage::reading)
        return tr("Proof lit un morceau : attends qu'il finisse.");
    if (!domain::rights::allows(domain::rights::Feature::generation))
        return domain::rights::refusal(domain::rights::Feature::generation);
    if (stage_ == Stage::tried)
    {
        // A beat that waits for « Garder » gives way to the next sentence's; a base is
        // kept.
        if (!beat_)
            keep();
        else if (auto said = undoBeat(); !said.empty())
            return said;
    }
    // An empty project only.
    if (!noMusic(wiring_.state))
        return tr("Fais-moi un beat part d'un projet vide : ouvre un projet neuf (Fichier > Nouveau).");
    endBeat();
    reading_.reset();
    undone_.reset();
    beat_ = plan;
    seed_ = 0;
    return writeBeat();
}

std::string BaseSession::writeBeat()
{
    const auto plan = *beat_;
    stopSound();
    ++generation_; // a sound still coming for the beat before is not this one's
    if (voice_ == Voice::adopt)
        voice_ = Voice::drop;
    beatGroups_.clear();
    beatUndone_.clear();
    beatParts_.clear();

    domain::beat::Request request;
    request.plan = plan;
    request.seed = seed_;
    // The kit: the rules on the plan's tonic, darker or brighter by its words.
    const auto& own = wiring_.kit.library();
    proofSoundsUsed_ = own.empty();
    const auto& library = proofSoundsUsed_ ? proofLibrary() : own;
    domain::kit::Axes axes;
    for (const auto& word : plan.words)
        axes.bright += word == "bright" ? 1.0 : word == "dark" ? -1.0 : 0.0;
    auto kit = domain::kit::choose(library, plan.key.tonic, axes);
    if (auto kick = domain::kit::kickAnyway(library, kit))
        kit.picks.push_back(std::move(*kick));
    request.kit = importKit(kit, library);

    // The notes: the rules, at once (the model never writes one).
    const auto& model = ui::styleModel();
    const auto notesOf = [&model](const domain::generation::RangeRequest& asked)
    { return domain::generation::generate(asked.context, asked.constraints, model, asked.variant); };
    auto song = domain::beat::compose(request,
                                      notesOf(domain::beat::chordsRequest(request)),
                                      notesOf(domain::beat::melodyRequest(request)),
                                      [] { return domain::Ulid::generate(); });
    // The starter channel, untouched, goes with the tempo: the song has its own channels.
    if (ui::newProject::untouched(wiring_.state) && !wiring_.state.tracks().empty() && !song.steps.empty())
        song.steps.front().commands.insert(
            song.steps.front().commands.begin(),
            std::make_unique<domain::RemoveTrack>(wiring_.state.tracks().front().id));

    domain::GroupOptions group{};
    group.origin.actor = domain::Actor::generator;
    // What the song was made from, by digest: the plan, its sentence, the seed, the kit.
    if (auto* store = wiring_.store ? wiring_.store() : nullptr; store != nullptr)
    {
        const auto text = domain::json::write(song.provenance);
        if (auto blob = store->put(text.data(), text.size()); blob)
            group.origin.context = blob.value();
    }
    for (auto& step : song.steps)
    {
        group.label = step.label;
        if (auto done = wiring_.bus.executeGroup(std::move(step.commands), group); !done)
        {
            const std::string why =
                tr("Le beat s'est arrêté à « {1} » : {2}", step.label, done.error().message);
            static_cast<void>(undoBeat());
            endBeat();
            setStage(Stage::failed, why);
            return why;
        }
        if (const auto id = wiring_.bus.undoGroup())
            beatGroups_.push_back(*id);
        juce::Logger::writeToLog(toJuce("beat: " + step.said));
    }
    if (wiring_.state.transport().mode != domain::PlayMode::song)
        static_cast<void>(wiring_.bus.execute(
            std::make_unique<domain::TransportSetMode>(domain::PlayMode::song, domain::PatternId{})));

    // What the rules read and chose; a plan of the model's, or of no sentence, is told
    // whole.
    beatSaid_ = !plan.reading.empty() ? plan.reading
                                      : tr("Ton beat : {1} · {2} BPM · {3} · {4} mesures",
                                           std::string{domain::base::nameOf(plan.family)},
                                           static_cast<int>(std::lround(plan.bpm)),
                                           lowered(domain::generation::describe(plan.key)),
                                           song.bars);
    if (proofSoundsUsed_ && proofLibrary().empty())
        beatParts_.push_back(tr("Pas fait : les sons de batterie de Proof manquent, la batterie se tait"));

    // The voice of the chorus: the lyrics on the melody, then
    // sung there when this machine can sing.
    if (plan.lyrics.empty())
        beatParts_.push_back(
            tr("Pas fait : la voix. C'est ton IA qui écrit les paroles : demande-lui ton beat "
               "dans le terminal"));
    else if (const auto* clip = wiring_.state.findClip(song.melodyClip); clip != nullptr)
    {
        if (auto laid = domain::beat::lyricsOn(plan, song.melodyClip, clip->notes); laid != nullptr)
        {
            group.label = tr("Fais-moi un beat : les paroles");
            if (wiring_.bus.executeGroup(alone(std::move(laid)), group).ok())
                if (const auto id = wiring_.bus.undoGroup())
                    beatGroups_.push_back(*id);
        }
        if (voice_ == Voice::drop)
            // The voice of the beat before is still sung: it is refused when it lands, this one not asked.
            beatParts_.push_back(tr("Pas fait : la voix, celle du beat d'avant se chante encore"));
        else if (wiring_.singOn && wiring_.singOn())
        {
            voice_ = Voice::adopt;
            wiring_.stems.sing(song.melodyClip, song.firstChorusBeats);
            if (wiring_.stems.stage() == ui::StemHost::Stage::failed)
            {
                voice_ = Voice::none;
                beatParts_.push_back(tr("Pas fait : la voix, {1}", lowered(wiring_.stems.status())));
            }
            else
                beatParts_.push_back(tr("la voix se prépare au premier refrain"));
        }
        else
            beatParts_.push_back(
                tr("Pas fait : la voix, le chant n'est pas réglé (Fichier > Génération > Clé de RunPod…)"));
    }

    // The son phare: an 808 generated at the kit's note, in place of the kit's; at the tonic when the kit has
    // none tuned to the key (the 808 then plays on the synth until it comes).
    const auto* bass = domain::base::soundOf(request.kit, domain::kit::Role::bass808);
    askSound(song.bassTrack, bass != nullptr && bass->pitchClass >= 0 ? bass->pitchClass : plan.key.tonic);

    juce::Logger::writeToLog(toJuce("beat: " + beatSaid_ + " (graine " + std::to_string(seed_) +
                                    (proofSoundsUsed_ ? ", les sons de Proof)" : ", tes samples)")));
    sayBeat();
    return {};
}

std::string BaseSession::beatLine() const
{
    auto line = beatSaid_;
    for (const auto& part : beatParts_)
        line += (line.ends_with('.') ? std::string{" "} : domain::semicolon()) + part;
    return line;
}

void BaseSession::sayBeat()
{
    said_ = beatLine();
    setStage(beatGroups_.empty() ? Stage::idle : Stage::tried, said_);
}

void BaseSession::askSound(domain::TrackId track, int note, int tries)
{
    auto* sounds = wiring_.sounds ? wiring_.sounds() : nullptr;
    if (sounds == nullptr)
        return;
    if (const auto why = sounds->refusal(); !why.empty())
    {
        beatParts_.push_back(tr("Pas fait : le son phare, {1}", lowered(why)));
        return;
    }
    // Turned on by the door, as « Générer des sons » would.
    if (!sounds->enabled())
        sounds->setEnabled(true);
    if (tries == 0)
        soundOpened_ = sounds->stage() == ui::SoundHost::Stage::closed;
    if (sounds->stage() == ui::SoundHost::Stage::closed || sounds->stage() == ui::SoundHost::Stage::failed)
        sounds->open();
    const auto role = domain::kit::Role::bass808;
    const auto words = domain::kit::generated::followed(role, soundWords(beat_->words));
    const auto phrase = domain::kit::generated::phrase(role, words, note);
    const auto generation = generation_;
    soundAsked_ = sounds->ask(
        phrase,
        domain::kit::generated::secondsOf(role),
        static_cast<int>(seed_ * domain::kit::generated::triesAtMost) + tries,
        [this, alive = alive_, generation, track, note, tries](domain::Result<ui::SoundHost::Sound> made)
        {
            if (alive->load() && generation == generation_)
                soundArrived(track, note, tries, std::move(made));
        });
    if (tries == 0)
        beatParts_.push_back(tr("le son phare se prépare"));
    juce::Logger::writeToLog(toJuce("beat: son phare demandé : " + phrase));
}

void BaseSession::soundArrived(domain::TrackId track,
                               int note,
                               int tries,
                               domain::Result<ui::SoundHost::Sound> made)
{
    soundAsked_.reset();
    // The model misses the note on some seeds, as « Remplacer ce son » knows: the next seed, eight at most.
    if (made && made.value().features.pitchClass != note &&
        tries + 1 < static_cast<int>(domain::kit::generated::triesAtMost))
    {
        askSound(track, note, tries + 1);
        return;
    }
    std::erase(beatParts_, std::string{tr("le son phare se prépare")});
    const auto said = [this](std::string part)
    {
        beatParts_.push_back(std::move(part));
        if (!soundOpened_)
            return;
        soundOpened_ = false;
        // shortcut: closes the model the beat opened, under a « Remplacer ce son » card opened meanwhile too.
        if (auto* sounds = wiring_.sounds ? wiring_.sounds() : nullptr; sounds != nullptr)
            sounds->close();
    };
    // A step undone meanwhile: a new group now would end its Ctrl+Y.
    if (!beatUndone_.empty())
    {
        said(tr("Pas fait : le son phare, une étape a été défaite avant lui"));
        sayBeat();
        return;
    }
    if (!made)
    {
        said(tr("Pas fait : le son phare, {1}", lowered(made.error().message)));
        sayBeat();
        return;
    }
    const auto& sound = made.value();
    // The 808 was written for the kit's note: a sound at another one would put the song out of key.
    if (sound.features.pitchClass != note)
    {
        said(tr("Pas fait : le son phare n'est pas sorti en {1} (en {2}), la 808 reste",
                domain::kit::noteName(note),
                (sound.features.pitchClass >= 0 ? domain::kit::noteName(sound.features.pitchClass)
                                                : tr("aucune note"))));
        sayBeat();
        return;
    }
    auto imported = wiring_.samples.import(juce::File{toJuce(sound.file)});
    if (!imported)
    {
        said(tr("Pas fait : le son phare ne s'est pas lu"));
        sayBeat();
        return;
    }
    auto sample = std::move(imported).value();
    sample.name = tr("808 générée");
    domain::GroupOptions group{};
    group.label = tr("Fais-moi un beat : le son phare");
    group.origin.actor = domain::Actor::generator;
    if (auto* sounds = wiring_.sounds ? wiring_.sounds() : nullptr; sounds != nullptr)
        group.origin.context = sounds->provenance(sound);
    const auto* channel = wiring_.state.findTrack(track);
    if (channel == nullptr)
    {
        said(tr("Pas fait : le son phare, le canal de la 808 n'est plus là"));
        sayBeat();
        return;
    }
    // On the channel as a sample is (its synth taken off), and its notes moved to play the tonic on it.
    auto commands = ui::newProject::sampleOn(*channel, std::move(sample));
    const auto pitch = domain::base::bassNote(beat_->key.tonic, note, true);
    for (const auto& pattern : wiring_.state.patterns())
        for (const auto& clip : pattern.clips)
            if (clip.trackId == track)
                for (const auto& played : clip.notes)
                    if (played.pitch != pitch)
                        commands.push_back(
                            std::make_unique<domain::MoveNote>(clip.id, played.id, pitch, played.startBeats));
    if (wiring_.bus.executeGroup(std::move(commands), group).ok())
    {
        if (const auto id = wiring_.bus.undoGroup())
            beatGroups_.push_back(*id);
        said(tr("la 808 générée par Proof"));
    }
    else
        said(tr("Pas fait : le son phare ne s'est pas posé"));
    sayBeat();
}

void BaseSession::stopSound()
{
    auto* sounds = wiring_.sounds ? wiring_.sounds() : nullptr;
    if (sounds == nullptr)
        return;
    if (soundAsked_)
        sounds->cancel(*soundAsked_);
    soundAsked_.reset();
    if (std::exchange(soundOpened_, false))
        sounds->close();
}

std::string BaseSession::undoBeat()
{
    // The steps from the last: each only while it is the last thing done.
    const auto all = beatGroups_;
    while (!beatGroups_.empty())
    {
        if (wiring_.bus.undoGroup() != beatGroups_.back())
        {
            // All of it or nothing: a step that came after another change (the son phare,
            // the voice) is given back.
            for (auto missing = all.size() - beatGroups_.size(); missing > 0; --missing)
                static_cast<void>(wiring_.bus.redo());
            beatGroups_ = all;
            return tr("Le beat reste : d'autres changements sont venus après lui (Ctrl+Z les défait dans "
                      "l'ordre).");
        }
        undoing_ = true;
        const auto undone = wiring_.bus.undo();
        undoing_ = false;
        if (!undone)
            return tr("Le beat n'a pas pu être défait : {1}", undone.error().message);
        beatGroups_.pop_back();
    }
    return {};
}

void BaseSession::endBeat()
{
    if (!beat_)
        return;
    stopSound();
    ++generation_; // a sound handed over before its cancel is not laid
    if (voice_ == Voice::adopt)
        voice_ = Voice::drop;
    beat_.reset();
    beatGroups_.clear();
    beatUndone_.clear();
    beatParts_.clear();
    beatSaid_.clear();
}

void BaseSession::changeListenerCallback(juce::ChangeBroadcaster* /*source*/)
{
    if (voice_ == Voice::none)
        return;
    const auto& stems = wiring_.stems;
    if (stems.laidSong())
    {
        const auto adopt = voice_ == Voice::adopt;
        voice_ = Voice::none;
        if (!adopt)
        {
            static_cast<void>(wiring_.stems.refuse()); // sung for a beat that is gone
            return;
        }
        // One card for the whole song: the voice's group joins the beat's, by its id
        // (the change message comes later: another group may be on top by then).
        if (const auto id = domain::GroupId::parse(wiring_.stems.laidGroup()); id.ok())
            beatGroups_.push_back(id.value());
        wiring_.stems.keep();
        std::erase(beatParts_, std::string{tr("la voix se prépare au premier refrain")});
        beatParts_.push_back(tr("la voix chante le premier refrain"));
        sayBeat();
    }
    else if (stems.stage() == ui::StemHost::Stage::failed)
    {
        const auto adopt = voice_ == Voice::adopt;
        voice_ = Voice::none;
        if (!adopt)
            return;
        std::erase(beatParts_, std::string{tr("la voix se prépare au premier refrain")});
        beatParts_.push_back(tr("Pas fait : la voix, {1}", lowered(stems.status())));
        sayBeat();
    }
}

void BaseSession::offerDepartures(bool offered)
{
    if (departures_ == offered)
        return;
    departures_ = offered;
    sendChangeMessage();
}

void BaseSession::onUndone(const domain::Receipt& receipt)
{
    // Ctrl+Z on a beat takes back a step: the card stays while one is left, Ctrl+Y gives it back.
    if (beat_ && !undoing_ && receipt.group)
    {
        const auto found = std::find(beatGroups_.begin(), beatGroups_.end(), receipt.group->id);
        if (found == beatGroups_.end())
            return;
        beatUndone_.push_back(*found);
        beatGroups_.erase(found);
        if (beatGroups_.empty())
        {
            if (soundAsked_)
            {
                std::erase(beatParts_, std::string{tr("le son phare se prépare")});
                beatParts_.push_back(tr("Pas fait : le son phare, le beat défait avant lui"));
                said_ = beatLine();
            }
            stopSound();
            setStage(Stage::idle, {});
        }
        return;
    }
    // Ctrl+Z on the base: the card comes back to its boxes; Ctrl+Y keeps it.
    if (undoing_ || !pending_ || !receipt.group || receipt.group->id != *pending_)
        return;
    undone_ = pending_;
    pending_.reset();
    setStage(Stage::card, tr("Ce morceau me sert de modèle pour :"));
}

void BaseSession::onRedone(const domain::Receipt& receipt)
{
    if (beat_ && receipt.group)
    {
        const auto found = std::find(beatUndone_.begin(), beatUndone_.end(), receipt.group->id);
        if (found == beatUndone_.end())
            return;
        beatGroups_.push_back(*found);
        beatUndone_.erase(found);
        if (stage_ != Stage::tried)
            setStage(Stage::tried, said_);
        return;
    }
    if (!undone_ || !receipt.group || receipt.group->id != *undone_)
        return;
    undone_.reset();
    if (stage_ == Stage::card)
        setStage(Stage::idle, {});
}

} // namespace daw::app
