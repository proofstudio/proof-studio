// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/FirstMelody.h"

#include "daw/domain/Tr.h"
#include "daw/domain/commands/DirectionCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/generation/Continuation.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/domain/project/PatternNames.h"
#include "daw/ui/model/NewProject.h"

#include <algorithm>

namespace daw::ui::firstMelody
{

namespace
{

// « Mélodie », then « Mélodie 2 »: the guide finds the line by its name, which is a lane's, a pattern's or a
// track's (CanvasPanel::laneLabel), in any case.
std::string freeName(const domain::ProjectState& state)
{
    auto taken = domain::shownNames(state);
    for (const auto& lane : state.lanes())
        taken.push_back(lane.name);
    for (const auto& track : state.tracks())
        taken.push_back(track.name);
    std::string name = tr("Mélodie");
    const auto held = [&name](const std::string& other)
    { return (other.starts_with('M') || other.starts_with('m')) && other.substr(1) == name.substr(1); };
    for (int number = 2; std::any_of(taken.begin(), taken.end(), held); ++number)
        name = tr("Mélodie {1}", number);
    return name;
}

} // namespace

Table lay(const domain::ProjectState& state, const std::vector<domain::TrackId>& unkept)
{
    Table table;
    table.line = freeName(state);

    const auto& tracks = state.tracks();
    const auto piano =
        std::find_if(tracks.begin(),
                     tracks.end(),
                     [](const domain::Track& track) {
                         return !track.plugins.empty() && domain::isInternalInstrument(track.plugins.front());
                     });
    const auto channel = piano != tracks.end() ? piano->id : domain::TrackId::generate();
    if (piano == tracks.end())
    {
        table.commands.push_back(std::make_unique<domain::AddTrack>(
            channel, std::string{newProject::starterName}, 0.0, domain::TrackId::generate()));
        table.commands.push_back(
            std::make_unique<domain::InsertPlugin>(channel, newProject::pianoInstance(), 0));
    }

    const auto pattern = domain::PatternId::generate();
    const auto bar = state.beatsPerBar();
    table.commands.push_back(std::make_unique<domain::CreatePattern>(pattern, table.line, bar, true));
    table.commands.push_back(
        std::make_unique<domain::AddPatternTrack>(pattern, domain::ClipId::generate(), channel));
    // Bars 1 and 3: the two bars the melody grows to fill the four bars of the beat.
    for (const auto at : {0.0, 2.0 * bar})
        table.commands.push_back(
            std::make_unique<domain::PlacePattern>(domain::PlacementId::generate(), pattern, at));

    table.lit = domain::direction::combine(state.direction()).key.has_value();
    if (!table.lit && !domain::generation::keyOfSong(state, unkept).has_value())
    {
        auto direction = state.direction();
        direction.corrections.key = domain::generation::Key{9, domain::generation::Mode::minor};
        table.commands.push_back(std::make_unique<domain::SetDirection>(std::move(direction)));
        table.lit = true;
    }
    return table;
}

guide::Plan steps(const Table& table)
{
    const auto& line = table.line;
    guide::Plan plan;
    const auto add = [&plan](std::string target, std::string subject, std::string phrase)
    { plan.steps.push_back({std::move(target), std::move(subject), std::move(phrase)}); };
    add("canvas.line_name",
        line,
        tr("Ouvre ta mélodie : sur la toile, clique sur « {1} », le nom de sa ligne", line));
    add("canvas.note1",
        line,
        tr(table.lit ? "Écris ta première note : un clic sur une rangée claire, au début du bloc"
                     : "Écris ta première note : un clic dans la grille, au début du bloc"));
    add("canvas.notes4",
        line,
        tr(table.lit ? "Trois notes de plus, vers la droite, sur les rangées claires : monte, descends, "
                       "comme tu veux"
                     : "Trois notes de plus, vers la droite : monte, descends, comme tu veux"));
    add("transport.song", "", tr("Passe en SONG : un clic sur SONG, pour l'entendre sur ta batterie"));
    add("transport.listen", "", tr("Écoute-la sur ta batterie : Espace"));
    add("canvas.move_note",
        line,
        tr("Change une note : glisse-la plus haut ou plus bas, jusqu'à ce qu'elle te plaise"));
    add("canvas.suite",
        line,
        tr("Écris encore une note et attends deux secondes : Proof propose la suite, en gris. Tab la garde"));
    add("transport.listen", "", tr("Écoute ton morceau : Espace"));
    plan.offer = guide::Offer::after;
    return plan;
}

Card card(guide::Offer offer)
{
    switch (offer)
    {
    case guide::Offer::melody:
        return {tr("Ton beat tourne"),
                tr("Il lui manque une mélodie."),
                {tr("Ajouter ma mélodie"), tr("Plus tard")}};
    case guide::Offer::after:
        return {tr("Et maintenant ?"),
                tr("Ta mélodie est dans le morceau."),
                {tr("Mixer le morceau"), tr("Exporter…"), tr("Continuer seul")}};
    case guide::Offer::none:
        break;
    }
    return {};
}

} // namespace daw::ui::firstMelody
