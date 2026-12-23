// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/copilot/PluginParameters.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/project/InternalEffects.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <utility>

namespace daw::domain::copilot
{
namespace
{

constexpr std::string_view insertType = "plugin.insert";
constexpr std::string_view setType = "plugin.set_parameter";

// Beyond this many, the refusal names the closest ones only: a synthesizer
// declares thousands, and the copilot has plugin.parameters for the rest.
constexpr std::size_t maxNamed = 80;

// What a normalised value may differ by and still be the value asked: a
// plugin rounds to its own steps (a switch, a list of choices).
constexpr double playedTolerance = 0.02;

std::string lowered(std::string_view text)
{
    std::string out{text};
    std::transform(out.begin(),
                   out.end(),
                   out.begin(),
                   [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
    return out;
}

// The plugins the steps know, by identifier: those of the project, then those
// the steps insert, in order.
class Plugins
{
public:
    explicit Plugins(const ProjectState& state)
        : state_{state}
    {
    }

    void note(const CommandQueue::Step& step)
    {
        if (step.type != insertType)
            return;
        const auto* plugin = step.payload.find("plugin");
        if (plugin == nullptr)
            return;
        auto instance = PluginInstance::fromValue(*plugin);
        if (instance)
            inserted_[instance.value().id.toString()] = instance.value().ref;
    }

    [[nodiscard]] std::optional<PluginRef> refOf(const std::string& pluginId) const
    {
        if (const auto found = inserted_.find(pluginId); found != inserted_.end())
            return found->second;
        if (auto parsed = PluginId::parse(pluginId); parsed)
        {
            if (const auto* plugin = state_.findPlugin(parsed.value()); plugin != nullptr)
                return plugin->ref;
        }
        return std::nullopt;
    }

private:
    const ProjectState& state_;
    std::map<std::string, PluginRef> inserted_;
};

std::string listOf(const std::vector<DeclaredParameter>& parameters, std::size_t limit)
{
    std::string text;
    const auto shown = std::min(limit, parameters.size());
    for (std::size_t index = 0; index < shown; ++index)
    {
        if (!text.empty())
            text += ", ";
        text += parameters[index].id + " " + quoted(parameters[index].name);
    }
    if (shown < parameters.size())
        text += tr(", et {1} autres (plugin.parameters)", parameters.size() - shown);
    return text;
}

std::string percent(double value)
{
    return domain::percent(static_cast<int>(std::lround(value * 100.0)));
}

} // namespace

std::optional<ParameterRefusal> checkPluginParameters(const ProjectState& state,
                                                      const std::vector<CommandQueue::Step>& steps,
                                                      const DeclaredParametersOf& declared)
{
    if (!declared)
        return std::nullopt;

    Plugins plugins{state};
    for (std::size_t index = 0; index < steps.size(); ++index)
    {
        const auto& step = steps[index];
        plugins.note(step);
        if (step.type != setType)
            continue;

        const auto pluginId = step.payload.stringAt("pluginId");
        const auto paramId = step.payload.stringAt("paramId");
        if (!pluginId || !paramId)
            continue; // the command refuses its own payload

        const auto ref = plugins.refOf(pluginId.value());
        if (!ref.has_value() || ref->format == PluginRef::internalFormat)
            continue; // the domain checks an internal effect's parameters itself

        const auto parameters = declared(*ref);
        if (!parameters.has_value())
            continue;

        const auto exists = std::any_of(parameters->begin(),
                                        parameters->end(),
                                        [&paramId](const DeclaredParameter& parameter)
                                        { return parameter.id == paramId.value(); });
        if (exists)
            continue;

        std::string message =
            tr("« {1} » n'est pas un identifiant de paramètre de {2}.", paramId.value(), shownName(*ref));

        // The usual mistake: the name the person says, given as the identifier.
        const auto wanted = lowered(paramId.value());
        std::vector<DeclaredParameter> close;
        for (const auto& parameter : *parameters)
        {
            const auto name = lowered(parameter.name);
            if (name == wanted || name.find(wanted) != std::string::npos ||
                (!name.empty() && wanted.find(name) != std::string::npos))
                close.push_back(parameter);
        }
        if (!close.empty())
            message += tr(" Paramètres de ce nom (identifiant « nom ») : {1}.", listOf(close, maxNamed));
        else
            message += tr(" Ses paramètres (identifiant « nom ») : {1}.", listOf(*parameters, maxNamed));
        message += tr(" Donne l'identifiant comme paramId.");

        return ParameterRefusal{index, std::move(message)};
    }
    return std::nullopt;
}

Value describeParameters(const PluginRef& ref, const std::vector<DeclaredParameter>& parameters)
{
    Value::Array list;
    list.reserve(parameters.size());
    for (const auto& parameter : parameters)
        list.push_back(Value::object({{"id", Value{parameter.id}}, {"name", Value{parameter.name}}}));
    return Value::object(
        {{"plugin", Value{shownName(ref)}},
         {"note", Value{std::string{tr("paramId prend id ; la valeur est normalisée, de 0 à 1.")}}},
         {"parameters", Value::array(std::move(list))}});
}

std::vector<UnplayedParameter> unplayedParameters(const ProjectState& state,
                                                  const std::vector<CommandQueue::Step>& steps,
                                                  const PlayedParameter& played)
{
    std::vector<UnplayedParameter> unplayed;
    if (!played)
        return unplayed;

    // The last value written to each parameter, in the order first written.
    std::vector<std::pair<std::string, std::string>> order;
    std::map<std::pair<std::string, std::string>, double> wanted;
    for (const auto& step : steps)
    {
        if (step.type != setType)
            continue;
        const auto pluginId = step.payload.stringAt("pluginId");
        const auto paramId = step.payload.stringAt("paramId");
        const auto value = step.payload.doubleAt("value");
        if (!pluginId || !paramId || !value)
            continue;
        const auto key = std::make_pair(pluginId.value(), paramId.value());
        if (wanted.find(key) == wanted.end())
            order.push_back(key);
        wanted[key] = value.value();
    }

    for (const auto& key : order)
    {
        auto pluginId = PluginId::parse(key.first);
        if (!pluginId)
            continue;
        const auto* plugin = state.findPlugin(pluginId.value());
        if (plugin == nullptr || plugin->ref.format == PluginRef::internalFormat)
            continue;

        const auto reading = played(pluginId.value(), key.second);
        if (!reading.followed)
            continue;

        const auto value = wanted[key];
        if (reading.value.has_value() && std::abs(*reading.value - value) <= playedTolerance)
            continue;

        unplayed.push_back(
            UnplayedParameter{pluginId.value(), shownName(plugin->ref), key.second, value, reading.value});
    }
    return unplayed;
}

std::string describeUnplayed(const std::vector<UnplayedParameter>& unplayed)
{
    std::string text;
    for (const auto& entry : unplayed)
    {
        if (!text.empty())
            text += " ";
        if (entry.played.has_value())
            text += tr("Attention : {1} joue le paramètre « {2} » à {3}, pas à {4} comme demandé.",
                       entry.pluginName,
                       entry.paramId,
                       percent(*entry.played),
                       percent(entry.wanted));
        else
            text += tr("Attention : {1} n'a pas de paramètre « {2} » ; ce réglage n'est pas joué.",
                       entry.pluginName,
                       entry.paramId);
    }
    return text;
}

} // namespace daw::domain::copilot
