// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/command/Command.h"
#include "daw/domain/project/ProjectState.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace daw::ui::inserts
{

// How the screen names where a strip goes (as FL): « Master »,
// or an insert by its number and its name, « 1 Batterie ». The number is the
// insert's place among the project's buses, from 1: what the domain calls a
// bus, the screen calls an insert.
[[nodiscard]] std::string label(const domain::ProjectState& state, domain::TrackId strip);

// Where an effect asked for on a strip goes: an insert or
// the master keeps it; a channel has no effects of its own, so it goes to the
// channel's insert, and a channel on the master first gets one, named after
// it, by `commands`, to run in the same group before the effect. A nil strip:
// every insert is taken, there is nowhere to put it.
struct EffectPlace
{
    domain::TrackId strip;
    std::vector<std::unique_ptr<domain::Command>> commands;
};
[[nodiscard]] EffectPlace
effectPlace(const domain::ProjectState& state, domain::TrackId strip, domain::TrackId newInsert);

// A project written before schema 11, brought to the inserts at its opening:
// each channel with effects or sends gets an insert of its
// own, named after it; its effects (never its instrument) and its sends move
// there, the insert goes where the channel went and the channel into it.
// Volume, pan and mute stay on the channel. The sound is the same when the
// effects are linear; a compressor now hears the channel's fader, its pan law
// included (-3 dB at the centre, even at 0 dB). Empty: nothing to move.
// `isInstrument` says what stays on the channel: a plugin the machine does not
// know should stay too, which never changes the sound.
using IsInstrument = std::function<bool(const domain::PluginRef&)>;
[[nodiscard]] std::vector<std::unique_ptr<domain::Command>>
toInserts(const domain::ProjectState& state,
          const IsInstrument& isInstrument,
          const std::function<domain::TrackId()>& newInsert);

} // namespace daw::ui::inserts
