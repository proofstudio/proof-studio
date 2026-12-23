// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/ChannelRackPanel.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/MixCommands.h"
#include "daw/domain/commands/NoteCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/SetTrackVolume.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/tidy/Roles.h"
#include "daw/ui/DialogLayout.h"
#include "daw/ui/EffectPickerView.h"
#include "daw/ui/model/Inserts.h"
#include "daw/ui/model/KnobTurn.h"
#include "daw/ui/model/LaneEditing.h"
#include "daw/ui/model/ListScroll.h"
#include "daw/ui/model/NewProject.h"
#include "daw/ui/model/PatternEditing.h"
#include "daw/ui/model/PatternFit.h"
#include "daw/ui/model/StepBrush.h"
#include "daw/ui/model/TrackColours.h"
#include "daw/ui/model/VolumeScale.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

namespace daw::ui
{

namespace
{
constexpr double stepBeats = 0.25;
constexpr int stepVelocity = 100;
} // namespace

ChannelRackPanel::ChannelRackPanel(const PanelContext& context)
    : tokens_(context.tokens)
    , lookAndFeel_(context.lookAndFeel)
    , bus_(context.bus)
    , state_(context.state)
    , project_(context.project)
    , selection_(context.selection)
    , proof_(context.proof)
    , samples_(context.samples)
    , live_(context.live)
    , plugins_(context.plugins)
{
    titled_ = context.titled;
    setLookAndFeel(&lookAndFeel_);
    setOpaque(true); // paint() fills the whole rectangle: what is behind is never painted

    // A button that kept the focus after a click would take the next press
    // of Space instead of the transport.
    for (auto* control : std::initializer_list<juce::Component*>{&addSample_, &addInstrument_, &addAudio_})
    {
        control->setWantsKeyboardFocus(false);
        addAndMakeVisible(*control);
    }

    addSample_.onClick = [this] { chooseSample(); };
    addInstrument_.onClick = [this] { showInstrumentMenu(); };
    addAudio_.onClick = [this] { addAudioChannel(); };
    addAudio_.setTooltip(tr("Un nouveau canal pour une voix, armé : ● enregistre le micro dessus"));
    addSample_.setTooltip(tr("Un nouveau canal qui joue un sample de la machine"));
    addInstrument_.setTooltip(tr("Un nouveau canal sur un instrument VST ou CLAP, ou sur le synthé intégré"));

    project_.addChangeListener(this);
    selection_.addChangeListener(this);
    noteSounds(); // the sounds as they are: the first one replaced after this is lit

    // F frames the chosen channel; every other key goes on to the workspace.
    setWantsKeyboardFocus(true);
}

ChannelRackPanel::~ChannelRackPanel()
{
    selection_.removeChangeListener(this);
    project_.removeChangeListener(this);
    setLookAndFeel(nullptr);
}

void ChannelRackPanel::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    juce::ignoreUnused(source);
    // A channel removed at the bottom must not leave the list scrolled past
    // its end.
    scrollTo(scroll_);
    if (source == &project_)
        noteSounds();
    repaint();
}

std::optional<domain::TrackId> ChannelRackPanel::swapShown() const
{
    return swap_.has_value() ? std::optional{swap_->track} : std::nullopt;
}

void ChannelRackPanel::noteSounds()
{
    std::vector<std::pair<domain::TrackId, std::string>> now;
    now.reserve(state_.tracks().size());
    for (const auto& track : state_.tracks())
        now.emplace_back(track.id,
                         track.sample.has_value() ? track.sample->blob.digest + track.sample->name
                                                  : std::string{});

    // One channel with another sound, or a new channel with a sound: that one is shown. Several at
    // once (a project opened, a kit laid) is not a sound replaced, and nothing is lit.
    std::vector<domain::TrackId> changed;
    for (const auto& [id, sound] : now)
    {
        const auto was = std::find_if(
            sounds_.begin(), sounds_.end(), [id = id](const auto& entry) { return entry.first == id; });
        if (!sound.empty() && (was == sounds_.end() || was->second != sound))
            changed.push_back(id);
    }
    const auto first = !soundsRead_;
    sounds_ = std::move(now);
    soundsRead_ = true;
    if (first || changed.size() != 1)
        return;

    const auto start = FrameTicker::nowMs();
    swap_ = Swap{changed.front(), start};
    frameChannel(changed.front());
    if (FrameTicker::animates())
        swapTicker_ = std::make_unique<FrameTicker>(*this, [this] { repaint(channelArea()); });
    // The end by a timer in both modes: reduced, the row is lit and says the sound, without a fade.
    juce::Timer::callAfterDelay(tokens_.integer("motion.duration.swap"),
                                [safe = juce::Component::SafePointer<ChannelRackPanel>{this}, start]
                                {
                                    if (safe == nullptr || !safe->swap_.has_value() ||
                                        safe->swap_->startMs != start)
                                        return;
                                    safe->swap_.reset();
                                    safe->swapTicker_.reset();
                                    safe->repaint();
                                });
}

// --- geometry ---------------------------------------------------------------

juce::Rectangle<int> ChannelRackPanel::channelArea() const
{
    auto area = getLocalBounds();
    area.removeFromTop(captionBand(tokens_, titled_));
    // The ruler of the steps: « le pas 5 » is read, not counted.
    area.removeFromTop(tokens_.integer("metric.channelRack.rulerHeight"));
    area.removeFromBottom(tokens_.integer("metric.channelRack.rowHeight") + tokens_.integer("space.sm"));
    return area;
}

juce::Rectangle<int> ChannelRackPanel::channelBounds(int row) const
{
    const auto area = channelArea();
    const auto rowHeight = tokens_.integer("metric.channelRack.rowHeight");
    return {area.getX(), area.getY() + row * rowHeight - scroll_, area.getWidth(), rowHeight};
}

int ChannelRackPanel::contentHeight() const
{
    return static_cast<int>(state_.tracks().size()) * tokens_.integer("metric.channelRack.rowHeight");
}

void ChannelRackPanel::scrollTo(int offset)
{
    const auto clamped = listScroll::clamped(offset, contentHeight(), channelArea().getHeight());
    if (clamped == scroll_)
        return;
    scroll_ = clamped;
    repaint();
}

int ChannelRackPanel::rowAtY(int y) const
{
    const auto area = channelArea();
    const auto rowHeight = tokens_.integer("metric.channelRack.rowHeight");
    if (y < area.getY() || y >= area.getBottom() || rowHeight <= 0)
        return -1;

    const auto row = (y - area.getY() + scroll_) / rowHeight;
    return row < static_cast<int>(state_.tracks().size()) ? row : -1;
}

