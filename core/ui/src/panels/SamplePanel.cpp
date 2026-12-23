// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/SamplePanel.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/SetTrackVolume.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/direction/Direction.h"
#include "daw/domain/kit/Choice.h"
#include "daw/ui/FrenchSlider.h"
#include "daw/ui/Skeleton.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace daw::ui
{

namespace sample = domain::sample;
using sample::SampleEdit;

namespace
{

juce::String utf8(const std::string& text)
{
    return juce::String::fromUTF8(text.c_str());
}

// « 2,41 » : a number said the French way.
juce::String decimal(double value, int places)
{
    return utf8(domain::written(value, places));
}

constexpr double tinySeconds = 1.0e-6;

} // namespace

// A value dragged or turned by the wheel: Ctrl turns it by an octave when it
// is a count of semitones.
class SamplePanel::Steps final : public juce::Slider
{
public:
    int octave{0};

    // A notch is a step, Ctrl an octave: JUCE moves 15 % of the range, which
    // snapped to the step is two semitones, or seven cents, a notch.
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override
    {
        if (wheel.deltaY == 0.0f || !isEnabled())
            return juce::Slider::mouseWheelMove(event, wheel);
        const auto step = octave > 0 && event.mods.isCtrlDown() ? static_cast<double>(octave) : getInterval();
        const auto up = (wheel.deltaY > 0.0f) != wheel.isReversed;
        setValue(getValue() + (up ? step : -step), juce::sendNotificationSync);
    }
};

// The whole file, the part kept in colour, its four handles: the start, the
// end, and a fade at each side of the part kept. A handle dragged moves on the
// screen only, and is written when it is let go.
class SamplePanel::Wave final : public juce::Component
{
public:
    explicit Wave(SamplePanel& owner)
        : owner_(owner)
    {
    }

    enum class Grab
    {
        none,
        start,
        end,
        leftFade, // the fade at the start of the part kept in the file: the fade in, unless reversed
        rightFade
    };

    [[nodiscard]] juce::Point<int> where(Grab grab) const
    {
        const auto shown = this->shown();
        const auto file = fileSeconds();
        const auto start = shown.startSeconds;
        const auto end = shown.endSeconds > 0.0 ? shown.endSeconds : file;
        const auto left = shown.reverse ? shown.fadeOutSeconds : shown.fadeInSeconds;
        const auto right = shown.reverse ? shown.fadeInSeconds : shown.fadeOutSeconds;
        const auto top = owner_.tokens_.integer("metric.sample.fadeHandle");
        switch (grab)
        {
        case Grab::start:
            return {xOf(start), getHeight() / 2};
        case Grab::end:
            return {xOf(end), getHeight() / 2};
        case Grab::leftFade:
            return {xOf(start + left), top};
        case Grab::rightFade:
            return {xOf(end - right), top};
        case Grab::none:
        default:
            return {};
        }
    }

    void paint(juce::Graphics& g) override
    {
        const auto& tokens = owner_.tokens_;
        g.fillAll(tokens.colour("color.surface.sunken"));
        const auto* sampleRef = owner_.sample();
        if (sampleRef == nullptr)
            return;
        const auto shown = this->shown();
        const auto file = fileSeconds();
        const auto start = shown.startSeconds;
        const auto end = shown.endSeconds > 0.0 ? shown.endSeconds : file;
        const auto from = xOf(start);
        const auto to = xOf(end);

        // Nothing yet the first time: the sample is measured on another thread.
        if (const auto peaks = owner_.samples_.waveform(*sampleRef); peaks != nullptr && span() > 0)
        {
            const auto columns = peaks->columns(0.0, file, span());
            const auto middle = static_cast<float>(getHeight()) / 2.0f;
            for (int x = inset(); x < inset() + span(); ++x)
            {
                const auto& column = columns[static_cast<std::size_t>(x - inset())];
                g.setColour(
                    tokens.colour(x >= from && x < to ? "color.accent.primary" : "color.text.disabled"));
                g.drawVerticalLine(
                    x, middle - column.maximum * middle, middle - column.minimum * middle + 1.0f);
            }
        }
        else if (span() > 0)
        {
            // Measured on another thread: where it will be drawn.
            const auto height = static_cast<float>(getHeight());
            Skeleton::paintAtRest(
                g,
                tokens,
                {static_cast<float>(inset()), height / 4.0f, static_cast<float>(span()), height / 2.0f});
        }

        // The fades, as the square of a line the render applies.
        const auto left = shown.reverse ? shown.fadeOutSeconds : shown.fadeInSeconds;
        const auto right = shown.reverse ? shown.fadeInSeconds : shown.fadeOutSeconds;
        const auto top = static_cast<float>(tokens.integer("metric.sample.fadeHandle"));
        const auto bottom = static_cast<float>(getHeight());
        juce::Path curve;
        constexpr int steps = 24;
        for (int step = 0; step <= steps; ++step)
        {
            const auto fraction = static_cast<double>(step) / steps;
            const auto x = static_cast<float>(xOf(start + fraction * left));
            const auto y = bottom - (bottom - top) * static_cast<float>(fraction * fraction);
            step == 0 ? curve.startNewSubPath(x, y) : curve.lineTo(x, y);
        }
        for (int step = 0; step <= steps; ++step)
        {
            const auto fraction = 1.0 - static_cast<double>(step) / steps;
            const auto x = static_cast<float>(xOf(end - fraction * right));
            curve.lineTo(x, bottom - (bottom - top) * static_cast<float>(fraction * fraction));
        }
        const auto stroke = static_cast<float>(tokens.integer("stroke.focus"));
        g.setColour(tokens.colour("color.text.secondary"));
        g.strokePath(curve, juce::PathStrokeType{static_cast<float>(tokens.integer("stroke.hairline"))});

        g.setColour(tokens.colour("color.accent.primary"));
        g.fillRect(juce::Rectangle<float>{static_cast<float>(from), 0.0f, stroke, bottom});
        g.fillRect(juce::Rectangle<float>{static_cast<float>(to) - stroke, 0.0f, stroke, bottom});
        const auto side = static_cast<float>(tokens.integer("metric.sample.fadeHandle"));
        for (const auto grab : {Grab::leftFade, Grab::rightFade})
        {
            const auto point = where(grab).toFloat();
            g.fillRect(juce::Rectangle<float>{side, side}.withCentre(point));
        }
    }

    void mouseDown(const juce::MouseEvent& event) override
    {
        grab_ = Grab::none;
        // A file shorter than the 5 ms kept has nothing to cut, and its bounds would cross.
        if (owner_.sample() == nullptr || fileSeconds() < sample::shortestKeptSeconds)
            return;
        const auto reach = owner_.tokens_.integer("metric.sample.grab");
        const auto fadeBand = 2 * owner_.tokens_.integer("metric.sample.fadeHandle");
        auto nearest = reach + 1;
        // The fades are taken by the top of the waveform, the cuts anywhere else.
        const auto choices = event.y < fadeBand ? std::array{Grab::leftFade, Grab::rightFade}
                                                : std::array{Grab::start, Grab::end};
        for (const auto grab : choices)
        {
            const auto distance = std::abs(where(grab).x - event.x);
            if (distance < nearest)
            {
                nearest = distance;
                grab_ = grab;
            }
        }
        if (grab_ != Grab::none)
            dragged_ = owner_.edit();
    }

    void mouseDrag(const juce::MouseEvent& event) override
    {
        if (grab_ == Grab::none || !dragged_.has_value())
            return;
        const auto file = fileSeconds();
        const auto at = std::clamp(secondsOf(event.x), 0.0, file);
        auto& edit = *dragged_;
        const auto end = edit.endSeconds > 0.0 ? edit.endSeconds : file;
        auto& left = edit.reverse ? edit.fadeOutSeconds : edit.fadeInSeconds;
        auto& right = edit.reverse ? edit.fadeInSeconds : edit.fadeOutSeconds;
        switch (grab_)
        {
        case Grab::start:
            edit.startSeconds = std::clamp(at, 0.0, end - sample::shortestKeptSeconds);
            break;
        case Grab::end:
        {
            const auto moved = std::clamp(at, edit.startSeconds + sample::shortestKeptSeconds, file);
            // To the end of the file is no end at all: the edit stays neutral.
            edit.endSeconds = moved >= file - tinySeconds ? 0.0 : moved;
            break;
        }
        case Grab::leftFade:
            left = std::clamp(at - edit.startSeconds, 0.0, std::max(0.0, end - edit.startSeconds - right));
            break;
        case Grab::rightFade:
            right = std::clamp(end - at, 0.0, std::max(0.0, end - edit.startSeconds - left));
            break;
        case Grab::none:
        default:
            break;
        }
        // A cut moved past a fade shortens the fade with it.
        const auto kept = sample::keptSeconds(edit, file);
        left = std::min(left, kept);
        right = std::min(right, kept - left);
        repaint();
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        grab_ = Grab::none;
        if (auto edit = std::exchange(dragged_, std::nullopt); edit.has_value())
            owner_.write(*edit);
        repaint();
    }

private:
    [[nodiscard]] SampleEdit shown() const { return dragged_.value_or(owner_.edit()); }

    [[nodiscard]] double fileSeconds() const
    {
        const auto* sampleRef = owner_.sample();
        return sampleRef != nullptr ? std::max(sampleRef->seconds, tinySeconds) : 1.0;
    }

    // The file drawn half a handle inside each side, so that a handle at its end is still in reach.
    [[nodiscard]] int inset() const { return owner_.tokens_.integer("metric.sample.fadeHandle") / 2 + 1; }
    [[nodiscard]] int span() const { return std::max(0, getWidth() - 2 * inset()); }

    [[nodiscard]] int xOf(double seconds) const
    {
        return inset() + static_cast<int>(std::lround(seconds / fileSeconds() * span()));
    }

    [[nodiscard]] double secondsOf(int x) const
    {
        return span() > 0 ? static_cast<double>(x - inset()) / span() * fileSeconds() : 0.0;
    }

    SamplePanel& owner_;
    Grab grab_{Grab::none};
    std::optional<SampleEdit> dragged_;
};

SamplePanel::SamplePanel(const Tokens& tokens,
                         DawLookAndFeel& lookAndFeel,
                         domain::CommandBus& bus,
                         const domain::ProjectState& state,
                         ProjectObserver& project,
                         SampleHost& samples,
                         SampleHost::Page page)
    : tokens_(tokens)
    , lookAndFeel_(lookAndFeel)
    , bus_(bus)
    , state_(state)
    , project_(project)
    , samples_(samples)
    , page_(page)
    , wave_(std::make_unique<Wave>(*this))
    , semitones_(std::make_unique<Steps>())
    , cents_(std::make_unique<Steps>())
    , stretchValue_(std::make_unique<Steps>())
{
    setLookAndFeel(&lookAndFeel_);
    setOpaque(true);
    setWantsKeyboardFocus(true);

    for (auto* label : {&facts_, &summary_, &pitchLabel_, &stretchLabel_, &channelLabel_, &measured_, &said_})
    {
        label->setColour(juce::Label::textColourId, tokens_.colour("color.text.secondary"));
        label->setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));
        addAndMakeVisible(*label);
    }
    facts_.setJustificationType(juce::Justification::centredLeft);
    pitchLabel_.setText(tr("Hauteur"), juce::dontSendNotification);
    stretchLabel_.setText(tr("Étirement"), juce::dontSendNotification);
    channelLabel_.setText(tr("Canal"), juce::dontSendNotification);
    measured_.setColour(juce::Label::textColourId, tokens_.colour("color.text.primary"));

    addAndMakeVisible(*wave_);

    reverse_.onClick = [this]
    {
        auto changed = edit();
        changed.reverse = !changed.reverse;
        write(changed);
    };
    normalize_.onClick = [this]
    {
        auto changed = edit();
        changed.normalize = !changed.normalize;
        write(changed);
    };

    // The pitch in two values, a count of semitones and its cents.
    semitones_->octave = 12;
    semitones_->setRange(-24.0, 24.0, 1.0);
    // Whole words, as the summary says them: « −2 demi-tons », « 0 cent », « +1 cent ».
    const auto sign = [](int count) { return std::string{count < 0 ? "−" : count > 0 ? "+" : ""}; };
    semitones_->textFromValueFunction = [sign](double value)
    {
        const auto count = juce::roundToInt(value);
        return juce::String{tr("{1}{2} {2<2|demi-ton|demi-tons}", sign(count), std::abs(count))};
    };
    cents_->setRange(-99.0, 99.0, 1.0);
    cents_->textFromValueFunction = [sign](double value)
    {
        const auto count = juce::roundToInt(value);
        return juce::String{tr("{1}{2} {2<2|cent|cents}", sign(count), std::abs(count))};
    };
    stretchValue_->setNumDecimalPlacesToDisplay(2);
    writeFrench(*stretchValue_);
    for (auto* slider : {semitones_.get(), cents_.get(), stretchValue_.get()})
    {
        slider->setSliderStyle(juce::Slider::LinearBar);
        // Read only, and dragged from where it is: an editable bar opens its text at the first click,
        // and a double-click would never reach the value it resets to.
        slider->setTextBoxStyle(juce::Slider::TextBoxLeft,
                                true,
                                tokens_.integer("metric.sample.valueWidth"),
                                tokens_.integer("metric.sample.rowHeight"));
        slider->setSliderSnapsToMousePosition(false);
        slider->updateText(); // its words, not JUCE's number, before any value changes
        // A drag is written when it is let go: the engine renders once per gesture.
        slider->setChangeNotificationOnlyOnRelease(true);
        addAndMakeVisible(*slider);
    }
    semitones_->setDoubleClickReturnValue(true, 0.0);
    cents_->setDoubleClickReturnValue(true, 0.0);
    semitones_->onValueChange = [this] { writePitch(); };
    cents_->onValueChange = [this] { writePitch(); };
    stretchValue_->onValueChange = [this] { writeStretchValue(); };

    const auto stretchTo = [this](SampleEdit::Stretch stretch)
    {
        auto changed = edit();
        if (changed.stretch == stretch)
            return;
        if (stretch == SampleEdit::Stretch::tempo)
        {
            // Its tempo read in its name, else the one that makes whole bars of it.
            const auto* sampleRef = sample();
            const auto kept = sampleRef != nullptr ? sample::keptSeconds(changed, sampleRef->seconds) : 0.0;
            changed.sampleBpm = sample::bpmInName(sampleRef != nullptr ? sampleRef->name : std::string{})
                                    .value_or(sample::bpmFromLength(kept, bpm()).value_or(bpm()));
        }
        changed.stretch = stretch;
        write(changed);
    };
    none_.onClick = [stretchTo] { stretchTo(SampleEdit::Stretch::none); };
    tempo_.onClick = [stretchTo] { stretchTo(SampleEdit::Stretch::tempo); };
    ratio_.onClick = [stretchTo] { stretchTo(SampleEdit::Stretch::ratio); };
    resample_.onClick = [this]
    {
        auto changed = edit();
        changed.resample = true;
        write(changed);
    };
    keepPitch_.onClick = [this]
    {
        auto changed = edit();
        changed.resample = false;
        write(changed);
    };

    // The channel's, as on the rack: a drag is one gesture.
    volume_.setRange(domain::ProjectState::minVolumeDb, domain::ProjectState::maxVolumeDb, 0.1);
    volume_.setSkewFactorFromMidPoint(-12.0);
    volume_.setTextValueSuffix(" dB");
    writeFrench(volume_);
    volume_.setDoubleClickReturnValue(true, 0.0);
    pan_.setRange(domain::ProjectState::minPan, domain::ProjectState::maxPan, 0.01);
    pan_.textFromValueFunction = [](double pan) { return utf8(domain::panWord(pan)); };
    pan_.setDoubleClickReturnValue(true, 0.0);
    for (auto* slider : {&volume_, &pan_})
    {
        slider->setSliderStyle(juce::Slider::LinearBar);
        slider->setTextBoxStyle(juce::Slider::TextBoxLeft,
                                true,
                                tokens_.integer("metric.sample.valueWidth"),
                                tokens_.integer("metric.sample.rowHeight"));
        slider->setSliderSnapsToMousePosition(false);
        slider->updateText();
        slider->onDragStart = [this] { gesture_ = bus_.beginGesture(tr("canal du sample")); };
        slider->onDragEnd = [this]
        {
            if (gesture_.has_value())
                static_cast<void>(bus_.endGesture(*gesture_));
            gesture_.reset();
        };
        addAndMakeVisible(*slider);
    }
    volume_.onValueChange = [this]
    {
        domain::ExecuteOptions options{};
        options.gesture = gesture_;
        static_cast<void>(
            bus_.execute(std::make_unique<domain::SetTrackVolume>(page_.track, volume_.getValue()), options));
    };
    pan_.onValueChange = [this]
    {
        domain::ExecuteOptions options{};
        options.gesture = gesture_;
        static_cast<void>(
            bus_.execute(std::make_unique<domain::SetTrackPan>(page_.track, pan_.getValue()), options));
    };

    tuneC_.onClick = [this] { tune(0); };
    tuneTonic_.onClick = [this]
    {
        if (const auto key = tonic(); key.has_value())
            tune(*key);
    };
    before_.onClick = [this]
    {
        if (const auto* sampleRef = sample(); sampleRef != nullptr)
            listen(*sampleRef);
    };
    after_.onClick = [this]
    {
        const auto* sampleRef = sample();
        if (sampleRef == nullptr || !tuning_.has_value() || !tuning_->proposed.has_value())
            return;
        auto proposed = *sampleRef;
        proposed.edit = tuning_->proposed;
        listen(proposed);
    };
    keep_.onClick = [this]
    {
        if (!tuning_.has_value() || !tuning_->proposed.has_value())
            return;
        const auto kept = std::exchange(tuning_, std::nullopt);
        samples_.stopAudition();
        write(*kept->proposed);
        if (said_.getText().isEmpty())
            said_.setText(tr("Gardé : {1}", utf8(kept->said)), juce::dontSendNotification);
    };
    refuse_.onClick = [this]
    {
        tuning_.reset();
        samples_.stopAudition();
        refresh();
    };
    listen_.onClick = [this]
    {
        if (const auto* sampleRef = sample(); sampleRef != nullptr)
            listen(*sampleRef);
    };

    for (auto* button : {&reverse_, &normalize_, &none_, &tempo_, &ratio_, &resample_, &keepPitch_})
        addAndMakeVisible(*button);
    for (auto* button : {&tuneC_, &tuneTonic_, &before_, &after_, &keep_, &refuse_, &listen_})
        addAndMakeVisible(*button);

    const std::pair<juce::Component*, const char*> ids[] = {{&reverse_, "reverse"},
                                                            {&normalize_, "normalize"},
                                                            {semitones_.get(), "semitones"},
                                                            {cents_.get(), "cents"},
                                                            {&none_, "stretch.none"},
                                                            {&tempo_, "stretch.tempo"},
                                                            {&ratio_, "stretch.ratio"},
                                                            {stretchValue_.get(), "stretch.value"},
                                                            {&resample_, "mode.resample"},
                                                            {&keepPitch_, "mode.stretch"},
                                                            {&volume_, "volume"},
                                                            {&pan_, "pan"},
                                                            {&tuneC_, "tune"},
                                                            {&tuneTonic_, "tune.tonic"},
                                                            {&before_, "before"},
                                                            {&after_, "after"},
                                                            {&keep_, "keep"},
                                                            {&refuse_, "refuse"},
                                                            {&listen_, "listen"}};
    for (const auto& [component, id] : ids)
        component->setComponentID(id);

    project_.addChangeListener(this);
    samples_.addChangeListener(this);
    if (const auto* sampleRef = sample(); sampleRef != nullptr)
    {
        auto facts = decimal(sampleRef->seconds, 2) + " s";
        if (const auto measure = samples_.measureKept(*sampleRef); measure.has_value())
            facts << juce::String::fromUTF8(" · ") << decimal(measure->sampleRate / 1000.0, 1) << " kHz"
                  << juce::String::fromUTF8(" · ")
                  << (measure->channels == 1   ? juce::String{"mono"}
                      : measure->channels == 2 ? tr("stéréo")
                                               : tr("{1} voies", measure->channels));
        facts_.setText(facts, juce::dontSendNotification);
    }
    refresh();

    const auto row = tokens_.integer("metric.sample.rowHeight");
    // What it plays, four rows of settings, the channel for a channel, then « Accorder », its proposal, «
    // Écouter ».
    const auto rows = page_.track.isNil() ? 8 : 9;
    setSize(tokens_.integer("metric.sample.width"),
            tokens_.integer("metric.panel.headerHeight") + tokens_.integer("metric.sample.waveHeight") +
                rows * row + 3 * tokens_.integer("space.md"));
}

