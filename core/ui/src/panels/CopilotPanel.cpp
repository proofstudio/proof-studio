// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/CopilotPanel.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/base/Beat.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/copilot/SongReading.h"
#include "daw/domain/direction/Direction.h"
#include "daw/domain/kit/Choice.h"
#include "daw/domain/rights/Rights.h"
#include "daw/ui/Icons.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace daw::ui
{
namespace
{

[[nodiscard]] juce::String utf8(const std::string& text)
{
    return juce::String::fromUTF8(text.data(), static_cast<int>(text.size()));
}

[[nodiscard]] juce::String utf8(std::string_view text)
{
    return juce::String::fromUTF8(text.data(), static_cast<int>(text.size()));
}

// « la mineur »: a key inside a sentence (the names of the notes begin with an ASCII letter).
[[nodiscard]] std::string keyWord(domain::generation::Key key)
{
    auto word = domain::generation::describe(key);
    if (!word.empty() && word.front() >= 'A' && word.front() <= 'Z')
        word.front() = static_cast<char>(word.front() - 'A' + 'a');
    return word;
}

// What the key's button asks: the other key of a reading that hesitates, the two nearest of
// one that read none, the person's own knowledge when nothing came near, another key otherwise.
[[nodiscard]] std::string keyQuestion(const BaseHost::Offer& offer)
{
    if (offer.keyChosen || offer.keyChoices.empty())
        return offer.keyRead ? tr("une autre…") : tr("Tu la connais ?");
    if (!offer.keyRead && offer.keyChoices.size() > 1)
        return tr("{1} ou {2} ?", keyWord(offer.keyChoices[0]), keyWord(offer.keyChoices[1]));
    if (!offer.keyRead)
        return tr("{1} ?", keyWord(offer.keyChoices[0]));
    return offer.keyChoices.size() > 1 ? tr("ou {1} ?", keyWord(offer.keyChoices[1])) : tr("une autre…");
}

constexpr int voiceRefreshMs = 50;

// Where « Pas fait : … » starts in what Proof wrote (CopilotBridge).
juce::String undoneLead()
{
    return tr("\nPas fait : ");
}

} // namespace

namespace
{

// A round control of an icon.
void paintRound(const Tokens& tokens,
                juce::Graphics& g,
                const juce::Button& button,
                Icon icon,
                bool highlighted,
                bool down)
{
    const auto side = static_cast<float>(std::min(button.getWidth(), button.getHeight()));
    const auto disc = button.getLocalBounds().toFloat().withSizeKeepingCentre(side, side);
    g.setColour(tokens.colour("color.control.rest"));
    g.fillEllipse(disc);
    if (down || highlighted)
    {
        g.setColour(tokens.colour(down ? "color.state.pressed" : "color.state.hover"));
        g.fillEllipse(disc);
    }
    // The icon on the grid of the bar's, inside the disc.
    const auto glyph = side - 2.0f * (tokens.number("space.xs") + tokens.number("space.xs"));
    paintIcon(g,
              icon,
              disc.withSizeKeepingCentre(glyph, glyph),
              tokens.colour(button.isEnabled() ? "color.text.secondary" : "color.text.disabled"));
}

} // namespace

CopilotPanel::HoldButton::HoldButton(CopilotPanel& owner)
    : juce::TextButton(tr("Parler"))
    , owner_(owner)
{
    setTooltip(tr("Tenir pour dicter une phrase à ton IA (ou tenir Ctrl droit)"));
}

void CopilotPanel::HoldButton::paintButton(juce::Graphics& g, bool highlighted, bool down)
{
    // The offer to install it is words, at the end of a line; installed, the microphone.
    if (getButtonText() != tr("Parler"))
    {
        juce::TextButton::paintButton(g, highlighted, down);
        return;
    }
    paintRound(owner_.tokens_, g, *this, Icon::microphone, highlighted, down || isDown());
}

void CopilotPanel::HoldButton::mouseDown(const juce::MouseEvent& event)
{
    juce::TextButton::mouseDown(event);
    if (onPress)
        onPress();
}

void CopilotPanel::HoldButton::mouseUp(const juce::MouseEvent& event)
{
    juce::TextButton::mouseUp(event);
    if (onRelease)
        onRelease();
    if (onTap)
        onTap();
}

CopilotPanel::ActionButton::ActionButton(CopilotPanel& owner)
    : juce::Button({})
    , owner_(owner)
{
}

void CopilotPanel::ActionButton::paintButton(juce::Graphics& g, bool highlighted, bool down)
{
    const auto& tokens = owner_.tokens_;
    const auto area = getLocalBounds().toFloat();
    const auto radius = tokens.number("radius.lg");
    g.setColour(tokens.colour("color.surface.sunken"));
    g.fillRoundedRectangle(area, radius);
    if (highlighted || down)
    {
        g.setColour(tokens.colour(down ? "color.state.pressed" : "color.state.hover"));
        g.fillRoundedRectangle(area, radius);
    }

    const auto title = utf8(prompt.title);
    auto box = getLocalBounds().reduced(tokens.integer("space.md"), tokens.integer("space.xs"));
    const auto name = owner_.lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold");
    const auto small = owner_.lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular");
    const auto whereColour = tokens.colour(!isEnabled() ? "color.text.disabled"
                                           : remote     ? "color.actor.copilot"
                                                        : "color.text.tertiary");
    // One slot high, in a narrow panel: the name, then where it runs, on one line.
    if (getHeight() < tokens.integer("metric.plugin.slotHeight") * 3 / 2)
    {
        g.setFont(name);
        g.setColour(tokens.colour(isEnabled() ? "color.text.primary" : "color.text.disabled"));
        const auto label = title;
        const auto named = std::min(box.getWidth(), juce::GlyphArrangement::getStringWidthInt(name, label));
        g.drawText(label, box.removeFromLeft(named), juce::Justification::centredLeft, true);
        box.removeFromLeft(tokens.integer("space.sm"));
        g.setFont(small);
        g.setColour(whereColour);
        g.drawText(where, box, juce::Justification::centredRight, true);
        return;
    }
    // A card: its name at the top, where it runs at the foot, on two lines if it needs them.
    box = getLocalBounds().reduced(tokens.integer("space.md"), tokens.integer("space.sm"));
    g.setFont(name);
    g.setColour(tokens.colour(isEnabled() ? "color.text.primary" : "color.text.disabled"));
    g.drawText(
        title, box.removeFromTop(juce::roundToInt(name.getHeight())), juce::Justification::topLeft, true);
    g.setFont(small);
    g.setColour(whereColour);
    g.drawFittedText(where, box, juce::Justification::bottomLeft, 2, 1.0f);
}

CopilotPanel::CopilotPanel(const PanelContext& context)
    : tokens_(context.tokens)
    , lookAndFeel_(context.lookAndFeel)
    , state_(context.state)
    , selection_(context.selection)
    , copilot_(context.copilot)
    , voice_(context.voice)
    , proof_(context.proof)
    , mix_(context.mix)
    , stems_(context.stems)
    , direction_(context.direction)
    , kit_(context.kit)
    , samples_(context.samples)
    , base_(context.base)
    , project_(context.project)
    , bus_(context.bus)
    , replace_(context)
{
    titled_ = context.titled;
    setLookAndFeel(&lookAndFeel_);
    setOpaque(true); // paint() fills the whole rectangle: what is behind is never painted
    setWantsKeyboardFocus(true);

    // On the receipt: kept, it is signed; refused, its group is taken back,
    // as a Ctrl+Z would, while it is still the last entry.
    keepAnswer_.onClick = [this]
    {
        const auto group = refusable();
        if (group.empty())
            return;
        keptAnswers_.insert(group);
        signedArea_ = keepAnswer_.getBounds();
        signedAtMs_ = FrameTicker::animates() ? FrameTicker::nowMs() : -1.0;
        refresh();
    };
    refuseAnswer_.onClick = [this]
    {
        const auto group = refusable();
        if (group.empty())
            return;
        if (const auto undone = bus_.undo(); !undone.ok())
            juce::Logger::writeToLog("proof: answer not refused, " + utf8(undone.error().message));
        else
            refusedAnswers_.insert(group);
        refresh();
    };
    DawLookAndFeel::makePrimary(keepAnswer_);
    DawLookAndFeel::makePill(keepAnswer_);
    DawLookAndFeel::makeGhost(refuseAnswer_);
    addChildComponent(keepAnswer_);
    addChildComponent(refuseAnswer_);

    talk_.onPress = [this]
    {
        if (voice_.stage() != VoiceHost::Stage::absent && voice_.stage() != VoiceHost::Stage::installing)
            voice_.press();
    };
    talk_.onRelease = [this]
    {
        if (voice_.stage() != VoiceHost::Stage::absent && voice_.stage() != VoiceHost::Stage::installing)
            voice_.release();
    };
    talk_.onTap = [this]
    {
        if (voice_.stage() == VoiceHost::Stage::absent)
            voice_.install();
    };
    addAndMakeVisible(talk_);

    for (auto& button : actions_)
    {
        button = std::make_unique<ActionButton>(*this);
        auto* raw = button.get();
        raw->onClick = [this, raw] { act(proof::Prompt{raw->prompt}); };
        addChildComponent(*button);
    }

    previous_.onClick = [this]
    {
        if (auto* canvas = proof_.canvas(); canvas != nullptr)
            canvas->shift(-1);
    };
    next_.onClick = [this]
    {
        if (auto* canvas = proof_.canvas(); canvas != nullptr)
            canvas->shift(+1);
    };
    listen_.onClick = [this]
    {
        if (card() == Card::base)
        {
            // The base from its start, in SONG: what Space does from the canvas.
            if (state_.transport().playing)
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            else
            {
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetPosition>(0.0)));
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
            }
            refresh();
        }
        else if (auto* canvas = proof_.canvas(); canvas != nullptr)
            canvas->listen();
    };
    // The mix's, or those of « Humaniser », written at once.
    before_.onClick = [this]
    {
        if (card() == Card::replace)
        {
            replace_.showAfter(false);
            return;
        }
        if (card() == Card::tuning)
        {
            if (const auto* sample = tunedSample(); sample != nullptr)
                samples_.audition(samples_.playedFileOf(*sample, state_.tempoAt(0.0)));
            return;
        }
        if (auto* canvas = proof_.canvas(); canvas != nullptr && card() == Card::trial)
            canvas->beforeAfter(false);
        else
            mix_.listen(false);
    };
    after_.onClick = [this]
    {
        if (card() == Card::replace)
        {
            replace_.showAfter(true);
            return;
        }
        if (card() == Card::tuning)
        {
            if (const auto* sample = tunedSample(); sample != nullptr)
            {
                auto proposed = *sample;
                proposed.edit = tuned_->tuning.proposed;
                samples_.audition(samples_.playedFileOf(proposed, state_.tempoAt(0.0)));
            }
            return;
        }
        if (auto* canvas = proof_.canvas(); canvas != nullptr && card() == Card::trial)
            canvas->beforeAfter(true);
        else
            mix_.listen(true);
    };
    inMixer_.onClick = [this]
    {
        const auto& focus = proof_.focus();
        selection_.showInFlux(focus.kind == proof::Focus::Kind::strip ? focus.track : state_.master().id);
    };
    keep_.onClick = [this] { keepCard(); };
    refuse_.onClick = [this] { refuseCard(); };
    DawLookAndFeel::makePrimary(keep_);
    DawLookAndFeel::makePill(keep_);
    DawLookAndFeel::makeGhost(refuse_);
    cancel_.onClick = [this]
    {
        if (const auto run = running(); run.has_value() && run->cancel)
            run->cancel();
    };

    // The front door's card: what of the song serves as the model, each box
    // unchecked by a click; then the base prepared, made again or closed.
    for (auto& box : uses_)
    {
        box = std::make_unique<juce::TextButton>();
        box->setClickingTogglesState(true);
        box->onClick = [this]
        {
            domain::base::Uses uses;
            uses.tempo = uses_[0]->getToggleState();
            uses.key = uses_[1]->getToggleState();
            uses.sound = uses_[2]->getToggleState();
            uses.structure = uses_[3]->getToggleState();
            base_.setUses(uses);
        };
        addChildComponent(*box);
    }
    otherTempo_.onClick = [this] { base_.swapTempo(); };
    otherKey_.onClick = [this] { showKeyMenu(); };
    prepare_.onClick = [this]
    {
        said_ = utf8(base_.prepare());
        if (said_.isEmpty())
            proof_.showPage("canvas"); // the blocks are seen where they were laid
        refresh();
    };
    redo_.onClick = [this]
    {
        said_ = utf8(base_.redo());
        refresh();
    };
    tuneTonic_.onClick = [this]
    {
        // The other note of the card: the Direction's tonic from C, C from the tonic.
        if (const auto key = tonic(); tuned_.has_value() && key.has_value())
            tune(tuned_->track, tuned_->tuning.targetClass == 0 ? *key : 0);
        refresh();
    };
    close_.onClick = [this]
    {
        said_ = {};
        base_.close();
        refresh();
    };
    for (auto* button : std::initializer_list<juce::Component*>{&previous_,
                                                                &next_,
                                                                &listen_,
                                                                &before_,
                                                                &after_,
                                                                &tuneTonic_,
                                                                &inMixer_,
                                                                &keep_,
                                                                &refuse_,
                                                                &cancel_,
                                                                &otherTempo_,
                                                                &otherKey_,
                                                                &prepare_,
                                                                &redo_,
                                                                &close_})
        addChildComponent(*button);

    copilot_.addChangeListener(this);
    voice_.addChangeListener(this);
    proof_.addChangeListener(this);
    mix_.addChangeListener(this);
    stems_.addChangeListener(this);
    direction_.addChangeListener(this);
    kit_.addChangeListener(this);
    base_.addChangeListener(this);
    project_.addChangeListener(this);
    seenChoices_ = proof_.choices();
    addChildComponent(replace_);
    replace_.onChange = [this] { refresh(); };

    // The terminal, where the person writes to their AI.
    terminal_ = std::make_unique<TerminalPanel>(context);
    terminal_->onHeightChanged = [this] { resized(); };
    addAndMakeVisible(*terminal_);
    seenTerminalRequests_ = proof_.terminalRequests();
    if (const auto phrase = proof_.takePhrase(); !phrase.empty())
        terminal_->lay(utf8(phrase));
    // Opened by the ask (the rack's right click): what it asked for.
    if (const auto asked = proof_.takeAsked(); asked.has_value())
        act(*asked);
    refresh();
}

