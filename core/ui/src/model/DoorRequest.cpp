// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/DoorRequest.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/copilot/DoorTools.h"
#include "daw/ui/model/CopilotRequest.h"

#include <cstdint>
#include <random>
#include <utility>

namespace daw::ui::door
{
namespace
{

using domain::Value;

domain::Result<Step> sampleSet(const domain::ProjectState& state, const Value& payload)
{
    auto set = domain::copilot::readSampleSet(state, payload);
    if (!set)
        return set.error();
    auto edit = set.value().edit.isNeutral() ? std::optional<domain::sample::SampleEdit>{}
                                             : std::optional<domain::sample::SampleEdit>{set.value().edit};
    Step out{};
    if (set.value().trackId.has_value())
        out.commands.push_back(std::make_unique<domain::EditSample>(*set.value().trackId, std::move(edit)));
    else
        out.commands.push_back(std::make_unique<domain::EditSample>(*set.value().clipId, std::move(edit)));
    return out;
}

domain::Result<Step> drumsWrite(const domain::ProjectState& state, const Value& payload)
{
    auto written = domain::copilot::readDrumsWrite(state, payload);
    if (!written)
        return written.error();
    Step out{};
    const auto* clip = state.findClip(written.value().clipId);
    const auto* track = clip != nullptr ? state.findTrack(clip->trackId) : nullptr;
    out.told = tr("{1} coups de batterie sur « {2} »",
                  written.value().notes.size(),
                  (track != nullptr ? track->name : std::string{}));
    out.commands = copilot::writeCommands(state, written.value());
    return out;
}

domain::Result<Step> drumsStyle(const domain::ProjectState& state, const Value& payload)
{
    auto styled = domain::copilot::readDrumsStyle(state, payload);
    if (!styled)
        return styled.error();
    Step out{};
    out.told = styled.value().name + domain::colon();
    for (std::size_t index = 0; index < styled.value().rows.size(); ++index)
    {
        for (auto& command : copilot::writeCommands(state, styled.value().rows[index]))
            out.commands.push_back(std::move(command));
        out.told += (index == 0 ? "" : ", ") + styled.value().parts[index];
    }
    return out;
}

domain::Result<Step> notesHumanize(const domain::ProjectState& state, const Value& payload)
{
    // The chance drawn here, by the caller, as Ctrl+H draws it: the rules are a pure function of it.
    std::random_device device;
    const auto seed = (static_cast<std::uint64_t>(device()) << 32U) | device();
    auto commands = domain::copilot::readHumanize(state, payload, seed);
    if (!commands)
        return commands.error();
    Step out{};
    out.commands = std::move(commands).value();
    out.told = tr("humanisé comme Ctrl+H");
    return out;
}

} // namespace

bool needsSounds(std::string_view type)
{
    namespace tools = domain::copilot;
    return type == tools::samplerAddName || type == tools::samplerReplaceName ||
           type == tools::sampleTuneName;
}

domain::Result<Step> commandsOf(const domain::ProjectState& state, const domain::CommandQueue::Step& step)
{
    namespace tools = domain::copilot;
    if (step.type == tools::sampleSetName)
        return sampleSet(state, step.payload);
    if (step.type == tools::drumsWriteName)
        return drumsWrite(state, step.payload);
    if (step.type == tools::drumsStyleName)
        return drumsStyle(state, step.payload);
    if (step.type == tools::notesHumanizeName)
        return notesHumanize(state, step.payload);
    return domain::fail(domain::ErrorCode::notFound, tr("pas un outil de la porte : {1}", step.type));
}

} // namespace daw::ui::door