SamplePanel::~SamplePanel()
{
    if (gesture_.has_value())
        static_cast<void>(bus_.endGesture(*gesture_));
    samples_.removeChangeListener(this);
    project_.removeChangeListener(this);
    setLookAndFeel(nullptr);
}

const domain::SampleRef* SamplePanel::sample() const
{
    if (!page_.track.isNil())
    {
        const auto* track = state_.findTrack(page_.track);
        return track != nullptr && track->sample.has_value() ? &*track->sample : nullptr;
    }
    const auto* clip = state_.findAudioClip(page_.clip);
    return clip != nullptr ? &clip->sample : nullptr;
}

std::string SamplePanel::title() const
{
    const auto* sampleRef = sample();
    return sampleRef != nullptr ? sampleRef->name : std::string{};
}

juce::Component* SamplePanel::control(std::string_view id) const
{
    for (auto* child : getChildren())
        if (child->getComponentID() == juce::String::fromUTF8(id.data(), static_cast<int>(id.size())))
            return child;
    return nullptr;
}

juce::Component& SamplePanel::wave() const
{
    return *wave_;
}

juce::Point<int> SamplePanel::handle(std::string_view which) const
{
    const auto reversed = edit().reverse;
    if (which == "start")
        return wave_->where(Wave::Grab::start);
    if (which == "end")
        return wave_->where(Wave::Grab::end);
    if (which == "fadeIn")
        return wave_->where(reversed ? Wave::Grab::rightFade : Wave::Grab::leftFade);
    return wave_->where(reversed ? Wave::Grab::leftFade : Wave::Grab::rightFade);
}