CopilotPanel::~CopilotPanel()
{
    stopTimer();
    project_.removeChangeListener(this);
    base_.removeChangeListener(this);
    kit_.removeChangeListener(this);
    direction_.removeChangeListener(this);
    stems_.removeChangeListener(this);
    mix_.removeChangeListener(this);
    proof_.removeChangeListener(this);
    voice_.removeChangeListener(this);
    copilot_.removeChangeListener(this);
    setLookAndFeel(nullptr);
}

void CopilotPanel::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    if (source == &proof_ && proof_.choices() != seenChoices_)
    {
        seenChoices_ = proof_.choices();
        said_ = {};
        toldFrom_ = copilot_.transcript().size(); // what was told before is read
    }
    // The song that could not be read, or the base that could not be written.
    if (source == &base_ && base_.stage() == BaseHost::Stage::failed)
        said_ = utf8(base_.status());
    // F4: the terminal started, the keys given to it.
    if (source == &proof_ && proof_.terminalRequests() != seenTerminalRequests_)
    {
        seenTerminalRequests_ = proof_.terminalRequests();
        refresh();
        terminal_->openShell();
    }
    if (source == &proof_)
    {
        // A phrase said aloud: laid in the AI's field, never sent.
        if (const auto phrase = proof_.takePhrase(); !phrase.empty())
            terminal_->lay(utf8(phrase));
        // An action asked from elsewhere: « Remplacer ce son » from the rack.
        if (const auto asked = proof_.takeAsked(); asked.has_value())
        {
            act(*asked);
            return;
        }
    }
    refresh();
}

bool CopilotPanel::voiceSpeaks() const
{
    const auto stage = voice_.stage();
    return stage == VoiceHost::Stage::opening || stage == VoiceHost::Stage::listening ||
           stage == VoiceHost::Stage::transcribing || stage == VoiceHost::Stage::installing;
}

// --- what is chosen, and its doors ---------------------------------------------------

proof::Headline CopilotPanel::headline() const
{
    return proof::headline(state_, proof_.focus(), stems_.unkeptTracks());
}

juce::Button* CopilotPanel::actionButton(proof::Action action)
{
    for (auto& button : actions_)
    {
        if (button->isVisible() && button->prompt.kind == proof::Prompt::Kind::door &&
            button->action == action)
            return button.get();
    }
    return nullptr;
}

juce::Button* CopilotPanel::promptButton(const std::string& title)
{
    for (auto& button : actions_)
        if (button->isVisible() && button->prompt.title == title)
            return button.get();
    return nullptr;
}

// A card: a door runs as it does; « Fais-moi un beat » by Proof's rules, as the
// departure with an empty sentence; « Ton premier beat » by the canvas's departure; a sentence is laid in
// the field of the person's AI, who presses Entrée.
void CopilotPanel::act(const proof::Prompt& prompt)
{
    using Kind = proof::Prompt::Kind;
    switch (prompt.kind)
    {
    case Kind::door:
        act(prompt.door);
        return;
    case Kind::beat:
        said_ = utf8(base_.beat(domain::beat::readSentence(tr("Fais-moi un beat"))));
        break;
    case Kind::firstBeat:
        if (auto* canvas = proof_.canvas(); canvas != nullptr)
            canvas->startFirstBeat();
        break;
    case Kind::resume:
        copilot_.ask("reprends");
        break;
    case Kind::ask:
    default:
        terminal_->lay(utf8(prompt.sentence));
        break;
    }
    refresh();
}

juce::String CopilotPanel::whereOf(const proof::Prompt& prompt) const
{
    using Kind = proof::Prompt::Kind;
    switch (prompt.kind)
    {
    case Kind::door:
        return whereOf(prompt.door);
    case Kind::beat:
        return tr("un morceau entier, par les règles, à blanc");
    case Kind::firstBeat:
        return tr("je te montre, tu fais");
    case Kind::resume:
        return tr("là où tu l'as arrêté");
    case Kind::ask:
    default:
        return tr("écrit la phrase à ton IA");
    }
}

juce::String CopilotPanel::actionWhere(proof::Action action) const
{
    for (const auto& button : actions_)
    {
        if (button->isVisible() && button->action == action)
            return button->where;
    }
    return {};
}

// « Lire mon morceau »: the remarks of the rules on the notes, said here; more of it is a
// question to the person's AI, which has song.read (lire_le_morceau) at the door.
void CopilotPanel::readSong()
{
    const auto remarks = domain::copilot::remarksOf(domain::copilot::readSong(state_, stems_.unkeptTracks()));
    if (remarks.empty())
        said_ = tr("Rien qui cloche à coup sûr dans tes notes.");
    for (const auto& remark : remarks)
        said_ += (said_.isEmpty() ? juce::String{} : juce::String{" "}) + utf8(remark.sentence);
    read_ = said_;
}

bool CopilotPanel::mixRemote() const
{
    const auto status = copilot_.status();
    return mix_.remote() && (status == CopilotHost::Status::ready || status == CopilotHost::Status::working);
}

