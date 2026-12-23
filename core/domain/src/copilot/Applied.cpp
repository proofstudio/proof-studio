// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/copilot/Applied.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/project/InternalEffects.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw::domain::copilot
{
namespace
{

// A number as the screen writes it: a decimal comma, a true minus sign,
// no trailing zero.
std::string number(double value, int decimals)
{
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.*f", decimals, std::abs(value));
    std::string text{buffer};
    if (text.find('.') != std::string::npos)
    {
        while (text.back() == '0')
            text.pop_back();
        if (text.back() == '.')
            text.pop_back();
    }
    for (auto& character : text)
        if (character == '.')
            character = decimalMark();
    const bool negative = value < 0.0 && text != "0";
    return negative ? "\xE2\x88\x92" + text : text;
}

const Track* stripAt(const ProjectState& state, const Value& payload)
{
    const auto text = payload.stringAt("trackId");
    if (!text)
        return nullptr;
    const auto id = TrackId::parse(text.value());
    return id ? state.findStrip(id.value()) : nullptr;
}

// The strip a plugin is on, and the plugin.
std::pair<const Track*, const PluginInstance*> pluginAt(const ProjectState& state, const Value& payload)
{
    const auto text = payload.stringAt("pluginId");
    if (!text)
        return {nullptr, nullptr};
    const auto id = PluginId::parse(text.value());
    if (!id)
        return {nullptr, nullptr};

    const auto search = [&](const Track& strip) -> const PluginInstance*
    {
        for (const auto& plugin : strip.plugins)
            if (plugin.id == id.value())
                return &plugin;
        return nullptr;
    };
    for (const auto* strips : {&state.tracks(), &state.buses()})
        for (const auto& strip : *strips)
            if (const auto* found = search(strip))
                return {&strip, found};
    if (const auto* found = search(state.master()))
        return {&state.master(), found};
    return {nullptr, nullptr};
}

std::string onStrip(const Track* strip)
{
    return strip != nullptr ? tr(" sur {1}", quoted(strip->name)) : std::string{};
}

std::string phraseOf(const ProjectState& state,
                     const CommandQueue::Step& step,
                     const std::function<std::string(std::string_view)>& labelOf)
{
    const auto& payload = step.payload;
    const auto* strip = stripAt(state, payload);
    const auto name = strip != nullptr ? quoted(strip->name) : std::string{"?"};

    if (step.type == "track.add" && strip != nullptr)
        return tr("piste {1} ajoutée", name);
    if (step.type == "track.set_volume" && strip != nullptr)
        return tr("volume de {1} : {2} dB", name, number(strip->volumeDb, 1));
    if (step.type == "track.set_pan" && strip != nullptr)
    {
        const auto pan = strip->pan;
        if (std::abs(pan) < 0.005)
            return tr("pan de {1} : au centre", name);
        return tr(pan < 0.0 ? "pan de {1} : {2} % à gauche" : "pan de {1} : {2} % à droite",
                  name,
                  number(std::abs(pan) * 100.0, 0));
    }
    // The sounds of the MCP door: the sound a channel plays, its tuning.
    if (step.type == "track.set_sample" && strip != nullptr && strip->sample.has_value())
        return tr("son de {1} : {2}", name, quoted(strip->sample->name));
    if (step.type == "sample.edit" && strip != nullptr && strip->sample.has_value())
    {
        const auto& edit = strip->sample->edit;
        if (!edit.has_value() || edit->pitchCents == 0)
            return tr("réglage du son de {1}", name);
        return tr("son de {1} transposé de {2} demi-tons", name, number(edit->pitchCents / 100.0, 2));
    }
    // A glide is said with what will play it: a sample glides, anything else as it can.
    if (step.type == "note.set_glide")
    {
        const auto clipText = payload.stringAt("clipId");
        const auto clipId = clipText ? ClipId::parse(clipText.value()) : Result<ClipId>{clipText.error()};
        const auto* clip = clipId ? state.findClip(clipId.value()) : nullptr;
        const auto* track = clip != nullptr ? state.findTrack(clip->trackId) : nullptr;
        const auto* ids = payload.find("noteIds");
        const auto count = ids != nullptr && ids->asArray() != nullptr ? ids->asArray()->size() : 0;
        const auto glide = payload.boolAt("glide");
        if (track != nullptr && count > 0 && glide)
            return tr(glide.value() && !track->sample.has_value()
                          ? "{1}{1| note de | notes de }{2}{3} (sans sample sur ce canal : le synthé ou le "
                            "plugin glisse s'il le sait)"
                          : "{1}{1| note de | notes de }{2}{3}",
                      count,
                      quoted(track->name),
                      (glide.value() ? (count == 1 ? tr(" glisse") : tr(" glissent"))
                                     : (count == 1 ? tr(" ne glisse plus") : tr(" ne glissent plus"))));
    }
    if (step.type == "track.set_muted" && strip != nullptr)
        return tr(strip->muted ? "{1} coupée" : "{1} rétablie", name);
    if (step.type == "lane.set_muted")
    {
        const auto text = payload.stringAt("laneId");
        const auto laneId = text ? LaneId::parse(text.value()) : Result<LaneId>{text.error()};
        const auto index = laneId ? state.laneIndex(laneId.value()) : Result<std::size_t>{laneId.error()};
        if (index)
        {
            const auto& lane = state.lanes()[index.value()];
            return tr(lane.muted ? "ligne {1} coupée" : "ligne {1} rendue",
                      (lane.name.empty() ? std::to_string(index.value() + 1) : quoted(lane.name)));
        }
    }
    if (step.type == "plugin.insert")
    {
        if (const auto* plugin = payload.find("plugin"))
            if (const auto instance = PluginInstance::fromValue(*plugin); instance)
                return tr("{1} posé{2}", shownName(instance.value().ref), onStrip(strip));
    }
    if (step.type == "plugin.set_parameter")
    {
        const auto [owner, plugin] = pluginAt(state, payload);
        const auto paramId = payload.stringAt("paramId");
        // The value the plugin holds after the group: a parameter written
        // twice is said once, with the value it kept.
        const auto* held = plugin != nullptr && paramId ? plugin->findParam(paramId.value()) : nullptr;
        if (held != nullptr)
        {
            const auto value = held->value;
            if (plugin->ref.format == PluginRef::internalFormat)
                if (const auto* effect = findInternalEffect(plugin->ref.identifier))
                    if (const auto* parameter = effect->find(paramId.value()))
                        return tr("{1} de {2}{3} : {4}{5}",
                                  tr(parameter->label),
                                  tr(effect->name),
                                  onStrip(owner),
                                  number(value, 1),
                                  (parameter->unit == ":1" ? ":1" : " " + std::string{parameter->unit}));
            return tr("{1} de {2}{3} : {4} %",
                      quoted(paramId.value()),
                      shownName(plugin->ref),
                      onStrip(owner),
                      number(value * 100.0, 0));
        }
    }

    auto label = labelOf ? labelOf(step.type) : step.type;
    if (label.empty())
        label = step.type;
    return label + onStrip(strip);
}

} // namespace

std::vector<std::string> describeApplied(const ProjectState& state,
                                         const std::vector<CommandQueue::Step>& steps,
                                         const std::function<std::string(std::string_view)>& labelOf)
{
    // What the model says of a generation is checked against this number.
    const auto notes = std::count_if(
        steps.begin(), steps.end(), [](const CommandQueue::Step& step) { return step.type == "note.add"; });

    std::vector<std::string> phrases;
    phrases.reserve(steps.size());
    for (const auto& step : steps)
    {
        auto phrase = step.type == "note.add" && notes > 1 ? tr("{1} notes ajoutées", notes)
                                                           : phraseOf(state, step, labelOf);
        if (std::find(phrases.begin(), phrases.end(), phrase) == phrases.end())
            phrases.push_back(std::move(phrase));
    }
    return phrases;
}

} // namespace daw::domain::copilot
