// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/sample/SampleEdit.h"

#include "daw/domain/Tr.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>

namespace daw::domain::sample
{
namespace
{

constexpr std::array<std::string_view, 3> stretchTokens{"none", "tempo", "ratio"};

bool finite(std::initializer_list<double> numbers)
{
    return std::all_of(numbers.begin(), numbers.end(), [](double number) { return std::isfinite(number); });
}

Result<bool> optionalFlag(const Value& value, std::string_view key)
{
    if (value.find(key) == nullptr)
        return false;
    return value.boolAt(key);
}

Result<double> optionalNumber(const Value& value, std::string_view key, double fallback)
{
    if (value.find(key) == nullptr)
        return fallback;
    return value.doubleAt(key);
}

bool alnum(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) != 0;
}

} // namespace

bool SampleEdit::isNeutral() const noexcept
{
    // A stretch turned off keeps nothing of its numbers, and the mode only
    // matters to a pitch or a stretch: « Aucun » after « Rapport » is no edit.
    auto heard = *this;
    if (heard.stretch == Stretch::none)
    {
        heard.ratio = SampleEdit{}.ratio;
        heard.sampleBpm = SampleEdit{}.sampleBpm;
        if (heard.pitchCents == 0.0)
            heard.resample = SampleEdit{}.resample;
    }
    return heard == SampleEdit{};
}

Result<void> SampleEdit::validate(double fileSeconds) const
{
    if (!finite({startSeconds, endSeconds, fadeInSeconds, fadeOutSeconds, pitchCents, ratio, sampleBpm}))
        return fail(ErrorCode::invalidArgument, "a sample edit is made of numbers");
    // A start at or past the file's end keeps nothing: the 5 ms below refuse it.
    if (startSeconds < 0.0)
        return fail(ErrorCode::invalidArgument, "a sample starts inside its file");
    if (endSeconds != 0.0 && (endSeconds <= startSeconds || endSeconds > fileSeconds + 1e-9))
        return fail(ErrorCode::invalidArgument, "a sample ends after its start, inside its file");
    const auto kept = keptSeconds(*this, fileSeconds);
    if (kept < shortestKeptSeconds - 1e-12)
        return fail(ErrorCode::invalidArgument, "a sample keeps 5 ms at least");
    if (fadeInSeconds < 0.0 || fadeOutSeconds < 0.0 || fadeInSeconds + fadeOutSeconds > kept + 1e-9)
        return fail(ErrorCode::invalidArgument, "the fades of a sample fit in the part kept");
    if (std::abs(pitchCents) > highestPitchCents)
        return fail(ErrorCode::invalidArgument, "a sample is transposed by two octaves at most");
    if (ratio < lowestRatio || ratio > highestRatio)
        return fail(ErrorCode::invalidArgument, "a sample is stretched from 0.25 to 4 times its length");
    if (sampleBpm < lowestSampleBpm || sampleBpm > highestSampleBpm)
        return fail(ErrorCode::invalidArgument, "a sample's tempo is from 20 to 999 BPM");
    return {};
}

Value SampleEdit::toValue() const
{
    return Value::object({{"startSeconds", Value{startSeconds}},
                          {"endSeconds", Value{endSeconds}},
                          {"fadeInSeconds", Value{fadeInSeconds}},
                          {"fadeOutSeconds", Value{fadeOutSeconds}},
                          {"reverse", Value{reverse}},
                          {"normalize", Value{normalize}},
                          {"pitchCents", Value{pitchCents}},
                          {"stretch", Value{tokenOf(stretch)}},
                          {"ratio", Value{ratio}},
                          {"sampleBpm", Value{sampleBpm}},
                          {"resample", Value{resample}}});
}

Result<SampleEdit> SampleEdit::fromValue(const Value& value)
{
    if (!value.isObject())
        return fail(ErrorCode::invalidPayload, "a sample edit is an object");

    SampleEdit edit{};
    for (auto [key, target] : {std::pair{"startSeconds", &edit.startSeconds},
                               std::pair{"endSeconds", &edit.endSeconds},
                               std::pair{"fadeInSeconds", &edit.fadeInSeconds},
                               std::pair{"fadeOutSeconds", &edit.fadeOutSeconds},
                               std::pair{"pitchCents", &edit.pitchCents}})
    {
        auto number = optionalNumber(value, key, 0.0);
        if (!number)
            return number.error();
        *target = number.value();
    }
    auto ratio = optionalNumber(value, "ratio", 1.0);
    if (!ratio)
        return ratio.error();
    edit.ratio = ratio.value();
    auto bpm = optionalNumber(value, "sampleBpm", 120.0);
    if (!bpm)
        return bpm.error();
    edit.sampleBpm = bpm.value();

    auto reverse = optionalFlag(value, "reverse");
    if (!reverse)
        return reverse.error();
    edit.reverse = reverse.value();
    auto normalize = optionalFlag(value, "normalize");
    if (!normalize)
        return normalize.error();
    edit.normalize = normalize.value();
    if (value.find("resample") != nullptr)
    {
        auto resample = value.boolAt("resample");
        if (!resample)
            return resample.error();
        edit.resample = resample.value();
    }

    if (value.find("stretch") != nullptr)
    {
        auto token = value.stringAt("stretch");
        if (!token)
            return token.error();
        const auto found = std::find(stretchTokens.begin(), stretchTokens.end(), token.value());
        if (found == stretchTokens.end())
            return fail(ErrorCode::invalidPayload, "unknown stretch: " + token.value());
        edit.stretch = static_cast<Stretch>(std::distance(stretchTokens.begin(), found));
    }
    return edit;
}