juce::String CopilotPanel::whereOf(proof::Action action) const
{
    using proof::Action;
    if (proof::mixes(action))
        return mixRemote() ? tr("avec le modèle distant") : tr("sur ta machine, par les règles");
    const juce::String here = tr("sur ta machine");
    switch (action)
    {
    case Action::chordsBelow:
    {
        const auto target = proof::targetOf(state_, proof_.focus());
        const auto chords =
            target.has_value() ? proof::chordsChannel(state_, target->track) : domain::TrackId{};
        const auto* track = state_.findTrack(chords);
        return track != nullptr ? tr("{1} · sur « {2} »", here, track->name)
                                : tr("{1} · sur un canal « Accords » neuf", here);
    }
    case Action::separateStems:
        return tr("{1} · quelques minutes", here);
    case Action::transcribe:
        return tr("{1} · le temps de séparer, puis quelques secondes", here);
    case Action::sing: // ce qui part, redit à chaque fois
        return stems_.singsRemotely()
                   ? tr("avec le modèle distant · en anglais · quelques secondes · ne part "
                        "que les notes et les paroles")
                   : tr("{1} · brouillon · en anglais · une demi-minute par mesure", here);
    case Action::makeReference:
    case Action::startFromSong:
        return tr("{1} · quelques minutes", here);
    case Action::kit:
        return tr("{1} · ouvre la page Kit", here);
    case Action::buses:
        return tr("{1} · ouvre la vue des inserts", here);
    case Action::readSong:
        return tr("{1} · par les règles", here);
    default:
        return here;
    }
}

juce::String CopilotPanel::whyNot(proof::Action action) const
{
    using proof::Action;
    if (proof::transformOf(action).has_value() || action == Action::chordsBelow ||
        action == Action::humanize || action == Action::suite)
        return proof_.canvas() == nullptr ? tr("la toile est fermée") : juce::String{};
    if (proof::mixes(action))
    {
        const auto stage = mix_.stage();
        if (stage != MixHost::Stage::idle && stage != MixHost::Stage::failed)
            return tr("un mixage est en cours");
        if (action == Action::mixLikeThis && direction_.stage() == DirectionHost::Stage::reading)
            return tr("une référence est en lecture");
        return {};
    }
    switch (action)
    {
    case Action::separateStems:
    case Action::transcribe:
    case Action::sing:
        return stems_.stage() == StemHost::Stage::idle || stems_.stage() == StemHost::Stage::failed
                   ? juce::String{}
                   : tr("une séparation est en cours");
    case Action::makeReference:
    case Action::startFromSong:
        return base_.stage() == BaseHost::Stage::reading             ? tr("un morceau est en lecture")
               : direction_.stage() == DirectionHost::Stage::reading ? tr("une référence est en lecture")
                                                                     : juce::String{};
    case Action::kit:
        return kit_.stage() == KitHost::Stage::indexing ? tr("tes samples sont en mesure") : juce::String{};
    case Action::readSong:
        return copilot_.status() == CopilotHost::Status::working ? tr("une demande est en cours")
                                                                 : juce::String{};
    default:
        return {};
    }
}

proof::Focus CopilotPanel::doorFocus() const
{
    auto focus = proof_.focus();
    if (focus.kind != proof::Focus::Kind::channel)
        return focus;
    const auto* track = state_.findTrack(focus.track);
    if (track != nullptr && track->sample.has_value())
        if (const auto measure = samples_.measureKept(*track->sample); measure.has_value())
            focus.pitched = measure->features.pitched;
    return focus;
}

void CopilotPanel::showKeyMenu()
{
    using domain::generation::Key;
    using domain::generation::Mode;
    // The keys the reading keeps first, then the twenty-four: twelve notes, major and minor.
    const auto choices = base_.offer().keyChoices;
    std::vector<Key> keys = choices;
    juce::PopupMenu menu;
    for (const auto& key : choices)
        menu.addItem(static_cast<int>(&key - choices.data()) + 1, utf8(keyWord(key)));
    juce::PopupMenu all;
    for (const auto mode : {Mode::major, Mode::minor})
    {
        for (int tonic = 0; tonic < 12; ++tonic)
        {
            keys.push_back({tonic, mode});
            all.addItem(static_cast<int>(keys.size()), utf8(keyWord(keys.back())));
        }
        if (mode == Mode::major)
            all.addSeparator();
    }
    if (choices.empty())
        menu = all;
    else
        menu.addSubMenu(tr("une autre…"), all);
    juce::Component::SafePointer<CopilotPanel> safe{this};
    menu.showMenuAsync(juce::PopupMenu::Options{}.withTargetComponent(&otherKey_),
                       [safe, keys](int chosen)
                       {
                           if (safe != nullptr && chosen > 0 && chosen <= static_cast<int>(keys.size()))
                               safe->base_.chooseKey(keys[static_cast<std::size_t>(chosen - 1)]);
                       });
}

void CopilotPanel::transcribe(domain::AudioClipId clip)
{
    using domain::transcription::Role;
    const auto* found = state_.findAudioClip(clip);
    if (found == nullptr)
        return;
    if (const auto stem = domain::transcription::roleOfStem(found->sample.name))
    {
        stems_.transcribe(clip, *stem);
        return;
    }
    juce::PopupMenu roles;
    roles.addItem(1 + static_cast<int>(Role::melody), tr("Une mélodie"));
    roles.addItem(1 + static_cast<int>(Role::bass), tr("Une basse"));
    roles.addItem(1 + static_cast<int>(Role::drums), tr("Une batterie"));
    juce::Component::SafePointer<CopilotPanel> safe{this};
    roles.showMenuAsync(juce::PopupMenu::Options{}.withMousePosition(),
                        [safe, clip](int chosen)
                        {
                            if (safe != nullptr && chosen > 0)
                                safe->stems_.transcribe(clip, static_cast<Role>(chosen - 1));
                        });
}

void CopilotPanel::tune(const domain::TrackId& trackId, int targetClass)
{
    // Measured where it is kept, proposed by the rule of the page.
    const auto* track = state_.findTrack(trackId);
    const auto measure =
        track != nullptr && track->sample.has_value() ? samples_.measureKept(*track->sample) : std::nullopt;
    if (!measure.has_value())
    {
        tuned_.reset();
        said_ = tr(
            "Le son du sample ne se lit pas : remplace-le, clic droit sur son canal, « Remplacer ce son ».");
        return;
    }
    auto tuning =
        tuningOf(measure->features, track->sample->editOrNeutral(), state_.tempoAt(0.0), targetClass);
    if (tuning.proposed.has_value())
    {
        tuned_ = Tuned{track->id, *track->sample, std::move(tuning)};
        return;
    }
    tuned_.reset();
    said_ = utf8(tuning.measured) +
            (tuning.said.empty() ? juce::String{} : juce::String{domain::colon()} + utf8(tuning.said)) + ".";
}

std::optional<int> CopilotPanel::tonic() const
{
    const auto combined = domain::direction::combine(state_.direction());
    return combined.key.has_value() ? std::optional<int>{combined.key->tonic} : std::nullopt;
}

const domain::SampleRef* CopilotPanel::tunedSample() const
{
    const auto* track = tuned_.has_value() ? state_.findTrack(tuned_->track) : nullptr;
    return track != nullptr && track->sample.has_value() ? &*track->sample : nullptr;
}

CopilotPanel::Card CopilotPanel::card() const
{
    if (proof_.trial().open)
        return Card::trial;
    if (tuned_.has_value())
        return Card::tuning;
    if (replace_.isOpen())
        return Card::replace;
    if (mix_.stage() == MixHost::Stage::ready)
        return Card::mix;
    if (stems_.laid())
        return Card::stems;
    if (base_.stage() == BaseHost::Stage::card)
        return Card::song;
    if (base_.stage() == BaseHost::Stage::tried)
        return Card::base;
    // The reference of « Mixer comme ce morceau » is the mix's own card.
    const auto mixing = mix_.stage() != MixHost::Stage::idle && mix_.stage() != MixHost::Stage::failed;
    if (direction_.referencePending() && !(mixLike_ && mixing))
        return Card::reference;
    if (direction_.arrangementPending())
        return Card::arrangement;
    return Card::none;
}

std::optional<CopilotPanel::Running> CopilotPanel::running() const
{
    const auto mixStage = mix_.stage();
    if (mixStage == MixHost::Stage::measuring || mixStage == MixHost::Stage::deciding ||
        mixStage == MixHost::Stage::verifying)
        return Running{utf8(mix_.status()), mix_.progress(), [this] { mix_.cancel(); }};
    if (stems_.stage() == StemHost::Stage::installing || stems_.stage() == StemHost::Stage::separating)
        return Running{utf8(stems_.status()), stems_.progress(), [this] { stems_.cancel(); }};
    // The front door reads through the direction: its own line, its own cancel.
    if (base_.stage() == BaseHost::Stage::reading)
        return Running{utf8(base_.status()), base_.progress(), [this] { base_.cancel(); }};
    if (direction_.stage() == DirectionHost::Stage::reading)
        return Running{utf8(direction_.status()), direction_.progress(), [this] { direction_.cancel(); }};
    if (kit_.stage() == KitHost::Stage::indexing)
        return Running{utf8(kit_.status()), kit_.progress(), [this] { kit_.cancel(); }};
    return std::nullopt;
}

juce::String CopilotPanel::cardTitle() const
{
    switch (card())
    {
    case Card::trial:
        return tr("{1} · sur ta machine", utf8(proof::label(proof_.trial().action)));
    case Card::mix:
        return tr("Mixage · par Proof"); // never the model's name; who decided is in daw.log
    case Card::stems:
        if (stems_.laidSong())
            return tr(stems_.laidRemotely() ? "Chant · avec le modèle distant"
                                            : "Chant · brouillon, sur ta machine");
        return tr(stems_.laidNotes() ? "Notes · sur ta machine" : "Stems · sur ta machine");
    case Card::reference:
        return tr("Référence · sur ta machine");
    case Card::arrangement:
        return tr("Arranger comme la référence · sur ta machine");
    case Card::tuning:
        return tr("Accorder en {1} · sur ta machine",
                  utf8(domain::kit::noteName(tuned_->tuning.targetClass)));
    case Card::replace:
        return tr("{1} · sur ta machine", replace_.title());
    case Card::song:
        return tr("Partir d'un morceau · sur ta machine");
    case Card::base:
        return tr(base_.beating() ? "Ton beat · sur ta machine" : "Ta base · sur ta machine");
    case Card::none:
    default:
        return {};
    }
}