juce::String ChannelRackPanel::instrumentName(const domain::Track& track) const
{
    if (track.sample.has_value())
        return juce::String::fromUTF8(track.sample->name.c_str());

    // The first instrument of the chain is the one that plays; without one,
    // the projection puts Tracktion's own synth there.
    for (const auto& plugin : track.plugins)
    {
        if (plugins_.isInstrument(plugin.ref))
            return juce::String::fromUTF8(plugin.ref.name.c_str());
    }

    // Audio clips and no note: nothing asks that synth to play.
    const auto& clips = state_.audioClips();
    const auto& patterns = state_.patterns();
    const auto carriesAudio =
        std::any_of(clips.begin(),
                    clips.end(),
                    [&track](const domain::AudioClip& clip) { return clip.trackId == track.id; });
    const auto hasNotes = std::any_of(patterns.begin(),
                                      patterns.end(),
                                      [&track](const domain::Pattern& pattern)
                                      {
                                          const auto* row = pattern.findClipForTrack(track.id);
                                          return row != nullptr && !row->notes.empty();
                                      });
    return tr(carriesAudio && !hasNotes ? "audio" : "synthé intégré");
}

std::string ChannelRackPanel::suggestedName(const domain::Track& track) const
{
    // Only over a name nobody chose: « Piste 3 », or the instrument's own
    // name, which says what plays and not what is played.
    const auto instrument = instrumentName(track).toStdString();
    if (!domain::tidy::isDefaultName(track.name) && track.name != instrument)
        return {};

    const domain::tidy::PresetNames presets = [this](domain::TrackId id) -> std::string
    {
        const auto* found = state_.findTrack(id);
        if (found == nullptr)
            return {};
        for (const auto& plugin : found->plugins)
        {
            if (plugins_.isInstrument(plugin.ref))
                return plugins_.presetName(plugin.id);
        }
        return {};
    };

    const auto guess = domain::tidy::classifyTrack(state_, track.id, presets);
    if (guess.family == domain::tidy::Family::unknown || guess.evidence == domain::tidy::Evidence::trackName)
        return {};

    auto name = domain::tidy::suggestedName(guess.family);
    return name == track.name ? std::string{} : name;
}

juce::Rectangle<int> ChannelRackPanel::partBounds(int row, Part part) const
{
    auto content = channelBounds(row).reduced(tokens_.integer("space.sm"), 0);
    const auto inset = tokens_.integer("space.xs");
    const auto take = [&content, inset](int width, int gap)
    {
        auto taken = content.removeFromLeft(width).withTrimmedTop(inset).withTrimmedBottom(inset);
        content.removeFromLeft(gap);
        return taken;
    };
    const auto chip = tokens_.integer("metric.channelRack.chipWidth");
    const auto knob = tokens_.integer("metric.channelRack.knobWidth");
    const auto mute = take(chip, inset);
    const auto solo = take(chip, tokens_.integer("space.sm"));
    // The steps first (a small screen): when the pattern's
    // steps do not all fit, the volume, the pan and the output give way.
    const auto controls = 2 * knob + inset + 2 * tokens_.integer("space.sm") +
                          tokens_.integer("metric.channelRack.outputWidth");
    const auto stepsFirst =
        content.getWidth() - controls - tokens_.integer("metric.channelRack.channelWidth") <
        stepCount() * tokens_.integer("metric.channelRack.stepWidthMin");
    const auto volume = stepsFirst ? juce::Rectangle<int>{} : take(knob, inset);
    const auto pan = stepsFirst ? juce::Rectangle<int>{} : take(knob, tokens_.integer("space.sm"));
    const auto output =
        stepsFirst ? juce::Rectangle<int>{}
                   : take(tokens_.integer("metric.channelRack.outputWidth"), tokens_.integer("space.sm"));
    const auto name = content.removeFromLeft(tokens_.integer("metric.channelRack.channelWidth"));
    switch (part)
    {
    case Part::mute:
        return mute;
    case Part::solo:
        return solo;
    case Part::volume:
        return volume;
    case Part::pan:
        return pan;
    case Part::output:
        return output;
    case Part::name:
        return name;
    case Part::steps:
        return content.withTrimmedTop(inset).withTrimmedBottom(inset);
    }
    return {};
}

int ChannelRackPanel::stepCount() const
{
    const auto* pattern = patternEditing::current(state_, selection_);
    return pattern != nullptr ? static_cast<int>(std::round(pattern->lengthBeats / stepBeats)) : 0;
}

int ChannelRackPanel::stepsShown(int row) const
{
    // shortcut: past what fits at the narrowest step, steps are not shown;
    // scroll them sideways once patterns wider than the rack are common.
    const auto width = partBounds(row, Part::steps).getWidth();
    return std::min(stepCount(), width / std::max(1, tokens_.integer("metric.channelRack.stepWidthMin")));
}

juce::Rectangle<int> ChannelRackPanel::stepBounds(int row, int step) const
{
    if (row < 0 || row >= static_cast<int>(state_.tracks().size()) ||
        !state_.tracks()[static_cast<std::size_t>(row)].sample.has_value())
        return {};
    const auto shown = stepsShown(row);
    if (step < 0 || step >= shown)
        return {};
    const auto area = partBounds(row, Part::steps);
    const auto width = std::min(area.getWidth() / shown, area.getHeight());
    return {area.getX() + step * width, area.getY(), width, area.getHeight()};
}

bool ChannelRackPanel::stepLit(const domain::Track& track, int step) const
{
    const auto* pattern = patternEditing::current(state_, selection_);
    const auto* clip = pattern != nullptr ? pattern->findClipForTrack(track.id) : nullptr;
    if (clip == nullptr)
        return false;
    return std::any_of(clip->notes.begin(),
                       clip->notes.end(),
                       [step](const domain::Note& note)
                       { return static_cast<int>(std::floor(note.startBeats / stepBeats + 1e-9)) == step; });
}

juce::Rectangle<int> ChannelRackPanel::suggestionBounds(int row) const
{
    return partBounds(row, Part::steps).removeFromRight(tokens_.integer("metric.channelRack.channelWidth"));
}

// --- painting ---------------------------------------------------------------