juce::String SamplePanel::said() const
{
    return said_.getText();
}

double SamplePanel::bpm() const
{
    // A sampler channel plays at the tempo its song starts at, a clip at the one where it starts.
    if (const auto* clip = state_.findAudioClip(page_.clip); page_.track.isNil() && clip != nullptr)
        return state_.tempoAt(clip->startBeats);
    return state_.tempoAt(0.0);
}

SampleEdit SamplePanel::edit() const
{
    const auto* sampleRef = sample();
    return sampleRef != nullptr ? sampleRef->editOrNeutral() : SampleEdit{};
}

void SamplePanel::write(const SampleEdit& edit)
{
    const auto* sampleRef = sample();
    if (sampleRef == nullptr)
        return;
    const auto wanted = edit.isNeutral() ? std::nullopt : std::optional<SampleEdit>{edit};
    if (wanted == sampleRef->edit)
    {
        refresh();
        return;
    }
    auto command = page_.track.isNil() ? std::make_unique<domain::EditSample>(page_.clip, wanted)
                                       : std::make_unique<domain::EditSample>(page_.track, wanted);
    const auto result = bus_.execute(std::move(command));
    said_.setText(result.ok() ? juce::String{} : tr("Refusé : {1}", utf8(result.error().message)),
                  juce::dontSendNotification);
    refresh();
}

