// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/live/AudioAdvice.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/live/Timeline.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>

namespace daw::domain::live
{
namespace
{

// A number of milliseconds the French way: one decimal, a comma.
std::string milliseconds(double seconds)
{
    return written(seconds * 1000.0, 1) + " ms";
}

const AudioDriver* find(const std::vector<AudioDriver>& drivers, std::string_view type)
{
    for (const auto& driver : drivers)
    {
        if (driver.type == type)
            return &driver;
    }
    return nullptr;
}

// Less wait at worst; on a tie, the driver then the buffer, so the advice
// is the same for the same trials.
bool waitsLess(const CardTrial& lhs, const CardTrial& rhs)
{
    const auto a = worstKeyToEar(lhs);
    const auto b = worstKeyToEar(rhs);
    if (a != b)
        return a < b;
    if (lhs.type != rhs.type)
        return lhs.type < rhs.type;
    return lhs.buffer < rhs.buffer;
}

} // namespace

std::vector<TrialSetup> trialSetups(const std::vector<AudioDriver>& drivers)
{
    std::vector<TrialSetup> setups;
    if (const auto* shared = find(drivers, sharedDriver); shared != nullptr && !shared->buffers.empty())
        setups.push_back({std::string{sharedDriver}, shared->buffers.front()});
    if (const auto* low = find(drivers, lowLatencyDriver); low != nullptr)
    {
        for (const auto size : low->buffers)
        {
            if (size > 0 && size <= 480)
                setups.push_back({std::string{lowLatencyDriver}, size});
        }
    }
    if (const auto* exclusive = find(drivers, exclusiveDriver);
        exclusive != nullptr && !exclusive->buffers.empty())
    {
        bool any = false;
        for (const auto wanted : exclusiveTrials)
        {
            if (std::find(exclusive->buffers.begin(), exclusive->buffers.end(), wanted) !=
                exclusive->buffers.end())
            {
                setups.push_back({std::string{exclusiveDriver}, wanted});
                any = true;
            }
        }
        if (!any)
            setups.push_back({std::string{exclusiveDriver},
                              *std::min_element(exclusive->buffers.begin(), exclusive->buffers.end())});
    }
    return setups;
}

bool held(const CardTrial& trial) noexcept
{
    return trial.timing.blocks >= trialMinBlocks && trial.timing.late == 0;
}

bool exclusiveDrops(const std::vector<CardTrial>& trials) noexcept
{
    bool tried = false;
    for (const auto& trial : trials)
    {
        if (trial.type != exclusiveDriver || trial.timing.blocks < trialMinBlocks)
            continue;
        if (held(trial))
            return false;
        tried = true;
    }
    return tried;
}

double worstKeyToEar(const CardTrial& trial) noexcept
{
    if (trial.sampleRate <= 0.0 || trial.buffer <= 0)
        return 0.0;
    const auto block = trial.buffer / trial.sampleRate;
    const auto margin = std::max(Timeline::marginSeconds, Timeline::marginShare * block);
    const auto overshoot = std::max(0.0, trial.timing.worstSeconds - block - margin);
    return block + margin + overshoot + trial.outputSeconds;
}

int closestBuffer(const std::vector<int>& buffers, int wanted)
{
    int best = 0;
    for (const auto size : buffers)
    {
        if (size <= 0)
            continue;
        if (best == 0 || std::abs(size - wanted) < std::abs(best - wanted) ||
            (std::abs(size - wanted) == std::abs(best - wanted) && size < best))
            best = size;
    }
    return best;
}

std::string cardOf(const std::string& output)
{
    // The first « ( » opens the card, which may hold brackets of its own:
    // « Haut-parleurs (Realtek(R) Audio) ».
    const auto open = output.find(" (");
    if (open == std::string::npos || open == 0 || output.size() < open + 4 || output.back() != ')')
        return output;
    return output.substr(open + 2, output.size() - open - 3);
}

AudioAdvice advise(const std::vector<CardTrial>& trials, const std::string& currentType, int currentBuffer)
{
    AudioAdvice advice;
    advice.type = currentType;
    advice.buffer = currentBuffer;

    if (trials.empty())
    {
        advice.already = true;
        advice.sentence =
            tr("Pas encore mesurée : « Tester ma carte » essaie chaque réglage quelques secondes, "
               "le son coupé, et conseille celui qui tient.");
        return advice;
    }
    advice.measured = true;

    std::optional<CardTrial> best;
    std::optional<CardTrial> bestSmall;
    for (const auto& trial : trials)
    {
        if (!held(trial))
            continue;
        if (!best.has_value() || waitsLess(trial, *best))
            best = trial;
        if (trial.buffer <= advisedMaxBuffer && (!bestSmall.has_value() || waitsLess(trial, *bestSmall)))
            bestSmall = trial;
    }
    if (bestSmall.has_value())
        best = bestSmall;

    const auto dropped =
        std::count_if(trials.begin(), trials.end(), [](const CardTrial& trial) { return !held(trial); });
    const std::string said =
        tr("{1} réglages essayés, {2}{2<2| décroche| décrochent}", trials.size(), dropped);

    if (!best.has_value())
    {
        advice.already = true;
        advice.sentence = tr("Aucun réglage n'a tenu sans décrocher ({1}) : on garde {2}, {3} échantillons.",
                             said,
                             currentType,
                             currentBuffer);
        return advice;
    }

    advice.type = best->type;
    advice.buffer = best->buffer;
    advice.silencesOthers = best->type == exclusiveDriver;
    advice.already = advice.type == currentType && advice.buffer == currentBuffer;
    advice.sentence =
        tr(advice.silencesOthers
               ? "{1}, {2} échantillons : au pire {3} de la touche à l'oreille, sans un décrochage ({4}). "
                 "Les autres logiciels se taisent tant que Proof Studio joue."
               : "{1}, {2} échantillons : au pire {3} de la touche à l'oreille, sans un décrochage ({4}).",
           best->type,
           best->buffer,
           milliseconds(worstKeyToEar(*best)),
           said);
    if (advice.already)
        advice.sentence = tr("Réglage conseillé, déjà en place. {1}", advice.sentence);
    return advice;
}

std::string describeLatency(double playSeconds, bool measured, double outputSeconds)
{
    return tr(measured ? "de la touche au premier échantillon rendu : {1} (mesuré) ; la carte déclare {2} ; "
                         "de la touche à l'oreille : {3}"
                       : "de la touche au premier échantillon rendu : {1} (attente du jeu) ; la carte "
                         "déclare {2} ; de la touche à l'oreille : {3}",
              milliseconds(playSeconds),
              milliseconds(outputSeconds),
              milliseconds(playSeconds + outputSeconds));
}

Value toValue(const std::vector<CardTrial>& trials)
{
    Value::Array items;
    for (const auto& trial : trials)
    {
        items.push_back(Value::object({{"type", Value{trial.type}},
                                       {"buffer", Value{trial.buffer}},
                                       {"rate", Value{trial.sampleRate}},
                                       {"output", Value{trial.outputSeconds}},
                                       {"blocks", Value{trial.timing.blocks}},
                                       {"size", Value{trial.timing.lastSize}},
                                       {"mean", Value{trial.timing.meanSeconds}},
                                       {"worst", Value{trial.timing.worstSeconds}},
                                       {"late", Value{trial.timing.late}}}));
    }
    return Value::array(std::move(items));
}

std::vector<CardTrial> trialsFromValue(const Value& value)
{
    std::vector<CardTrial> trials;
    const auto* items = value.asArray();
    if (items == nullptr)
        return trials;
    for (const auto& item : *items)
    {
        const auto type = item.stringAt("type");
        const auto buffer = item.intAt("buffer");
        const auto rate = item.doubleAt("rate");
        const auto output = item.doubleAt("output");
        const auto blocks = item.intAt("blocks");
        const auto size = item.intAt("size");
        const auto mean = item.doubleAt("mean");
        const auto worst = item.doubleAt("worst");
        const auto late = item.intAt("late");
        // A trial written by another version, or damaged: left out whole.
        if (!type || !buffer || !rate || !output || !blocks || !size || !mean || !worst || !late)
            continue;
        CardTrial trial;
        trial.type = type.value();
        trial.buffer = static_cast<int>(buffer.value());
        trial.sampleRate = rate.value();
        trial.outputSeconds = output.value();
        trial.timing.blocks = blocks.value();
        trial.timing.lastSize = static_cast<int>(size.value());
        trial.timing.meanSeconds = mean.value();
        trial.timing.worstSeconds = worst.value();
        trial.timing.late = late.value();
        trials.push_back(std::move(trial));
    }
    return trials;
}

} // namespace daw::domain::live
