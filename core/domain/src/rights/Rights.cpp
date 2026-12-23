// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/rights/Rights.h"

#include "daw/domain/Tr.h"

#include <atomic>

namespace daw::domain::rights
{
namespace
{

std::atomic<bool> refusingForCheck{false};

Said nameOf(Feature feature) noexcept
{
    switch (feature)
    {
    case Feature::copilot:
        return tr("le copilote");
    case Feature::mixByModel:
        return tr("le mixage par le modèle");
    case Feature::mix:
        return tr("le mixage par Proof");
    case Feature::generation:
        return tr("la génération");
    case Feature::stems:
        return tr("la séparation en stems");
    case Feature::voice:
        return tr("la voix##dictée");
    case Feature::kit:
        return tr("le kit");
    case Feature::buses:
        return tr("les bus intelligents");
    case Feature::direction:
        return tr("la direction par références");
    case Feature::singing:
        return tr("le chant");
    }
    return tr("cette fonction");
}

} // namespace

Route routeOf(Feature feature) noexcept
{
    if (feature == Feature::singing) // its draft here is the way out when the network goes, not the route
        return Route::rented;
    return feature == Feature::copilot || feature == Feature::mixByModel ? Route::api : Route::local;
}

bool allows(Feature) noexcept
{
    // Everything, for everyone.
    return !refusingForCheck.load();
}

std::string refusal(Feature feature)
{
    return tr("Ta licence ne comprend pas {1} : rien n'a changé.", nameOf(feature));
}

void refuseAllForCheck(bool refuse) noexcept
{
    refusingForCheck.store(refuse);
}

} // namespace daw::domain::rights