juce::String CopilotPanel::cardSentence() const
{
    switch (card())
    {
    case Card::trial:
        return utf8(proof_.trial().sentence);
    case Card::mix:
    {
        const auto* proposal = mix_.proposal();
        if (proposal == nullptr)
            return utf8(mix_.status());
        std::set<std::string> strips;
        auto changes = 0;
        for (const auto& change : proposal->changes)
        {
            if (mix_.isRefused(change.track))
                continue;
            strips.insert(change.track.toString());
            ++changes;
        }
        // Nothing to set is said as such, over what was measured:
        // « 0 réglages sur 0 tranches » read as a measure that failed.
        const auto* brief = mix_.brief();
        const auto measured = brief != nullptr ? static_cast<int>(brief->strips.size()) : 0;
        juce::String sentence =
            changes == 0 ? tr("Rien à régler sur {1}{1| tranche mesurée.| tranches mesurées.}", measured)
                         : tr("{1}{1| réglage sur | réglages sur }{2}{2| tranche.| tranches.}",
                              changes,
                              static_cast<int>(strips.size()));
        if (const auto master = mix_.masterSentence(); !master.empty())
            sentence << " " << utf8(master);
        return sentence;
    }
    case Card::stems:
        return utf8(stems_.status());
    case Card::reference:
    {
        auto sentence = utf8(direction_.status());
        const auto combined = domain::direction::combine(state_.direction());
        if (combined.bpm.has_value())
            sentence << " " << juce::String(static_cast<int>(std::lround(*combined.bpm))) << " BPM";
        if (combined.key.has_value())
            sentence << juce::String::fromUTF8(" · ") << utf8(domain::generation::describe(*combined.key));
        if (!combined.sections.empty())
            sentence << tr(" · {1}{1| section| sections}", static_cast<int>(combined.sections.size()));
        return sentence;
    }
    case Card::arrangement:
    {
        juce::String sentence;
        for (const auto& line : direction_.arrangementSaid())
            sentence << (sentence.isEmpty() ? "" : " ") << utf8(line);
        return sentence;
    }
    case Card::tuning:
        return utf8(tuned_->tuning.measured) + juce::String{domain::colon()} + utf8(tuned_->tuning.said) +
               ".";
    case Card::replace:
        return replace_.sentence();
    case Card::song:
        return tr("Ce morceau me sert de modèle pour :");
    case Card::base:
        return tr(base_.beating() ? "{1}. Espace l'écoute ; Ctrl+Z le défait étape par étape."
                                  : "{1}. Espace l'écoute ; Ctrl+Z la retire.",
                  utf8(base_.said()));
    case Card::none:
    default:
        return {};
    }
}

// --- acting -------------------------------------------------------------------------

juce::File CopilotPanel::clipFile() const
{
    // Read as it sounds: an edited clip is a reference by its rendered sound.
    const auto* clip = state_.findAudioClip(proof_.focus().audio);
    return clip != nullptr ? samples_.playedFileOf(clip->sample, state_.tempoAt(clip->startBeats))
                           : juce::File{};
}

void CopilotPanel::act(proof::Action action)
{
    using proof::Action;
    said_ = {};
    const auto& focus = proof_.focus();

    if (proof::transformOf(action).has_value() || action == Action::chordsBelow ||
        action == Action::humanize || action == Action::suite)
    {
        auto* canvas = proof_.canvas();
        if (canvas != nullptr)
            proof_.showPage("canvas"); // the grey notes are seen where they would write
        said_ = canvas != nullptr ? utf8(canvas->tryOut(action)) : tr("La toile est fermée.");
    }
    else
    {
        switch (action)
        {
        case Action::separateStems:
            stems_.separate(focus.audio, StemHost::Quality::best);
            break;
        case Action::makeReference:
        case Action::mixLikeThis:
        {
            const auto file = clipFile();
            if (file == juce::File{})
            {
                said_ = tr("Le son du clip ne se lit pas : glisse de nouveau son fichier sur la toile.");
                break;
            }
            // The clip's sound is kept under its digest: the reference takes the clip's name.
            direction_.addReference(file.getFullPathName().toStdString(),
                                    state_.findAudioClip(focus.audio)->sample.name);
            if (action == Action::mixLikeThis)
                mixAfterReference_ = true;
            break;
        }
        case Action::mixStrip:
            mixOnly_ = focus.track;
            mix_.start();
            break;
        case Action::mixSong:
            mixOnly_.reset();
            mix_.start();
            break;
        case Action::startFromSong:
            if (songForCheck_ != juce::File{})
            {
                startFromSong(std::exchange(songForCheck_, juce::File{}));
                break;
            }
            chooser_ = std::make_unique<juce::FileChooser>(
                tr("Un morceau que tu aimes"), juce::File{}, "*.wav;*.mp3;*.flac;*.aif;*.aiff;*.ogg");
            chooser_->launchAsync(juce::FileBrowserComponent::openMode |
                                      juce::FileBrowserComponent::canSelectFiles,
                                  [this](const juce::FileChooser& chosen)
                                  {
                                      if (const auto file = chosen.getResult(); file.existsAsFile())
                                          startFromSong(file);
                                  });
            break;
        case Action::arrange:
            said_ = utf8(direction_.arrange());
            break;
        case Action::kit:
            if (kit_.stage() == KitHost::Stage::ready)
                kit_.choose(kit_.directionAxes());
            else
                kit_.index();
            proof_.showPage("kit");
            break;
        case Action::buses:
            proof_.showPage("buses");
            break;
        case Action::readSong:
            readSong();
            break;
        case Action::tune:
            tune(focus.track, 0);
            break;
        case Action::replace:
            said_ = utf8(replace_.open(focus));
            break;
        case Action::transcribe:
            transcribe(focus.audio);
            break;
        case Action::sing:
        {
            // The row of the block's channel, sung from where its block starts in the song.
            // shortcut: a block cut at its start is sung from its pattern's time 0; fix with placement.trim.
            const auto target = proof::targetOf(state_, focus);
            const auto* pattern = target.has_value() ? state_.findPattern(target->pattern) : nullptr;
            const auto* placement = state_.findPlacement(focus.placement);
            if (pattern != nullptr)
                for (const auto& row : pattern->clips)
                    if (row.trackId == target->track)
                        stems_.sing(row.id, placement != nullptr ? placement->startBeats : 0.0);
            break;
        }
        default:
            break;
        }
    }
    juce::Logger::writeToLog("proof: " + utf8(proof::key(action)) +
                             (said_.isEmpty() ? "" : juce::String::fromUTF8(" · ") + said_));
    refresh();
}

void CopilotPanel::startFromSong(const juce::File& song)
{
    said_ = {};
    base_.read(song.getFullPathName().toStdString());
    refresh();
}

void CopilotPanel::keepCard()
{
    const auto image = cardImage();
    const auto area = cardArea();
    const auto kept = keep_.getBounds();
    said_ = {};
    switch (card())
    {
    case Card::trial:
        if (auto* canvas = proof_.canvas(); canvas != nullptr)
            canvas->keep();
        break;
    case Card::mix:
        mix_.accept();
        if (std::exchange(mixLike_, false))
            direction_.keepReference();
        break;
    case Card::stems:
        stems_.keep();
        break;
    case Card::reference:
        mixLike_ = false;
        direction_.keepReference();
        break;
    case Card::arrangement:
        direction_.keepArrangement();
        break;
    case Card::replace:
        replace_.keep();
        break;
    case Card::tuning:
    {
        // One entry: a Ctrl+Z gives the sample its pitch back.
        const auto tuned = std::exchange(tuned_, std::nullopt);
        samples_.stopAudition();
        if (const auto result =
                bus_.execute(std::make_unique<domain::EditSample>(tuned->track, tuned->tuning.proposed));
            !result.ok())
        {
            juce::Logger::writeToLog("proof: tuning refused, " + utf8(result.error().message));
            said_ = tr("L'accord ne s'est pas écrit, rien n'a changé : règle la hauteur sur la "
                       "page du sample (double-clic sur son canal).");
        }
        break;
    }
    case Card::base:
        base_.keep();
        break;
    case Card::song:
    case Card::none:
    default:
        break;
    }
    // A keep that was refused signs nothing: the sentence says why.
    keptArea_ = kept;
    startLeaving(image, area, said_.isEmpty());
    refresh();
}

void CopilotPanel::refuseCard()
{
    startLeaving(cardImage(), cardArea(), false);
    said_ = {};
    switch (card())
    {
    case Card::trial:
        if (auto* canvas = proof_.canvas(); canvas != nullptr)
            canvas->refuse();
        break;
    case Card::mix:
        mix_.reject();
        if (std::exchange(mixLike_, false))
            said_ = utf8(direction_.refuseReference());
        break;
    case Card::stems:
        said_ = utf8(stems_.refuse());
        break;
    case Card::reference:
        mixLike_ = false;
        said_ = utf8(direction_.refuseReference());
        break;
    case Card::arrangement:
        said_ = utf8(direction_.refuseArrangement());
        break;
    case Card::tuning:
        tuned_.reset();
        samples_.stopAudition();
        break;
    case Card::replace:
        replace_.refuse();
        break;
    case Card::base:
        said_ = utf8(base_.refuse());
        break;
    case Card::song:
        base_.close();
        break;
    case Card::none:
    default:
        break;
    }
    refresh();
}

// What Proof wrote last under a request of an AI (« Fait : … », « Pas fait : … »); else the last thing Proof
// said, a failure, a guide stopped or the remark it made unasked, while nothing came after it.
void CopilotPanel::readTranscript()
{
    done_.clear();
    told_ = {};
    const auto lines = copilot_.transcript();
    for (std::size_t index = 0; index < lines.size(); ++index)
    {
        const auto& line = lines[index];
        using From = CopilotHost::Line::From;
        if (line.from == From::user || !line.group.empty())
        {
            done_ = line.from == From::daw ? utf8(line.text) : juce::String{};
            told_ = {};
        }
        else if (line.from == From::daw && line.text.rfind(tr("Remarqué seul.").view(), 0) == 0 && index > 0)
            told_ = {utf8(lines[index - 1].text), Told::Kind::remark};
        else if ((line.from == From::daw || line.from == From::failure) && index >= toldFrom_)
            told_ = {utf8(line.text), line.from == From::failure ? Told::Kind::failure : Told::Kind::said};
    }
}

