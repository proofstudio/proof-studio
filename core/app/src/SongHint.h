// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"
#include "daw/domain/command/BusObserver.h"
#include "daw/domain/project/ProjectState.h"

#include <functional>
#include <string>
#include <utility>

namespace daw::app
{

// « SONG pour l'entendre »:
// the first block a person lays in the song while Proof plays the pattern
// alone (PAT), the transport line says once that SONG plays it. Once said, or once the person has clicked
// SONG, never again on this machine.
class SongHint final : public domain::BusObserver
{
public:
    SongHint(const domain::ProjectState& state,
             std::function<bool()> learned,
             std::function<void()> learn,
             std::function<void(std::string)> say)
        : state_(state)
        , learned_(std::move(learned))
        , learn_(std::move(learn))
        , say_(std::move(say))
    {
    }

    void onExecuted(const domain::Receipt& receipt) override
    {
        // Said, then SONG: the line has nothing left to say.
        if (said_ && receipt.type == "transport.set_mode" &&
            state_.transport().mode == domain::PlayMode::song)
        {
            said_ = false;
            say_({});
        }
        // Kept here too: without the machine's settings, said once per launch, not at each block.
        if (receipt.origin.actor != domain::Actor::user || done_ || learned_())
            return;
        const auto pat = state_.transport().mode == domain::PlayMode::pattern;
        if (receipt.type == "pattern.place" && pat)
        {
            said_ = true;
            say_(tr("Tes blocs sont dans le morceau : SONG pour l'entendre"));
        }
        else if (receipt.type != "transport.set_mode" || pat)
            return;
        done_ = true;
        learn_();
    }

private:
    const domain::ProjectState& state_;
    std::function<bool()> learned_;
    std::function<void()> learn_;
    std::function<void(std::string)> say_;
    bool done_{false};
    bool said_{false};
};

} // namespace daw::app
