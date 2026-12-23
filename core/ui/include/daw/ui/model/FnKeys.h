// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <string>
#include <string_view>

namespace daw::ui::fnkeys
{

// How an F key is said: on a machine that has a
// battery, a laptop, the F row is most often behind Fn, so « F5 » is said « Fn+F5 » — menus, tips, F1, the
// wheel; on a desktop, « F5 ». Proof cannot know a locked Fn: such a laptop reads one « Fn+ » too many, and
// the key alone works too. What is written (docs/gestes.md, the F1 table) stays « F5 »: only what is shown
// goes through said().

// Every « F1 » to « F12 » of the text that stands as a key (no letter or digit against it, no « Fn+ » before
// it already), with « Fn+ » before it.
[[nodiscard]] std::string withFn(std::string_view text);

// withFn() on a machine with a battery, the text as it is otherwise.
[[nodiscard]] std::string said(std::string_view text);

// What the application read at launch; false until then, and for a whole verification.
void setBattery(bool battery) noexcept;
[[nodiscard]] bool battery() noexcept;

} // namespace daw::ui::fnkeys
