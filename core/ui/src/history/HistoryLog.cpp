// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/history/HistoryLog.h"

#include "daw/domain/Tr.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace daw::ui
{
namespace
{

// One label per command the registry knows. Kept next to nothing else, so that
// adding a command and forgetting its label shows the command's own name in
// the panel rather than a wrong sentence.
constexpr std::pair<std::string_view, std::string_view> labels[] = {
    {"track.add", trKey("Nouvelle piste")},
    {"track.remove", trKey("Piste supprimée")},
    {"track.rename", trKey("Piste renommée")},
    {"track.reorder", trKey("Piste déplacée")},
    {"track.set_volume", trKey("Volume de piste")},
    {"track.set_pan", trKey("Panoramique")},
    {"track.set_muted", trKey("Piste coupée")},
    {"track.set_role", trKey("Rôle dans le mix")},
    {"track.set_channel_pitch", trKey("Hauteur du canal")},
    {"track.set_sample", trKey("Sample du canal")},
    {"sample.edit", trKey("Réglage du sample")},
    {"audio.place", trKey("Clip audio posé")},
    {"audio.move", trKey("Clip audio déplacé")},
    {"audio.remove", trKey("Clip audio retiré")},
    {"clip.create_midi", trKey("Nouveau clip")},
    {"note.add", trKey("Note ajoutée")},
    {"note.remove", trKey("Note effacée")},
    {"note.move", trKey("Note déplacée")},
    {"note.resize", trKey("Note allongée")},
    {"note.set_velocity", trKey("Vélocité")},
    {"note.set_lyrics", trKey("Paroles")},
    {"note.set_glide", trKey("Glisser")},
    {"note.quantize", trKey("Quantification")},
    {"note.transpose", trKey("Transposition")},
    {"pattern.create", trKey("Nouveau pattern")},
    {"pattern.place", trKey("Pattern posé")},
    {"pattern.add_track", trKey("Ligne ouverte")},
    {"pattern.set_length", trKey("Longueur du pattern")},
    {"pattern.rename", trKey("Pattern renommé")},
    {"pattern.remove", trKey("Pattern supprimé")},
    {"placement.move", trKey("Pose déplacée")},
    {"placement.trim", trKey("Pose coupée")},
    {"placement.set_repeat", trKey("Répétition du pattern dans le bloc")},
    {"placement.remove", trKey("Pose retirée")},
    {"lane.create", trKey("Nouvelle ligne")},
    {"lane.remove", trKey("Ligne supprimée")},
    {"lane.rename", trKey("Ligne renommée")},
    {"lane.move", trKey("Ligne déplacée")},
    {"lane.set_muted", trKey("Ligne coupée ou rendue")},
    {"tempo.insert", trKey("Changement de tempo")},
    {"tempo.remove", trKey("Tempo retiré")},
    {"tempo.set_bpm", trKey("Tempo")},
    {"tempo.move", trKey("Tempo déplacé")},
    {"project.set_time_signature", trKey("Signature rythmique")},
    {"automation.create_line", trKey("Ligne d'automation")},
    {"automation.remove_line", trKey("Automation supprimée")},
    {"automation.add_point", trKey("Point d'automation")},
    {"automation.move_point", trKey("Point d'automation déplacé")},
    {"automation.remove_point", trKey("Point d'automation retiré")},
    {"automation.set_curve", trKey("Courbe d'automation")},
    {"automation.write", trKey("Automation écrite")},
    {"plugin.insert", trKey("Plugin inséré")},
    {"plugin.remove", trKey("Plugin retiré")},
    {"plugin.set_bypassed", trKey("Plugin contourné")},
    {"plugin.set_sidechain", trKey("Sidechain réglé")},
    {"plugin.set_parameter", trKey("Paramètre de plugin")},
    {"plugin.capture_state", trKey("État de plugin")},
    {"plugin.move", trKey("Effet déplacé")},
    {"bus.add", trKey("Nouvel insert")},
    {"track.set_output", trKey("Sortie de la piste")},
    {"track.set_send", trKey("Envoi réglé")},
    {"track.remove_send", trKey("Envoi retiré")},
    {"track.set_solo", trKey("Solo")},
    {"direction.set", "Direction"},
    {"transport.play", trKey("Lecture")},
    {"transport.stop", trKey("Arrêt")},
    {"transport.set_position", "Position"},
    {"transport.set_loop", trKey("Boucle")},
    {"transport.set_mode", trKey("Mode de lecture")},
};

} // namespace

std::string_view HistoryLog::Entry::label() const noexcept
{
    // The group label is the sentence that was asked; the type is what the
    // command was called. When both exist the first one is the one that tells
    // the user what they can undo.
    if (group.has_value())
        return group->label;

    return HistoryLog::describe(type);
}

std::string_view HistoryLog::describe(std::string_view type) noexcept
{
    const auto found = std::find_if(
        std::begin(labels), std::end(labels), [type](const auto& pair) { return pair.first == type; });

    return found != std::end(labels) ? tr(found->second).view() : type;
}

void HistoryLog::clear() noexcept
{
    entries_.clear();
    cursor_ = 0;
}

void HistoryLog::onExecuted(const domain::Receipt& receipt)
{
    // A transport command is executed and notified like the others and leaves
    // no history entry. Showing it here would put a line in the panel that no
    // undo can ever reach.
    if (receipt.policy == domain::HistoryPolicy::transient)
        return;

    // The commands of a group are notified one by one, because the journal
    // needs every payload. Here they are one line: the second command of a
    // group joins the entry the first one opened.
    if (receipt.group.has_value() && cursor_ > 0)
    {
        auto& top = entries_[cursor_ - 1];
        if (top.group.has_value() && top.group->id == receipt.group->id)
        {
            ++top.merged;
            return;
        }
    }

    // Executing after an undo kills the redo branch, in the bus and here.
    entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(cursor_), entries_.end());

    Entry entry{};
    entry.id = receipt.id;
    entry.type = receipt.type;
    entry.at = receipt.at;
    entry.actor = receipt.origin.actor;
    entry.group = receipt.group;
    entry.context = receipt.origin.context;
    entries_.push_back(std::move(entry));
    cursor_ = entries_.size();
}

void HistoryLog::onCoalesced(const domain::Receipt& receipt)
{
    // A coalesced command joined the entry on top instead of creating one, so
    // the list does not grow: the sixty steps of a fader sweep are one line
    // that says it holds sixty.
    if (cursor_ == 0)
        return;

    auto& top = entries_[cursor_ - 1];
    if (top.id != receipt.id)
        return;

    ++top.merged;
}

void HistoryLog::onUndone(const domain::Receipt& receipt)
{
    static_cast<void>(receipt);

    if (cursor_ > 0)
        --cursor_;
}

void HistoryLog::onRedone(const domain::Receipt& receipt)
{
    static_cast<void>(receipt);

    if (cursor_ < entries_.size())
        ++cursor_;
}

void HistoryLog::onHistoryTruncated(std::size_t droppedEntries)
{
    // The bus drops the oldest entries when the stack is too deep. They go
    // from here too, or the panel would offer to come back to a state the bus
    // can no longer reach.
    const auto dropped = std::min(droppedEntries, entries_.size());
    entries_.erase(entries_.begin(), entries_.begin() + static_cast<std::ptrdiff_t>(dropped));
    cursor_ -= std::min(cursor_, dropped);
}

} // namespace daw::ui
