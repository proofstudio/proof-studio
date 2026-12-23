// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/Tr.h"

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>

namespace daw
{
namespace
{

struct Hash
{
    using is_transparent = void;
    std::size_t operator()(std::string_view text) const noexcept
    {
        return std::hash<std::string_view>{}(text);
    }
};

using Table = std::unordered_map<std::string, std::string, Hash, std::equal_to<>>;

std::atomic<Language> chosenLanguage{Language::french};
std::atomic<const Table*> englishTable{nullptr};

std::mutex& guard()
{
    static std::mutex mutex;
    return mutex;
}

// Every table ever read: what `tr` gave out points into them.
std::vector<std::unique_ptr<const Table>>& tables()
{
    static std::vector<std::unique_ptr<const Table>> kept;
    return kept;
}

std::set<std::string, std::less<>>& missing()
{
    static std::set<std::string, std::less<>> keys;
    return keys;
}

// "..." from `at`, which is left after the closing quote. False when there is none.
bool quotedText(std::string_view line, std::size_t& at, std::string& out)
{
    at = line.find('"', at);
    if (at == std::string_view::npos)
        return false;
    for (++at; at < line.size(); ++at)
    {
        if (line[at] == '"')
        {
            ++at;
            return true;
        }
        if (line[at] != '\\' || at + 1 == line.size())
        {
            out += line[at];
            continue;
        }
        ++at;
        out += line[at] == 'n' ? '\n' : line[at] == 't' ? '\t' : line[at];
    }
    return false;
}

Table read(std::string_view text)
{
    Table out;
    while (!text.empty())
    {
        const auto end = text.find('\n');
        const auto line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (line.empty() || line.front() != '"')
            continue; // a comment, a title, an empty line

        std::size_t at = 0;
        std::string french;
        std::string english;
        if (quotedText(line, at, french) && line.find('=', at) != std::string_view::npos &&
            quotedText(line, at, english))
            out.insert_or_assign(std::move(french), std::move(english));
    }
    return out;
}

std::string_view withoutSense(std::string_view text) noexcept
{
    return text.substr(0, text.find("##"));
}

std::string_view found(std::string_view french)
{
    if (language() == Language::french || french.empty())
        return withoutSense(french);
    if (const auto* table = englishTable.load(std::memory_order_acquire); table != nullptr)
        if (const auto line = table->find(french); line != table->end())
            return line->second;
    const std::lock_guard lock{guard()};
    missing().emplace(french);
    return withoutSense(french);
}

// "{1}", "{1|one|many}", "{1<2|one|many}": what stands between the braces, `inside`.
bool put(std::string_view inside, const std::vector<std::string>& values, std::string& out)
{
    std::size_t digits = 0;
    std::size_t index = 0;
    while (digits < inside.size() && inside[digits] >= '0' && inside[digits] <= '9')
        index = index * 10 + static_cast<std::size_t>(inside[digits++] - '0');
    if (digits == 0 || index == 0 || index > values.size())
        return false;

    const auto& value = values[index - 1];
    inside.remove_prefix(digits);
    if (inside.empty())
    {
        out += value;
        return true;
    }
    const bool zeroIsOne = inside.substr(0, 2) == "<2";
    if (zeroIsOne)
        inside.remove_prefix(2);
    const auto cut = inside.find('|', 1);
    if (inside.empty() || inside.front() != '|' || cut == std::string_view::npos)
        return false;

    auto number = value;
    for (auto& character : number)
        if (character == ',')
            character = '.';
    const auto counted = std::abs(std::strtod(number.c_str(), nullptr));
    out += (zeroIsOne ? counted < 2.0 : counted == 1.0) ? inside.substr(1, cut - 1) : inside.substr(cut + 1);
    return true;
}

} // namespace

Language language() noexcept
{
    return chosenLanguage.load(std::memory_order_acquire);
}

void setLanguage(Language chosen, std::string_view table)
{
    const std::lock_guard lock{guard()};
    if (chosen == Language::english)
    {
        tables().push_back(std::make_unique<const Table>(read(table)));
        englishTable.store(tables().back().get(), std::memory_order_release);
        missing().clear();
    }
    chosenLanguage.store(chosen, std::memory_order_release);
}

std::vector<std::string> missingWords()
{
    const std::lock_guard lock{guard()};
    return {missing().begin(), missing().end()};
}

Said tr(const char* french)
{
    return Said{found(french)};
}

Said tr(std::string_view french)
{
    return Said{found(french)};
}

std::string words::filled(std::string_view french, const std::vector<std::string>& values)
{
    auto text = found(french);
    std::string out;
    out.reserve(text.size() + 16 * values.size());
    while (!text.empty())
    {
        const auto open = text.find('{');
        const auto close = open == std::string_view::npos ? open : text.find('}', open);
        if (close == std::string_view::npos)
            break;
        out += text.substr(0, open);
        if (!put(text.substr(open + 1, close - open - 1), values, out))
            out += text.substr(open, close - open + 1);
        text.remove_prefix(close + 1);
    }
    out += text;
    return out;
}

} // namespace daw
