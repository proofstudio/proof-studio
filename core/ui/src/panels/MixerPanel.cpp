// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/MixerPanel.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/MixCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/SetTrackVolume.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/ui/AutomatableSlider.h"
#include "daw/ui/EffectPickerView.h"
#include "daw/ui/model/AutomationEditing.h"
#include "daw/ui/model/Inserts.h"
#include "daw/ui/model/Motion.h"
#include "daw/ui/model/NewProject.h"
#include "daw/ui/model/PatternEditing.h"
#include "daw/ui/panels/BusPanel.h"
#include "daw/ui/panels/FluxPanel.h"
#include "daw/ui/panels/InsertSlots.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>

namespace daw::ui
{
namespace
{

// The meter's scale: sixty decibels under full scale, six over. A reading
// below is drawn empty.
constexpr float meterFloorDb = -60.0f;
constexpr float meterCeilingDb = 6.0f;

[[nodiscard]] float meterFraction(float db)
{
    return std::clamp((db - meterFloorDb) / (meterCeilingDb - meterFloorDb), 0.0f, 1.0f);
}

[[nodiscard]] juce::String text(const std::string& value)
{
    return juce::String::fromUTF8(value.c_str());
}

} // namespace

// --- the meter ------------------------------------------------------------------

class MixerPanel::Meter final : public juce::Component
{
public:
    explicit Meter(const Tokens& tokens)
        : tokens_(tokens)
    {
    }

    // A reading. On the light pace, shown as it is. On the fluid one, a level
    // above the one shown takes it up at once, a level under it lets it fall
    // at its rate, image by image (advance).
    void show(const StripMeter& meter)
    {
        read_ = meter;
        if (!FrameTicker::animates())
        {
            meter_ = meter;
            repaint();
            return;
        }
        advance(FrameTicker::nowMs());
    }

    // One image of the fall; repaints only when what is drawn moved.
    void advance(double nowMs)
    {
        if (!FrameTicker::animates())
            return;

        const auto rate = tokens_.number("motion.meter.fallDbPerSecond");
        const auto hold = static_cast<double>(tokens_.integer("motion.duration.peakHold"));
        auto shown = read_;
        shown.rmsLeftDb = rmsLeft_.advance(read_.rmsLeftDb, nowMs, rate, 0.0, meterFloorDb);
        shown.rmsRightDb = rmsRight_.advance(read_.rmsRightDb, nowMs, rate, 0.0, meterFloorDb);
        shown.peakLeftDb = peakLeft_.advance(read_.peakLeftDb, nowMs, rate, hold, meterFloorDb);
        shown.peakRightDb = peakRight_.advance(read_.peakRightDb, nowMs, rate, hold, meterFloorDb);

        const auto moved = [](float a, float b) { return std::abs(a - b) > 0.05f; };
        if (moved(shown.rmsLeftDb, meter_.rmsLeftDb) || moved(shown.rmsRightDb, meter_.rmsRightDb) ||
            moved(shown.peakLeftDb, meter_.peakLeftDb) || moved(shown.peakRightDb, meter_.peakRightDb) ||
            shown.over != meter_.over)
        {
            meter_ = shown;
            repaint();
        }
    }

    std::function<void()> onClick;

    void mouseDown(const juce::MouseEvent&) override
    {
        if (onClick)
            onClick();
    }

    void paint(juce::Graphics& g) override
    {
        auto area = getLocalBounds();
        const auto over = area.removeFromTop(tokens_.integer("metric.mixer.overHeight"));
        g.setColour(tokens_.colour(meter_.over ? "color.meter.peak" : "color.meter.track"));
        g.fillRect(over.withTrimmedTop(tokens_.integer("stroke.hairline"))
                       .withTrimmedBottom(tokens_.integer("stroke.hairline")));

        const auto gap = tokens_.integer("stroke.hairline");
        const auto half = (area.getWidth() - gap) / 2;
        paintBar(g, area.removeFromLeft(half), meter_.rmsLeftDb, meter_.peakLeftDb);
        area.removeFromLeft(gap);
        paintBar(g, area, meter_.rmsRightDb, meter_.peakRightDb);
    }

private:
    void paintBar(juce::Graphics& g, juce::Rectangle<int> bar, float rmsDb, float peakDb) const
    {
        const auto whole = bar.toFloat();
        const auto corner = tokens_.number("radius.sm");
        g.setColour(tokens_.colour("color.meter.track"));
        g.fillRoundedRectangle(whole, corner);

        // One column, never segments: the signal, warm from two thirds up, the peak at its head.
        const auto height = static_cast<float>(bar.getHeight());
        const auto rms = static_cast<int>(height * meterFraction(rmsDb));
        if (rms > 0)
        {
            auto level = juce::ColourGradient::vertical(tokens_.colour("color.meter.levelActive"),
                                                        whole.getBottom(),
                                                        tokens_.colour("color.meter.peak"),
                                                        whole.getY());
            level.addColour(tokens_.number("metric.mixer.warmFrom"), tokens_.colour("color.meter.warm"));
            g.setGradientFill(level);
            g.fillRoundedRectangle(whole.withTop(whole.getBottom() - static_cast<float>(rms)), corner);
        }

        if (peakDb > meterFloorDb)
        {
            const auto y = bar.getBottom() - static_cast<int>(height * meterFraction(peakDb));
            g.setColour(tokens_.colour(peakDb >= 0.0f ? "color.meter.peak" : "color.meter.levelActive"));
            g.fillRect(bar.getX(), y, bar.getWidth(), tokens_.integer("stroke.hairline"));
        }
    }

    const Tokens& tokens_;
    StripMeter meter_{}; // as drawn
    StripMeter read_{};  // as last read
    FallingLevel rmsLeft_;
    FallingLevel rmsRight_;
    FallingLevel peakLeft_;
    FallingLevel peakRight_;
};

// --- a strip -------------------------------------------------------------------

class MixerPanel::Strip final : public juce::Component, public juce::DragAndDropTarget
{
public:
    enum class Kind
    {
        channel,
        bus,
        master
    };

