// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/TransportPanel.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/TempoCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/project/PatternNames.h"
#include "daw/ui/Band.h"
#include "daw/ui/DialogLayout.h"
#include "daw/ui/model/PatternCopy.h"
#include "daw/ui/model/PatternEditing.h"
#include "daw/ui/model/PatternFit.h"
#include "daw/ui/model/TempoEditing.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace daw::ui
{
namespace
{

constexpr int sixteenthsPerBeat = 4;

// How long the wheel rests before its turn is over, and the next notch opens
// a new history entry.
constexpr juce::uint32 wheelRestMs = 500;

// The chooser's last entry, "Cloner …", far past any pattern's rank.
constexpr int cloneItemId = 1000000;

} // namespace

TransportPanel::TransportPanel(const PanelContext& context)
    : tokens_(context.tokens)
    , lookAndFeel_(context.lookAndFeel)
    , bus_(context.bus)
    , state_(context.state)
    , project_(context.project)
    , clock_(context.clock)
    , selection_(context.selection)
    , levels_(context.levels)
    , workspacesOffered_(static_cast<int>(context.workspaces.available().size()))
    , live_(context.live)
    , positionReadout_(context.positionReadout)
{
    setLookAndFeel(&lookAndFeel_);
    // Not opaque: the band's glass under it is the workspace's.

    rewind_ = std::make_unique<IconButton>(tokens_, Icon::rewind, tr("Retour au début"));
    play_ = std::make_unique<PlayKey>(tokens_, tr("Lecture"));
    stop_ = std::make_unique<IconButton>(tokens_, Icon::stop, tr("Arrêt"));

    DawLookAndFeel::makeGhost(*rewind_);
    DawLookAndFeel::makeGhost(*stop_);
    for (auto* button : std::initializer_list<juce::Button*>{rewind_.get(), play_.get(), stop_.get()})
        addAndMakeVisible(*button);

    rewind_->onClick = [this]
    { static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetPosition>(0.0))); };

    // Logged: the transport buttons are one of the doors a stop comes in by,
    // and the log has to say which door when a song stops by itself.
    play_->onClick = [this]
    {
        juce::Logger::writeToLog("ui: play button");
        static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
    };
    stop_->onClick = [this]
    {
        juce::Logger::writeToLog("ui: stop button");
        static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
    };

    // Pattern mode plays the pattern the rack and the canvas show, and
    // names it in the command: the transport never reads a screen on its own.
    for (auto* button : {&patternMode_, &songMode_})
    {
        button->setClickingTogglesState(false);
        DawLookAndFeel::makeGhost(*button);
        DawLookAndFeel::makePill(*button);
        // In their capsule, the chosen one in ink, its word in the panel's colour.
        button->setColour(juce::TextButton::buttonOnColourId, tokens_.colour("color.text.primary"));
        button->setColour(juce::TextButton::textColourOnId, tokens_.colour("color.surface.panel"));
        addAndMakeVisible(*button);
    }

    patternMode_.setTooltip(tr("Joue le pattern en cours d'édition, seul, en boucle"));
    songMode_.setTooltip(tr("Joue tout le morceau"));

    patternMode_.onClick = [this]
    {
        const auto* shown = patternEditing::current(state_, selection_);
        static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetMode>(
            domain::PlayMode::pattern, shown != nullptr ? shown->id : domain::PatternId{})));
    };

    songMode_.onClick = [this]
    {
        static_cast<void>(bus_.execute(
            std::make_unique<domain::TransportSetMode>(domain::PlayMode::song, domain::PatternId{})));
    };

    // A chooser or a button that kept the focus after a click would take the
    // next press of Space instead of play.
    for (auto* control : std::initializer_list<juce::Component*>{&patternChooser_, &addPattern_})
    {
        control->setWantsKeyboardFocus(false);
        addAndMakeVisible(*control);
    }
    DawLookAndFeel::makePill(patternChooser_);
    DawLookAndFeel::makeGhost(addPattern_);
    addPattern_.setTooltip(tr("Un nouveau pattern, montré en PAT pour y écrire"));
    lookAndFeel_.styleField(inPlace_, {});
    inPlace_.onReturnKey = [this] { closeInPlace(true); };
    inPlace_.onEscapeKey = [this] { closeInPlace(false); };
    inPlace_.onFocusLost = [this] { closeInPlace(true); };
    addChildComponent(inPlace_);

    patternChooser_.setTextWhenNothingSelected(tr("aucun pattern"));
    patternChooser_.setTooltip(tr("Le pattern que PAT montre dans la toile et joue"));
    patternChooser_.addMouseListener(&chooserMenu_, true);

    patternChooser_.onChange = [this]
    {
        if (patternChooser_.getSelectedId() == cloneItemId)
        {
            clonePattern();
            chooserBuiltFrom_.clear(); // the box shows « Cloner » until rebuilt
            rebuildPatternChooser();
            return;
        }
        const auto index = patternChooser_.getSelectedId() - 1;
        if (index < 0 || index >= static_cast<int>(state_.patterns().size()))
            return;

        const auto& chosen = state_.patterns()[static_cast<std::size_t>(index)];
        if (chosen.id != selection_.pattern())
        {
            selection_.selectPattern(chosen.id);
            patternEditing::follow(bus_, state_, chosen.id);
        }
    };
    addPattern_.onClick = [this] { createPattern(); };

    // Playing live. None of these takes the focus: Space stays play.
    // The keyboard, its velocity and the count-in stay off the line.
    for (auto* control : std::initializer_list<juce::Component*>{
             &record_, &keyboard_, &metronome_, &countIn_, &velocity_, &liveLine_})
    {
        control->setWantsKeyboardFocus(false);
        addChildComponent(*control);
    }
    for (auto* button :
         std::initializer_list<juce::TextButton*>{&record_, &keyboard_, &metronome_, &countIn_})
        button->setClickingTogglesState(false);
    for (auto* button :
         std::initializer_list<juce::TextButton*>{&record_, &metronome_, &undo_, &redo_, &more_})
        DawLookAndFeel::makeGhost(*button);
    for (auto* button : {&undo_, &redo_})
    {
        button->setWantsKeyboardFocus(false);
        addChildComponent(*button);
    }
    undo_.setTooltip(tr("Annuler (Ctrl+Z)"));
    redo_.setTooltip(tr("Rétablir (Ctrl+Y)"));
    undo_.onClick = [this] { static_cast<void>(bus_.undo()); };
    redo_.onClick = [this] { static_cast<void>(bus_.redo()); };
    record_.setColour(juce::TextButton::buttonOnColourId, tokens_.colour("color.accent.record"));
    record_.setColour(juce::TextButton::textColourOnId, tokens_.colour("color.text.primary"));
    record_.setTooltip(tr("Enregistrer ce que tu joues dans le pattern en cours (Ctrl+R)"));
    keyboard_.setTooltip(tr("Le clavier de l'ordinateur joue la piste choisie, "
                            "comme un piano (Ctrl+T)"));
    metronome_.setTooltip(tr("Le clic du métronome, en lecture et pendant une prise"));
    countIn_.setTooltip(tr("Une mesure de décompte avant l'enregistrement"));
    velocity_.setSliderStyle(juce::Slider::LinearBar);
    velocity_.setRange(1.0, 127.0, 1.0);
    velocity_.setTextValueSuffix(tr(" vél."));
    velocity_.setTooltip(tr("La vélocité des touches du clavier de l'ordinateur"));
    velocity_.setValue(live_.velocity(), juce::dontSendNotification);
    velocity_.onValueChange = [this] { live_.setVelocity(static_cast<int>(velocity_.getValue())); };
    liveLine_.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    liveLine_.setColour(juce::Label::textColourId, tokens_.colour("color.text.secondary"));
    liveLine_.setMinimumHorizontalScale(1.0f); // cut with « … », never letters squeezed

    more_.setWantsKeyboardFocus(false);
    more_.setTooltip(tr("Le clavier de l'ordinateur, sa vélocité, le décompte, "
                        "et ce qui ne tient pas dans la barre"));
    more_.onClick = [this] { showMoreMenu(); };
    addAndMakeVisible(more_);

    record_.onClick = [this]
    {
        live_.toggleRecording();
        refreshLive();
    };
    keyboard_.onClick = [this]
    {
        live_.setKeyboardPlaying(!live_.keyboardPlaying());
        refreshLive();
    };
    metronome_.onClick = [this]
    {
        live_.setMetronome(!live_.metronome());
        refreshLive();
    };
    countIn_.onClick = [this]
    {
        live_.setCountIn(!live_.countIn());
        refreshLive();
    };
    refreshLive();

    project_.addChangeListener(this);
    selection_.addChangeListener(this);
    refresh();
    rebuildPatternChooser();
}