void ChannelRackPanel::resized()
{
    // The two ways in, under the channels, where FL keeps its "+".
    auto footer =
        getLocalBounds()
            .removeFromBottom(tokens_.integer("metric.channelRack.rowHeight") + tokens_.integer("space.sm"))
            .reduced(tokens_.integer("space.md"), tokens_.integer("space.xs"));
    addSample_.setBounds(footer.removeFromLeft(tokens_.integer("metric.channelRack.channelWidth") * 3 / 4));
    footer.removeFromLeft(tokens_.integer("space.sm"));
    addInstrument_.setBounds(
        footer.removeFromLeft(tokens_.integer("metric.channelRack.channelWidth") * 3 / 4));
    footer.removeFromLeft(tokens_.integer("space.sm"));
    addAudio_.setBounds(footer.removeFromLeft(tokens_.integer("metric.channelRack.channelWidth") * 3 / 4));
    scrollTo(scroll_);
}

void ChannelRackPanel::paint(juce::Graphics& g)
{
    g.fillAll(tokens_.colour("color.surface.sunken"));

    // Inside a page, no band: its head says the name.
    if (!titled_)
    {
        auto header = getLocalBounds().removeFromTop(captionBand(tokens_, titled_));
        g.setColour(tokens_.colour("color.surface.panel"));
        g.fillRect(header);
        g.setColour(tokens_.colour("color.border.hairline"));
        g.fillRect(header.removeFromBottom(tokens_.integer("stroke.hairline")));

        header.removeFromLeft(tokens_.integer("space.md"));
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.setFont(lookAndFeel_.typography().caps("font.size.micro"));
        g.drawText("CHANNEL RACK",
                   header.removeFromLeft(tokens_.integer("metric.channelRack.channelWidth")),
                   juce::Justification::centredLeft,
                   false);
    }

    if (state_.tracks().empty())
    {
        paintEmpty(g);
        return;
    }

    paintChannels(g, channelArea());
    paintRuler(g);
}

int ChannelRackPanel::firstSamplerRow() const
{
    const auto& tracks = state_.tracks();
    const auto sampler = std::find_if(
        tracks.begin(), tracks.end(), [](const auto& track) { return track.sample.has_value(); });
    return sampler == tracks.end() ? -1 : static_cast<int>(sampler - tracks.begin());
}

juce::Rectangle<int> ChannelRackPanel::rulerBounds() const
{
    if (firstSamplerRow() < 0)
        return {};
    const auto height = tokens_.integer("metric.channelRack.rulerHeight");
    return channelArea().withY(channelArea().getY() - height).withHeight(height);
}