void CopilotPanel::refresh()
{
    // A card goes with what made it: the channel gone, or its sample changed (another one, or edited on its
    // page).
    if (tuned_.has_value() && (tunedSample() == nullptr || *tunedSample() != tuned_->sample))
        tuned_.reset();
    replace_.follow();
    readTranscript();

    const auto stage = voice_.stage();
    const auto offered = stage == VoiceHost::Stage::absent || stage == VoiceHost::Stage::installing;
    talk_.setButtonText(stage == VoiceHost::Stage::absent       ? tr("Installer (641 Mo)")
                        : stage == VoiceHost::Stage::installing ? tr("Installation…")
                                                                : tr("Parler"));
    // Not installed, the last words of the foot, in the accent; what it
    // downloads, in its tooltip.
    DawLookAndFeel::makeGhost(talk_, offered);
    talk_.getProperties().set("glyph", !offered); // installed, the microphone, not its word
    if (offered)
        talk_.setColour(juce::TextButton::textColourOffId, tokens_.colour("color.accent.primary"));
    else
        talk_.removeColour(juce::TextButton::textColourOffId);
    talk_.setTooltip(offered ? voiceOffer() : juce::String{});
    talk_.setEnabled(stage != VoiceHost::Stage::installing && stage != VoiceHost::Stage::transcribing);

    if (voiceSpeaks())
        startTimer(voiceRefreshMs);
    else
        stopTimer();

    // « Mixer cette tranche »: while the proposal is there, every other strip
    // is refused, so that what is kept is this one's. A decision made again
    // (the axes, the direction) comes back refusing nothing: refused again,
    // once per decision; a strip allowed again by hand stays allowed.
    if (mixOnly_.has_value())
    {
        const auto mixStage = mix_.stage();
        std::vector<domain::TrackId> others;
        for (const auto& strip : state_.tracks())
            others.push_back(strip.id);
        for (const auto& strip : state_.buses())
            others.push_back(strip.id);
        others.push_back(state_.master().id);
        std::erase(others, *mixOnly_);
        if (mixStage == MixHost::Stage::idle || mixStage == MixHost::Stage::failed)
            mixOnly_.reset(); // kept, refused, cancelled or failed
        else if (mixStage == MixHost::Stage::ready && mix_.decisions() != refusedAtDecision_)
        {
            refusedAtDecision_ = mix_.decisions();
            for (const auto id : others)
                mix_.refuseTrack(id, true);
        }
    }
    if (mixAfterReference_ && direction_.referencePending())
    {
        mixAfterReference_ = false;
        mixLike_ = true;
        mix_.start();
    }
    else if (mixAfterReference_ && direction_.stage() != DirectionHost::Stage::reading)
    {
        // The reading failed or was cancelled: no mix.
        mixAfterReference_ = false;
        if (direction_.stage() == DirectionHost::Stage::failed)
            said_ = utf8(direction_.status());
    }

    // The cards, or the one that waits to be kept or refused.
    const auto shownCard = card();
    const auto run = running();
    using Kind = proof::Prompt::Kind;
    prompts_.clear();
    if (shownCard == Card::none)
        prompts_ = proof::prompts(state_, doorFocus(), proof_.kept());
    if (!stems_.sings()) // the machine's setting, off by default
        std::erase_if(prompts_,
                      [](const proof::Prompt& prompt)
                      { return prompt.kind == Kind::door && prompt.door == proof::Action::sing; });
    if (shownCard == Card::none && copilot_.guideWaits())
    {
        prompts_.insert(prompts_.begin(), {Kind::resume, {}, tr("Reprendre le guide"), {}});
        prompts_.resize(std::min(prompts_.size(), actions_.size()));
    }
    shown_.clear();
    for (const auto& prompt : prompts_)
        if (prompt.kind == Kind::door)
            shown_.push_back(prompt.door);
    for (std::size_t index = 0; index < actions_.size(); ++index)
    {
        auto& button = *actions_[index];
        button.setVisible(index < prompts_.size());
        if (index >= prompts_.size())
            continue;
        button.prompt = prompts_[index];
        button.action = button.prompt.door;
        const auto door = button.prompt.kind == Kind::door;
        const auto why = door ? whyNot(button.action) : juce::String{};
        button.setEnabled(why.isEmpty());
        button.where = why.isEmpty() ? whereOf(button.prompt) : why;
        button.remote = why.isEmpty() && ((door && proof::mixes(button.action) && mixRemote()) ||
                                          button.prompt.kind == Kind::ask);
        button.setTitle(utf8(button.prompt.title));
        button.repaint();
    }

    // On the receipt: « Garder » and « Refuser » while its group is the last entry.
    receipt_ = shownCard == Card::none && !refusable().empty();
    keepAnswer_.setVisible(receipt_);
    refuseAnswer_.setVisible(receipt_);

    // « Humaniser » is written at once and heard at once: « Avant » / « Après », no variants.
    const auto humanizing = shownCard == Card::trial && proof_.trial().action == proof::Action::humanize;
    const auto variants = shownCard == Card::trial && !humanizing;
    const auto onCard = shownCard != Card::none;
    // The next variant is drawn by ▶: the arrows show from the first.
    previous_.setVisible(onCard && variants);
    next_.setVisible(onCard && variants);
    const auto baseCard = onCard && shownCard == Card::base;
    listen_.setVisible((onCard && variants) || baseCard);
    const auto listening = baseCard ? state_.transport().playing : proof_.trial().listening;
    listen_.setButtonText(tr(listening ? "■ Arrêter" : "▶ Écouter"));
    redo_.setVisible(baseCard);

    // The front door's boxes: what was read, checked; what was not, said and greyed.
    const auto songCard = onCard && shownCard == Card::song;
    const auto offer = base_.offer();
    const auto uses = base_.uses();
    const std::array<std::tuple<Said, std::string, bool, bool>, 4> boxes{
        std::tuple{tr("le tempo"), offer.tempo, offer.tempoRead, uses.tempo},
        std::tuple{tr("la tonalité"), offer.key, offer.keyRead, uses.key},
        std::tuple{tr("le son"), offer.sound, true, uses.sound},
        std::tuple{tr("la structure"), offer.structure, offer.structureRead, uses.structure}};
    for (std::size_t box = 0; box < uses_.size(); ++box)
    {
        const auto& [word, value, read, used] = boxes[box];
        uses_[box]->setVisible(songCard);
        uses_[box]->setButtonText(juce::String{word} + " (" + utf8(value) + ")");
        uses_[box]->setEnabled(read);
        uses_[box]->setToggleState(read && used, juce::dontSendNotification);
    }
    otherTempo_.setVisible(songCard && !offer.tempoOther.empty());
    otherTempo_.setButtonText(tr("ou {1} ?", utf8(offer.tempoOther)));
    otherKey_.setVisible(songCard);
    otherKey_.setButtonText(utf8(keyQuestion(offer)));
    prepare_.setVisible(songCard);
    close_.setVisible(songCard);
    const auto tuning = shownCard == Card::tuning;
    const auto replacing = onCard && shownCard == Card::replace;
    replace_.setVisible(replacing);
    before_.setVisible(onCard &&
                       (shownCard == Card::mix || humanizing || tuning || (replacing && replace_.tried())));
    after_.setVisible(before_.isVisible());
    const auto key = tuning ? tonic() : std::nullopt;
    tuneTonic_.setVisible(onCard && key.has_value() && *key != 0);
    if (tuneTonic_.isVisible())
        tuneTonic_.setButtonText(
            tr("en {1}", utf8(domain::kit::noteName(tuned_->tuning.targetClass == 0 ? *key : 0))));
    before_.setToggleState(replacing    ? !replace_.after()
                           : humanizing ? !proof_.trial().after
                                        : mix_.listening() && !mix_.listeningAfter(),
                           juce::dontSendNotification);
    after_.setToggleState(replacing    ? replace_.after()
                          : humanizing ? proof_.trial().after
                                       : mix_.listening() && mix_.listeningAfter(),
                          juce::dontSendNotification);
    // « Remplacer » keeps the sound tried; nothing tried, nothing to keep.
    keep_.setButtonText(replacing ? tr("Remplacer") : tr("Garder"));
    keep_.setEnabled(!replacing || replace_.tried());
    inMixer_.setVisible(onCard && shownCard == Card::mix);
    keep_.setVisible(onCard && !songCard);
    refuse_.setVisible(onCard && !songCard);
    cancel_.setVisible(run.has_value() && run->cancel != nullptr);

    if (onCard && !hadCard_ && FrameTicker::animates())
    {
        cardIn_ = Glide{
            0.0, 1.0, FrameTicker::nowMs(), static_cast<double>(tokens_.integer("motion.duration.card"))};
        ++cardsArrived_;
    }
    hadCard_ = onCard;

    resized();
    repaint();
}

juce::Image CopilotPanel::cardImage()
{
    if (!FrameTicker::animates() || !isShowing() || card() == Card::none)
        return {};
    return FrameTicker::imageOf(*this, cardArea());
}

void CopilotPanel::startLeaving(const juce::Image& image, juce::Rectangle<int> area, bool kept)
{
    leftImage_ = image;
    leftArea_ = area;
    leftKept_ = kept;
    leftAtMs_ = FrameTicker::nowMs();
}

void CopilotPanel::frame()
{
    const auto now = FrameTicker::nowMs();
    if (FrameTicker::animates())
        if (const auto working = runningArea(); !working.isEmpty())
            repaint(working);
    if (cardIn_.has_value())
    {
        // Repainted once more at the end, so the last image is the settled card.
        repaint(cardArea());
        if (cardIn_->done(now))
            cardIn_.reset();
    }
    if (leftImage_.isValid())
    {
        repaint(leftArea_);
        const auto hold = leftKept_ ? static_cast<double>(tokens_.integer("motion.duration.check")) : 0.0;
        if (now - leftAtMs_ >= hold + static_cast<double>(tokens_.integer("motion.duration.leave")))
            leftImage_ = {};
    }
    if (signedAtMs_ >= 0.0)
    {
        repaint(signedArea_);
        if (now - signedAtMs_ >= static_cast<double>(tokens_.integer("motion.duration.check") +
                                                     tokens_.integer("motion.duration.leave")))
            signedAtMs_ = -1.0;
    }
}