    Strip(MixerPanel& owner, domain::TrackId id, Kind kind)
        : owner_(owner)
        , tokens_(owner.tokens_)
        , bus_(owner.bus_)
        , state_(owner.state_)
        , id_(id)
        , kind_(kind)
        , meter_(owner.tokens_)
    {
        setLookAndFeel(&owner.lookAndFeel_);
        setOpaque(true); // paint() fills the whole rectangle: what is behind is never painted

        addAndMakeVisible(name_);
        name_.setJustificationType(juce::Justification::centred);
        name_.setInterceptsMouseClicks(false, false);
        // A channel's colour is a dot before its name: the name moves over for it.
        if (kind_ == Kind::channel)
            name_.setBorderSize(juce::BorderSize<int>{0, dotSize() + tokens_.integer("space.xs"), 0, 0});

        addAndMakeVisible(fader_);
        fader_.setSliderStyle(juce::Slider::LinearVertical);
        fader_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        fader_.setRange(domain::ProjectState::minVolumeDb, domain::ProjectState::maxVolumeDb);
        fader_.setSkewFactorFromMidPoint(-12.0);
        fader_.setDoubleClickReturnValue(true, 0.0);
        fader_.onDragStart = [this] { gesture_ = bus_.beginGesture("fader"); };
        fader_.onValueChange = [this]
        { execute(std::make_unique<domain::SetTrackVolume>(id_, fader_.getValue())); };
        fader_.onDragEnd = [this] { endGesture(); };
        fader_.onAutomate = [this] { automate(domain::AutomationTarget::volumeOf(id_)); };

        addAndMakeVisible(pan_);
        pan_.setSliderStyle(juce::Slider::LinearHorizontal);
        pan_.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        pan_.setRange(domain::ProjectState::minPan, domain::ProjectState::maxPan);
        pan_.setDoubleClickReturnValue(true, 0.0);
        pan_.onDragStart = [this] { gesture_ = bus_.beginGesture(tr("panoramique")); };
        pan_.onValueChange = [this] { execute(std::make_unique<domain::SetTrackPan>(id_, pan_.getValue())); };
        pan_.onDragEnd = [this] { endGesture(); };
        pan_.onAutomate = [this] { automate(domain::AutomationTarget::panOf(id_)); };

        addAndMakeVisible(mute_);
        mute_.setButtonText("M");
        mute_.setMouseClickGrabsKeyboardFocus(false);
        mute_.onClick = [this]
        {
            if (const auto* strip = state_.findStrip(id_); strip != nullptr)
                static_cast<void>(bus_.execute(std::make_unique<domain::SetTrackMuted>(id_, !strip->muted)));
        };

        if (kind_ != Kind::master)
        {
            addAndMakeVisible(solo_);
            solo_.setButtonText("S");
            solo_.setMouseClickGrabsKeyboardFocus(false);
            solo_.onClick = [this]
            {
                if (const auto* strip = state_.findStrip(id_); strip != nullptr)
                    static_cast<void>(
                        bus_.execute(std::make_unique<domain::SetTrackSolo>(id_, !strip->soloed)));
            };

            // The output in a word, a menu at the click; the sends, a knob
            // per bus under the strip: no menu says
            // « Master » or « aucun envoi » any more.
            addAndMakeVisible(output_);
            output_.setTooltip(tr("Sortie : le master ou un insert"));
            output_.setMouseClickGrabsKeyboardFocus(false);
            output_.onClick = [this] { showOutputMenu(); };

            addChildComponent(moreSends_);
            moreSends_.setTooltip(tr("Les autres envois, dans le flux"));
            moreSends_.setMouseClickGrabsKeyboardFocus(false);
            moreSends_.onClick = [this] { showInFlux(); };
        }

        addAndMakeVisible(meter_);
        meter_.onClick = [&owner] { owner.levels_.clearOvers(); };

        inserts_ = std::make_unique<InsertSlots>(
            owner.tokens_, owner.lookAndFeel_, owner.bus_, owner.state_, owner.plugins_, id_);
        inserts_->onAutomationOpened = [&owner](domain::AutomationLineId line)
        { owner.selection_.showAutomation(line); };
        addAndMakeVisible(*inserts_);

        refresh();
    }

    ~Strip() override { setLookAndFeel(nullptr); }

    [[nodiscard]] domain::TrackId id() const noexcept { return id_; }
    [[nodiscard]] Kind kind() const noexcept { return kind_; }
    [[nodiscard]] InsertSlots& inserts() const noexcept { return *inserts_; }
    [[nodiscard]] StripFacts facts() const
    {
        return StripFacts{name_.getText(), fader_.getHeight(), static_cast<int>(sends_.size()), hidden_};
    }

    // Near the view or not: far from it, a strip makes no rows of sends.
    void setInView(bool inView)
    {
        if (std::exchange(inView_, inView) != inView)
            resized();
    }

    void showMeter(const StripMeter& meter) { meter_.show(meter); }
    void advanceMeter(double nowMs) { meter_.advance(nowMs); }

    void mouseDown(const juce::MouseEvent& event) override
    {
        if (!name_.getBounds().contains(event.getPosition()))
            return;
        // A right-click on the name: « Voir dans le flux »,
        // the flux opened on this strip's chain.
        if (event.mods.isPopupMenu())
        {
            showNameMenu();
            return;
        }
        // The name selects a channel: the canvas and the plugin page
        // follow the selected track.
        if (kind_ == Kind::channel)
        {
            owner_.selection_.selectTrack(id_);
            proof::Focus channel;
            channel.kind = proof::Focus::Kind::channel;
            channel.track = id_;
            if (const auto* shown = patternEditing::current(state_, owner_.selection_); shown != nullptr)
                channel.pattern = shown->id;
            owner_.proof_.setFocus(channel);
        }
        else
        {
            // An insert or the master, for the Proof panel.
            proof::Focus strip;
            strip.kind = proof::Focus::Kind::strip;
            strip.track = id_;
            owner_.proof_.setFocus(strip);
        }
    }

