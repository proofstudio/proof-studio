// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/panels/InsertSlots.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/ui/EffectPickerView.h"
#include "daw/ui/model/AutomationEditing.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace daw::ui
{
namespace
{

juce::String text(const std::string& value)
{
    return juce::String::fromUTF8(value.c_str());
}

using domain::written;

// What the slot says of an effect without opening it.
std::string summaryOf(const domain::PluginInstance& instance)
{
    if (instance.ref.format == domain::PluginRef::internalFormat)
    {
        if (instance.ref.identifier == domain::internal::equaliser)
        {
            const auto highPass = domain::internalValue(instance, domain::internal::highPassFrequency);
            int bands = 0;
            for (const auto gain : {domain::internal::lowGain,
                                    domain::internal::mid1Gain,
                                    domain::internal::mid2Gain,
                                    domain::internal::highGain})
                bands += domain::internalValue(instance, gain) != 0.0 ? 1 : 0;
            std::string said;
            if (highPass > domain::internal::highPassOff)
                said = tr("coupe-bas {1} Hz", written(highPass, 0));
            if (bands > 0)
                said += tr(said.empty() ? "{1}{1<2| bande| bandes}" : " · {1}{1<2| bande| bandes}", bands);
            return said.empty() ? tr("plat") : said;
        }
        if (instance.ref.identifier == domain::internal::compressor)
            return tr("seuil {1} dB · {2}:1",
                      written(domain::internalValue(instance, domain::internal::threshold), 0),
                      written(domain::internalValue(instance, domain::internal::ratio), 1));
        return {};
    }
    // A plugin of the person's: its settings mean nothing to the DAW.
    const auto touched = instance.params.size();
    if (touched == 0)
        return instance.state.digest.empty() ? tr("réglages d'origine") : tr("réglages gardés");
    return tr("{1}{1<2| réglage touché| réglages touchés}", touched);
}

} // namespace

InsertSlots::InsertSlots(const Tokens& tokens,
                         DawLookAndFeel& lookAndFeel,
                         domain::CommandBus& bus,
                         const domain::ProjectState& state,
                         PluginHost& plugins,
                         domain::TrackId strip)
    : tokens_(tokens)
    , lookAndFeel_(lookAndFeel)
    , bus_(bus)
    , state_(state)
    , plugins_(plugins)
    , strip_(strip)
{
    refresh();
}

void InsertSlots::refresh()
{
    slots_.clear();
    if (const auto* strip = state_.findStrip(strip_); strip != nullptr)
    {
        for (const auto& plugin : strip->plugins)
        {
            Slot slot;
            slot.id = plugin.id;
            slot.name = domain::shownName(plugin.ref);
            slot.summary = summaryOf(plugin);
            slot.bypassed = plugin.bypassed;
            slot.installed =
                plugin.ref.format == domain::PluginRef::internalFormat || plugins_.isInstalled(plugin.ref);
            slot.stopped = plugins_.stopped(plugin.id);
            slot.equaliser = plugin.ref.format == domain::PluginRef::internalFormat &&
                             plugin.ref.identifier == domain::internal::equaliser;
            slot.instance = plugin;
            slots_.push_back(std::move(slot));
        }
    }
    repaint();
}

int InsertSlots::rowHeight() const
{
    return tokens_.integer("metric.mixer.insertHeight");
}

int InsertSlots::rows() const
{
    return std::max(2, getHeight() / std::max(1, rowHeight()));
}

int InsertSlots::shownSlots() const
{
    const auto room = rows() - 1;
    const auto count = static_cast<int>(slots_.size());
    return count > room ? room - 1 : count;
}

std::optional<std::size_t> InsertSlots::slotAt(juce::Point<int> position) const
{
    const auto row = position.y / std::max(1, rowHeight());
    if (row < 0 || row >= shownSlots())
        return std::nullopt;
    return static_cast<std::size_t>(row);
}

bool InsertSlots::onDot(juce::Point<int> position) const
{
    return position.x < rowHeight();
}

bool InsertSlots::onAdd(juce::Point<int> position) const
{
    return addArea().contains(position);
}

bool InsertSlots::takesEffects() const
{
    return state_.findTrack(strip_) == nullptr;
}

juce::Rectangle<int> InsertSlots::addArea() const
{
    if (!takesEffects())
        return {};
    const auto addRow = shownSlots() + (shownSlots() < static_cast<int>(slots_.size()) ? 1 : 0);
    return {0, addRow * rowHeight(), getWidth(), rowHeight()};
}

std::vector<std::string> InsertSlots::shown() const
{
    std::vector<std::string> lines;
    for (const auto& slot : slots_)
        lines.push_back(std::string{slot.bypassed ? "○ " : "● "} + slot.name +
                        (slot.summary.empty() ? "" : " · " + slot.summary) +
                        (slot.installed ? "" : tr(" · absent")) +
                        (slot.stopped.empty() ? "" : " · " + stoppedLine(slot.stopped)));
    if (takesEffects())
        lines.emplace_back(tr("＋ effet"));
    return lines;
}

// --- the gestures ----------------------------------------------------------------

void InsertSlots::toggleBypass(std::size_t slot)
{
    if (slot < slots_.size())
        static_cast<void>(bus_.execute(
            std::make_unique<domain::SetPluginBypassed>(slots_[slot].id, !slots_[slot].bypassed)));
}

void InsertSlots::remove(std::size_t slot)
{
    if (slot < slots_.size())
        static_cast<void>(bus_.execute(std::make_unique<domain::RemovePlugin>(slots_[slot].id)));
}

void InsertSlots::move(std::size_t from, std::size_t to)
{
    if (from < slots_.size() && to < slots_.size() && from != to)
        static_cast<void>(bus_.execute(std::make_unique<domain::MovePlugin>(slots_[from].id, to)));
}

void InsertSlots::insert(const domain::PluginRef& ref)
{
    // The identifier is made here and travels in the payload: a replay
    // rebuilds this instance, not another one.
    domain::PluginInstance instance{};
    instance.id = domain::PluginId::generate();
    instance.ref = ref;
    static_cast<void>(bus_.execute(std::make_unique<domain::InsertPlugin>(strip_, instance, slots_.size())));
}

void InsertSlots::open(std::size_t slot)
{
    if (slot >= slots_.size() || !plugins_.hasEditor(slots_[slot].id))
        return;
    // Beside its case: the case's row, on the screen.
    const auto row = rowHeight();
    const auto area =
        localAreaToGlobal(juce::Rectangle<int>{0, static_cast<int>(slot) * row, getWidth(), row});
    plugins_.openEditorNear(slots_[slot].id, {area.getX(), area.getY(), area.getWidth(), area.getHeight()});
}

// --- the mouse ---------------------------------------------------------------------

void InsertSlots::mouseDown(const juce::MouseEvent& event)
{
    pressed_ = slotAt(event.getPosition());
    dropAt_.reset();
    dragging_ = false;
    if (event.mods.isPopupMenu() && pressed_.has_value())
    {
        showSlotMenu(*pressed_);
        pressed_.reset();
    }
}

void InsertSlots::mouseDrag(const juce::MouseEvent& event)
{
    if (!pressed_.has_value() || event.getDistanceFromDragStart() < rowHeight() / 2)
        return;
    dragging_ = true;
    const auto row =
        std::clamp(event.getPosition().y / std::max(1, rowHeight()), 0, std::max(0, shownSlots() - 1));
    dropAt_ = static_cast<std::size_t>(row);
    repaint();
}

void InsertSlots::mouseUp(const juce::MouseEvent& event)
{
    const auto pressed = pressed_;
    const auto dropAt = dropAt_;
    const auto dragged = dragging_;
    pressed_.reset();
    dropAt_.reset();
    dragging_ = false;
    repaint();

    if (event.mods.isPopupMenu())
        return;
    if (dragged && pressed.has_value() && dropAt.has_value())
    {
        move(*pressed, *dropAt);
        return;
    }
    if (pressed.has_value() && onDot(event.getPosition()) && slotAt(event.getPosition()) == pressed)
    {
        toggleBypass(*pressed);
        return;
    }
    // A plugin whose host stopped: one click gives it a new one.
    if (pressed.has_value() && slotAt(event.getPosition()) == pressed && *pressed < slots_.size() &&
        !slots_[*pressed].stopped.empty())
    {
        plugins_.relaunch(slots_[*pressed].id);
        return;
    }
    if (!pressed.has_value() && onAdd(event.getPosition()))
        showAddMenu();
}

void InsertSlots::mouseMove(const juce::MouseEvent& event)
{
    const auto over = onAdd(event.getPosition());
    setMouseCursor(over ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    if (over != overAdd_)
    {
        overAdd_ = over;
        repaint(addArea());
    }
}

void InsertSlots::mouseExit(const juce::MouseEvent& event)
{
    juce::ignoreUnused(event);
    if (overAdd_)
    {
        overAdd_ = false;
        repaint(addArea());
    }
}

bool InsertSlots::isInterestedInDragSource(const SourceDetails& details)
{
    return takesEffects() && EffectPickerView::fromDrag(details.description).has_value();
}

void InsertSlots::itemDropped(const SourceDetails& details)
{
    if (const auto ref = EffectPickerView::fromDrag(details.description); ref.has_value())
        insert(*ref);
}

void InsertSlots::mouseDoubleClick(const juce::MouseEvent& event)
{
    if (const auto slot = slotAt(event.getPosition()); slot.has_value() && !onDot(event.getPosition()))
        open(*slot);
}

void InsertSlots::showSlotMenu(std::size_t slot)
{
    if (slot >= slots_.size())
        return;
    juce::PopupMenu menu;
    menu.addItem(1, tr("Ouvrir"), plugins_.hasEditor(slots_[slot].id));
    menu.addItem(2, tr(slots_[slot].bypassed ? "Rétablir##effet" : "Contourner"));
    menu.addSeparator();
    menu.addItem(3, tr("Retirer"));
    const auto id = slots_[slot].id;

    // The parameter the hand last moved first, as FL offers its last tweaked
    // one; then all of them, in the plugin's order.
    constexpr int lastTouchedItem = 4;
    constexpr int firstParameterItem = 100;
    const auto parameters = plugins_.parameters(id);
    const auto touched = plugins_.lastTouched(id);
    if (!parameters.empty())
    {
        menu.addSeparator();
        if (touched.has_value())
        {
            const auto found =
                std::find_if(parameters.begin(),
                             parameters.end(),
                             [&touched](const auto& parameter) { return parameter.id == *touched; });
            if (found != parameters.end())
                menu.addItem(lastTouchedItem,
                             juce::String::fromUTF8((tr("Automatiser « {1} »", found->name)).c_str()));
        }
        juce::PopupMenu all;
        for (std::size_t index = 0; index < parameters.size(); ++index)
            all.addItem(firstParameterItem + static_cast<int>(index),
                        juce::String::fromUTF8(parameters[index].name.c_str()));
        menu.addSubMenu(tr("Automatiser…"), all);
    }

    menu.showMenuAsync(
        juce::PopupMenu::Options{}.withTargetComponent(this).withMousePosition(),
        [this, id, parameters, touched](int choice)
        {
            // Found again by its identifier: the chain may have
            // changed while the menu was open.
            for (std::size_t index = 0; index < slots_.size(); ++index)
            {
                if (slots_[index].id != id)
                    continue;
                if (choice == 1)
                    open(index);
                else if (choice == 2)
                    toggleBypass(index);
                else if (choice == 3)
                    remove(index);
                else if (choice == lastTouchedItem && touched.has_value())
                    static_cast<void>(automate(index, *touched));
                else if (choice >= firstParameterItem &&
                         static_cast<std::size_t>(choice - firstParameterItem) < parameters.size())
                    static_cast<void>(automate(
                        index, parameters[static_cast<std::size_t>(choice - firstParameterItem)].id));
                return;
            }
        });
}

domain::AutomationLineId InsertSlots::automate(std::size_t slot, const std::string& paramId)
{
    if (slot >= slots_.size())
        return {};
    const auto line = automationEditing::open(
        bus_, state_, domain::AutomationTarget::parameterOf(slots_[slot].id, paramId));
    if (!line.isNil() && onAutomationOpened)
        onAutomationOpened(line);
    return line;
}

void InsertSlots::showAddMenu()
{
    // The picker of the strip and of the flux, the same everywhere: one
    // types, or takes an effect of Proof Studio, a recent one, a family.
    juce::Component::SafePointer<InsertSlots> safe{this};
    EffectPickerView::open(*this,
                           addArea(),
                           tokens_,
                           lookAndFeel_,
                           plugins_,
                           [safe](const domain::PluginRef& ref)
                           {
                               if (safe != nullptr)
                                   safe->insert(ref);
                           });
}

// --- painting ----------------------------------------------------------------------

void InsertSlots::drawCurve(juce::Graphics& g,
                            const domain::PluginInstance& instance,
                            juce::Rectangle<int> area) const
{
    // 20 Hz to 20 kHz on a log scale, ±12 dB over the height: the curve the
    // engine plays, computed by the domain (equaliserGainDb).
    juce::Path curve;
    const auto width = std::max(2, area.getWidth());
    for (int x = 0; x < width; ++x)
    {
        const auto frequency = 20.0 * std::pow(1000.0, static_cast<double>(x) / (width - 1));
        const auto gain = std::clamp(domain::equaliserGainDb(instance, frequency), -12.0, 12.0);
        const auto y = static_cast<float>(area.getCentreY()) -
                       static_cast<float>(gain / 12.0) * (static_cast<float>(area.getHeight()) / 2.0f);
        if (x == 0)
            curve.startNewSubPath(static_cast<float>(area.getX()), y);
        else
            curve.lineTo(static_cast<float>(area.getX() + x), y);
    }
    g.strokePath(curve, juce::PathStrokeType{static_cast<float>(tokens_.integer("stroke.hairline"))});
}

void InsertSlots::paint(juce::Graphics& g)
{
    const auto row = rowHeight();
    const auto shown = shownSlots();
    g.setFont(lookAndFeel_.typography().sans("font.size.caption", "font.weight.regular"));

    for (int index = 0; index < shown; ++index)
    {
        const auto& slot = slots_[static_cast<std::size_t>(index)];
        auto area = juce::Rectangle<int>{0, index * row, getWidth(), row};
        if (pressed_ == static_cast<std::size_t>(index) && dragging_)
        {
            g.setColour(tokens_.colour("color.state.pressed"));
            g.fillRect(area);
        }

        auto dot = area.removeFromLeft(row).reduced(row / 4).toFloat();
        g.setColour(tokens_.colour(slot.bypassed ? "color.text.disabled" : "color.accent.primary"));
        if (slot.bypassed)
            g.drawEllipse(dot, static_cast<float>(tokens_.integer("stroke.hairline")));
        else
            g.fillEllipse(dot);

        const auto textColour = onItsWay(slot.stopped)                     ? "color.text.tertiary"
                                : !slot.installed || !slot.stopped.empty() ? "color.accent.danger"
                                : slot.bypassed                            ? "color.text.disabled"
                                                                           : "color.text.primary";
        // The name first: the curve or the summary only in
        // what it leaves, else not at all — « Com… seuil -… » read as nothing
        // in a narrow strip. The summary is in the slot's tooltip.
        const auto gap = tokens_.integer("space.xs");
        if (onItsWay(slot.stopped))
            skeleton_.paintBar(g, area.withSizeKeepingCentre(area.getWidth(), row / 2));
        const auto name = text(slot.name);
        const auto rest =
            area.getWidth() - juce::GlyphArrangement::getStringWidthInt(g.getCurrentFont(), name) - gap;
        if (slot.equaliser)
        {
            if (rest >= row)
            {
                auto curveArea = area.removeFromRight(std::min(rest, area.getWidth() / 2))
                                     .withTrimmedTop(row / 6)
                                     .withTrimmedBottom(row / 6);
                g.setColour(tokens_.colour(slot.bypassed ? "color.text.disabled" : "color.accent.primary"));
                drawCurve(g, slot.instance, curveArea);
            }
            g.setColour(tokens_.colour(textColour));
            g.drawText(name, area, juce::Justification::centredLeft, true);
        }
        else
        {
            const auto summary = text(!slot.stopped.empty() ? stoppedLine(slot.stopped)
                                      : slot.installed      ? slot.summary
                                                            : tr("absent"));
            const auto summaryWidth = juce::GlyphArrangement::getStringWidthInt(g.getCurrentFont(), summary);
            if (summaryWidth <= rest || !slot.installed || !slot.stopped.empty())
            {
                const auto summaryArea = area.removeFromRight(std::min(area.getWidth() / 2, summaryWidth));
                g.setColour(tokens_.colour("color.text.tertiary"));
                g.drawText(summary, summaryArea, juce::Justification::centredRight, true);
            }
            g.setColour(tokens_.colour(textColour));
            g.drawText(name, area.withTrimmedRight(gap), juce::Justification::centredLeft, true);
        }
    }

    auto next = shown;
    if (shown < static_cast<int>(slots_.size()))
    {
        g.setColour(tokens_.colour("color.text.tertiary"));
        g.drawText(tr("… {1} de plus, page Plugins", static_cast<int>(slots_.size()) - shown),
                   juce::Rectangle<int>{0, next * row, getWidth(), row},
                   juce::Justification::centredLeft,
                   true);
        ++next;
    }

    // The empty slot: a slot's outline, lit under the pointer, so that it
    // reads as a place to put something and not as a label.
    juce::ignoreUnused(next);
    if (takesEffects())
    {
        const auto add = addArea().reduced(tokens_.integer("stroke.hairline")).toFloat();
        const auto radius = static_cast<float>(tokens_.number("radius.sm"));
        if (overAdd_)
        {
            g.setColour(tokens_.colour("color.state.hover"));
            g.fillRoundedRectangle(add, radius);
        }
        g.setColour(tokens_.colour(overAdd_ ? "color.accent.primary" : "color.border.strong"));
        g.drawRoundedRectangle(add, radius, static_cast<float>(tokens_.integer("stroke.hairline")));
        g.setColour(tokens_.colour(overAdd_ ? "color.text.primary" : "color.text.secondary"));
        g.drawText(tr("＋ effet"), add.toNearestInt(), juce::Justification::centred, true);
    }

    // Where a dragged effect will land.
    if (dragging_ && dropAt_.has_value())
    {
        const auto down = pressed_.has_value() && *dropAt_ > *pressed_;
        const auto y = static_cast<int>(*dropAt_) * row + (down ? row : 0);
        g.setColour(tokens_.colour("color.state.focus"));
        g.fillRect(
            0, y - tokens_.integer("stroke.hairline"), getWidth(), 2 * tokens_.integer("stroke.hairline"));
    }
}

} // namespace daw::ui
