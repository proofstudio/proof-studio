// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/Numbers.h"

#include "daw/domain/Tr.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace daw::domain
{

char decimalMark() noexcept
{
    return language() == Language::english ? '.' : ',';
}

std::string written(double value, int decimals)
{
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%.*f", decimals, value);
    std::string said{text.data()};
    std::replace(said.begin(), said.end(), '.', decimalMark());
    if (said.front() == '-' && said.find_first_of("123456789") == std::string::npos)
        said.erase(0, 1);
    return said;
}

std::string quoted(std::string_view name)
{
    return tr("« {1} »", name);
}

std::string colon()
{
    return tr(" : ");
}

std::string semicolon()
{
    return tr(" ; ");
}

std::string percent(int value)
{
    return tr("{1} %", value);
}

std::string panWord(double pan)
{
    const auto share = written(std::abs(pan) * 100.0, 0);
    if (share == "0")
        return tr("centre");
    return pan < 0.0 ? tr("{1} % G", share) : tr("{1} % D", share);
}

} // namespace daw::domain