    void showNameMenu()
    {
        constexpr int fluxItem = 1;
        juce::PopupMenu menu;
        menu.addItem(fluxItem, tr("Voir dans le flux"));
        juce::Component::SafePointer<Strip> safe{this};
        menu.showMenuAsync(juce::PopupMenu::Options{}.withTargetComponent(&name_).withMousePosition(),
                           [safe](int chosen)
                           {
                               if (safe != nullptr && chosen == fluxItem)
                                   safe->showInFlux();
                           });
    }

    void showInFlux() { owner_.selection_.showInFlux(id_); }

    // A plugin dragged from the browser onto the strip: at the end of its
    // chain, as the « ＋ » does. A sound: a channel that goes into this strip.
    bool isInterestedInDragSource(const SourceDetails& details) override
    {
        return EffectPickerView::fromDrag(details.description).has_value() ||
               details.description.toString().startsWith("sample:");
    }
    void itemDropped(const SourceDetails& details) override
    {
        if (const auto ref = EffectPickerView::fromDrag(details.description); ref.has_value())
            inserts_->insert(*ref);
        else if (const auto description = details.description.toString(); description.startsWith("sample:"))
            owner_.dropSample(juce::File{description.fromFirstOccurrenceOf("sample:", false, false)}, id_);
    }

    // `force` after a refused choice: the combo shows what the hand chose, and
    // the project, which did not change, is what it must show again.
    void refresh(bool force = false)
    {
        const auto* strip = state_.findStrip(id_);
        if (strip == nullptr)
            return;

        // Every command reaches here: a strip whose name, state, inserts and
        // routing are what it already shows follows its fader and pan and
        // stops there. What it shows is compared as it is, not
        // written out as text: a string of the 64 inserts and every plugin,
        // for each of 129 strips, was 20 to 90 ms per message.
        auto shown = shownOf(*strip);
        if (!force && shown == shown_)
        {
            follow();
            return;
        }
        shown_ = std::move(shown);

        name_.setText(text(shown_.label), juce::dontSendNotification);
        name_.setColour(juce::Label::textColourId,
                        tokens_.colour(shown_.audible ? "color.text.primary" : "color.text.disabled"));

        follow();
        mute_.setToggleState(strip->muted, juce::dontSendNotification);

        inserts_->refresh();

        if (kind_ == Kind::master)
        {
            repaint();
            return;
        }

        solo_.setToggleState(strip->soloed, juce::dontSendNotification);

        output_.setButtonText(juce::String::fromUTF8(u8"→ ") + text(inserts::label(state_, strip->output)));
        if (fitSends(*strip))
            layOut();
        showSendLevels(*strip);

        repaint();
    }

    // The fader and the pan as they should be shown now: the curve while the
    // song plays, the project otherwise, and the hand while it holds them.
    void follow()
    {
        const auto playing = owner_.clock_.isPlaying();
        const auto beats = owner_.clock_.positionBeats();
        const auto shown = [&](const domain::AutomationTarget& target)
        { return automationEditing::shownValue(state_, target, playing, beats); };
        const auto faderMoved = fader_.follow(shown(domain::AutomationTarget::volumeOf(id_)));
        pan_.follow(shown(domain::AutomationTarget::panOf(id_)));
        if (faderMoved)
            repaint(readoutArea_);
    }

    void paint(juce::Graphics& g) override
    {
        // A card on the mixer's ground: half a gap on each side, so two
        // strips side by side are a whole gap apart.
        g.fillAll(tokens_.colour("color.surface.sunken"));
        g.setColour(tokens_.colour("color.surface.raised"));
        g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(static_cast<float>(halfGap())),
                               tokens_.number("radius.md"));

        // The channel's colour, a dot before its name, as on the canvas and the rack.
        if (kind_ == Kind::channel)
        {
            const auto label = name_.getBounds();
            const auto inner = name_.getBorderSize().subtractedFrom(label);
            const auto width = std::min(inner.getWidth(),
                                        juce::GlyphArrangement::getStringWidthInt(
                                            owner_.lookAndFeel_.getLabelFont(name_), name_.getText()));
            const auto size = dotSize();
            const auto x =
                std::max(label.getX(),
                         inner.getX() + (inner.getWidth() - width) / 2 - tokens_.integer("space.xs") - size);
            g.setColour(tokens_.colour("color.track.fill." + juce::String{owner_.colours_.ofTrack(id_)}));
            g.fillEllipse(juce::Rectangle<int>{x, label.getCentreY() - size / 2, size, size}.toFloat());
        }

        g.setColour(tokens_.colour("color.text.secondary"));
        g.setFont(owner_.lookAndFeel_.typography().mono("font.size.caption", "font.weight.regular"));
        g.drawText(juce::String::fromUTF8(domain::written(fader_.getValue(), 1).c_str()) + " dB",
                   readoutArea_,
                   juce::Justification::centred,
                   false);
    }

