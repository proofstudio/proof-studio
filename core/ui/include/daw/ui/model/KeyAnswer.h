// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"

#include <string>

namespace daw::ui
{

// What Fichier > Clé d'API does with Anthropic's answer to a key typed:
// a key Anthropic refuses (401, 403) is not kept, the one already kept
// stays; a ceiling, a 429, a 5xx or no network keep it, so that a good key is never refused. `status` 0: no
// answer.
struct KeyAnswer
{
    bool kept{false};
    std::string said; // UTF-8, Proof's « tu »
};

[[nodiscard]] inline KeyAnswer keyAnswer(int status)
{
    if (status == 401 || status == 403)
        return {
            false,
            tr("Anthropic refuse cette clé : elle n'est pas rangée. Recolle-la, ou prends-en une autre.")};
    if (status == 0)
        return {
            true,
            tr("Clé rangée. Pas de réponse d'Anthropic (réseau ?) : elle sera essayée au premier usage.")};
    if (status == 200)
        return {true, tr("Clé rangée. Anthropic l'accepte.")};
    return {true, tr("Clé rangée. Anthropic répond {1} : elle sera essayée au premier usage.", status)};
}

} // namespace daw::ui