void SamplePanel::writePitch()
{
    auto changed = edit();
    changed.pitchCents = semitones_->getValue() * 100.0 + cents_->getValue();
    write(changed);
}

void SamplePanel::writeStretchValue()
{
    auto changed = edit();
    if (changed.stretch == SampleEdit::Stretch::tempo)
        changed.sampleBpm = stretchValue_->getValue();
    else if (changed.stretch == SampleEdit::Stretch::ratio)
        changed.ratio = stretchValue_->getValue();
    write(changed);
}

std::optional<int> SamplePanel::tonic() const
{
    const auto combined = domain::direction::combine(state_.direction());
    return combined.key.has_value() ? std::optional<int>{combined.key->tonic} : std::nullopt;
}

void SamplePanel::tune(int targetClass)
{
    const auto* sampleRef = sample();
    if (sampleRef == nullptr)
        return;
    const auto measure = samples_.measureKept(*sampleRef);
    if (!measure.has_value())
    {
        said_.setText(tr("Le son n'a pas pu être lu."), juce::dontSendNotification);
        tuning_.reset();
        return;
    }
    tunedFrom_ = *sampleRef;
    tuning_ = tuningOf(measure->features, edit(), bpm(), targetClass);
    said_.setText({}, juce::dontSendNotification);
    juce::Logger::writeToLog("sample: accorder en " + utf8(domain::kit::noteName(targetClass)) +
                             juce::String::fromUTF8(" · ") + utf8(tuning_->measured) +
                             juce::String::fromUTF8(" · ") + utf8(tuning_->said));
    refresh();
}