    // A new height may fit more sends, or fewer: the rows are made for those
    // that fit, then everything is laid out.
    void resized() override
    {
        const auto room = sendRoom();
        if (room != sendRoom_)
        {
            sendRoom_ = room;
            if (const auto* strip = state_.findStrip(id_); strip != nullptr && kind_ != Kind::master)
            {
                static_cast<void>(fitSends(*strip));
                showSendLevels(*strip);
            }
        }
        layOut();
    }

private:
    void layOut()
    {
        auto area = getLocalBounds().reduced(halfGap() + tokens_.integer("space.xs"));
        name_.setBounds(area.removeFromTop(tokens_.integer("metric.mixer.nameHeight")));
        inserts_->setBounds(area.removeFromTop(tokens_.integer("metric.mixer.insertHeight") *
                                               tokens_.integer("metric.mixer.insertLines")));

        const auto row = tokens_.integer("metric.mixer.rowHeight");
        if (kind_ != Kind::master)
        {
            // A send's name over its level, the whole row wide: « 3 Charleys » is never cut.
            // Only the rows that fit above the fader are there: the others are
            // said by « + N envois ».
            for (auto& send : sends_)
            {
                const auto line = area.removeFromTop(row);
                send->level.setBounds(line);
                send->name.setBounds(line);
            }
            if (moreSends_.isVisible())
                moreSends_.setBounds(area.removeFromTop(row));
            output_.setBounds(area.removeFromTop(row));
        }
        area.removeFromTop(tokens_.integer("space.xs"));
        pan_.setBounds(area.removeFromTop(row));

        auto buttons = area.removeFromTop(row);
        if (kind_ != Kind::master)
        {
            mute_.setBounds(
                buttons.removeFromLeft(buttons.getWidth() / 2).reduced(tokens_.integer("stroke.hairline")));
            solo_.setBounds(buttons.reduced(tokens_.integer("stroke.hairline")));
        }
        else
        {
            mute_.setBounds(buttons.reduced(tokens_.integer("stroke.hairline")));
        }

        readoutArea_ = area.removeFromBottom(tokens_.integer("metric.mixer.readoutHeight"));
        area.removeFromTop(tokens_.integer("space.xs"));
        meter_.setBounds(area.removeFromRight(tokens_.integer("metric.mixer.meterWidth")));
        area.removeFromRight(tokens_.integer("space.xs"));
        fader_.setBounds(area);
    }

private:
    [[nodiscard]] int halfGap() const { return tokens_.integer("space.xs") / 2; }
    [[nodiscard]] int dotSize() const { return tokens_.integer("space.sm"); }

    void showOutputMenu()
    {
        const auto* strip = state_.findStrip(id_);
        if (strip == nullptr)
            return;
        juce::PopupMenu menu;
        menu.addItem(1, "Master", true, strip->output.isNil());
        std::vector<domain::TrackId> targets;
        for (const auto& bus : state_.buses())
        {
            if (bus.id == id_)
                continue;
            targets.push_back(bus.id);
            menu.addItem(static_cast<int>(targets.size()) + 1,
                         text(inserts::label(state_, bus.id)),
                         true,
                         bus.id == strip->output);
        }
        juce::Component::SafePointer<Strip> safe{this};
        menu.showMenuAsync(
            juce::PopupMenu::Options{}.withTargetComponent(&output_),
            [safe, targets](int chosen)
            {
                if (safe == nullptr || chosen <= 0 || chosen > static_cast<int>(targets.size()) + 1)
                    return;
                const auto output =
                    chosen == 1 ? domain::TrackId{} : targets[static_cast<std::size_t>(chosen - 2)];
                // A loop is refused by the domain: nothing changes.
                static_cast<void>(
                    safe->bus_.execute(std::make_unique<domain::SetTrackOutput>(safe->id_, output)));
            });
    }

    // A knob per bus: at its bottom, no send; turned up, the send is made at
    // that level, one entry for the gesture; turned back to the bottom, it
    // is taken out.
    struct SendRow
    {
        domain::TrackId bus;
        juce::Label name;
        juce::Slider level;
    };

    // How many rows of sends fit above the fader, « + N envois » included: the
    // fader, the pan, M and S and the output keep their place.
    [[nodiscard]] int sendRoom() const
    {
        if (kind_ == Kind::master)
            return 0;
        const auto row = tokens_.integer("metric.mixer.rowHeight");
        const auto xs = tokens_.integer("space.xs");
        const auto fixed =
            tokens_.integer("metric.mixer.nameHeight") +
            tokens_.integer("metric.mixer.insertHeight") * tokens_.integer("metric.mixer.insertLines") +
            row * 3 + xs * 2 + tokens_.integer("metric.mixer.readoutHeight") +
            tokens_.integer("metric.mixer.faderMinHeight");
        const auto height = getLocalBounds().reduced(halfGap() + xs).getHeight();
        const auto fits = std::max(0, (height - fixed) / row);
        // Far from the view, the rows made stay, and no new one is made.
        return inView_ ? fits : std::min(fits, sendRoom_);
    }

    // The buses whose rows the strip shows, in their order: all of them when
    // they fit; otherwise those it already sends to first, then the others,
    // and the last row says how many are left out. Only the shown rows exist:
    // 63 rows on each of 129 strips were 88 % of the mixer's rebuild, nearly
    // all of them too low to be seen. True when the rows changed.
    bool fitSends(const domain::Track& strip)
    {
        // A row in the hand stays where it is until it is let go.
        if (std::any_of(
                sends_.begin(), sends_.end(), [](const auto& row) { return row->level.isMouseButtonDown(); }))
            return false;

        std::vector<domain::TrackId> buses;
        for (const auto& bus : state_.buses())
            if (bus.id != id_)
                buses.push_back(bus.id);
        auto shown = buses;
        if (static_cast<int>(buses.size()) > sendRoom_)
        {
            const auto sends = [&strip](domain::TrackId bus)
            {
                return std::any_of(strip.sends.begin(),
                                   strip.sends.end(),
                                   [bus](const domain::Send& send) { return send.bus == bus; });
            };
            std::stable_partition(shown.begin(), shown.end(), sends);
            shown.resize(static_cast<std::size_t>(std::max(0, sendRoom_ - 1)));
        }
        const auto hidden = static_cast<int>(buses.size() - shown.size());
        hidden_ = hidden;

        // With no room at all, « + N envois » takes none either: the fader keeps its own.
        const auto more = hidden > 0 && sendRoom_ > 0;
        auto changed = shown.size() != sends_.size() || moreSends_.isVisible() != more;
        for (std::size_t index = 0; !changed && index < shown.size(); ++index)
            changed = sends_[index]->bus != shown[index];
        if (hidden > 0)
            moreSends_.setButtonText(tr("+ {1}{1<2| envoi| envois}", hidden));
        moreSends_.setVisible(more);

        // The rows of the buses still shown are kept, renamed: an insert added to a mixer of thirty
        // strips made thirty times thirty sliders again (459 ms in a real session).
        std::vector<std::unique_ptr<SendRow>> kept;
        kept.swap(sends_);
        for (const auto id : shown)
        {
            const auto said = text(inserts::label(state_, id));
            const auto found = std::find_if(
                kept.begin(), kept.end(), [id](const auto& row) { return row != nullptr && row->bus == id; });
            if (found != kept.end())
            {
                (*found)->name.setText(said, juce::dontSendNotification);
                (*found)->level.setTooltip(tr("Envoi vers {1}", said));
                sends_.push_back(std::move(*found));
                continue;
            }
            sends_.push_back(sendRow(id, said));
        }
        return changed;
    }

