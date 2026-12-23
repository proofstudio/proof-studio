// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <concepts>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

// The two languages of the screen. The code says its sentences in French, the table
// `core/domain/anglais.txt` says them in English, and `tr` picks. In French the code's own text comes back:
// the table cannot change a French screen.
//
//   tr("Retour au début")
//   tr("Annuler##boîte")                      a word with two senses: what follows ## is never shown
//   tr("Cloner « {1} »", name)                the values, in the order each language wants
//   tr("{1} {1|note|notes}", count)           the first word when {1} is exactly 1, the second otherwise
//   tr("{1} {1<2|note ajoutée|notes ajoutées}", n)   the first below 2 : French counts zero as one
//   trKey("Nouvelle piste")                   a table built before the language is known: `tr` when it is
//   shown
//
// Never on the audio thread: the lookup allocates.
namespace daw
{

enum class Language
{
    french,
    english
};

[[nodiscard]] Language language() noexcept;

// The language, and the table it reads. Once, at launch, before any window and any thread. A line that
// cannot be read is skipped. `english` with an empty table shows French, and `missingWords` says it.
void setLanguage(Language chosen, std::string_view table = {});

// The keys asked for in English that the table does not hold, sorted, once each: `--verify-anglais` reads it.
[[nodiscard]] std::vector<std::string> missingWords();

// A text of the screen, with nothing to put in it. It lives as long as the process: a `std::string_view`
// taken from it never dangles.
class Said
{
public:
    constexpr Said() noexcept = default;
    constexpr Said(const char* text) noexcept // NOLINT: "" beside a tr, in a ?:
        : text_(text)
    {
    }
    constexpr explicit Said(std::string_view text) noexcept
        : text_(text)
    {
    }

    constexpr operator std::string_view() const noexcept { return text_; } // NOLINT
    operator std::string() const { return std::string{text_}; }            // NOLINT

    // A juce::String, which the domain may not name: any UTF-8 string that takes a std::string.
    template <typename Text>
        requires requires(const Text& text) { text.toRawUTF8(); } &&
                 std::constructible_from<Text, std::string>
    operator Text() const // NOLINT
    {
        return Text(std::string{text_});
    }

    [[nodiscard]] constexpr std::string_view view() const noexcept { return text_; }
    [[nodiscard]] constexpr bool empty() const noexcept { return text_.empty(); }

private:
    std::string_view text_;
};

// Added to what stands beside it, as the literal it replaces was.
[[nodiscard]] inline std::string operator+(const std::string& left, Said right)
{
    return left + std::string{right.view()};
}
[[nodiscard]] inline std::string operator+(Said left, const std::string& right)
{
    return std::string{left.view()} + right;
}
[[nodiscard]] inline std::string operator+(Said left, Said right)
{
    return std::string{left.view()} + std::string{right.view()};
}
[[nodiscard]] inline std::string operator+(const char* left, Said right)
{
    return left + std::string{right.view()};
}
[[nodiscard]] inline std::string operator+(Said left, const char* right)
{
    return std::string{left.view()} + right;
}
template <typename Text>
    requires requires(const Text& text) { text.toRawUTF8(); }
[[nodiscard]] Text operator+(const Text& left, Said right)
{
    return left + Text(std::string{right.view()});
}
template <typename Text>
    requires requires(const Text& text) { text.toRawUTF8(); }
[[nodiscard]] Text operator+(Said left, const Text& right)
{
    return Text(std::string{left.view()}) + right;
}

// Marks a text in a table that outlives the choice of the language. The hygiene check reads it as a `tr`.
[[nodiscard]] constexpr const char* trKey(const char* french) noexcept
{
    return french;
}

[[nodiscard]] Said tr(const char* french);
[[nodiscard]] Said tr(std::string_view french);
// A string about to die: in French, what comes back would point into it.
template <std::same_as<std::string> Dying>
Said tr(Dying&&) = delete;

namespace words
{

[[nodiscard]] std::string filled(std::string_view french, const std::vector<std::string>& values);

template <typename Value>
[[nodiscard]] std::string shown(const Value& value)
{
    if constexpr (std::is_integral_v<Value>)
        return std::to_string(value);
    else if constexpr (std::is_convertible_v<const Value&, std::string_view>)
        return std::string{static_cast<std::string_view>(value)};
    else
        return value.toStdString(); // a juce::String
}

} // namespace words

template <typename First, typename... Rest>
[[nodiscard]] std::string tr(std::string_view french, const First& first, const Rest&... rest)
{
    return words::filled(french, {words::shown(first), words::shown(rest)...});
}

} // namespace daw
