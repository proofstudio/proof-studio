// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/SampleTuning.h"

#include "daw/domain/Tr.h"
#include "daw/domain/kit/Choice.h"

#include <cmath>

namespace daw::ui
{

namespace sample = domain::sample;

namespace
{

// Within a cent of the note, a proposal would be heard as nothing.
constexpr double closeEnoughCents = 1.0;

} // namespace

std::string describePitch(int pitchClass, double cents)
{
    const auto whole = static_cast<long>(std::lround(cents));
    const auto name = domain::kit::noteName(pitchClass);
    if (whole == 0)
        return name;
    // The typographic minus, as describeCents writes it.
    return tr(whole < 0 ? "{1} \xE2\x88\x92 {2} cents" : "{1} + {2} cents", name, std::labs(whole));
}

SampleTuning tuningOf(const domain::kit::Features& measured,
                      const sample::SampleEdit& edit,
                      double projectBpm,
                      int targetClass)
{
    SampleTuning tuning;
    tuning.targetClass = targetClass;
    if (!measured.pitched || measured.pitchClass < 0)
    {
        tuning.measured = tr("pas de hauteur claire : rien \xC3\xA0 accorder");
        return tuning;
    }

    // What is heard: the note of the file, moved by what the edit gives it.
    const auto heard = sample::heardCents(edit, projectBpm);
    const auto total = measured.pitchClass * 100.0 + measured.cents + heard;
    const auto nearest = std::lround(total / 100.0);
    tuning.pitched = true;
    tuning.heardClass = static_cast<int>(((nearest % 12) + 12) % 12);
    tuning.heardCents = total - static_cast<double>(nearest) * 100.0;
    tuning.measured = describePitch(tuning.heardClass, tuning.heardCents);

    tuning.shiftCents = sample::tuningCents(tuning.heardClass, tuning.heardCents, targetClass);
    const auto target = domain::kit::noteName(targetClass);
    if (std::abs(tuning.shiftCents) < closeEnoughCents)
    {
        tuning.said = tr("d\xC3\xA9j\xC3\xA0 en {1}", target);
        return tuning;
    }

    auto proposed = edit;
    proposed.pitchCents = sample::pitchCentsFor(edit, heard + tuning.shiftCents, projectBpm);
    // The page's pitch goes two octaves either way: past it, nothing to propose.
    if (std::abs(proposed.pitchCents) > sample::highestPitchCents)
        return tuning;
    tuning.proposed = proposed;
    tuning.said = tr("{1} pour {2}", sample::describeCents(tuning.shiftCents), target);
    return tuning;
}

std::optional<int> tunedClassOf(const domain::SampleRef& sample,
                                const std::function<std::optional<domain::kit::Features>()>& measure,
                                double bpm)
{
    const auto& edit = sample.edit;
    if (!edit.has_value() || edit->pitchCents == 0.0)
        return std::nullopt;
    const auto kept = measure();
    if (!kept.has_value())
        return std::nullopt;
    const auto heard = tuningOf(*kept, *edit, bpm, 0);
    if (!heard.pitched || std::abs(heard.heardCents) > 5.0)
        return std::nullopt;
    return heard.heardClass;
}

std::string
tuneOnto(domain::SampleRef& sample, const domain::kit::Features& measured, double bpm, int tunedClass)
{
    const auto tuning = tuningOf(measured, {}, bpm, tunedClass);
    const auto note = domain::kit::noteName(tunedClass);
    if (tuning.proposed.has_value())
    {
        sample.edit = tuning.proposed;
        return tr("accordé en {1} : {2}", note, tuning.said);
    }
    return tuning.pitched ? tuning.said : tr("pas de hauteur claire : pas accordé en {1}", note);
}

} // namespace daw::ui