    [[nodiscard]] std::unique_ptr<SendRow> sendRow(domain::TrackId bus, const juce::String& said)
    {
        auto row = std::make_unique<SendRow>();
        row->bus = bus;
        row->name.setText(said, juce::dontSendNotification);
        row->name.setInterceptsMouseClicks(false, false);
        row->name.setColour(juce::Label::textColourId, tokens_.colour("color.text.tertiary"));
        row->level.setSliderStyle(juce::Slider::LinearBar);
        row->level.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        row->level.setRange(domain::ProjectState::minVolumeDb, domain::ProjectState::maxVolumeDb);
        row->level.setSkewFactorFromMidPoint(-12.0);
        row->level.setTooltip(tr("Envoi vers {1}", said));
        auto* level = &row->level;
        row->level.onDragStart = [this] { gesture_ = bus_.beginGesture(tr("envoi")); };
        row->level.onValueChange = [this, bus, level]
        {
            if (level->getValue() > domain::ProjectState::minVolumeDb)
                execute(std::make_unique<domain::SetTrackSend>(id_, bus, level->getValue()));
        };
        row->level.onDragEnd = [this, bus, level]
        {
            const auto* found = state_.findStrip(id_);
            const auto sending =
                found != nullptr && std::any_of(found->sends.begin(),
                                                found->sends.end(),
                                                [bus](const domain::Send& send) { return send.bus == bus; });
            if (level->getValue() <= domain::ProjectState::minVolumeDb && sending)
                execute(std::make_unique<domain::RemoveTrackSend>(id_, bus));
            endGesture();
        };
        addAndMakeVisible(row->level);
        addAndMakeVisible(row->name); // over the bar, it lets the hand through
        return row;
    }

    // Each shown row at the level of its send, the bottom when there is none.
    void showSendLevels(const domain::Track& strip)
    {
        for (auto& row : sends_)
        {
            if (row->level.isMouseButtonDown())
                continue;
            auto level = domain::ProjectState::minVolumeDb;
            for (const auto& send : strip.sends)
            {
                if (send.bus == row->bus)
                    level = send.levelDb;
            }
            row->level.setValue(level, juce::dontSendNotification);
        }
    }

    void execute(std::unique_ptr<domain::Command> command)
    {
        domain::ExecuteOptions options{};
        options.gesture = gesture_;
        static_cast<void>(bus_.execute(std::move(command), options));
    }

    void endGesture()
    {
        if (gesture_.has_value())
            static_cast<void>(bus_.endGesture(*gesture_));
        gesture_.reset();
    }

    // The right-click on the fader or the pan: its line, created when it has
    // none, shown in the playlist.
    void automate(const domain::AutomationTarget& target)
    {
        const auto line = automationEditing::open(bus_, state_, target);
        if (!line.isNil())
            owner_.selection_.showAutomation(line);
    }

    // Everything refresh() shows but the fader and the pan. What comes from
    // the other strips is in it too: the insert's number (« 3 Basse » is
    // « 2 Basse » once an insert before it is gone), whether it is heard (a
    // solo elsewhere), the inserts its rows and its output name.
    struct Shown
    {
        bool read{false};
        std::string label;
        bool audible{false};
        bool muted{false};
        bool soloed{false};
        std::vector<domain::PluginInstance> plugins; // a bypass or a setting changes what a slot says
        std::vector<std::string> stopped;
        domain::TrackId output;
        std::vector<domain::Send> sends;
        std::uint64_t buses{0};

        friend bool operator==(const Shown& lhs, const Shown& rhs) = default;
    };

    [[nodiscard]] Shown shownOf(const domain::Track& strip) const
    {
        Shown shown;
        shown.read = true;
        shown.label = inserts::label(state_, id_);
        shown.audible = state_.isAudible(id_);
        shown.muted = strip.muted;
        shown.soloed = strip.soloed;
        shown.plugins = strip.plugins;
        for (const auto& plugin : strip.plugins)
            shown.stopped.push_back(owner_.plugins_.stopped(plugin.id));
        shown.output = strip.output;
        shown.sends = strip.sends;
        shown.buses = owner_.busesRead_;
        return shown;
    }

    MixerPanel& owner_;
    const Tokens& tokens_;
    domain::CommandBus& bus_;
    const domain::ProjectState& state_;
    domain::TrackId id_;
    Kind kind_;
    Shown shown_;

    juce::Label name_;
    AutomatableSlider fader_;
    AutomatableSlider pan_;
    juce::TextButton mute_;
    juce::TextButton solo_;
    juce::TextButton output_;
    std::vector<std::unique_ptr<SendRow>> sends_;
    // The sends left out when they do not all fit, said in one row: a click opens the flux on this
    // strip, where a send is drawn.
    juce::TextButton moreSends_;
    int sendRoom_{0};
    int hidden_{0};
    bool inView_{false};
    Meter meter_;
    std::unique_ptr<InsertSlots> inserts_;
    juce::Rectangle<int> readoutArea_;
    std::optional<domain::GestureId> gesture_;
};

// --- the scrolled row of strips --------------------------------------------------

class MixerPanel::Content final : public juce::Component
{
public:
    explicit Content(const Tokens& tokens)
        : tokens_(tokens)
    {
    }

    void place(const std::vector<std::unique_ptr<Strip>>& strips, int height)
    {
        const auto width = tokens_.integer("metric.mixer.stripWidth");
        setSize(std::max(1, width * static_cast<int>(strips.size())), height);
        for (std::size_t index = 0; index < strips.size(); ++index)
            strips[index]->setBounds(static_cast<int>(index) * width, 0, width, height);
    }

private:
    const Tokens& tokens_;
};