void CopilotPanel::paintWorking(juce::Graphics& g, juce::Rectangle<int> area) const
{
    juce::Path edge;
    edge.addRoundedRectangle(area.toFloat(), tokens_.number("radius.sm"));
    const auto length = edge.getLength();
    const auto period = tokens_.number("motion.duration.skeleton");
    // In double: after days of uptime, a float of milliseconds moves by tens of them.
    const auto head =
        static_cast<float>(std::fmod(FrameTicker::nowMs(), static_cast<double>(period))) / period;
    const auto trail = tokens_.number("motion.door.trail");
    juce::Path line;
    line.startNewSubPath(edge.getPointAlongPath(head * length));
    constexpr auto steps = 24;
    for (auto step = 1; step <= steps; ++step)
    {
        const auto along = head + trail * static_cast<float>(step) / static_cast<float>(steps);
        line.lineTo(edge.getPointAlongPath((along - std::floor(along)) * length));
    }
    g.setColour(tokens_.colour("color.accent.primary"));
    g.strokePath(line, juce::PathStrokeType{tokens_.number("stroke.focus")});
}

void CopilotPanel::paintKept(juce::Graphics& g, juce::Rectangle<int> where, double traced, float alpha) const
{
    // « Garder », the signed gesture: the end of the logo's stroke traced where the word was.
    const auto area = where.toFloat();
    g.setColour(tokens_.colour("color.accent.fill").withMultipliedAlpha(alpha));
    g.fillRoundedRectangle(area, area.getHeight() * 0.5f);

    auto tick = juce::Drawable::parseSVGPath("M96 100 L112 120 L156 70");
    const auto side = area.getHeight() * 0.5f;
    tick.applyTransform(tick.getTransformToScaleToFit(area.withSizeKeepingCentre(side, side), true));
    const auto length = tick.getLength();
    juce::Path drawn;
    drawn.startNewSubPath(tick.getPointAlongPath(0.0f));
    constexpr auto steps = 24;
    for (auto step = 1; step <= steps; ++step)
        drawn.lineTo(tick.getPointAlongPath(length * static_cast<float>(traced) * static_cast<float>(step) /
                                            static_cast<float>(steps)));
    g.setColour(tokens_.colour("color.accent.onFill").withMultipliedAlpha(alpha));
    g.strokePath(drawn,
                 juce::PathStrokeType{tokens_.number("stroke.focus"),
                                      juce::PathStrokeType::curved,
                                      juce::PathStrokeType::rounded});
}

void CopilotPanel::paintOverChildren(juce::Graphics& g)
{
    const auto now = FrameTicker::nowMs();
    if (cardIn_.has_value())
    {
        g.setColour(tokens_.colour("color.surface.panel")
                        .withMultipliedAlpha(static_cast<float>(1.0 - cardIn_->at(now))));
        g.fillRect(cardArea());
    }

    // An answer kept: the tick signed where « Garder » was, then gone.
    const auto check = static_cast<double>(tokens_.integer("motion.duration.check"));
    const auto leave = static_cast<double>(tokens_.integer("motion.duration.leave"));
    if (signedAtMs_ >= 0.0)
    {
        const auto since = now - signedAtMs_;
        paintKept(g,
                  signedArea_,
                  std::min(1.0, since / check),
                  static_cast<float>(1.0 - std::clamp((since - check) / leave, 0.0, 1.0)));
    }
    if (!leftImage_.isValid())
        return;

    const auto hold = leftKept_ ? check : 0.0;
    const auto since = now - leftAtMs_;
    const auto alpha = static_cast<float>(1.0 - std::clamp((since - hold) / leave, 0.0, 1.0));
    g.setOpacity(alpha);
    g.drawImage(leftImage_, leftArea_.toFloat());
    if (leftKept_)
        paintKept(g, keptArea_, std::min(1.0, since / hold), alpha);
}

void CopilotPanel::timerCallback()
{
    repaint(footArea());
}

std::string CopilotPanel::refusable() const
{
    // The last answer's « Fait : … », if nothing was asked after it, its group still the last entry.
    const auto lines = copilot_.transcript();
    for (auto line = lines.rbegin(); line != lines.rend(); ++line)
    {
        if (line->from == CopilotHost::Line::From::user)
            return {};
        if (line->group.empty())
            continue;
        const auto top = bus_.undoGroup();
        const auto& group = line->group;
        if (!top.has_value() || top->toString() != group || keptAnswers_.contains(group) ||
            refusedAnswers_.contains(group))
            return {};
        return group;
    }
    return {};
}

// --- where things are ---------------------------------------------------------------

juce::Rectangle<int> CopilotPanel::headlineArea() const
{
    auto area = getLocalBounds();
    area.removeFromTop(captionBand(tokens_, titled_));
    auto headline = area.removeFromTop(tokens_.integer("metric.history.rowHeight") * 2)
                        .reduced(tokens_.integer("space.md"), 0);
    return headline;
}

juce::Rectangle<int> CopilotPanel::footArea() const
{
    return getLocalBounds().removeFromBottom(tokens_.integer("metric.plugin.slotHeight"));
}

juce::Rectangle<int> CopilotPanel::bodyArea() const
{
    return getLocalBounds().withTrimmedBottom(footArea().getHeight());
}

juce::Rectangle<int> CopilotPanel::terminalArea() const
{
    auto area = bodyArea();
    area.removeFromTop(captionBand(tokens_, titled_));
    area.removeFromTop(tokens_.integer("metric.history.rowHeight") * 2);
    // Eight lines at least; over them, a card takes all it can, the cards what they need. The receipt takes
    // the place of the cards, never the terminal's: its grid does not move when the AI has finished.
    const auto least = std::min(area.getHeight(), terminal_->leastHeight());
    auto over = area.getHeight();
    if (card() == Card::none && !running().has_value())
        over = cardRows() * (cardHeight() + tokens_.integer("space.xs")) +
               tokens_.integer("metric.history.rowHeight") * 2 + 2 * tokens_.integer("space.sm");
    return area.removeFromBottom(std::max(least, area.getHeight() - over));
}

int CopilotPanel::cardColumns() const
{
    const auto width = getWidth() - 2 * tokens_.integer("space.md");
    return width >= tokens_.integer("metric.copilot.twoColumns") ? 2 : 1;
}

int CopilotPanel::cardRows() const
{
    return std::max(1, (static_cast<int>(prompts_.size()) + cardColumns() - 1) / cardColumns());
}

int CopilotPanel::cardHeight() const
{
    return tokens_.integer(cardColumns() == 2 ? "metric.copilot.cardHeight" : "metric.plugin.slotHeight");
}

juce::Rectangle<int> CopilotPanel::receiptArea() const
{
    if (!receipt_)
        return {};
    // Its title, two lines, one more for what was not done, its buttons; over the terminal, under the cards
    // that still fit.
    const auto row = tokens_.integer("metric.history.rowHeight");
    auto area = cardArea();
    return area.removeFromBottom(std::min(area.getHeight(),
                                          (undoneLine().isEmpty() ? 3 : 4) * row +
                                              tokens_.integer("metric.plugin.slotHeight") +
                                              2 * tokens_.integer("space.sm")));
}

juce::String CopilotPanel::undoneLine() const
{
    const auto rest = done_.fromFirstOccurrenceOf(undoneLead(), false, false);
    return rest.isEmpty() ? rest : undoneLead().trimStart() + rest;
}

// The receipt whole, for what its lines cut.
juce::String CopilotPanel::getTooltip()
{
    return receipt_ && receiptArea().contains(getMouseXYRelative()) ? done_ : juce::String{};
}

juce::Rectangle<int> CopilotPanel::middleArea() const
{
    auto area = bodyArea();
    area.removeFromTop(captionBand(tokens_, titled_));
    area.removeFromTop(tokens_.integer("metric.history.rowHeight") * 2);
    area.removeFromBottom(terminalArea().getHeight());
    return area.reduced(tokens_.integer("space.md"), tokens_.integer("space.sm"));
}

juce::Rectangle<int> CopilotPanel::runningArea() const
{
    if (!running().has_value())
        return {};
    return middleArea().removeFromTop(tokens_.integer("metric.plugin.slotHeight") * 2);
}

juce::Rectangle<int> CopilotPanel::cardArea() const
{
    auto area = middleArea();
    if (const auto run = runningArea(); !run.isEmpty())
        area.removeFromTop(run.getHeight() + tokens_.integer("space.sm"));
    return area;
}

juce::String CopilotPanel::voiceOffer() const
{
    const auto stage = voice_.stage();
    if (stage != VoiceHost::Stage::absent && stage != VoiceHost::Stage::installing)
        return {};
    // The weights (641 MB, four files downloaded as they are) and the engine that runs them (sherpa-onnx, 28
    // MB).
    return tr("Pour dicter une phrase à ton IA, Ctrl droit tenu : environ 641 Mo à télécharger une "
              "fois, 670 Mo sur le disque. Ce que tu dis reste sur ta machine.");
}

juce::String CopilotPanel::statusText() const
{
    const auto said = utf8(voice_.message());
    switch (voice_.stage())
    {
    case VoiceHost::Stage::opening:
        return tr("Le micro s'ouvre…");
    case VoiceHost::Stage::listening:
        return tr("J'écoute · {1} s", domain::written(voice_.elapsed(), 1));
    case VoiceHost::Stage::transcribing:
        return tr("Je transcris…");
    case VoiceHost::Stage::installing:
        return tr("Installation de la reconnaissance vocale : {1} %",
                  juce::String(juce::roundToInt(voice_.progress() * 100.0)));
    case VoiceHost::Stage::absent:
        return said.isNotEmpty() ? said : tr("Dicter une phrase : Ctrl droit tenu ·");
    case VoiceHost::Stage::failed:
    case VoiceHost::Stage::idle:
    default:
        return said.isNotEmpty() ? said : tr("Ctrl droit tenu : dicte une phrase à ton IA");
    }
}

