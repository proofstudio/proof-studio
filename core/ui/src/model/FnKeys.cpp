// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/FnKeys.h"

#include <cctype>

namespace daw::ui::fnkeys
{

namespace
{

bool machineHasBattery = false;

[[nodiscard]] bool wordByte(char byte) noexcept
{
    // ASCII only: the bytes of « and of a no-break space stand against a key (« F5 »), and are not letters.
    const auto value = static_cast<unsigned char>(byte);
    return value < 0x80 && std::isalnum(value) != 0;
}

// The length of « F1 » to « F12 » at `at`, 0 when no key stands there.
[[nodiscard]] std::size_t keyAt(std::string_view text, std::size_t at) noexcept
{
    if (text[at] != 'F' || (at > 0 && wordByte(text[at - 1])))
        return 0;
    std::size_t digits = 0;
    while (at + 1 + digits < text.size() &&
           std::isdigit(static_cast<unsigned char>(text[at + 1 + digits])) != 0)
        ++digits;
    if (digits == 0 || digits > 2 || text[at + 1] == '0')
        return 0;
    if (digits == 2 && (text[at + 1] != '1' || text[at + 2] > '2'))
        return 0;
    const auto end = at + 1 + digits;
    if (end < text.size() && wordByte(text[end]))
        return 0;
    return 1 + digits;
}

} // namespace

std::string withFn(std::string_view text)
{
    constexpr std::string_view fn{"Fn+"};
    std::string out;
    out.reserve(text.size() + fn.size());
    for (std::size_t at = 0; at < text.size();)
    {
        const auto length = keyAt(text, at);
        if (length == 0)
        {
            out.push_back(text[at++]);
            continue;
        }
        if (at < fn.size() || text.substr(at - fn.size(), fn.size()) != fn)
            out.append(fn);
        out.append(text.substr(at, length));
        at += length;
    }
    return out;
}

std::string said(std::string_view text)
{
    return machineHasBattery ? withFn(text) : std::string{text};
}

void setBattery(bool battery) noexcept
{
    machineHasBattery = battery;
}

bool battery() noexcept
{
    return machineHasBattery;
}

} // namespace daw::ui::fnkeys