// --- the panel ------------------------------------------------------------------

void MixerPanel::dropSample(const juce::File& file, domain::TrackId strip)
{
    auto sample = samples_.import(file);
    if (!sample)
        return;

    // A channel strip plays the sound, as a channel of the rack does when a
    // sample lands on it.
    if (const auto* channel = state_.findTrack(strip); channel != nullptr)
    {
        static_cast<void>(
            bus_.executeGroup(newProject::sampleOn(*channel, sample.value()),
                              domain::GroupOptions{tr("canal sampler : {1}", sample.value().name)}));
        selection_.selectTrack(strip);
        return;
    }

    // An insert or the Master: a new channel into it, one thing the user did, one Ctrl+Z.
    const auto trackId = domain::TrackId::generate();
    std::vector<std::unique_ptr<domain::Command>> commands;
    commands.push_back(
        std::make_unique<domain::AddTrack>(trackId, file.getFileNameWithoutExtension().toStdString()));
    commands.push_back(std::make_unique<domain::SetTrackSample>(trackId, sample.value()));
    if (strip != domain::ProjectState::masterTrackId())
        commands.push_back(std::make_unique<domain::SetTrackOutput>(trackId, strip));

    domain::GroupOptions group{};
    group.label = tr("canal sampler : {1}", sample.value().name);
    if (bus_.executeGroup(std::move(commands), group).ok())
        selection_.selectTrack(trackId);
}

MixerPanel::MixerPanel(const PanelContext& context)
    : tokens_(context.tokens)
    , lookAndFeel_(context.lookAndFeel)
    , bus_(context.bus)
    , state_(context.state)
    , project_(context.project)
    , selection_(context.selection)
    , proof_(context.proof)
    , clock_(context.clock)
    , mix_(context.mix)
    , plugins_(context.plugins)
    , samples_(context.samples)
    , levels_(context.levels)
    , titled_(context.titled)
    , content_(std::make_unique<Content>(context.tokens))
    , stripsOption_(context.mixerStrips)
    , buses_(context.buses)
{
    setLookAndFeel(&lookAndFeel_);
    setOpaque(true); // paint() fills the whole rectangle: what is behind is never painted

    addAndMakeVisible(addBus_);
    addBus_.setButtonText(tr("＋ Nouvel insert"));
    addBus_.onClick = [this]
    {
        // The caller names what it creates, here as everywhere.
        const std::string name = tr("Insert {1}", state_.buses().size() + 1);
        static_cast<void>(bus_.execute(std::make_unique<domain::AddBus>(domain::TrackId::generate(), name)));
    };

    addAndMakeVisible(mixButton_);
    mixButton_.setButtonText(tr("Mixer le morceau"));
    // One button: « Mixer le morceau » starts, and while it runs the same place cancels.
    mixButton_.onClick = [this]
    {
        const auto stage = mix_.stage();
        if (stage == MixHost::Stage::measuring || stage == MixHost::Stage::deciding ||
            stage == MixHost::Stage::verifying)
            mix_.cancel();
        else if (stage == MixHost::Stage::ready && proposalBehind_)
        {
            proposalBehind_ = false;
            resized();
        }
        else
            mix_.start();
    };
    addAndMakeVisible(mixStatus_);
    mixStatus_.setJustificationType(juce::Justification::centredRight);
    mixStatus_.setColour(juce::Label::textColourId, tokens_.colour("color.text.tertiary"));

    addAndMakeVisible(viewport_);
    viewport_.setViewedComponent(content_.get(), false);
    viewport_.setScrollBarsShown(false, true);
    viewport_.setScrollBarThickness(tokens_.integer("metric.scrollbar.thickness"));
    viewport_.onMoved = [this] { showStripsInView(); };

    proposal_ = std::make_unique<MixProposalView>(mix_, state_, tokens_, lookAndFeel_);
    addChildComponent(*proposal_);

    auto inside = context;
    inside.titled = true; // the mixer's header says where it is
    busPanel_ = std::make_unique<BusPanel>(inside);
    addChildComponent(*busPanel_);
    flux_ = std::make_unique<FluxPanel>(inside);
    addChildComponent(*flux_);
    fluxRequests_ = selection_.fluxRequests();
    for (auto [button, text, shown] : {std::tuple{&fluxView_, tr("Flux"), View::flux},
                                       std::tuple{&stripsView_, tr("Tranches"), View::strips},
                                       std::tuple{&proposeBuses_, tr("Proposer des inserts"), View::buses}})
    {
        button->setButtonText(text);
        button->setWantsKeyboardFocus(false);
        button->onClick = [this, shown] { showView(shown); };
        addAndMakeVisible(*button);
    }
    const auto foldSaid = [this](bool compact)
    {
        foldFlux_.setButtonText(tr(compact ? "Déplier" : "Replier"));
        foldFlux_.setIcon(compact ? Icon::unfold : Icon::fold);
        foldFlux_.setTooltip(tr(compact ? "Déplier : chaque état entre deux effets, la chaîne entière"
                                        : "Replier : la chaîne sans les états entre deux effets"));
    };
    foldSaid(false);
    foldFlux_.setWantsKeyboardFocus(false);
    foldFlux_.onClick = [this, foldSaid]
    {
        auto* flux = dynamic_cast<FluxPanel*>(flux_.get());
        flux->setCompact(!flux->compact());
        foldSaid(flux->compact());
    };
    addChildComponent(foldFlux_);
    mix_.addChangeListener(this);
    selection_.addChangeListener(this);
    proof_.addChangeListener(this);
    stripsOption_.addChangeListener(this);
    // The strips first when the machine offers them: the flux is one click away, and F3.
    if (stripsOption_.offered())
    {
        view_ = View::strips;
        selection_.setFluxShown(false);
    }
    pageRequests_ = proof_.pageRequests();

    project_.addChangeListener(this);
    levels_.addChangeListener(this);
    reconcile();
    refresh();
}

