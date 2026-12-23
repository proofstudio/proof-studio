// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/command/Command.h"
#include "daw/domain/project/ProjectState.h"

#include <memory>
#include <vector>

namespace daw::ui::patternFit
{

// How long a pattern lasts when its notes decide: one bar at least, past it the
// raw end of its last note, never rounded to the bar.
// No note: its length stays. A length set by hand (lengthFixed) is no longer
// moved by its notes.
[[nodiscard]] double fittedLength(const domain::Pattern& pattern, double beatsPerBar);

// A hand edit of notes, followed by a pattern.set_length for every pattern
// whose notes it changes and whose length no longer fits them: in one group,
// so one Ctrl+Z gives both back. The edit is tried on a copy of the state,
// never on the project; one that the copy refuses is left as it is, for the
// bus to refuse.
void fitLengths(const domain::ProjectState& state, std::vector<std::unique_ptr<domain::Command>>& commands);

} // namespace daw::ui::patternFit