void SamplePanel::listen(const domain::SampleRef& sampleRef)
{
    const auto file = samples_.playedFileOf(sampleRef, bpm());
    if (file == juce::File{})
    {
        said_.setText(tr("Le son n'a pas pu être rendu."), juce::dontSendNotification);
        return;
    }
    samples_.audition(file);
}

void SamplePanel::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    if (source == &samples_)
    {
        wave_->repaint(); // a waveform came back from its thread
        return;
    }
    refresh();
}

void SamplePanel::refresh()
{
    const auto* sampleRef = sample();
    if (sampleRef == nullptr)
    {
        // Gone from the project: the page goes with it, once this call is over.
        juce::MessageManager::callAsync(
            [safe = juce::Component::SafePointer<SamplePanel>{this}]
            {
                if (safe != nullptr && safe->sample() == nullptr && safe->onClose)
                    safe->onClose();
            });
        return;
    }
    const auto current = edit();
    const auto at = bpm();

    // A proposal made for another state of the page, or another sample dropped on the channel, no longer
    // holds.
    if (tuning_.has_value() && tunedFrom_ != *sample())
        tuning_.reset();

    reverse_.setToggleState(current.reverse, juce::dontSendNotification);
    normalize_.setToggleState(current.normalize, juce::dontSendNotification);
    // The split the hand made stays while it sums to the pitch: 13 dt −1 c is not redrawn as 12 dt 99 c,
    // whose semitones reset would leave 99 cents.
    if (semitones_->getValue() * 100.0 + cents_->getValue() != current.pitchCents)
    {
        const auto semis = std::trunc(current.pitchCents / 100.0);
        semitones_->setValue(semis, juce::dontSendNotification);
        cents_->setValue(std::round(current.pitchCents - semis * 100.0), juce::dontSendNotification);
    }
    none_.setToggleState(current.stretch == SampleEdit::Stretch::none, juce::dontSendNotification);
    tempo_.setToggleState(current.stretch == SampleEdit::Stretch::tempo, juce::dontSendNotification);
    ratio_.setToggleState(current.stretch == SampleEdit::Stretch::ratio, juce::dontSendNotification);
    stretchValue_->setVisible(current.stretch != SampleEdit::Stretch::none);
    if (current.stretch == SampleEdit::Stretch::tempo)
    {
        stretchValue_->setRange(sample::lowestSampleBpm, sample::highestSampleBpm, 0.1);
        stretchValue_->setTextValueSuffix(" BPM");
        stretchValue_->setValue(current.sampleBpm, juce::dontSendNotification);
    }
    else if (current.stretch == SampleEdit::Stretch::ratio)
    {
        stretchValue_->setRange(sample::lowestRatio, sample::highestRatio, 0.01);
        stretchValue_->setTextValueSuffix(juce::String::fromUTF8(" ×"));
        stretchValue_->setValue(current.ratio, juce::dontSendNotification);
    }
    resample_.setToggleState(current.resample, juce::dontSendNotification);
    keepPitch_.setToggleState(!current.resample, juce::dontSendNotification);

    const auto* track = page_.track.isNil() ? nullptr : state_.findTrack(page_.track);
    for (auto* component : std::initializer_list<juce::Component*>{&channelLabel_, &volume_, &pan_})
        component->setVisible(track != nullptr);
    if (track != nullptr && gesture_ == std::nullopt)
    {
        volume_.setValue(track->volumeDb, juce::dontSendNotification);
        pan_.setValue(track->pan, juce::dontSendNotification);
    }

    const auto key = tonic();
    tuneTonic_.setVisible(key.has_value() && *key != 0);
    if (key.has_value())
        tuneTonic_.setButtonText(tr("en {1}", utf8(domain::kit::noteName(*key))));
    const auto proposing = tuning_.has_value() && tuning_->proposed.has_value();
    measured_.setText(tuning_.has_value()
                          ? utf8(tuning_->measured) +
                                (tuning_->said.empty() ? juce::String{}
                                                       : juce::String::fromUTF8(" · ") + utf8(tuning_->said))
                          : juce::String{},
                      juce::dontSendNotification);
    for (auto* button : {&before_, &after_, &keep_, &refuse_})
        button->setVisible(proposing);

    // What the page plays, said in one line.
    juce::String summary = tr("joué : {1} s", decimal(sampleRef->playedSeconds(at), 2));
    if (current.pitchCents != 0.0)
        summary << juce::String::fromUTF8(" · ") << utf8(sample::describeCents(current.pitchCents));
    if (current.reverse)
        summary << juce::String{tr(" · inversé")};
    if (current.normalize)
        summary << juce::String{tr(" · normalisé")};
    if (current.stretch == SampleEdit::Stretch::tempo)
        summary << juce::String{tr(" · de {1} à {2} BPM", decimal(current.sampleBpm, 1), decimal(at, 1))};
    else if (current.stretch == SampleEdit::Stretch::ratio)
        summary << juce::String::fromUTF8(" · ×") << decimal(current.ratio, 2);
    if (current.stretch != SampleEdit::Stretch::none || current.pitchCents != 0.0)
        summary << juce::String{tr(current.resample ? " · rééchantillonné" : " · étiré")};
    summary_.setText(summary, juce::dontSendNotification);
    if (onTitle)
        onTitle(title());

    wave_->repaint();
    resized();
}