MixerPanel::~MixerPanel()
{
    selection_.removeChangeListener(this);
    proof_.removeChangeListener(this);
    stripsOption_.removeChangeListener(this);
    mix_.removeChangeListener(this);
    levels_.removeChangeListener(this);
    project_.removeChangeListener(this);
    setLookAndFeel(nullptr);
}

InsertSlots* MixerPanel::insertsOf(domain::TrackId strip) const
{
    for (const auto& shown : strips_)
        if (shown->id() == strip)
            return &shown->inserts();
    if (master_ != nullptr && master_->id() == strip)
        return &master_->inserts();
    return nullptr;
}

juce::Component* MixerPanel::stripOf(domain::TrackId strip) const
{
    for (const auto& shown : strips_)
        if (shown->id() == strip)
            return shown.get();
    if (master_ != nullptr && master_->id() == strip)
        return master_.get();
    return nullptr;
}

void MixerPanel::showStrip(domain::TrackId strip)
{
    if (const auto* shown = stripOf(strip); shown != nullptr)
        viewport_.setViewPosition(shown->getX(), 0);
}

std::vector<juce::Component*> MixerPanel::strips() const
{
    std::vector<juce::Component*> all;
    for (const auto& strip : strips_)
        all.push_back(strip.get());
    if (master_ != nullptr)
        all.push_back(master_.get());
    return all;
}

void MixerPanel::changeListenerCallback(juce::ChangeBroadcaster* source)
{
    // « Proposer des inserts » from the Proof panel: this view.
    if (source == &proof_)
    {
        if (proof_.pageRequests() != pageRequests_)
        {
            pageRequests_ = proof_.pageRequests();
            if (proof_.page() == "buses")
                showView(View::buses);
        }
        return;
    }

    // « Tranches » switched off while shown: the flux takes its place.
    if (source == &stripsOption_)
    {
        if (!stripsOption_.offered() && view_ == View::strips)
            showView(View::flux);
        else
            resized();
        return;
    }

    // « Voir dans le flux », or F3: the flux, here.
    if (source == &selection_)
    {
        if (selection_.fluxRequests() != fluxRequests_)
        {
            fluxRequests_ = selection_.fluxRequests();
            showView(View::flux);
        }
        return;
    }

    if (source == &mix_)
    {
        const auto stage = mix_.stage();
        const auto running = stage == MixHost::Stage::measuring || stage == MixHost::Stage::deciding ||
                             stage == MixHost::Stage::verifying;
        // A new mix, or none: its proposal in front again.
        if (running || stage == MixHost::Stage::idle)
            proposalBehind_ = false;
        mixStatus_.setText(stage == MixHost::Stage::idle ? juce::String::fromUTF8(mix_.status().c_str())
                                                         : juce::String{},
                           juce::dontSendNotification);
        // Laid out again when the stage changes, not at each step of a measure.
        if (std::exchange(laidStage_, stage) != stage)
            resized();
        return;
    }
    if (source == &levels_)
    {
        const auto meters = levels_.meters();
        const auto show = [&meters](Strip& strip)
        {
            const auto wanted = strip.id() == domain::ProjectState::masterTrackId()
                                    ? std::string{LevelSource::masterStrip}
                                    : strip.id().toString();
            const auto found =
                std::find_if(meters.begin(),
                             meters.end(),
                             [&wanted](const StripMeter& meter) { return meter.strip == wanted; });
            strip.showMeter(found != meters.end() ? *found : StripMeter{wanted});
        };
        for (auto& strip : strips_)
            show(*strip);
        if (master_ != nullptr)
            show(*master_);
        return;
    }

    // The project, every message, notes included: a plugin's host that stopped
    // says so by a message that may come with notes, and its slot must say
    // « arrêté ». Read, each strip compares what it shows (1 to 8 ms for 129
    // strips).

    // A strip that comes or goes, or moves, is placed again; the others are kept.
    std::vector<domain::TrackId> ids;
    for (const auto& track : state_.tracks())
        ids.push_back(track.id);
    for (const auto& bus : state_.buses())
        ids.push_back(bus.id);
    if (ids != shownIds_)
        reconcile();
    refresh();
}

std::optional<MixerPanel::StripFacts> MixerPanel::factsOf(domain::TrackId strip) const
{
    for (const auto& shown : strips_)
        if (shown->id() == strip)
            return shown->facts();
    if (master_ != nullptr && master_->id() == strip)
        return master_->facts();
    return std::nullopt;
}

void MixerPanel::frame()
{
    // A fader following its line moves once per image, so a fade reads as a
    // movement and not a series of jumps. Stopped with no line to follow,
    // every strip already shows the project: follow() finds nothing to move
    // and repaints nothing.
    //
    // And the meters fall, on the fluid pace, between two readings.
    const auto now = FrameTicker::nowMs();
    for (auto& strip : strips_)
    {
        strip->follow();
        strip->advanceMeter(now);
    }
    if (master_ != nullptr)
    {
        master_->follow();
        master_->advanceMeter(now);
    }
}

void MixerPanel::reconcile()
{
    // Each strip kept by its identity, never by its rank: only a new channel or insert
    // gets a strip made, only one gone loses it, and the row is put back in the project's order.
    // Every strip remade at each track or insert added was 0.5 to 2.9 s on a project of 129 strips.
    readBuses();
    std::vector<std::unique_ptr<Strip>> kept;
    kept.swap(strips_);
    shownIds_.clear();
    const auto take = [this, &kept](domain::TrackId id, Strip::Kind kind)
    {
        const auto found =
            std::find_if(kept.begin(),
                         kept.end(),
                         [id, kind](const auto& strip)
                         { return strip != nullptr && strip->id() == id && strip->kind() == kind; });
        if (found != kept.end())
            strips_.push_back(std::move(*found));
        else
        {
            strips_.push_back(std::make_unique<Strip>(*this, id, kind));
            content_->addAndMakeVisible(*strips_.back());
        }
        shownIds_.push_back(id);
    };
    for (const auto& track : state_.tracks())
        take(track.id, Strip::Kind::channel);
    for (const auto& bus : state_.buses())
        take(bus.id, Strip::Kind::bus);
    kept.clear(); // the strips of what is gone

    if (master_ == nullptr)
    {
        master_ = std::make_unique<Strip>(*this, domain::ProjectState::masterTrackId(), Strip::Kind::master);
        addAndMakeVisible(*master_);
    }

    resized();
}

