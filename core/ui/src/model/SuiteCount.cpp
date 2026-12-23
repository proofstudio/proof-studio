// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/SuiteCount.h"

#include <charconv>
#include <vector>

namespace daw::ui::suite
{
namespace
{

[[nodiscard]] std::string_view roleKey(domain::generation::Role role) noexcept
{
    switch (role)
    {
    case domain::generation::Role::melody:
        return "melody";
    case domain::generation::Role::bass:
        return "bass";
    case domain::generation::Role::chords:
        return "chords";
    case domain::generation::Role::rhythm:
        return "rhythm";
    }
    return "melody";
}

[[nodiscard]] std::vector<std::string_view> split(std::string_view text, char separator)
{
    std::vector<std::string_view> parts;
    while (true)
    {
        const auto at = text.find(separator);
        parts.push_back(text.substr(0, at));
        if (at == std::string_view::npos)
            return parts;
        text.remove_prefix(at + 1);
    }
}

[[nodiscard]] bool number(std::string_view text, int& out)
{
    const auto* end = text.data() + text.size();
    const auto [stop, error] = std::from_chars(text.data(), end, out);
    return error == std::errc{} && stop == end && out >= 0;
}

} // namespace

std::string keyOf(std::string_view source, domain::generation::Role role)
{
    return std::string{source} + "." + std::string{roleKey(role)};
}

void add(Counts& counts, const std::string& key, Outcome outcome)
{
    auto& count = counts[key];
    switch (outcome)
    {
    case Outcome::shown:
        ++count.shown;
        break;
    case Outcome::kept:
        ++count.kept;
        break;
    case Outcome::refused:
        ++count.refused;
        break;
    }
}

std::string write(const Counts& counts)
{
    std::string out;
    for (const auto& [key, count] : counts)
        out += (out.empty() ? "" : ";") + key + "=" + std::to_string(count.shown) + "/" +
               std::to_string(count.kept) + "/" + std::to_string(count.refused);
    return out;
}

Counts read(std::string_view text)
{
    Counts counts;
    for (const auto pair : split(text, ';'))
    {
        const auto equal = pair.find('=');
        if (equal == std::string_view::npos || equal == 0)
            continue;
        const auto values = split(pair.substr(equal + 1), '/');
        Count count{};
        if (values.size() != 3 || !number(values[0], count.shown) || !number(values[1], count.kept) ||
            !number(values[2], count.refused))
            continue;
        counts[std::string{pair.substr(0, equal)}] = count;
    }
    return counts;
}

} // namespace daw::ui::suite