std::string_view tokenOf(SampleEdit::Stretch stretch) noexcept
{
    return stretchTokens[static_cast<std::size_t>(stretch)];
}

double keptSeconds(const SampleEdit& edit, double fileSeconds) noexcept
{
    const auto end = edit.endSeconds > 0.0 ? std::min(edit.endSeconds, fileSeconds) : fileSeconds;
    return std::max(0.0, end - edit.startSeconds);
}

double timeFactor(const SampleEdit& edit, double projectBpm) noexcept
{
    switch (edit.stretch)
    {
    case SampleEdit::Stretch::ratio:
        return edit.ratio;
    case SampleEdit::Stretch::tempo:
        return projectBpm > 0.0 ? std::clamp(edit.sampleBpm / projectBpm, lowestRatio, highestRatio) : 1.0;
    case SampleEdit::Stretch::none:
    default:
        return 1.0;
    }
}

double playbackRate(const SampleEdit& edit, double projectBpm) noexcept
{
    if (!edit.resample)
        return 1.0;
    return std::exp2(edit.pitchCents / 1200.0) / timeFactor(edit, projectBpm);
}

double playedSeconds(const SampleEdit& edit, double fileSeconds, double projectBpm) noexcept
{
    const auto kept = keptSeconds(edit, fileSeconds);
    return edit.resample ? kept / playbackRate(edit, projectBpm) : kept * timeFactor(edit, projectBpm);
}

double heardCents(const SampleEdit& edit, double projectBpm) noexcept
{
    return edit.resample ? 1200.0 * std::log2(playbackRate(edit, projectBpm)) : edit.pitchCents;
}

double pitchCentsFor(const SampleEdit& edit, double heard, double projectBpm) noexcept
{
    return edit.resample ? heard + 1200.0 * std::log2(timeFactor(edit, projectBpm)) : heard;
}

std::optional<double> bpmInName(std::string_view name)
{
    std::optional<double> standalone;
    for (std::size_t at = 0; at < name.size();)
    {
        if (std::isdigit(static_cast<unsigned char>(name[at])) == 0)
        {
            ++at;
            continue;
        }
        auto end = at;
        while (end < name.size() && std::isdigit(static_cast<unsigned char>(name[end])) != 0)
            ++end;
        const auto before = at == 0 || !alnum(name[at - 1]);
        auto after = end;
        while (after < name.size() && name[after] == ' ')
            ++after;
        const auto bpmWord = after + 3 <= name.size() &&
                             std::tolower(static_cast<unsigned char>(name[after])) == 'b' &&
                             std::tolower(static_cast<unsigned char>(name[after + 1])) == 'p' &&
                             std::tolower(static_cast<unsigned char>(name[after + 2])) == 'm';
        const auto alone = end == name.size() || !alnum(name[end]);
        const auto number = std::atof(std::string{name.substr(at, end - at)}.c_str());
        if (before && (alone || bpmWord) && end - at <= 3 && number >= 60.0 && number <= 200.0)
        {
            if (bpmWord)
                return number; // « 140bpm » says it outright
            standalone = number;
        }
        at = end;
    }
    return standalone;
}

std::optional<double> bpmFromLength(double seconds, double projectBpm)
{
    std::optional<double> best;
    for (const auto bars : {1.0, 2.0, 4.0, 8.0, 16.0})
    {
        const auto bpm = bars * 4.0 * 60.0 / seconds;
        if (bpm < 70.0 || bpm > 180.0)
            continue;
        if (!best.has_value() ||
            std::abs(std::log(bpm / projectBpm)) < std::abs(std::log(*best / projectBpm)))
            best = bpm;
    }
    return best;
}

double tuningCents(int pitchClass, double cents, int targetClass) noexcept
{
    auto shift = std::fmod(targetClass * 100.0 - (pitchClass * 100.0 + cents), 1200.0);
    if (shift < -600.0)
        shift += 1200.0;
    if (shift >= 600.0)
        shift -= 1200.0;
    return shift;
}

std::string describeCents(double cents)
{
    const auto whole = static_cast<long>(std::lround(cents));
    if (whole == 0)
        return "0";
    const std::string minus = "\xE2\x88\x92"; // −, the typographic minus
    const auto sign = whole < 0 ? minus : std::string{"+"};
    const auto magnitude = std::labs(whole);
    const auto semitones = magnitude / 100;
    const auto rest = magnitude % 100;
    std::string out;
    if (semitones != 0)
        out += tr("{1}{2}{2| demi-ton| demi-tons}", sign, semitones);
    if (rest != 0)
        out += tr(out.empty() ? "{1}{2}{2| cent| cents}" : " {1}{2}{2| cent| cents}", sign, rest);
    return out;
}

} // namespace daw::domain::sample