void MixerPanel::readBuses()
{
    // The inserts as their rows and labels say them, read once for all the strips.
    std::vector<std::pair<domain::TrackId, std::string>> buses;
    for (const auto& bus : state_.buses())
        buses.emplace_back(bus.id, bus.name);
    if (buses != busesSeen_)
    {
        busesSeen_ = std::move(buses);
        ++busesRead_;
    }
}

void MixerPanel::refresh()
{
    readBuses();

    // A colour follows the order of the lines: a line moved repaints the strips it recolours.
    std::vector<int> before;
    for (const auto& track : state_.tracks())
        before.push_back(colours_.ofTrack(track.id));
    colours_.refresh(state_);
    for (std::size_t index = 0; index < before.size(); ++index)
        if (before[index] != colours_.ofTrack(state_.tracks()[index].id))
        {
            repaint();
            break;
        }
    for (auto& strip : strips_)
        strip->refresh();
    if (master_ != nullptr)
        master_->refresh();
}

void MixerPanel::paint(juce::Graphics& g)
{
    g.fillAll(tokens_.colour("color.surface.sunken"));

    auto header = getLocalBounds().removeFromTop(tokens_.integer("metric.panel.headerHeight"));
    g.setColour(tokens_.colour("color.surface.panel"));
    g.fillRect(header);
    g.setColour(tokens_.colour("color.border.hairline"));
    g.fillRect(header.removeFromBottom(tokens_.integer("stroke.hairline")));

    if (!titled_)
    {
        header.removeFromLeft(tokens_.integer("space.md"));
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.setFont(lookAndFeel_.typography().caps("font.size.micro"));
        g.drawText("MIXER", header, juce::Justification::centredLeft, false);
    }
}

void MixerPanel::showView(View view)
{
    view_ = view;
    proposalBehind_ = mix_.stage() == MixHost::Stage::ready;
    selection_.setFluxShown(view == View::flux);
    // Asked at once: the page that waited for « Chercher » said nothing.
    if (view == View::buses && buses_.stage() == BusHost::Stage::idle && buses_.proposals().empty())
        buses_.propose();
    resized();
}

void MixerPanel::resized()
{
    auto area = getLocalBounds();
    auto header = area.removeFromTop(tokens_.integer("metric.panel.headerHeight"));
    header = header.reduced(tokens_.integer("space.xs"));
    mixButton_.setBounds(header.removeFromRight(tokens_.integer("metric.mixer.newBusWidth")));
    header.removeFromRight(tokens_.integer("space.xs"));
    addBus_.setBounds(header.removeFromRight(tokens_.integer("metric.mixer.newBusWidth")));
    header.removeFromRight(tokens_.integer("space.xs"));
    stripsView_.setVisible(stripsOption_.offered());
    for (auto* button : {&proposeBuses_, &stripsView_, &fluxView_})
    {
        if (!button->isVisible())
            continue;
        button->setBounds(header.removeFromRight(tokens_.integer("metric.mixer.newBusWidth")));
        header.removeFromRight(tokens_.integer("space.xs"));
    }
    foldFlux_.setBounds(header.removeFromRight(header.getHeight()));
    header.removeFromRight(tokens_.integer("space.xs"));
    header.removeFromLeft(tokens_.integer("metric.mixer.headerButtonWidth"));
    mixStatus_.setBounds(header);

    // A mix running or proposed takes the place of the view, until another view
    // is chosen: then « Proposition » brings it back.
    const auto stage = mix_.stage();
    const auto running = stage == MixHost::Stage::measuring || stage == MixHost::Stage::deciding ||
                         stage == MixHost::Stage::verifying;
    const auto proposing = stage != MixHost::Stage::idle && !proposalBehind_;
    proposalShown_ = proposing;
    mixButton_.setButtonText(running                                             ? tr("Annuler")
                             : stage == MixHost::Stage::ready && proposalBehind_ ? tr("Proposition")
                                                                                 : tr("Mixer le morceau"));
    foldFlux_.setVisible(view_ == View::flux && !proposing);
    fluxView_.setToggleState(view_ == View::flux && !proposing, juce::dontSendNotification);
    stripsView_.setToggleState(view_ == View::strips && !proposing, juce::dontSendNotification);
    proposeBuses_.setToggleState(view_ == View::buses && !proposing, juce::dontSendNotification);
    proposal_->setVisible(proposing);
    if (proposing)
        proposal_->setBounds(area);
    const auto buses = view_ == View::buses && !proposing;
    busPanel_->setVisible(buses);
    if (buses)
        busPanel_->setBounds(area);
    const auto flux = view_ == View::flux && !proposing;
    flux_->setVisible(flux);
    if (flux)
        flux_->setBounds(area);
    const auto strips = view_ == View::strips && !proposing;
    viewport_.setVisible(strips);
    if (master_ != nullptr)
        master_->setVisible(strips);

    // The Master at the right end, set apart from the others.
    if (master_ != nullptr)
    {
        master_->setBounds(area.removeFromRight(tokens_.integer("metric.mixer.stripWidth")));
        area.removeFromRight(tokens_.integer("space.sm"));
    }

    viewport_.setBounds(area);
    content_->place(strips_, std::max(1, area.getHeight() - tokens_.integer("metric.scrollbar.thickness")));
    showStripsInView();
}

void MixerPanel::showStripsInView()
{
    // The view and as much again on each side: a strip makes its rows of sends there, before the
    // hand scrolls it in. A row is 0.4 ms to make, and a tall page holds some twenty a strip:
    // those of 129 strips at once would hold the screen a second.
    const auto near = viewport_.getViewArea().expanded(std::max(1, viewport_.getViewWidth()), 0);
    for (auto& strip : strips_)
        strip->setInView(strip->getBounds().intersects(near));
}

} // namespace daw::ui