TransportPanel::~TransportPanel()
{
    patternChooser_.removeMouseListener(&chooserMenu_);
    cancelPendingUpdate();
    selection_.removeChangeListener(this);
    project_.removeChangeListener(this);
    setLookAndFeel(nullptr);
}

void TransportPanel::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    // A selection is changed by a click, never by a command, so pattern mode
    // can follow it at once. A project change arrives from inside a bus
    // notification, where calling back into the bus is refused: the check is
    // put off until the notification is over.
    if (source == &selection_)
        followCurrentPattern();
    else
        triggerAsyncUpdate();

    refresh();
    rebuildPatternChooser();
    repaint();
}

void TransportPanel::handleAsyncUpdate()
{
    followCurrentPattern();
}

void TransportPanel::followCurrentPattern()
{
    // An undo that removed the pattern shown, or a pattern.remove, leaves the
    // chooser on another one, and pattern mode has to follow it there rather
    // than audition a name that finds nothing.
    const auto* shown = patternEditing::current(state_, selection_);
    patternEditing::follow(bus_, state_, shown != nullptr ? shown->id : domain::PatternId{});
}

void TransportPanel::rebuildPatternChooser()
{
    const auto* shown = patternEditing::current(state_, selection_);

    // Each name, each channel's colour and the pattern shown: the chooser's
    // whole content. A transport that starts or stops changes none of it.
    colours_.refresh(state_);
    std::string builtFrom = shown != nullptr ? shown->id.toString() : std::string{};
    for (const auto& candidate : state_.patterns())
    {
        builtFrom += "|" + candidate.id.toString() + ":" + patternEditing::displayName(state_, candidate);
        for (const auto& clip : candidate.clips)
            builtFrom += "," + std::to_string(colours_.ofTrack(clip.trackId));
    }
    if (builtFrom == chooserBuiltFrom_)
        return;
    chooserBuiltFrom_ = std::move(builtFrom);

    patternChooser_.clear(juce::dontSendNotification);
    for (std::size_t index = 0; index < state_.patterns().size(); ++index)
    {
        const auto& candidate = state_.patterns()[index];

        // A dot per channel the pattern holds, in its colour.
        juce::PopupMenu::Item item{
            juce::String::fromUTF8(patternEditing::displayName(state_, candidate).c_str())};
        item.itemID = static_cast<int>(index) + 1;
        if (!candidate.clips.empty())
        {
            const auto dot = tokens_.integer("space.sm");
            const auto gap = tokens_.integer("space.xs");
            // In memory, not on the graphics card: an
            // image drawn on the card is copied back to memory when its
            // Graphics ends, and with the display off the card wakes first —
            // 450 ms of a stopped message thread at each Space.
            juce::Image dots{juce::Image::ARGB,
                             static_cast<int>(candidate.clips.size()) * (dot + gap),
                             dot,
                             true,
                             juce::SoftwareImageType{}};
            juce::Graphics drawn{dots};
            for (std::size_t row = 0; row < candidate.clips.size(); ++row)
            {
                drawn.setColour(tokens_.colour("color.track.fill." +
                                               juce::String{colours_.ofTrack(candidate.clips[row].trackId)}));
                drawn.fillEllipse(static_cast<float>(static_cast<int>(row) * (dot + gap)),
                                  0.0f,
                                  static_cast<float>(dot),
                                  static_cast<float>(dot));
            }
            auto image = std::make_unique<juce::DrawableImage>();
            image->setImage(dots);
            item.image = std::move(image);
        }
        patternChooser_.getRootMenu()->addItem(std::move(item));

        if (shown != nullptr && candidate.id == shown->id)
            patternChooser_.setSelectedId(static_cast<int>(index) + 1, juce::dontSendNotification);
    }

    if (shown != nullptr)
    {
        patternChooser_.addSeparator();
        patternChooser_.addItem(tr("Cloner « {1} »", patternEditing::displayName(state_, *shown)),
                                cloneItemId);
    }
}

