// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/PromptReader.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace daw::ui
{

PromptReader::Reading PromptReader::parse(std::string_view text, bool hasNotes)
{
    Reading out;
    out.interpretation = domain::generation::LocalInterpreter::parse(text);

    // "plus sombre" asks to rework: its words are used, not ignored — when
    // there are notes to rework.
    if (!hasNotes)
        return out;
    std::vector<std::string> used;
    if (auto humanize = domain::generation::readHumanize(text); humanize.has_value())
    {
        out.humanize = true;
        used = std::move(*humanize);
    }
    else if (auto asked = domain::generation::readTransform(text); asked.has_value())
    {
        out.transform = asked->transform;
        used = std::move(asked->words);
    }
    auto& ignored = out.interpretation.ignored;
    ignored.erase(std::remove_if(ignored.begin(),
                                 ignored.end(),
                                 [&used](const std::string& word)
                                 {
                                     std::string lower = word;
                                     for (auto& c : lower)
                                         c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                                     return std::find(used.begin(), used.end(), lower) != used.end();
                                 }),
                  ignored.end());
    return out;
}

} // namespace daw::ui
