// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace daw::ui
{

// Where a launch that must not touch the person's machine keeps what it learns, from the words of its command
// line: a verification's own folder, else its throwaway settings (--reglages: the benches, which had written
// more than a thousand files among the person's). Nothing for the person's own launch:
// StyleLearning::defaultFolder().
[[nodiscard]] inline std::optional<std::string> throwawayLearning(const std::vector<std::string>& words)
{
    for (std::size_t index = 0; index + 1 < words.size(); ++index)
        if (words[index].rfind("--verify", 0) == 0)
            return words[index + 1];
    for (std::size_t index = 0; index + 1 < words.size(); ++index)
        if (words[index] == "--reglages")
            return words[index + 1];
    return std::nullopt;
}

} // namespace daw::ui