void TransportPanel::clonePattern()
{
    const auto* shown = patternEditing::current(state_, selection_);
    if (shown == nullptr)
        return;

    auto copy =
        patternCopy::duplicate(state_, shown->id, domain::freePatternName(domain::shownNames(state_)), true);
    domain::GroupOptions group{};
    group.label = tr("cloner un pattern");
    if (copy.commands.empty() || !bus_.executeGroup(std::move(copy.commands), group).ok())
        return;

    selection_.selectPattern(copy.patternId);
    static_cast<void>(
        bus_.execute(std::make_unique<domain::TransportSetMode>(domain::PlayMode::pattern, copy.patternId)));
}

void TransportPanel::showPatternMenu()
{
    const auto* shown = patternEditing::current(state_, selection_);
    if (shown == nullptr)
        return;

    const auto name = juce::String::fromUTF8(patternEditing::displayName(state_, *shown).c_str());
    juce::PopupMenu menu;
    menu.addItem(1, tr("Cloner « {1} »", name));
    menu.addItem(2, tr("Supprimer « {1} »…", name));
    // Its length by hand: fixed, it no longer follows the
    // notes; back to them in one item.
    menu.addSeparator();
    menu.addItem(3, tr("Longueur du pattern…"));
    menu.addItem(4, tr("Longueur d'après ses notes"), shown->lengthFixed);

    juce::Component::SafePointer<TransportPanel> safe{this};
    menu.showMenuAsync(juce::PopupMenu::Options{}.withTargetComponent(&patternChooser_).withMousePosition(),
                       [safe](int chosen)
                       {
                           if (safe == nullptr)
                               return;
                           if (chosen == 1)
                               safe->clonePattern();
                           else if (chosen == 2)
                               safe->askRemovePattern();
                           else if (chosen == 3)
                               safe->askPatternLength();
                           else if (chosen == 4)
                               safe->fitPatternLength();
                       });
}

void TransportPanel::askPatternLength()
{
    const auto* shown = patternEditing::current(state_, selection_);
    if (shown == nullptr)
        return;
    const auto id = shown->id;
    const auto bar = state_.beatsPerBar();
    typeInPlace(patternChooser_.getBounds(),
                juce::String::fromUTF8(domain::written(shown->lengthBeats / bar, 2).c_str()),
                lookAndFeel_.getComboBoxFont(patternChooser_),
                tr("en mesures : 2, 1,5…"),
                [this, id, bar](const juce::String& typed)
                {
                    const auto bars = typed.replaceCharacter(',', '.').getDoubleValue();
                    if (bars > 0.0 && bars <= 1024.0)
                        static_cast<void>(
                            bus_.execute(std::make_unique<domain::SetPatternLength>(id, bars * bar, true)));
                });
}

void TransportPanel::fitPatternLength()
{
    const auto* shown = patternEditing::current(state_, selection_);
    if (shown == nullptr)
        return;
    static_cast<void>(bus_.execute(std::make_unique<domain::SetPatternLength>(
        shown->id, patternFit::fittedLength(*shown, state_.beatsPerBar()), false)));
}