void ChannelRackPanel::paintRuler(juce::Graphics& g) const
{
    const auto row = firstSamplerRow();
    const auto band = rulerBounds();
    if (band.isEmpty())
        return;

    // The first step of each beat, numbered as the guide says them: 1, 5, 9, 13.
    g.setColour(tokens_.colour("color.text.tertiary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    for (int step = 0; step < stepsShown(row); step += 4)
    {
        const auto first = stepBounds(row, step);
        g.drawText(juce::String{step + 1},
                   first.withY(band.getY()).withHeight(band.getHeight()).withWidth(first.getWidth() * 4),
                   juce::Justification::centredLeft,
                   false);
    }
}

void ChannelRackPanel::paintEmpty(juce::Graphics& g) const
{
    g.setColour(tokens_.colour("color.text.tertiary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    g.drawText(tr("« + Sample », « + Instrument », ou glisse un sample ici"),
               channelArea(),
               juce::Justification::centred,
               false);
}

void ChannelRackPanel::paintChannels(juce::Graphics& g, juce::Rectangle<int> area) const
{
    const auto hairline = tokens_.integer("stroke.hairline");

    g.saveState();
    g.reduceClipRegion(area);

    TrackColours colours;
    colours.refresh(state_);

    for (std::size_t index = 0; index < state_.tracks().size(); ++index)
    {
        const auto& track = state_.tracks()[index];
        const auto row = channelBounds(static_cast<int>(index));
        if (row.getY() >= area.getBottom())
            break;
        if (row.getBottom() <= area.getY())
            continue;

        g.setColour(tokens_.colour("color.surface.panel"));
        g.fillRect(row);
        if (track.id == selection_.track())
        {
            g.setColour(tokens_.colour("color.state.selected"));
            g.fillRect(row);
        }

        // Its sound just changed: the row lit in the channel's colour, fading.
        const auto swapped = swap_.has_value() && swap_->track == track.id;
        const auto swapLevel =
            !swapped ? 0.0f
            : !FrameTicker::animates()
                ? 1.0f
                : 1.0f - static_cast<float>(
                             Glide{0.0, 1.0, swap_->startMs, tokens_.number("motion.duration.swap")}.at(
                                 FrameTicker::nowMs()));
        if (swapped)
        {
            g.setColour(tokens_.colour("color.track.fill." + juce::String{colours.ofTrack(track.id)})
                            .withMultipliedAlpha(tokens_.number("motion.swap.veil") * swapLevel));
            g.fillRect(row);
        }

        g.setColour(tokens_.colour("color.border.hairline"));
        g.fillRect(row.getX(), row.getBottom() - hairline, row.getWidth(), hairline);

        // The channel's colour, the one its blocks wear on the canvas and its
        // strip in the mixer. A sampler channel says so in the column of what
        // plays it ("Kick sec.wav"), not by a mark of its own.
        g.setColour(tokens_.colour("color.track.fill." + juce::String{colours.ofTrack(track.id)}));
        g.fillRect(row.getX(), row.getY(), tokens_.integer("space.xs"), row.getHeight() - hairline);

        paintControls(g, track, static_cast<int>(index));
        const auto content = partBounds(static_cast<int>(index), Part::steps);
        const auto name = partBounds(static_cast<int>(index), Part::name);

        g.setColour(tokens_.colour(track.muted ? "color.text.disabled" : "color.text.primary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
        g.drawText(juce::String::fromUTF8(track.name.c_str()), name, juce::Justification::centredLeft, true);

        // What plays the notes of this channel, where the steps used to be;
        // armed, what ● will record on it.
        if (track.id == live_.armedTrack())
        {
            g.setColour(tokens_.colour("color.accent.record"));
            g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
            g.drawText(tr(live_.monitoring() ? "● armé pour le micro, avec retour" : "● armé pour le micro"),
                       content,
                       juce::Justification::centredLeft,
                       true);
        }
        else if (track.sample.has_value() && stepsShown(static_cast<int>(index)) > 0)
        {
            paintSteps(g, track, static_cast<int>(index), colours);
        }
        else
        {
            // An instrument whose host stopped says so, and a click
            // on the row's name relaunches it.
            const auto stopped = stoppedInstrument(track);
            if (onItsWay(stopped))
                skeleton_.paintBar(
                    g, content.withSizeKeepingCentre(content.getWidth(), content.getHeight() / 2));
            g.setColour(tokens_.colour(stopped.empty() || onItsWay(stopped) ? "color.text.tertiary"
                                                                            : "color.accent.danger"));
            g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
            g.drawText(stopped.empty() ? instrumentName(track)
                                       : instrumentName(track) +
                                             juce::String::fromUTF8((" · " + stoppedLine(stopped)).c_str()),
                       content,
                       juce::Justification::centredLeft,
                       true);
        }

        // And the new sound said over its steps, which come back as it fades.
        if (swapped && track.sample.has_value())
        {
            g.setColour(tokens_.colour("color.surface.panel").withMultipliedAlpha(swapLevel));
            g.fillRect(content);
            g.setColour(tokens_.colour("color.text.primary").withMultipliedAlpha(swapLevel));
            g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
            g.drawText(instrumentName(track), content, juce::Justification::centredLeft, true);
        }

        // A name to accept, in grey, like a proposal: nothing is written
        // until it is clicked.
        if (const auto suggestion = suggestedName(track); !suggestion.empty())
        {
            g.setColour(tokens_.colour("color.note.ghost"));
            g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
            g.drawText(juce::String::fromUTF8(u8"→ ") + juce::String::fromUTF8(suggestion.c_str()),
                       suggestionBounds(static_cast<int>(index)),
                       juce::Justification::centredRight,
                       true);
        }
    }

    g.restoreState();
}

void ChannelRackPanel::paintControls(juce::Graphics& g, const domain::Track& track, int row) const
{
    const auto radius = static_cast<float>(tokens_.integer("radius.sm"));

    const auto chip = [&](Part part, const char* text, bool on)
    {
        const auto area = partBounds(row, part).toFloat();
        g.setColour(tokens_.colour(on ? "color.accent.primary" : "color.grid.beat"));
        g.fillRoundedRectangle(area, radius);
        g.setColour(tokens_.colour(on ? "color.accent.onPrimary" : "color.text.secondary"));
        g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.semibold"));
        g.drawText(text, area, juce::Justification::centred, false);
    };
    chip(Part::mute, "M", track.muted);
    chip(Part::solo, "S", track.soloed);

    // Volume and pan, a thin groove each with a thumb at the value: the
    // volume filled from the left, the pan from the middle.
    // The eye goes to the steps; the thumb is in the accent while it turns.
    const auto thumb = tokens_.number("metric.slider.thumb");
    const auto line = tokens_.number("stroke.hairline");
    const auto bar = [&](Part part, double from, double to)
    {
        if (partBounds(row, part).isEmpty())
            return; // given way to the steps
        const auto area = partBounds(row, part).toFloat().reduced(thumb * 0.5f, 0.0f);
        const auto groove =
            area.withSizeKeepingCentre(area.getWidth(), tokens_.number("metric.track.faderHeight"));
        const auto at = [&groove](double value)
        { return groove.getX() + groove.getWidth() * static_cast<float>(value); };
        g.setColour(tokens_.colour("color.border.strong"));
        g.fillRoundedRectangle(groove, radius);
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.fillRect(groove.withLeft(at(std::min(from, to))).withRight(at(std::max(from, to))));

        const auto knob = juce::Rectangle<float>{thumb, thumb}.withCentre({at(to), groove.getCentreY()});
        const auto turning =
            turn_.has_value() && turn_->track == track.id && turn_->pan == (part == Part::pan);
        g.setColour(tokens_.colour("color.surface.raised"));
        g.fillEllipse(knob);
        g.setColour(tokens_.colour(turning ? "color.accent.primary" : "color.text.tertiary"));
        g.drawEllipse(knob.reduced(line * 0.5f),
                      tokens_.number(turning ? "stroke.focus" : "stroke.hairline"));
    };
    bar(Part::volume, 0.0, volumeScale::proportion(track.volumeDb));
    bar(Part::pan,
        0.5,
        (track.pan - domain::ProjectState::minPan) /
            (domain::ProjectState::maxPan - domain::ProjectState::minPan));

    // Its insert, by number, as FL.
    const auto output = juce::String::fromUTF8(inserts::label(state_, track.output).c_str());
    g.setColour(tokens_.colour("color.text.tertiary"));
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
    g.drawText(juce::String::fromUTF8(u8"→ ") + output,
               partBounds(row, Part::output),
               juce::Justification::centredLeft,
               true);
}

void ChannelRackPanel::paintSteps(juce::Graphics& g,
                                  const domain::Track& track,
                                  int row,
                                  const TrackColours& colours) const
{
    const auto lit = tokens_.colour("color.track.fill." + juce::String{colours.ofTrack(track.id)});
    const auto gap = tokens_.integer("stroke.hairline");

    for (int step = 0; step < stepsShown(row); ++step)
    {
        auto on = stepLit(track, step);
        if (stroke_.has_value() && stroke_->track == track.id &&
            std::find(stroke_->steps.begin(), stroke_->steps.end(), step) != stroke_->steps.end())
            on = !stroke_->erase;
        // Every other beat a shade darker, as FL groups its steps by four; the grid's two greys, which
        // the row never wears (in the light theme a step off was white on a white row).
        g.setColour(on ? lit : tokens_.colour((step / 4) % 2 == 0 ? "color.grid.beat" : "color.grid.bar"));
        g.fillRect(stepBounds(row, step).reduced(gap, 0));
    }
}

// --- editing ------------------------------------------------------------------

void ChannelRackPanel::mouseDown(const juce::MouseEvent& event)
{
    // The middle button drags the list, as it drags every view.
    middleDragging_ = event.mods.isMiddleButtonDown();
    if (middleDragging_)
    {
        dragFrom_ = scroll_;
        return;
    }

    const auto row = rowAtY(event.getPosition().getY());
    if (row < 0)
        return;

    const auto& rowTrack = state_.tracks()[static_cast<std::size_t>(row)];
    const auto at = event.getPosition();

    // The channel clicked is what the Proof panel acts on.
    proof::Focus chosen;
    chosen.kind = proof::Focus::Kind::channel;
    chosen.track = rowTrack.id;
    if (const auto* shown = patternEditing::current(state_, selection_); shown != nullptr)
        chosen.pattern = shown->id; // the rack shows that pattern's steps
    proof_.setFocus(chosen);

    // The steps: the right button clears, the left lights or clears what it
    // lands on; the stroke is written at the release.
    for (int step = 0; step < stepsShown(row); ++step)
    {
        if (!stepBounds(row, step).contains(at))
            continue;
        const auto* pattern = patternEditing::current(state_, selection_);
        if (pattern == nullptr)
            return;
        selection_.selectTrack(rowTrack.id);
        stroke_ = StepStroke{rowTrack.id,
                             pattern->id,
                             event.mods.isRightButtonDown() || stepLit(rowTrack, step),
                             step,
                             {step}};
        repaint();
        return;
    }

    if (event.mods.isRightButtonDown())
    {
        showChannelMenu(row);
        return;
    }

    if (partBounds(row, Part::mute).contains(at))
    {
        static_cast<void>(
            bus_.execute(std::make_unique<domain::SetTrackMuted>(rowTrack.id, !rowTrack.muted)));
        return;
    }
    if (partBounds(row, Part::solo).contains(at))
    {
        static_cast<void>(
            bus_.execute(std::make_unique<domain::SetTrackSolo>(rowTrack.id, !rowTrack.soloed)));
        return;
    }
    const auto onPan = partBounds(row, Part::pan).contains(at);
    if (onPan || partBounds(row, Part::volume).contains(at))
    {
        constexpr auto panRange = domain::ProjectState::maxPan - domain::ProjectState::minPan;
        turn_ = Turn{rowTrack.id,
                     onPan,
                     onPan ? (rowTrack.pan - domain::ProjectState::minPan) / panRange
                           : volumeScale::proportion(rowTrack.volumeDb),
                     bus_.beginGesture(onPan ? tr("panoramique") : tr("fader")),
                     event.position};
        repaint(); // the thumb under the hand turns to the accent at the press, as at the release
        return;
    }
    if (partBounds(row, Part::output).contains(at))
    {
        chooseOutput(row);
        return;
    }
    if (partBounds(row, Part::name).contains(at))
    {
        selection_.showNotes(rowTrack.id);
        openInstrument(rowTrack);
        repaint();
        return;
    }

    // The grey name, accepted: one track.rename, one Ctrl+Z.
    const auto& track = state_.tracks()[static_cast<std::size_t>(row)];
    if (const auto suggestion = suggestedName(track);
        !suggestion.empty() && suggestionBounds(row).contains(event.getPosition()))
    {
        static_cast<void>(bus_.execute(std::make_unique<domain::RenameTrack>(track.id, suggestion)));
        return;
    }

    // The instrument's own name, where a sampler channel shows its steps:
    // a click opens its window too.
    if (!track.sample.has_value() && partBounds(row, Part::steps).contains(at))
    {
        selection_.showNotes(track.id);
        openInstrument(track);
        repaint();
        return;
    }

    // Selecting is not an edit and writes no command: the canvas follows,
    // and shows the channel's notes.
    selection_.showNotes(state_.tracks()[static_cast<std::size_t>(row)].id);
    repaint();
}

void ChannelRackPanel::mouseMove(const juce::MouseEvent& event)
{
    // Over a knob, Proof's ↕: it turns by dragging (DawLookAndFeel::getMouseCursorFor draws it).
    const auto row = rowAtY(event.getPosition().getY());
    const auto onKnob = row >= 0 && (partBounds(row, Part::volume).contains(event.getPosition()) ||
                                     partBounds(row, Part::pan).contains(event.getPosition()));
    setMouseCursor(onKnob ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
}

void ChannelRackPanel::mouseDrag(const juce::MouseEvent& event)
{
    if (middleDragging_)
    {
        scrollTo(dragFrom_ - event.getDistanceFromDragStartY());
        return;
    }

    // To the right the bar follows the hand along it; up turns it up too, the
    // whole range over four rows of travel; Ctrl, finely.
    if (turn_.has_value())
    {
        const auto moved = event.position - turn_->last;
        turn_->last = event.position;
        turn_->level =
            knobTurn::turned(turn_->level,
                             static_cast<double>(moved.x),
                             static_cast<double>(moved.y),
                             static_cast<double>(tokens_.integer("metric.channelRack.knobWidth")),
                             static_cast<double>(4 * tokens_.integer("metric.channelRack.rowHeight")),
                             event.mods.isCtrlDown());
        domain::ExecuteOptions options{};
        options.gesture = turn_->gesture;
        if (turn_->pan)
        {
            const auto pan = domain::ProjectState::minPan +
                             turn_->level * (domain::ProjectState::maxPan - domain::ProjectState::minPan);
            static_cast<void>(
                bus_.execute(std::make_unique<domain::SetTrackPan>(turn_->track, pan), options));
        }
        else
        {
            static_cast<void>(bus_.execute(
                std::make_unique<domain::SetTrackVolume>(turn_->track, volumeScale::dbAt(turn_->level)),
                options));
        }
        // Drawn at the next frame, without waiting for the project's news.
        repaint();
        return;
    }

    if (!stroke_.has_value())
        return;
    const auto& tracks = state_.tracks();
    const auto found =
        std::find_if(tracks.begin(),
                     tracks.end(),
                     [this](const domain::Track& track) { return track.id == stroke_->track; });
    const auto row = static_cast<int>(found - tracks.begin());
    const auto first = stepBounds(row, 0);
    if (found == tracks.end() || first.isEmpty())
        return;
    const auto under =
        std::clamp((event.getPosition().getX() - first.getX()) / first.getWidth(), 0, stepsShown(row) - 1);
    for (const auto step : stepBrush::crossed(
             stroke_->last * stepBeats, under * stepBeats, stepBeats, stepsShown(row) * stepBeats))
    {
        if (std::find(stroke_->steps.begin(), stroke_->steps.end(), step) == stroke_->steps.end())
            stroke_->steps.push_back(step);
    }
    stroke_->last = under;
    repaint();
}

void ChannelRackPanel::mouseUp(const juce::MouseEvent& event)
{
    juce::ignoreUnused(event);
    if (turn_.has_value())
    {
        static_cast<void>(bus_.endGesture(turn_->gesture));
        turn_.reset();
        repaint(); // the thumb leaves the accent
    }
    commitSteps();
}

void ChannelRackPanel::commitSteps()
{
    if (!stroke_.has_value())
        return;
    const auto stroke = std::move(*stroke_);
    stroke_.reset();
    repaint();

    const auto* pattern = state_.findPattern(stroke.pattern);
    const auto* track = state_.findTrack(stroke.track);
    if (pattern == nullptr || track == nullptr)
        return;
    const auto* clip = pattern->findClipForTrack(stroke.track);
    const auto inStroke = [&stroke](int step)
    { return std::find(stroke.steps.begin(), stroke.steps.end(), step) != stroke.steps.end(); };

    // The notes the canvas's brush writes, through the same commands: one
    // entry for the stroke.
    std::vector<std::unique_ptr<domain::Command>> commands;
    if (stroke.erase)
    {
        if (clip == nullptr)
            return;
        for (const auto& note : clip->notes)
        {
            if (inStroke(static_cast<int>(std::floor(note.startBeats / stepBeats + 1e-9))))
                commands.push_back(std::make_unique<domain::RemoveNote>(clip->id, note.id));
        }
    }
    else
    {
        auto clipId = clip != nullptr ? clip->id : domain::ClipId{};
        if (clip == nullptr)
        {
            auto opened = patternEditing::rowFor(state_, stroke.pattern, stroke.track);
            clipId = opened.clipId;
            commands = std::move(opened.opening);
        }
        for (const auto step : stroke.steps)
        {
            if (stepLit(*track, step))
                continue;
            domain::Note note{};
            note.id = domain::NoteId::generate();
            note.pitch = track->channelPitch;
            note.velocity = stepVelocity;
            note.startBeats = step * stepBeats;
            note.lengthBeats = stepBeats;
            commands.push_back(std::make_unique<domain::AddNote>(clipId, note));
        }
    }
    if (commands.empty())
        return;

    patternFit::fitLengths(state_, commands);
    domain::GroupOptions group{};
    group.label = stroke.erase ? tr("effacer des pas") : tr("peindre des pas");
    static_cast<void>(bus_.executeGroup(std::move(commands), group));
}

void ChannelRackPanel::chooseOutput(int row)
{
    // Its insert (as FL): the master, an insert by number,
    // or a new one named after the channel, made and chosen in one gesture.
    constexpr int newInsertItem = 1;
    constexpr int masterItem = 2;
    const auto& track = state_.tracks()[static_cast<std::size_t>(row)];
    juce::PopupMenu menu;
    menu.addItem(masterItem, "Master", true, track.output.isNil());
    for (std::size_t index = 0; index < state_.buses().size(); ++index)
    {
        const auto& bus = state_.buses()[index];
        menu.addItem(static_cast<int>(index) + masterItem + 1,
                     juce::String::fromUTF8(inserts::label(state_, bus.id).c_str()),
                     true,
                     bus.id == track.output);
    }
    menu.addSeparator();
    menu.addItem(newInsertItem, tr("Nouvel insert"), state_.buses().size() < domain::ProjectState::maxBuses);

    juce::Component::SafePointer<ChannelRackPanel> safe{this};
    const auto trackId = track.id;
    const auto name = track.name;
    menu.showMenuAsync(
        juce::PopupMenu::Options{}.withTargetScreenArea(localAreaToGlobal(partBounds(row, Part::output))),
        [safe, trackId, name](int chosen)
        {
            if (safe == nullptr || chosen <= 0)
                return;
            if (chosen == newInsertItem)
            {
                const auto insert = domain::TrackId::generate();
                std::vector<std::unique_ptr<domain::Command>> commands;
                commands.push_back(std::make_unique<domain::AddBus>(insert, name));
                commands.push_back(std::make_unique<domain::SetTrackOutput>(trackId, insert));
                domain::GroupOptions group{};
                group.label = tr("nouvel insert");
                static_cast<void>(safe->bus_.executeGroup(std::move(commands), group));
                return;
            }
            const auto rank = static_cast<std::size_t>(chosen - masterItem - 1);
            const auto output = chosen == masterItem || rank >= safe->state_.buses().size()
                                    ? domain::TrackId{}
                                    : safe->state_.buses()[rank].id;
            // A loop is refused by the domain: nothing changes.
            static_cast<void>(safe->bus_.execute(std::make_unique<domain::SetTrackOutput>(trackId, output)));
        });
}

std::string ChannelRackPanel::stoppedInstrument(const domain::Track& track) const
{
    for (const auto& plugin : track.plugins)
        if (plugins_.isInstrument(plugin.ref))
            return plugins_.stopped(plugin.id);
    return {};
}

void ChannelRackPanel::openInstrument(const domain::Track& track)
{
    // The instrument that plays, the one its row names; a sampler and the
    // built-in synth have no window of their own. Stopped, it is relaunched.
    for (const auto& plugin : track.plugins)
    {
        if (plugins_.isInstrument(plugin.ref))
        {
            if (!plugins_.stopped(plugin.id).empty())
            {
                plugins_.relaunch(plugin.id);
                return;
            }
            // Beside its row.
            const auto& tracks = state_.tracks();
            const auto found =
                std::find_if(tracks.begin(),
                             tracks.end(),
                             [&track](const domain::Track& each) { return each.id == track.id; });
            if (found == tracks.end())
            {
                plugins_.openEditor(plugin.id);
                return;
            }
            const auto area =
                localAreaToGlobal(partBounds(static_cast<int>(found - tracks.begin()), Part::name));
            plugins_.openEditorNear(plugin.id, {area.getX(), area.getY(), area.getWidth(), area.getHeight()});
            return;
        }
    }
}

void ChannelRackPanel::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    // Ctrl zooms everywhere else; a list has nothing to zoom, so it lets the
    // wheel go on to what holds it.
    if (event.mods.isCtrlDown() || event.mods.isCommandDown() || event.mods.isAltDown() ||
        wheel.deltaY == 0.0f)
    {
        Component::mouseWheelMove(event, wheel);
        return;
    }
    scrollTo(listScroll::wheeled(scroll_,
                                 static_cast<double>(wheel.deltaY),
                                 tokens_.integer("metric.channelRack.rowHeight"),
                                 contentHeight(),
                                 channelArea().getHeight()));
}

bool ChannelRackPanel::keyPressed(const juce::KeyPress& key)
{
    if ((key.getKeyCode() != 'F' && key.getKeyCode() != 'f') || key.getModifiers().isAnyModifierKeyDown())
        return false;
    return frameChannel(selection_.track());
}

bool ChannelRackPanel::frameChannel(domain::TrackId id)
{
    const auto& tracks = state_.tracks();
    for (std::size_t index = 0; index < tracks.size(); ++index)
    {
        if (tracks[index].id != id)
            continue;
        const auto rowHeight = tokens_.integer("metric.channelRack.rowHeight");
        const auto top = static_cast<int>(index) * rowHeight;
        scrollTo(
            listScroll::framed(scroll_, top, top + rowHeight, contentHeight(), channelArea().getHeight()));
        return true;
    }
    return false;
}

juce::String ChannelRackPanel::getTooltip()
{
    const auto at = getMouseXYRelative();
    const auto row = rowAtY(at.getY());
    if (row < 0)
        return {};
    const auto& track = state_.tracks()[static_cast<std::size_t>(row)];
    const auto words = [](const std::string& text) { return juce::String::fromUTF8(text.c_str()); };

    if (partBounds(row, Part::mute).contains(at))
        return tr(track.muted ? "Rendre le son du canal" : "Couper le son du canal");
    if (partBounds(row, Part::solo).contains(at))
        return tr(track.soloed ? "Ne plus écouter ce canal seul" : "Écouter ce canal seul");
    if (partBounds(row, Part::volume).contains(at))
        return tr("Volume : {1} dB · double-clic : 0 dB", words(domain::written(track.volumeDb, 1)));
    if (partBounds(row, Part::pan).contains(at))
        return tr("Panoramique : {1} · double-clic : centre", words(domain::panWord(track.pan)));
    if (partBounds(row, Part::output).contains(at))
        return tr("Sortie : {1}", words(inserts::label(state_, track.output)));
    if (partBounds(row, Part::name).contains(at))
        return tr(track.sample.has_value() ? "{1} · double-clic : la page du sample"
                                           : "{1} · double-clic : renommer",
                  words(track.name));
    return {};
}

void ChannelRackPanel::mouseDoubleClick(const juce::MouseEvent& event)
{
    const auto row = rowAtY(event.getPosition().getY());
    if (row < 0)
        return;
    const auto at = event.getPosition();
    const auto& track = state_.tracks()[static_cast<std::size_t>(row)];

    // A double-click puts the volume or the pan back, as on the mixer.
    if (partBounds(row, Part::volume).contains(at))
    {
        static_cast<void>(bus_.execute(std::make_unique<domain::SetTrackVolume>(track.id, 0.0)));
        return;
    }
    if (partBounds(row, Part::pan).contains(at))
    {
        static_cast<void>(bus_.execute(std::make_unique<domain::SetTrackPan>(track.id, 0.0)));
        return;
    }
    for (const auto part : {Part::mute, Part::solo, Part::output})
    {
        if (partBounds(row, part).contains(at))
            return;
    }
    if (!stepBounds(row, 0).isEmpty() && partBounds(row, Part::steps).contains(at))
        return;
    // A sampler channel opens the page of its sample; renaming it is in
    // its menu (right-click), as for any channel.
    if (track.sample.has_value())
    {
        samples_.openPage({track.id, {}});
        return;
    }
    renameChannel(row);
}

void ChannelRackPanel::showChannelMenu(int row)
{
    juce::PopupMenu menu;
    menu.addItem(renameItem, tr("Renommer…"));
    menu.addItem(removeItem, tr("Retirer le canal"));
    menu.addSeparator();
    const auto trackId = state_.tracks()[static_cast<std::size_t>(row)].id;
    const auto armed = live_.armedTrack() == trackId;
    menu.addItem(armItem, armed ? tr("Désarmer") : tr("Armer pour le micro"));
    menu.addItem(monitorItem, tr("Retour pendant la prise"), true, live_.monitoring());
    // « Remplacer ce son »: its card in the Proof panel.
    if (state_.tracks()[static_cast<std::size_t>(row)].sample.has_value())
    {
        menu.addSeparator();
        menu.addItem(replaceItem, tr("Remplacer ce son"));
    }

    juce::Component::SafePointer<ChannelRackPanel> safe{this};
    menu.showMenuAsync(
        juce::PopupMenu::Options{}.withTargetComponent(this).withMousePosition(),
        [safe, trackId](int chosen)
        {
            if (safe == nullptr)
                return;

            const auto& tracks = safe->state_.tracks();
            const auto found =
                std::find_if(tracks.begin(),
                             tracks.end(),
                             [trackId](const domain::Track& track) { return track.id == trackId; });
            if (found == tracks.end())
                return;

            if (chosen == renameItem)
                safe->renameChannel(static_cast<int>(found - tracks.begin()));
            else if (chosen == removeItem)
                static_cast<void>(laneEditing::removeTrack(safe->bus_, safe->state_, trackId));
            else if (chosen == armItem)
                safe->live_.setArmedTrack(safe->live_.armedTrack() == trackId ? domain::TrackId{} : trackId);
            else if (chosen == monitorItem)
                safe->live_.setMonitoring(!safe->live_.monitoring());
            else if (chosen == replaceItem)
            {
                proof::Focus focus;
                focus.kind = proof::Focus::Kind::channel;
                focus.track = trackId;
                if (const auto* shown = patternEditing::current(safe->state_, safe->selection_);
                    shown != nullptr)
                    focus.pattern = shown->id;
                safe->proof_.setFocus(focus);
                safe->proof_.ask(proof::Action::replace);
            }
            safe->repaint();
        });
}

void ChannelRackPanel::renameChannel(int row)
{
    if (row < 0 || row >= static_cast<int>(state_.tracks().size()))
        return;

    const auto& track = state_.tracks()[static_cast<std::size_t>(row)];
    auto* window = new juce::AlertWindow(tr("Renommer le canal"), {}, juce::MessageBoxIconType::NoIcon, this);
    window->addTextEditor("name", juce::String::fromUTF8(track.name.c_str()));
    window->addButton(tr("Renommer"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton(tr("Annuler"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

    juce::Component::SafePointer<ChannelRackPanel> safe{this};
    const auto trackId = track.id;
    dialogs::show(window,
                  this,
                  [safe, window, trackId](int result)
                  {
                      if (safe == nullptr || result != 1)
                          return;

                      const auto name = window->getTextEditorContents("name").trim();
                      if (name.isNotEmpty())
                          static_cast<void>(safe->bus_.execute(
                              std::make_unique<domain::RenameTrack>(trackId, name.toStdString())));
                  });
}

void ChannelRackPanel::chooseSample()
{
    auto folders = samples_.folders();
    const auto start =
        folders.empty() ? juce::File::getSpecialLocation(juce::File::userMusicDirectory) : folders.front();
    chooser_ = std::make_unique<juce::FileChooser>(
        tr("Choisir un sample"), start, "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");

    juce::Component::SafePointer<ChannelRackPanel> safe{this};
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe](const juce::FileChooser& chooser)
                          {
                              if (safe != nullptr && chooser.getResult().existsAsFile())
                                  safe->dropSample(chooser.getResult(), safe->getHeight());
                          });
}

void ChannelRackPanel::showInstrumentMenu()
{
    // Instruments only: an effect as the first thing of a channel would play
    // no note at all.
    std::vector<domain::PluginRef> instruments;
    for (const auto& ref : plugins_.available())
    {
        if (plugins_.isInstrument(ref))
            instruments.push_back(ref);
    }
    std::sort(instruments.begin(),
              instruments.end(),
              [](const domain::PluginRef& lhs, const domain::PluginRef& rhs)
              { return juce::String(lhs.name).compareIgnoreCase(juce::String(rhs.name)) < 0; });

    juce::PopupMenu menu;
    menu.setLookAndFeel(&lookAndFeel_);
    // The instruments of Proof first: there without any plugin installed.
    menu.addItem(pianoItem, "Piano");
    menu.addItem(builtInSynthItem, tr("Synthé intégré (4OSC)"));
    menu.addSeparator();
    for (std::size_t index = 0; index < instruments.size(); ++index)
    {
        const auto& ref = instruments[index];
        menu.addItem(firstPluginItem + static_cast<int>(index),
                     juce::String::fromUTF8(ref.name.c_str()) + "  (" + juce::String(ref.format) + ")");
    }
    if (instruments.empty())
        menu.addItem(-1, tr("Aucun instrument installé trouvé"), false, false);
    menu.addSeparator();
    menu.addItem(rescanItem, tr("Rechercher les plugins installés"));

    juce::Component::SafePointer<ChannelRackPanel> safe{this};
    menu.showMenuAsync(juce::PopupMenu::Options{}.withTargetComponent(addInstrument_),
                       [safe, instruments](int chosen)
                       {
                           if (safe == nullptr)
                               return;
                           if (chosen == rescanItem)
                               safe->plugins_.rescan();
                           else if (chosen == pianoItem)
                               safe->addInstrument(newProject::pianoInstance().ref);
                           else if (chosen == builtInSynthItem)
                               safe->addInstrument(std::nullopt);
                           else if (chosen >= firstPluginItem &&
                                    chosen < firstPluginItem + static_cast<int>(instruments.size()))
                               safe->addInstrument(
                                   instruments[static_cast<std::size_t>(chosen - firstPluginItem)]);
                       });
}

void ChannelRackPanel::addAudioChannel()
{
    // Named after what it is for; armed at once, so that the next ● records
    // the microphone on it.
    const auto trackId = domain::TrackId::generate();
    std::vector<std::unique_ptr<domain::Command>> commands;
    commands.push_back(
        std::make_unique<domain::AddTrack>(trackId, tr("Voix"), 0.0, domain::TrackId::generate()));
    domain::GroupOptions group{};
    group.label = tr("canal audio : Voix");
    if (!bus_.executeGroup(std::move(commands), group).ok())
        return;
    selection_.selectTrack(trackId);
    live_.setArmedTrack(trackId);
    repaint();
}

void ChannelRackPanel::addInstrument(const std::optional<domain::PluginRef>& ref)
{
    // A channel and what plays on it: one thing the user did, one Ctrl+Z.
    const auto trackId = domain::TrackId::generate();
    std::vector<std::unique_ptr<domain::Command>> commands;
    commands.push_back(std::make_unique<domain::AddTrack>(
        trackId, ref.has_value() ? ref->name : std::string{"Synth"}, 0.0, domain::TrackId::generate()));

    if (ref.has_value())
    {
        // The identifier is generated here and travels in the payload: a
        // replay has to rebuild this instance, not another one.
        domain::PluginInstance instance{};
        instance.id = domain::PluginId::generate();
        instance.ref = *ref;
        commands.push_back(std::make_unique<domain::InsertPlugin>(trackId, instance, 0));
    }

    domain::GroupOptions group{};
    group.label = tr("canal instrument : {1}", (ref.has_value() ? ref->name : tr("synthé intégré")));
    if (bus_.executeGroup(std::move(commands), group).ok())
        selection_.selectTrack(trackId);
}

// --- dropping samples ---------------------------------------------------------

void ChannelRackPanel::dropSample(const juce::File& file, int y)
{
    auto sample = samples_.import(file);
    if (!sample)
        return;

    // On a channel: that channel plays the sample from now on.
    if (const auto row = rowAtY(y); row >= 0)
    {
        const auto& track = state_.tracks()[static_cast<std::size_t>(row)];
        static_cast<void>(
            bus_.executeGroup(newProject::sampleOn(track, sample.value()),
                              domain::GroupOptions{tr("canal sampler : {1}", sample.value().name)}));
        selection_.selectTrack(track.id);
        return;
    }

    // Below the channels: a new one, named after the sample. Two commands, one
    // thing the user did, one Ctrl+Z.
    const auto trackId = domain::TrackId::generate();
    std::vector<std::unique_ptr<domain::Command>> commands;
    commands.push_back(std::make_unique<domain::AddTrack>(
        trackId, samples_.titleOf(file).toStdString(), 0.0, domain::TrackId::generate()));
    commands.push_back(std::make_unique<domain::SetTrackSample>(trackId, sample.value()));

    domain::GroupOptions group{};
    group.label = tr("canal sampler : {1}", sample.value().name);

    if (bus_.executeGroup(std::move(commands), group).ok())
        selection_.selectTrack(trackId);
}

bool ChannelRackPanel::isInterestedInDragSource(const SourceDetails& details)
{
    if (const auto ref = EffectPickerView::fromDrag(details.description); ref.has_value())
        return plugins_.isInstrument(*ref);
    return details.description.toString().startsWith("sample:");
}

void ChannelRackPanel::itemDropped(const SourceDetails& details)
{
    // An instrument from the browser: a channel that plays it, as « + Instrument » does.
    if (const auto ref = EffectPickerView::fromDrag(details.description); ref.has_value())
    {
        if (plugins_.isInstrument(*ref))
            addInstrument(ref);
        return;
    }
    const auto description = details.description.toString();
    if (description.startsWith("sample:"))
        dropSample(juce::File{description.fromFirstOccurrenceOf("sample:", false, false)},
                   details.localPosition.y);
}

bool ChannelRackPanel::isInterestedInFileDrag(const juce::StringArray& files)
{
    return std::any_of(files.begin(),
                       files.end(),
                       [](const juce::String& path) { return SampleHost::isSampleFile(juce::File{path}); });
}

void ChannelRackPanel::filesDropped(const juce::StringArray& files, int x, int y)
{
    juce::ignoreUnused(x);
    for (const auto& path : files)
    {
        if (SampleHost::isSampleFile(juce::File{path}))
        {
            dropSample(juce::File{path}, y);
            return;
        }
    }
}

} // namespace daw::ui
