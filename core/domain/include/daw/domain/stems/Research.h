// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <optional>

namespace daw::domain::stems
{

// The research models: HTDemucs separates best, but Meta gives
// its weights for research only; ADTOF puts drums in notes, for non-commercial use. Both serve only after the
// person's yes, asked once and kept on the machine; Spleeter otherwise, and drums are then not put in notes.
//
// What a separation or a transcription does, from what is asked and what the machine says. Pure: the caller
// asks, separates or refuses.
enum class Way
{
    ask,    // never asked: the box first, then the same call again
    fast,   // Spleeter
    best,   // HTDemucs
    refuse, // drums in notes without ADTOF: said, nothing done
};

struct Asked
{
    bool best = false;            // « Séparer en stems »: the best quality asked
    bool light = false;           // the machine in léger: Spleeter whatever is asked
    bool drums = false;           // a transcription of drums (ADTOF)
    bool transcription = false;   // « En faire des notes »
    bool stem = false;            // a stem Proof laid, transcribed as it is: nothing to separate
    std::optional<bool> research; // modeles.recherche; empty while never asked
};

inline Way wayOf(const Asked& asked)
{
    // A separation runs HTDemucs only if best is asked on a machine that is not light; a transcription
    // separates by the best model unless the clip is a stem already or the machine is light.
    const bool wantsBest = asked.transcription ? !asked.light && !asked.stem : asked.best && !asked.light;
    if (!asked.research.has_value() && (wantsBest || asked.drums))
        return Way::ask;
    if (asked.drums && !*asked.research)
        return Way::refuse;
    return wantsBest && asked.research.value_or(false) ? Way::best : Way::fast;
}

} // namespace daw::domain::stems