void TransportPanel::askRemovePattern()
{
    const auto* shown = patternEditing::current(state_, selection_);
    if (shown == nullptr)
        return;

    const auto id = shown->id;
    const auto blocks = state_.placementsOf(id).size();
    const auto name = juce::String::fromUTF8(patternEditing::displayName(state_, *shown).c_str());
    // The blocks that go are said in the title, where the eye lands first.
    const auto blocksSaid = blocks == 0   ? juce::String{}
                            : blocks == 1 ? tr(" et son bloc")
                                          : tr(" et ses {1} blocs", static_cast<int>(blocks));

    auto* window = new juce::AlertWindow(tr("Supprimer « {1} »{2} ?", name, blocksSaid),
                                         tr("Ctrl+Z le remet."),
                                         juce::MessageBoxIconType::NoIcon,
                                         this);
    window->addButton(tr("Supprimer"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(tr("Annuler"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

    juce::Component::SafePointer<TransportPanel> safe{this};
    dialogs::show(window,
                  this,
                  [safe, id](int result)
                  {
                      if (safe == nullptr || result != 1)
                          return;
                      static_cast<void>(safe->bus_.execute(std::make_unique<domain::RemovePattern>(id)));
                  });
}

void TransportPanel::createPattern()
{
    auto created = patternEditing::newPatternFor(state_, selection_.track(), state_.beatsPerBar());

    // Created and not laid down: pattern mode plays it where it is, and the
    // playlist is where it goes onto the song. A group of one, so the history
    // names what the user did.
    domain::GroupOptions group{};
    group.label = tr("créer un pattern");

    if (!bus_.executeGroup(std::move(created.commands), group).ok())
        return;

    selection_.selectPattern(created.patternId);

    // A new pattern is one to write in, and only PAT shows an empty pattern
    // with a band per channel: in song mode it would have
    // nowhere to be seen until laid down. A transient command, no history.
    static_cast<void>(bus_.execute(
        std::make_unique<domain::TransportSetMode>(domain::PlayMode::pattern, created.patternId)));
}

void TransportPanel::frame()
{
    if (wheelGesture_.has_value() && juce::Time::getMillisecondCounter() - lastWheelMs_ > wheelRestMs)
        closeWheelGesture();

    refreshLive();

    // The play button: where the light is on its way, how bright, from the song and the Master.
    const auto playing = clock_.isPlaying();
    auto phase = 0.0;
    auto level = 0.0f;
    if (playing)
    {
        const auto pass = state_.beatsPerBar() * tokens_.number("motion.play.passBars");
        phase = std::fmod(std::max(0.0, clock_.displayBeats()) / pass, 1.0);
        const auto floorDb = tokens_.number("motion.play.floorDb");
        for (const auto& meter : levels_.meters())
            if (meter.strip == LevelSource::masterStrip)
                level = std::clamp(1.0f - std::max(meter.rmsLeftDb, meter.rmsRightDb) / floorDb, 0.0f, 1.0f);
    }
    play_->advance(playing, phase, level);

    const auto position = positionText();
    const auto notice = juce::String::fromUTF8(clock_.outputNotice().c_str());
    if (position == lastPosition_ && notice == lastNotice_)
        return;

    lastPosition_ = position;
    lastNotice_ = notice;

    // The position, and the tempo an automated tempo moves with it: the
    // buttons and the signature around them are not repainted at each image.
    repaint(readoutArea(0));
    repaint(readoutArea(1));
}

void TransportPanel::refresh()
{
    // From the clock, never from ProjectState. The domain remembers the last
    // transport command; the engine knows whether sound is coming out. They
    // disagree the moment playback runs off the end of the material, and a lit
    // play button over silence is the interface lying about the one thing the
    // user can hear. The play button reads it itself, at each image (frame()).
    undo_.setEnabled(bus_.canUndo());
    redo_.setEnabled(bus_.canRedo());

    const auto patternMode = state_.transport().mode == domain::PlayMode::pattern;
    patternMode_.setToggleState(patternMode, juce::dontSendNotification);
    songMode_.setToggleState(!patternMode, juce::dontSendNotification);

    lastPosition_ = positionText();
    if (signatureText() != laidSignature_)
        layoutLine();
}

void TransportPanel::refreshLive()
{
    // What the keys play, and the take. Built as one string, so that an
    // image that changes nothing repaints nothing.
    std::string line;
    const auto recording = live_.recording();
    if (recording == LiveHost::Recording::counting)
        line = tr("Décompte…");
    else if (recording == LiveHost::Recording::recording && live_.recordingAudio())
        line = tr("Prise audio en cours");
    else if (recording == LiveHost::Recording::recording)
        line = tr("Enregistrement : {1} notes", live_.takeNotes().size());
    else if (!live_.recordingSaid().empty())
        line = live_.recordingSaid();

    const auto target = live_.targetName();
    std::string keys = target.empty() ? tr("aucune piste choisie") : tr("joue « {1} »", target);
    // The track armed for the microphone: ● records it there.
    if (const auto* armed = state_.findTrack(live_.armedTrack()); armed != nullptr)
        keys += tr(" · ● micro sur « {1} »", armed->name);
    if (live_.keyboardPlaying())
        keys += tr(" · clavier, do{1} en bas", live_.octave() - 1);
    const auto midi = live_.midiInputs();
    if (!midi.empty())
        keys += tr(" · MIDI : {1}{2}",
                   midi.front(),
                   (midi.size() > 1 ? " +" + std::to_string(midi.size() - 1) : ""));
    line = line.empty() ? keys : keys + " · " + line;

    const auto text = juce::String::fromUTF8(line.c_str());
    const auto state = text + (live_.keyboardPlaying() ? "1" : "0") + (live_.metronome() ? "1" : "0") +
                       (live_.countIn() ? "1" : "0") + juce::String(static_cast<int>(recording)) +
                       (live_.keyboardAvailable() ? "1" : "0");
    if (state == lastLive_)
        return;
    lastLive_ = state;

    liveLine_.setText(text, juce::dontSendNotification);
    liveLine_.setTooltip(text);
    record_.setToggleState(recording != LiveHost::Recording::idle, juce::dontSendNotification);
    keyboard_.setToggleState(live_.keyboardPlaying(), juce::dontSendNotification);
    keyboard_.setEnabled(live_.keyboardAvailable());
    if (!live_.keyboardAvailable())
        keyboard_.setTooltip(tr("Le clavier de l'ordinateur ne se lit par la place "
                                "des touches que sous Windows"));
    metronome_.setToggleState(live_.metronome(), juce::dontSendNotification);
    countIn_.setToggleState(live_.countIn(), juce::dontSendNotification);

    // The line is said only while something is played or taken.
    const auto worth = live_.keyboardPlaying() || !midi.empty() ||
                       state_.findTrack(live_.armedTrack()) != nullptr ||
                       recording != LiveHost::Recording::idle || !live_.recordingSaid().empty();
    if (worth != liveWorthSaying_)
    {
        liveWorthSaying_ = worth;
        resized();
    }
    sayLiveElsewhere();
}

// At 1280 the line has no room left of play: the bar says it where the project's name is.
void TransportPanel::sayLiveElsewhere()
{
    live_.sayElsewhere(liveWorthSaying_ && !liveLine_.isVisible() ? liveLine_.getText().toStdString()
                                                                  : std::string{});
}

juce::String TransportPanel::positionText() const
{
    // Bars from one, beats from one, sixteenths from one: what a musician
    // counts out loud. A playhead at zero reads 001.1.01, not 000.0.00.
    //
    // The beat is a quarter note whatever the signature, so a bar of 6/8
    // counts three of them, and one of 7/8 three and a half: its last beat is
    // an eighth long.
    const auto beats = std::max(0.0, clock_.displayBeats());
    const auto barBeats = state_.beatsPerBar();

    const auto barIndex = std::floor(beats / barBeats + 1e-9);
    const auto inBar = std::max(0.0, beats - barIndex * barBeats);
    const auto bar = static_cast<int>(barIndex) + 1;
    const auto beat = static_cast<int>(inBar) + 1;
    const auto sixteenth =
        static_cast<int>((beats - std::floor(beats)) * static_cast<double>(sixteenthsPerBeat)) + 1;

    if (positionReadout_.inSeconds())
        return juce::String{tempoEditing::clockText(tempoEditing::secondsAt(state_, beats))};
    return juce::String::formatted("%03d.%d.%02d", bar, beat, sixteenth);
}

juce::String TransportPanel::tempoText() const
{
    // The project's tempo, the one the wheel changes: a readout that showed
    // the tempo under the playhead would not move when turned, the moment the
    // playhead sits after an automation point.
    const auto bpm = tempoEditing::projectTempo(state_);
    return juce::String(bpm, std::abs(bpm - std::round(bpm)) < 1e-9 ? 0 : 1);
}

juce::String TransportPanel::signatureText() const
{
    const auto& signature = state_.timeSignature();
    return juce::String(signature.numerator) + "/" + juce::String(signature.denominator);
}

juce::Rectangle<int> TransportPanel::valueArea(int index) const
{
    // A readout with no room is typed over the position, its « … » item having asked for it.
    const auto area = readoutArea(index);
    if (area.isEmpty())
        return valueArea(0);
    // paintReadout's split: the caption under, the value above.
    return area.withTrimmedBottom(tokens_.integer("font.size.micro") + tokens_.integer("space.xs"));
}

juce::Rectangle<int> TransportPanel::readoutArea(int index) const
{
    // Where resized() put them: the panel arranges its own children, so
    // it knows where they are — it just does not know where itself is.
    return readouts_[static_cast<std::size_t>(index)];
}

domain::ExecuteOptions TransportPanel::wheelOptions(const std::string& label)
{
    lastWheelMs_ = juce::Time::getMillisecondCounter();
    if (!wheelGesture_.has_value() || bus_.openGesture() != wheelGesture_)
        wheelGesture_ = bus_.beginGesture(label);

    domain::ExecuteOptions options;
    options.gesture = wheelGesture_;
    return options;
}

void TransportPanel::closeWheelGesture()
{
    if (wheelGesture_.has_value() && bus_.openGesture() == wheelGesture_)
        static_cast<void>(bus_.endGesture(*wheelGesture_));
    wheelGesture_.reset();
}

void TransportPanel::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    if (inPlace_.isVisible())
        return; // the value being typed is not turned under its field
    const auto point = event.getPosition();
    const auto notches = wheel.deltaY > 0.0f ? 1 : (wheel.deltaY < 0.0f ? -1 : 0);
    if (notches == 0)
        return;

    if (tempoArea().contains(point))
    {
        const auto wanted = tempoEditing::stepTempo(tempoEditing::projectTempo(state_), notches);
        if (wanted != tempoEditing::projectTempo(state_))
        {
            static_cast<void>(bus_.execute(std::make_unique<domain::SetTempoPointBpm>(
                                               domain::ProjectState::originTempoPointId(), wanted),
                                           wheelOptions(tr("molette sur le tempo"))));
        }
        return;
    }

    if (signatureArea().contains(point))
    {
        const auto wanted = tempoEditing::stepSignature(state_.timeSignature(), notches);
        if (!(wanted == state_.timeSignature()))
        {
            static_cast<void>(bus_.execute(std::make_unique<domain::SetTimeSignature>(wanted),
                                           wheelOptions(tr("molette sur la signature"))));
        }
        return;
    }

    Component::mouseWheelMove(event, wheel);
}

void TransportPanel::mouseDown(const juce::MouseEvent& event)
{
    closeInPlace(true);
    const auto point = event.getPosition();
    if (positionArea().contains(point))
    {
        positionReadout_.setInSeconds(!positionReadout_.inSeconds());
        lastPosition_ = positionText();
        layoutLine();
    }
    else if (tempoArea().contains(point) && event.mods.isPopupMenu())
        showTempoMenu();
}

void TransportPanel::mouseDoubleClick(const juce::MouseEvent& event)
{
    if (event.mods.isPopupMenu())
        return;
    const auto point = event.getPosition();
    if (tempoArea().contains(point))
        typeTempo();
    else if (signatureArea().contains(point))
        typeSignature();
}

juce::String TransportPanel::getTooltip()
{
    const auto point = getMouseXYRelative();
    if (positionArea().contains(point))
        return positionReadout_.inSeconds() ? tr("Clic : en mesures") : tr("Clic : en temps");
    if (tempoArea().contains(point))
        return tr("Molette : le tempo · double-clic : le saisir · clic droit : l'automatiser");
    if (signatureArea().contains(point))
        return tr("Molette : la mesure · double-clic : la saisir");
    return {};
}

void TransportPanel::showTempoMenu()
{
    closeWheelGesture();

    juce::PopupMenu menu;
    menu.addItem(typeTempoItem, tr("Saisir le tempo…"));
    menu.addItem(automateTempoItem,
                 tempoEditing::isAutomated(state_) ? tr("Ajouter un changement de tempo")
                                                   : tr("Automatiser le tempo"));

    juce::Component::SafePointer<TransportPanel> safe{this};
    menu.showMenuAsync(juce::PopupMenu::Options{}.withTargetComponent(this).withMousePosition(),
                       [safe](int chosen)
                       {
                           if (safe == nullptr)
                               return;
                           if (chosen == typeTempoItem)
                               safe->typeTempo();
                           else if (chosen == automateTempoItem)
                               safe->automateTempo();
                       });
}

void TransportPanel::typeTempo()
{
    typeInPlace(valueArea(1),
                tempoText(),
                lookAndFeel_.typography().mono("font.size.title", "font.weight.regular"),
                tr("20 à 300"),
                [this](const juce::String& typed)
                {
                    // A text that is not a tempo changes nothing: the readout
                    // still shows the old one, which says so.
                    if (const auto tempo = tempoEditing::parseTempo(typed.toStdString()); tempo.has_value())
                        static_cast<void>(bus_.execute(std::make_unique<domain::SetTempoPointBpm>(
                            domain::ProjectState::originTempoPointId(), *tempo)));
                });
}

void TransportPanel::typeSignature()
{
    typeInPlace(valueArea(2),
                signatureText(),
                lookAndFeel_.typography().mono("font.size.title", "font.weight.regular"),
                "6/8",
                [this](const juce::String& typed)
                {
                    if (const auto signature = tempoEditing::parseSignature(typed.toStdString());
                        signature.has_value())
                        static_cast<void>(
                            bus_.execute(std::make_unique<domain::SetTimeSignature>(*signature)));
                });
}

void TransportPanel::typeInPlace(juce::Rectangle<int> area,
                                 const juce::String& text,
                                 const juce::Font& font,
                                 const juce::String& hint,
                                 std::function<void(const juce::String&)> keep)
{
    closeWheelGesture();
    closeInPlace(true);
    inPlaceKeep_ = std::move(keep);
    inPlaceBefore_ = juce::Component::getCurrentlyFocusedComponent();
    inPlaceOpened_ = text;
    // A click on a button of the line takes the keyboard to the panel: the field loses it
    // and keeps, as a click anywhere else.
    setWantsKeyboardFocus(true);
    inPlace_.setFont(font);
    inPlace_.setText(text, false);
    inPlace_.setTextToShowWhenEmpty(hint, tokens_.colour("color.text.tertiary"));
    inPlace_.setBounds(area);
    inPlace_.setVisible(true);
    inPlace_.grabKeyboardFocus();
    inPlace_.selectAll();
}

void TransportPanel::closeInPlace(bool keep)
{
    if (!inPlace_.isVisible())
        return;
    auto act = std::exchange(inPlaceKeep_, {});
    const auto typed = inPlace_.getText();
    // The keyboard goes back only from the field or the line: a click into another field
    // keeps it there (the focus lost is told after the other has it).
    const auto* focused = juce::Component::getCurrentlyFocusedComponent();
    const auto ours = focused == &inPlace_ || focused == this;
    // Hidden first: the focus it loses comes back here and finds it closed.
    inPlace_.setVisible(false);
    setWantsKeyboardFocus(false);
    if (ours && inPlaceBefore_ != nullptr && inPlaceBefore_->isShowing())
        inPlaceBefore_->grabKeyboardFocus();
    // Untouched, the shown text is rounded (a tempo to a tenth): nothing is written.
    if (keep && act && typed != inPlaceOpened_)
        act(typed);
}

void TransportPanel::automateTempo()
{
    // FL's "create automation clip": the tempo lane appears in the playlist
    // with a first change to drag, at the tempo already playing — so nothing
    // is heard to change until the user moves it.
    const auto start = tempoEditing::automationStart(state_, clock_.positionBeats());
    static_cast<void>(bus_.execute(std::make_unique<domain::InsertTempoPoint>(
        domain::TempoPointId::generate(), start, state_.tempoAt(start))));
}

void TransportPanel::paintReadout(juce::Graphics& g,
                                  juce::Rectangle<int> area,
                                  const juce::String& value,
                                  const juce::String& label,
                                  bool strong,
                                  bool alarm) const
{
    auto bounds = area;
    auto caption = bounds.removeFromBottom(tokens_.integer("font.size.micro") + tokens_.integer("space.xs"));

    g.setColour(strong ? tokens_.colour("color.text.primary") : tokens_.colour("color.text.secondary"));
    g.setFont(strong && !positionSmall_
                  ? lookAndFeel_.typography().mono("font.size.display", "font.weight.semibold")
                  : lookAndFeel_.typography().mono("font.size.title", "font.weight.regular"));
    g.drawText(value, bounds, juce::Justification::centredLeft, false);

    g.setColour(alarm ? tokens_.colour("color.accent.danger") : tokens_.colour("color.text.tertiary"));
    g.setFont(lookAndFeel_.typography().caps("font.size.micro"));
    g.drawText(Typography::capitals(label), caption, juce::Justification::centredLeft, false);
}

void TransportPanel::paint(juce::Graphics& g)
{
    if (!modes_.isEmpty())
    {
        g.setColour(tokens_.colour("color.surface.sunken"));
        g.fillRoundedRectangle(modes_.toFloat(), static_cast<float>(modes_.getHeight()) * 0.5f);
    }

    paintReadout(g,
                 readoutArea(0),
                 lastPosition_,
                 lastNotice_.isNotEmpty()       ? lastNotice_
                 : positionReadout_.inSeconds() ? tr("temps##position")
                                                : tr("mesure"),
                 true,
                 clock_.outputLost());
    if (!readoutArea(1).isEmpty())
        paintReadout(g,
                     readoutArea(1),
                     tempoText(),
                     tempoEditing::isAutomated(state_) ? juce::String{u8"auto"} : juce::String{"tempo"},
                     false);
    if (!readoutArea(2).isEmpty())
        paintReadout(g, readoutArea(2), signatureText(), tr("sign."), false);

    // The groups of the line, a filet between each.
    g.setColour(tokens_.colour("color.border.hairline"));
    const auto inset = tokens_.integer("space.lg");
    for (const auto x : separators_)
        g.fillRect(x, inset, tokens_.integer("stroke.hairline"), getHeight() - inset * 2);
}

bool TransportPanel::lineComplete() const
{
    const juce::Component* controls[] = {rewind_.get(),
                                         play_.get(),
                                         stop_.get(),
                                         &record_,
                                         &patternMode_,
                                         &songMode_,
                                         &patternChooser_,
                                         &addPattern_,
                                         &metronome_,
                                         &undo_,
                                         &redo_};
    return !readoutArea(1).isEmpty() && !readoutArea(2).isEmpty() &&
           std::all_of(std::begin(controls),
                       std::end(controls),
                       [](const juce::Component* control) { return control->isVisible(); });
}

void TransportPanel::resized()
{
    closeInPlace(true); // laid over a readout that moves: kept, as a click elsewhere
    layoutLine();
}

auto TransportPanel::findControlAtPoint(juce::Point<float> point) const -> WindowControlKind
{
    // Only rectangles: asking a component whether it contains a point may ask the system, which is
    // asking this. On the band only: laid elsewhere (a split workspace), it moves nothing.
    if (getY() > tokens_.integer("metric.page.gap"))
        return WindowControlKind::client;
    for (const auto* child : getChildren())
        if (child->isVisible() && child->getBounds().toFloat().contains(point))
            return WindowControlKind::client;
    for (const auto& readout : readouts_)
        if (readout.toFloat().contains(point))
            return WindowControlKind::client;
    return WindowControlKind::caption;
}

juce::Rectangle<int> TransportPanel::moreBounds() const
{
    return more_.getBounds();
}

std::vector<TransportPanel::MoreEntry> TransportPanel::moreEntries()
{
    std::vector<MoreEntry> entries;
    const auto taken = [](const juce::Component& control) { return !control.isVisible(); };
    const auto text = [](const juce::String& label) { return std::string{label.toRawUTF8()}; };

    // Always here: undo and redo, asked of the bus each time the menu
    // opens; then what is set when one starts to play.
    entries.push_back(
        {tr("Annuler##action"), false, bus_.canUndo(), [this] { static_cast<void>(bus_.undo()); }, {}});
    entries.push_back(
        {tr("Rétablir"), false, bus_.canRedo(), [this] { static_cast<void>(bus_.redo()); }, {}});
    entries.push_back({tr("Clavier de l'ordinateur"),
                       keyboard_.getToggleState(),
                       keyboard_.isEnabled(),
                       [this] { keyboard_.triggerClick(); },
                       {}});
    // The current velocity is said in the item, as the slider said it; a value of the
    // list is ticked only when it is exactly it (the default, 100, is none of them).
    MoreEntry velocity{
        tr("Vélocité : {1} vél.", static_cast<int>(velocity_.getValue())), false, true, nullptr, {}};
    for (const auto value : {16, 32, 48, 64, 80, 96, 112, 127})
        velocity.children.push_back({tr("{1} vél.", value),
                                     static_cast<int>(velocity_.getValue()) == value,
                                     true,
                                     [this, value] { velocity_.setValue(value, juce::sendNotificationSync); },
                                     {}});
    entries.push_back(std::move(velocity));
    entries.push_back({text(countIn_.getButtonText()),
                       countIn_.getToggleState(),
                       true,
                       [this] { countIn_.triggerClick(); },
                       {}});

    // What plays, then the pattern it plays: the same buttons and chooser, clicked.
    if (taken(patternChooser_))
    {
        MoreEntry patterns{tr("Pattern"), false, true, nullptr, {}};
        for (auto index = 0; index < patternChooser_.getNumItems(); ++index)
        {
            const auto id = patternChooser_.getItemId(index);
            patterns.children.push_back({text(patternChooser_.getItemText(index)),
                                         id == patternChooser_.getSelectedId(),
                                         patternChooser_.isItemEnabled(id),
                                         [this, id]
                                         { patternChooser_.setSelectedId(id, juce::sendNotificationSync); },
                                         {}});
        }
        entries.push_back(std::move(patterns));
    }
    if (taken(addPattern_))
        entries.push_back({text(addPattern_.getButtonText()), false, true, [this] { createPattern(); }, {}});

    // Then what the line could not hold: the tempo, the signature, the click.
    if (readoutArea(1).isEmpty())
        entries.push_back({tr("Tempo : {1}", text(tempoText())), false, true, [this] { typeTempo(); }, {}});
    if (readoutArea(2).isEmpty())
        entries.push_back(
            {tr("Signature : {1}", text(signatureText())), false, true, [this] { typeSignature(); }, {}});
    if (taken(metronome_))
        entries.push_back({text(metronome_.getButtonText()),
                           metronome_.getToggleState(),
                           true,
                           [this] { metronome_.triggerClick(); },
                           {}});
    return entries;
}

std::vector<std::string> TransportPanel::moreLabels()
{
    std::vector<std::string> labels;
    for (const auto& entry : moreEntries())
        labels.push_back(entry.label);
    return labels;
}

int TransportPanel::morePosition(const std::string& label)
{
    int position = 0;
    for (const auto& entry : moreEntries())
    {
        if (!entry.enabled)
        {
            if (entry.label == label)
                return 0;
            continue;
        }
        ++position;
        if (entry.label == label)
            return position;
    }
    return 0;
}

void TransportPanel::showMoreMenu()
{
    const auto entries = moreEntries();
    auto actions = std::make_shared<std::vector<std::function<void()>>>();
    // Items numbered from 1, the action of each kept by its number.
    const std::function<juce::PopupMenu(const std::vector<MoreEntry>&)> build =
        [&](const std::vector<MoreEntry>& list)
    {
        juce::PopupMenu menu;
        for (const auto& entry : list)
        {
            const auto label = juce::String::fromUTF8(entry.label.c_str());
            if (!entry.children.empty())
            {
                menu.addSubMenu(label, build(entry.children), entry.enabled);
                continue;
            }
            actions->push_back(entry.act);
            menu.addItem(static_cast<int>(actions->size()), label, entry.enabled, entry.ticked);
        }
        return menu;
    };
    auto menu = build(entries);
    juce::Component::SafePointer<TransportPanel> safe{this};
    menu.showMenuAsync(juce::PopupMenu::Options{}.withTargetComponent(&more_),
                       [safe, actions](int chosen)
                       {
                           if (safe == nullptr || chosen < 1 || chosen > static_cast<int>(actions->size()))
                               return;
                           if (const auto& act = (*actions)[static_cast<std::size_t>(chosen - 1)]; act)
                               act();
                       });
}

void TransportPanel::layoutLine()
{
    const auto size = tokens_.integer("metric.transport.buttonSize");
    const auto gap = tokens_.integer("space.xs");
    const auto between = tokens_.integer("space.md");
    // The band's ends are worked out from the window; this panel stops short of them by the gap and
    // the rounded corner, as much on each side, so its middle is the window's.
    const auto corner = tokens_.integer("radius.page");
    const auto inset = tokens_.integer("metric.page.gap") + corner;
    auto edges = bandEdges(tokens_, getWidth() + inset * 2, workspacesOffered_);
    edges.left -= corner;
    edges.right -= corner;
    const auto middle = getHeight() / 2;
    const auto placedAt = [&](int x, int width, int height)
    { return juce::Rectangle<int>{x, middle - height / 2, width, height}; };

    // Play on the very middle of the window: this panel has the whole row. ⏮ before it, ■ and ● after.
    const auto key = tokens_.integer("metric.transport.playSize");
    play_->setBounds(placedAt(getWidth() / 2 - key / 2, key, key));
    rewind_->setBounds(placedAt(play_->getX() - gap - size, size, size));
    stop_->setBounds(placedAt(play_->getRight() + gap, size, size));
    record_.setBounds(placedAt(stop_->getRight() + gap, size, size));
    record_.setVisible(true);

    // The left end: PAT and SONG always, the pattern if it fits, a filet after the shell's menus.
    separators_.clear();
    auto x = edges.left;
    const auto leftEnd = rewind_->getX() - between;
    const auto fitted = [&](juce::TextButton& button)
    {
        const auto font = lookAndFeel_.getTextButtonFont(button, size);
        return juce::GlyphArrangement::getStringWidthInt(font, button.getButtonText()) +
               tokens_.integer("space.md") * 2;
    };
    const auto row = tokens_.integer("metric.row.medium");
    separators_.push_back(x);
    x += between;
    const auto pat = fitted(patternMode_);
    const auto song = fitted(songMode_);
    modes_ = placedAt(x, pat + song, row);
    patternMode_.setBounds(placedAt(x, pat, row));
    songMode_.setBounds(placedAt(x + pat, song, row));
    x = modes_.getRight() + gap;
    const auto chooser = size * 4;
    const auto hasChooser = x + chooser + gap + row <= leftEnd;
    patternChooser_.setVisible(hasChooser);
    addPattern_.setVisible(hasChooser);
    if (hasChooser)
    {
        patternChooser_.setBounds(placedAt(x, chooser, row));
        x += chooser + gap;
        addPattern_.setBounds(placedAt(x, row, row));
        x += row + gap;
    }

    // The right end, from the page badge back: « … » and the position always; then, as far as there is
    // room, the tempo, the signature, undo and redo, the click.
    auto end = getWidth() - edges.right - gap;
    const auto rightEnd = record_.getRight() + between;
    const auto small = row;
    more_.setBounds(placedAt(end - small, small, small));
    end = more_.getX() - gap;

    const auto display = lookAndFeel_.typography().mono("font.size.display", "font.weight.semibold");
    const auto title = lookAndFeel_.typography().mono("font.size.title", "font.weight.regular");
    const auto widthOf = [](const juce::Font& font, const char* text)
    { return juce::GlyphArrangement::getStringWidthInt(font, text) + 2; };
    const auto positionIn = [&](const juce::Font& font)
    { return widthOf(font, positionReadout_.inSeconds() ? "00:00.000" : "000.0.00"); };
    positionSmall_ = end - rightEnd < positionIn(display);
    const auto position = positionIn(positionSmall_ ? title : display);
    const auto tempo = widthOf(title, "000.0");
    laidSignature_ = signatureText();
    const auto signature = juce::jmax(widthOf(title, laidSignature_.toRawUTF8()),
                                      widthOf(lookAndFeel_.typography().caps("font.size.micro"),
                                              Typography::capitals(tr("sign.")).toRawUTF8()));
    const auto readoutGap = tokens_.integer("space.sm");

    // What each adds, in the order they stay.
    auto room = end - rightEnd - position;
    const auto fits = [&room](int width)
    {
        if (width > room)
            return false;
        room -= width;
        return true;
    };
    // Undo and redo before the click: a beginner looks for the arrow back; the « ? » took room.
    const auto hasTempo = fits(tempo + readoutGap);
    const auto hasSignature = hasTempo && fits(signature + readoutGap);
    const auto hasUndo = hasSignature && fits((small + gap) * 2);
    const auto hasClick = hasUndo && fits(small + gap);

    for (auto* button : {&undo_, &redo_})
        button->setVisible(hasUndo);
    if (hasUndo)
    {
        redo_.setBounds(placedAt(end - small, small, small));
        undo_.setBounds(placedAt(redo_.getX() - gap - small, small, small));
        end = undo_.getX() - gap;
    }
    metronome_.setVisible(hasClick);
    if (hasClick)
    {
        metronome_.setBounds(placedAt(end - small, small, small));
        end = metronome_.getX() - gap;
    }

    // The readouts, drawn by paint(): the value above its caption, as high as the band lets them.
    const auto top = tokens_.integer("space.xs");
    const auto readout = [&](int index, int width)
    {
        readouts_[static_cast<std::size_t>(index)] = {end - width, top, width, getHeight() - top * 2};
        end -= width + readoutGap;
    };
    readouts_ = {};
    if (hasSignature)
        readout(2, signature);
    if (hasTempo)
        readout(1, tempo);
    readout(0, position);

    // The line that says what the keys play takes what is left on the left of play, while something is
    // played and if there is room for it; its whole text in its bubble.
    const auto shown = leftEnd - x >= tokens_.integer("space.xl") * 3 && liveWorthSaying_;
    liveLine_.setVisible(shown);
    if (shown)
        liveLine_.setBounds(placedAt(x, leftEnd - x, row));
    sayLiveElsewhere();
    repaint();
}

std::optional<juce::Rectangle<int>> TransportPanel::guideSpot(std::string_view spot, bool& inMore) const
{
    const auto onLine = [this, &inMore](const juce::Component& control) -> std::optional<juce::Rectangle<int>>
    {
        inMore = !control.isVisible();
        return inMore ? moreBounds() : control.getBounds();
    };
    inMore = false;
    if (spot == "play")
        return play_->getBounds();
    if (spot == "record")
        return onLine(record_);
    if (spot == "mode")
        return patternMode_.getBounds().getUnion(songMode_.getBounds());
    if (spot == "song")
        return songMode_.getBounds();
    if (spot == "new_pattern")
        return onLine(addPattern_);
    if (spot == "undo")
        return onLine(undo_);
    if (spot == "tempo")
    {
        const auto area = readoutArea(1);
        inMore = area.isEmpty();
        return inMore ? moreBounds() : area;
    }
    return std::nullopt;
}

} // namespace daw::ui