// No title of its own: its window's bar says « Sample · <name> » (a title once).
void SamplePanel::paint(juce::Graphics& g)
{
    g.fillAll(tokens_.colour("color.surface.panel"));
}

void SamplePanel::resized()
{
    const auto row = tokens_.integer("metric.sample.rowHeight");
    const auto label = tokens_.integer("metric.sample.labelWidth");
    const auto button = tokens_.integer("metric.sample.buttonWidth");
    const auto value = tokens_.integer("metric.sample.valueWidth");
    const auto gap = tokens_.integer("space.xs");
    auto area = getLocalBounds().reduced(tokens_.integer("space.md"), 0);
    auto header = area.removeFromTop(tokens_.integer("metric.panel.headerHeight"));
    facts_.setBounds(header);
    summary_.setBounds(area.removeFromTop(row));
    wave_->setBounds(area.removeFromTop(tokens_.integer("metric.sample.waveHeight")));
    area.removeFromTop(tokens_.integer("space.md"));

    const auto place = [gap](juce::Rectangle<int>& line, juce::Component& component, int width)
    {
        component.setBounds(line.removeFromLeft(width));
        line.removeFromLeft(gap);
    };

    auto line = area.removeFromTop(row);
    place(line, reverse_, button);
    place(line, normalize_, button);

    line = area.removeFromTop(row);
    place(line, pitchLabel_, label);
    place(line, *semitones_, value);
    place(line, *cents_, value);

    line = area.removeFromTop(row);
    place(line, stretchLabel_, label);
    place(line, none_, button);
    place(line, tempo_, button);
    place(line, ratio_, button);
    stretchValue_->setBounds(line.removeFromLeft(value));

    line = area.removeFromTop(row);
    line.removeFromLeft(label + gap);
    place(line, resample_, button);
    place(line, keepPitch_, button);

    if (channelLabel_.isVisible())
    {
        line = area.removeFromTop(row);
        place(line, channelLabel_, label);
        place(line, volume_, 2 * value);
        place(line, pan_, value);
    }

    area.removeFromTop(tokens_.integer("space.md"));
    line = area.removeFromTop(row);
    place(line, tuneC_, button);
    if (tuneTonic_.isVisible())
        place(line, tuneTonic_, button);
    measured_.setBounds(line);

    line = area.removeFromTop(row);
    for (auto* component : {&before_, &after_, &keep_, &refuse_})
        place(line, *component, button);

    line = area.removeFromTop(row);
    place(line, listen_, button);
    said_.setBounds(line);
}

bool SamplePanel::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey && onClose)
    {
        onClose();
        return true;
    }
    return false;
}

} // namespace daw::ui