// --- painting -----------------------------------------------------------------------

void CopilotPanel::paint(juce::Graphics& g)
{
    g.fillAll(tokens_.colour("color.surface.panel"));

    // Inside a page, no band: its head says the name.
    if (!titled_)
    {
        auto header = getLocalBounds().removeFromTop(captionBand(tokens_, titled_));
        g.setColour(tokens_.colour("color.border.hairline"));
        g.fillRect(header.removeFromBottom(tokens_.integer("stroke.hairline")));

        header.removeFromLeft(tokens_.integer("space.md"));
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.setFont(lookAndFeel_.typography().caps("font.size.micro"));
        g.drawText("PROOF", header, juce::Justification::centredLeft, false);
    }

    // What is chosen, in words: the title, and what it is under it.
    const auto said = headline();
    auto top = headlineArea();
    const auto row = tokens_.integer("metric.history.rowHeight");
    g.setColour(tokens_.colour("color.text.primary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
    g.drawText(utf8(said.title), top.removeFromTop(row), juce::Justification::bottomLeft, true);
    g.setColour(tokens_.colour("color.text.secondary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    g.drawText(utf8(said.detail), top, juce::Justification::topLeft, true);

    // A long action, at the head of the middle while it runs.
    if (const auto run = running(); run.has_value())
    {
        auto area = runningArea();
        g.setColour(tokens_.colour("color.border.hairline"));
        g.drawRoundedRectangle(area.toFloat(),
                               tokens_.number("radius.sm"),
                               static_cast<float>(tokens_.integer("stroke.hairline")));
        if (FrameTicker::animates())
            paintWorking(g, area);
        // The ring: filled by what is counted, turning while a model loads; then the line,
        // the time spent, and the cancel button placed by resized().
        auto inner = area.reduced(tokens_.integer("space.sm"));
        inner.removeFromRight(cancel_.getWidth() + tokens_.integer("space.sm"));
        if (!ring_.running())
            ring_.start();
        const auto side = tokens_.integer("metric.wait.ringRow");
        ring_.paint(g,
                    inner.removeFromLeft(side).withSizeKeepingCentre(side, side),
                    run->progress < 0.0 ? std::nullopt : std::optional<double>{run->progress});
        inner.removeFromLeft(tokens_.integer("space.sm"));
        const auto clock = lookAndFeel_.typography().mono("font.size.caption", "font.weight.regular");
        ring_.paintElapsed(
            g,
            inner.removeFromRight(juce::GlyphArrangement::getStringWidthInt(clock, "00 min 00 s")),
            clock,
            juce::Justification::centredRight);
        g.setColour(tokens_.colour("color.text.primary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
        g.drawFittedText(run->text, inner, juce::Justification::centredLeft, 2);
    }
    else if (ring_.running())
        ring_.stop();

    if (receipt_)
        paintReceipt(g);
    if (card() != Card::none && !FrozenGlass::freezing())
        paintCard(g);
    else if (saidShown_)
    {
        // Why the last action did not run, or why there is nothing to do.
        auto area = cardArea();
        for (const auto& door : actions_)
            if (door->isVisible())
                area.setTop(door->getBottom() + tokens_.integer("space.xs"));
        const auto told = said_.isEmpty() && told_.text.isNotEmpty();
        const auto failed = said_.isNotEmpty() ? said_ != read_ : told && told_.kind == Told::Kind::failure;
        g.setColour(tokens_.colour(failed                       ? "color.accent.danger"
                                   : said_.isNotEmpty() || told ? "color.text.primary"
                                                                : "color.text.tertiary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
        // Nothing to do says what would give something; several blocks have it in their headline.
        // A block, notes or a channel already chosen: only what to write in it.
        using Kind = proof::Focus::Kind;
        const auto kind = proof_.focus().kind;
        const auto nothing = kind == Kind::several ? juce::String{}
                             : kind == Kind::block || kind == Kind::notes || kind == Kind::channel
                                 ? tr("Rien ici pour Proof : écris des notes dedans.")
                                 : tr("Rien ici pour Proof : écris des notes, ou choisis un bloc, un canal "
                                      "ou une tranche.");
        g.drawFittedText(said_.isNotEmpty() ? said_
                         : told             ? told_.text
                                            : nothing,
                         area.removeFromTop(saidHeight()),
                         juce::Justification::topLeft,
                         saidHeight() / row);
    }

    // The terminal and the foot, each under a hairline: the voice, its level while the microphone is held.
    g.setColour(tokens_.colour("color.border.hairline"));
    g.fillRect(terminalArea().withHeight(tokens_.integer("stroke.hairline")));
    auto foot = footArea();
    g.fillRect(foot.withHeight(tokens_.integer("stroke.hairline")));
    const auto stage = voice_.stage();
    if (stage == VoiceHost::Stage::listening || stage == VoiceHost::Stage::opening)
    {
        auto level = foot.removeFromBottom(tokens_.integer("stroke.focus"));
        g.setColour(tokens_.colour("color.meter.track"));
        g.fillRect(level);
        const auto heard = std::clamp((voice_.levelDb() + 60.0f) / 60.0f, 0.0f, 1.0f);
        g.setColour(tokens_.colour("color.meter.level"));
        g.fillRect(level.withWidth(juce::roundToInt(static_cast<float>(level.getWidth()) * heard)));
    }
    foot.removeFromLeft(tokens_.integer("space.md"));
    foot.setRight(talk_.getX());
    g.setColour(tokens_.colour(stage == VoiceHost::Stage::failed ? "color.accent.danger"
                               : voiceSpeaks()                   ? "color.text.primary"
                                                                 : "color.text.tertiary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    g.drawText(statusText(), foot, juce::Justification::centredLeft, true);
}

// The room of what Proof said under the cards: two lines, four for « Lire mon morceau », none when silent.
int CopilotPanel::saidHeight() const
{
    const auto row = tokens_.integer("metric.history.rowHeight");
    if (said_.isNotEmpty() && said_ == read_)
        return row * 4;
    return said_.isNotEmpty() || told_.text.isNotEmpty() || prompts_.empty() ? row * 2 : 0;
}

// What the AI's request did, as Proof wrote it: its buttons are placed by resized().
void CopilotPanel::paintReceipt(juce::Graphics& g) const
{
    const auto area = receiptArea();
    const auto hairline = tokens_.number("stroke.hairline");
    const auto corner = tokens_.number("radius.page");
    g.setColour(tokens_.colour("color.surface.raised"));
    g.fillRoundedRectangle(area.toFloat(), corner);
    g.setColour(tokens_.colour("color.border.strong"));
    g.drawRoundedRectangle(area.toFloat().reduced(hairline * 0.5f), corner, hairline);

    auto inner = area.reduced(tokens_.integer("space.md"), tokens_.integer("space.sm"));
    const auto row = tokens_.integer("metric.history.rowHeight");
    g.setColour(tokens_.colour("color.text.tertiary"));
    g.setFont(lookAndFeel_.typography().caps("font.size.micro"));
    g.drawText(lookAndFeel_.typography().capitals(tr("Fait")),
               inner.removeFromTop(row),
               juce::Justification::centredLeft,
               false);
    const auto foot = inner.removeFromBottom(tokens_.integer("metric.plugin.slotHeight"));
    const juce::String lead = tr("Fait : ");
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    // What was not done keeps its own line, however long what was done is.
    if (const auto undone = undoneLine(); undone.isNotEmpty())
    {
        g.setColour(tokens_.colour("color.accent.danger"));
        g.drawText(undone, inner.removeFromBottom(row), juce::Justification::centredLeft, true);
    }
    const auto done = done_.upToFirstOccurrenceOf(undoneLead(), false, false);
    g.setColour(tokens_.colour("color.text.primary"));
    g.drawFittedText(done.startsWith(lead) ? done.substring(lead.length()) : done,
                     inner,
                     juce::Justification::topLeft,
                     2,
                     1.0f);
    g.setColour(tokens_.colour("color.text.tertiary"));
    g.drawText("Ctrl+Z", foot, juce::Justification::centredLeft, false);
}

void CopilotPanel::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    if (card() == Card::none || !cardArea().contains(event.getPosition()) ||
        (cardRest_ == 0 && cardScroll_ == 0))
    {
        juce::Component::mouseWheelMove(event, wheel);
        return;
    }
    if (cardScrolled_ != static_cast<int>(card()))
        cardScroll_ = 0;
    cardScrolled_ = static_cast<int>(card());
    // A notch of the wheel (0.15 in JUCE) is three lines; down reads on, never past the end.
    constexpr float notch = 0.15f;
    const auto lines =
        juce::roundToInt(-wheel.deltaY / notch * 3.0f) * tokens_.integer("metric.history.rowHeight");
    if (lines > 0 && cardRest_ == 0)
        return;
    cardScroll_ = std::max(0, cardScroll_ + std::min(lines, cardRest_ > 0 ? cardRest_ : lines));
    repaint(cardArea());
}

void CopilotPanel::paintCard(juce::Graphics& g) const
{
    auto area = cardArea();
    const auto corner = tokens_.number("radius.page");
    const auto hairline = tokens_.number("stroke.hairline");
    juce::Path shape;
    shape.addRoundedRectangle(area.toFloat(), corner);
    const auto shadow = tokens_.integer("space.sm");
    juce::DropShadow{tokens_.colour("color.shadow.page"), shadow, {0, shadow / 4}}.drawForPath(g, shape);
    // Its frozen glass, taken when the card came or its room changed; its sentences on the veil.
    if (cardGlassArea_ == area)
        cardGlass_.paint(g, tokens_);
    else
    {
        g.setColour(tokens_.colour("color.surface.raised"));
        g.fillPath(shape);
        g.setColour(tokens_.colour("color.border.strong"));
        g.drawRoundedRectangle(area.toFloat().reduced(hairline * 0.5f), corner, hairline);
    }
    auto inner = area.reduced(tokens_.integer("space.md"));
    const auto row = tokens_.integer("metric.history.rowHeight");
    g.setColour(tokens_.colour("color.text.primary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
    // A title too wide for a narrow panel keeps its words and lets go of « · sur ta machine » first
    // (« Remplacer le son de « Kick » · s… »).
    auto title = cardTitle();
    const juce::String local = tr(" · sur ta machine");
    if (title.endsWith(local) && juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), title) >
                                     static_cast<float>(inner.getWidth()))
        title = title.dropLastCharacters(local.length());
    g.drawText(title, inner.removeFromTop(row), juce::Justification::centredLeft, true);

    const auto font = lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular");
    if (card() == Card::arrangement)
    {
        // One line a section, cut at its end in a narrow panel, never over the buttons at the card's foot:
        // seven lines of every pattern used to run over « Garder » and « Refuser ».
        auto lines = inner.withTrimmedBottom(tokens_.integer("metric.plugin.slotHeight") * 2 +
                                             tokens_.integer("space.xs"));
        const auto height = juce::roundToInt(font.getHeight());
        g.setColour(tokens_.colour("color.text.secondary"));
        g.setFont(font);
        // The sections that do not fit are counted on the last line that does: none is kept unseen.
        const auto said = direction_.arrangementSaid();
        const auto room = static_cast<std::size_t>(std::max(0, lines.getHeight() / std::max(1, height)));
        for (std::size_t at = 0; at < said.size() && at < room; ++at)
        {
            const auto rest = said.size() - at;
            const auto text =
                rest > 1 && at + 1 == room ? tr("… et {1} autres sections", rest) : utf8(said[at]);
            g.drawText(text, lines.removeFromTop(height), juce::Justification::centredLeft, true);
        }
    }
    else
    {
        juce::AttributedString sentence;
        sentence.append(cardSentence(), font, tokens_.colour("color.text.secondary"));
        juce::TextLayout layout;
        layout.createLayout(sentence, static_cast<float>(inner.getWidth()));
        // Above the buttons at the card's foot. A sentence taller than that scrolls and says there is more
        // (note 5: « Partir d'un morceau » cut in a low page was taken for a wait that never ends).
        const auto foot = tokens_.integer("metric.plugin.slotHeight") * 2 + tokens_.integer("space.xs");
        const auto room = std::max(row, inner.getHeight() - foot);
        const auto tall = static_cast<int>(std::ceil(layout.getHeight()));
        const auto scroll = cardScrolled_ == static_cast<int>(card())
                                ? std::clamp(cardScroll_, 0, std::max(0, tall - room))
                                : 0;
        cardRest_ = std::max(0, tall - room - scroll);
        auto shown = inner.removeFromTop(std::min(tall, room));
        {
            const juce::Graphics::ScopedSaveState keep{g};
            g.reduceClipRegion(shown);
            layout.draw(g, shown.withY(shown.getY() - scroll).withHeight(tall).toFloat());
        }
        if (cardRest_ > 0)
        {
            g.setColour(tokens_.colour("color.text.tertiary"));
            g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
            g.drawText(tr("↓ la suite plus bas, à la molette"),
                       inner.removeFromTop(row),
                       juce::Justification::centredLeft,
                       true);
        }
    }

    if (proof_.trial().open && previous_.isVisible())
    {
        g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
        g.drawText(juce::String(proof_.trial().rank + 1) + " / " + juce::String(proof_.trial().drawn),
                   previous_.getBounds().withX(previous_.getRight()).withWidth(previous_.getWidth()),
                   juce::Justification::centred,
                   false);
    }

    if (said_.isNotEmpty())
    {
        g.setColour(tokens_.colour("color.accent.danger"));
        g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
        g.drawFittedText(said_, inner.withTop(keep_.getBottom()), juce::Justification::topLeft, 2);
    }
}

void CopilotPanel::resized()
{
    // A card's glass, once for its room: what is under it does not move (the panel's own surface).
    if (card() == Card::none)
    {
        cardGlass_.forget();
        cardGlassArea_ = {};
    }
    else if (const auto area = cardArea(); area != cardGlassArea_ && isShowing())
    {
        cardGlassArea_ = area;
        cardGlass_.freeze(*this, area.toFloat(), tokens_.number("radius.page"), tokens_);
    }

    terminal_->setBounds(terminalArea());
    const auto button = tokens_.integer("space.xxl") * 2;

    // The voice at the right of the foot: the microphone, or the words that install it.
    {
        auto foot = footArea().reduced(tokens_.integer("space.xs"), tokens_.integer("space.xxs"));
        const auto stage = voice_.stage();
        const auto words =
            stage == VoiceHost::Stage::absent || stage == VoiceHost::Stage::installing
                ? juce::GlyphArrangement::getStringWidthInt(
                      lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"),
                      talk_.getButtonText()) +
                      2 * tokens_.integer("space.sm")
                : foot.getHeight();
        talk_.setBounds(foot.removeFromRight(words));
    }

    const auto slot = tokens_.integer("metric.plugin.slotHeight");
    const auto gap = tokens_.integer("space.xs");

    // A long action's « Annuler », at the right of its bar.
    if (const auto run = runningArea(); !run.isEmpty())
        cancel_.setBounds(
            run.reduced(tokens_.integer("space.sm")).removeFromRight(button).removeFromBottom(slot));

    auto middle = cardArea();
    if (card() != Card::none)
    {
        // The card: its title and sentence painted, its controls at its foot.
        auto inner = middle.reduced(tokens_.integer("space.sm"));
        auto controls = inner.removeFromBottom(slot * 2 + gap);
        // « Remplacer ce son »: its words and proposals under the title and the two lines of its sound.
        if (replace_.isVisible())
            replace_.setBounds(
                inner.withTrimmedTop(tokens_.integer("metric.history.rowHeight") * 3).withTrimmedBottom(gap));
        auto first = controls.removeFromTop(slot);
        auto second = controls.removeFromBottom(slot);
        if (previous_.isVisible())
        {
            previous_.setBounds(first.removeFromLeft(slot));
            first.removeFromLeft(slot); // the rank, painted
            next_.setBounds(first.removeFromLeft(slot));
            first.removeFromLeft(gap);
        }
        if (listen_.isVisible())
            listen_.setBounds(first.removeFromLeft(button * 2));
        if (redo_.isVisible())
        {
            first.removeFromLeft(gap);
            redo_.setBounds(first.removeFromLeft(button * 2));
        }
        if (before_.isVisible())
        {
            before_.setBounds(first.removeFromLeft(button));
            first.removeFromLeft(gap);
            after_.setBounds(first.removeFromLeft(button));
            first.removeFromLeft(gap);
            if (tuneTonic_.isVisible())
                tuneTonic_.setBounds(first.removeFromLeft(button));
            inMixer_.setBounds(first);
        }
        if (prepare_.isVisible())
        {
            // The boxes under the sentence, one a slot, down to the buttons at the foot (its first row of
            // controls is empty); a short panel makes them shorter, never under the buttons.
            auto boxes = inner.withTrimmedTop(tokens_.integer("metric.history.rowHeight") * 2)
                             .withBottom(first.getBottom());
            const auto boxHeight = std::min(slot, boxes.getHeight() / static_cast<int>(uses_.size()));
            for (auto& box : uses_)
            {
                auto row = boxes.removeFromTop(boxHeight);
                if (box == uses_.front() && otherTempo_.isVisible())
                {
                    otherTempo_.setBounds(row.removeFromRight(button * 2));
                    row.removeFromRight(gap);
                }
                if (box == uses_[1] && otherKey_.isVisible())
                {
                    // As wide as its words (« fa dièse mineur ou do dièse mineur ? »), half the row at most.
                    const auto words = juce::GlyphArrangement::getStringWidthInt(
                        lookAndFeel_.typography().sans("font.size.body", "font.weight.semibold"),
                        otherKey_.getButtonText());
                    otherKey_.setBounds(row.removeFromRight(juce::jlimit(
                        button * 2, row.getWidth() / 2, words + 2 * tokens_.integer("space.md"))));
                    row.removeFromRight(gap);
                }
                box->setBounds(row);
            }
            prepare_.setBounds(second.removeFromLeft(button * 3));
            second.removeFromLeft(gap);
            close_.setBounds(second.removeFromLeft(button * 2));
            return;
        }
        keep_.setBounds(second.removeFromLeft(button * 2));
        second.removeFromLeft(gap);
        refuse_.setBounds(second.removeFromLeft(button * 2));
        return;
    }
    // The receipt over the terminal, its buttons at its foot; the cards that still fit over it.
    if (receipt_)
    {
        const auto receipt = receiptArea();
        auto foot =
            receipt.reduced(tokens_.integer("space.md"), tokens_.integer("space.sm")).removeFromBottom(slot);
        keepAnswer_.setBounds(foot.removeFromRight(button * 3 / 2));
        foot.removeFromRight(gap);
        refuseAnswer_.setBounds(foot.removeFromRight(button * 3 / 2));
        middle.setBottom(receipt.getY() - gap);
    }
    // The cards, two to a row where the panel is wide enough, one slot each where not; a short panel makes
    // them shorter, down to a row of the history, then a row that does not fit is not shown. Under them, the
    // sentence of an action that could not run, or the remark Proof made unasked.
    const auto columns = cardColumns();
    const auto row = tokens_.integer("metric.history.rowHeight");
    const auto line = saidHeight();
    const auto room = std::max(0, middle.getHeight() - line);
    const auto height = std::clamp(room / cardRows() - gap, row, cardHeight());
    const auto count = std::min(prompts_.size(), static_cast<std::size_t>(room / (height + gap) * columns));
    const auto width = (middle.getWidth() - (columns - 1) * gap) / columns;
    for (std::size_t index = 0; index < prompts_.size(); ++index)
    {
        auto& card = *actions_[index];
        card.setVisible(index < count);
        const auto column = static_cast<int>(index) % columns;
        const auto at = static_cast<int>(index) / columns;
        card.setBounds(
            middle.getX() + column * (width + gap), middle.getY() + at * (height + gap), width, height);
    }
    saidShown_ = line > 0 && middle.getHeight() >= line;
}

} // namespace daw::ui
