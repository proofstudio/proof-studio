// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/copilot/Tools.h"

#include "daw/domain/copilot/DoorTools.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/domain/project/ProjectState.h"

#include <algorithm>
#include <string>
#include <utility>

namespace daw::domain::copilot
{
namespace
{

// --- the small pieces a schema is made of ----------------------------------

Value field(std::string type, std::string description)
{
    return Value::object({{"type", Value{std::move(type)}}, {"description", Value{std::move(description)}}});
}

Value identifier(std::string description)
{
    return Value::object({{"type", Value{std::string{"string"}}},
                          {"description", Value{std::move(description)}},
                          {"minLength", Value{static_cast<std::int64_t>(Ulid::textLength)}},
                          {"maxLength", Value{static_cast<std::int64_t>(Ulid::textLength)}}});
}

// The identifier of something the caller is about to create.
//
// A ULID is twenty-six characters of Crockford base32, and asking a language
// model to invent one is asking for payloads the domain will refuse: the
// alphabet leaves out I, L, O and U, and nothing in a sentence says which
// twenty-six characters to pick. So the model writes a name it chose —
// "$new:basse" — and the copilot process mints the ULID before the payload
// reaches the bus.
//
// The rule is untouched: the caller still supplies the identifier, and the bus
// still engenders none. What changed is which part of the caller writes it.
// The same token used twice in one request names the same thing, which is what
// makes "add a Bass track and put Vital on it" work at all.
Value newIdentifier(std::string description)
{
    return Value::object(
        {{"type", Value{std::string{"string"}}},
         {"description",
          Value{std::move(description) + " Écrivez un nom court précédé de $new:, par exemple $new:basse. "
                                         "Le même nom dans la même requête désigne la même chose."}},
         {"pattern", Value{std::string{"^\\$new:[a-z0-9_-]{1,32}$|^[0-9A-HJKMNP-TV-Z]{26}$"}}}});
}

Value number(std::string description, double minimum, double maximum)
{
    return Value::object({{"type", Value{std::string{"number"}}},
                          {"description", Value{std::move(description)}},
                          {"minimum", Value{minimum}},
                          {"maximum", Value{maximum}}});
}

Value integer(std::string description, std::int64_t minimum, std::int64_t maximum)
{
    return Value::object({{"type", Value{std::string{"integer"}}},
                          {"description", Value{std::move(description)}},
                          {"minimum", Value{minimum}},
                          {"maximum", Value{maximum}}});
}

Value arrayOf(Value items, std::string description)
{
    return Value::object({{"type", Value{std::string{"array"}}},
                          {"description", Value{std::move(description)}},
                          {"minItems", Value{std::int64_t{1}}},
                          {"items", std::move(items)}});
}

Value schema(Value::Object properties, std::vector<std::string> required)
{
    Value::Array names;
    names.reserve(required.size());
    for (auto& name : required)
        names.push_back(Value{std::move(name)});

    return Value::object({{"type", Value{std::string{"object"}}},
                          {"properties", Value::object(std::move(properties))},
                          {"required", Value::array(std::move(names))},
                          {"additionalProperties", Value{false}}});
}

// The internal effects and their parameters, in the words a copilot reads:
// generated from the domain's table, so a parameter added there is a parameter
// the copilot is told about.
std::string describeInternalEffects()
{
    std::string text;
    for (const auto& effect : internalEffects())
    {
        text += std::string{effect.identifier} + " (" + std::string{effect.name} + ") :";
        for (const auto& parameter : effect.parameters)
        {
            auto bound = [](double value)
            {
                auto written = std::to_string(value);
                written.erase(written.find_last_not_of('0') + 1);
                if (!written.empty() && written.back() == '.')
                    written.pop_back();
                return written;
            };
            text += " " + std::string{parameter.id} + " " + bound(parameter.minimum) + " à " +
                    bound(parameter.maximum) + " " + std::string{parameter.unit} + " (défaut " +
                    bound(parameter.defaultValue) + ") ;";
        }
        text += " ";
    }
    return text + "Un paramètre absent vaut son défaut. Le coupe-bas est coupé à 20 Hz.";
}

Value pluginSchema()
{
    // The whole instance, because that is what plugin.insert reads. bypassed
    // is required and not defaulted: a command whose payload leaves a field to
    // the reader is a command that means two things.
    return Value::object(
        {{"type", Value{std::string{"object"}}},
         {"properties",
          Value::object(
              {{"id", newIdentifier("Identifiant de cette instance de plugin.")},
               {"bypassed", field("boolean", "Faux pour un plugin qui joue. Mettez faux par défaut.")},
               {"ref",
                Value::object(
                    {{"type", Value{std::string{"object"}}},
                     {"properties",
                      Value::object(
                          {{"format",
                            field("string",
                                  "VST3 ou CLAP, tel que l'état le donne ; internal pour un "
                                  "effet du DAW (daw.eq, daw.compressor) ou son piano (daw.piano).")},
                           {"identifier",
                            field("string",
                                  "Identifiant stable du plugin, tel que la "
                                  "machine le déclare. Jamais un chemin.")},
                           {"name", field("string", "Nom lisible du plugin.")}})},
                     {"required",
                      Value::array({Value{std::string{"format"}},
                                    Value{std::string{"identifier"}},
                                    Value{std::string{"name"}}})},
                     {"additionalProperties", Value{false}}})}})},
         {"required",
          Value::array(
              {Value{std::string{"id"}}, Value{std::string{"ref"}}, Value{std::string{"bypassed"}}})},
         {"additionalProperties", Value{false}}});
}

Tool make(std::string name, std::string summary, Value payloadSchema)
{
    Tool tool{};
    tool.name = std::move(name);
    tool.summary = std::move(summary);
    tool.schema = std::move(payloadSchema);
    return tool;
}

// A command the application calls and the model cannot: capturing the state of
// a plugin means holding its bytes, and the copilot holds none. It is in the
// table because the table describes the registry, and out of the list the
// model is given because a tool nobody can call well is a tool called badly.
Tool hidden(Tool tool)
{
    tool.offeredToModel = false;
    return tool;
}

} // namespace

Value Tool::toValue() const
{
    return Value::object({{"name", Value{name}}, {"description", Value{summary}}, {"input_schema", schema}});
}

Value toValue(const std::vector<Tool>& tools)
{
    Value::Array items;
    items.reserve(tools.size());
    for (const auto& tool : tools)
    {
        if (tool.offeredToModel)
            items.push_back(tool.toValue());
    }

    return Value::array(std::move(items));
}

Tool generationTool()
{
    const auto oneOf = [](std::string description, std::vector<std::string> values)
    {
        Value::Array items;
        for (auto& value : values)
            items.push_back(Value{std::move(value)});
        return Value::object({{"type", Value{std::string{"string"}}},
                              {"description", Value{std::move(description)}},
                              {"enum", Value::array(std::move(items))}});
    };

    auto clipId = Value::object(
        {{"type", Value{std::string{"string"}}},
         {"description",
          Value{std::string{"La ligne où écrire : son clipId dans l'état, ou le $new: d'une ligne créée plus "
                            "haut dans la même requête (clip.create_midi ou pattern.add_track)."}}},
         {"pattern", Value{std::string{"^\\$new:[a-z0-9_-]{1,32}$|^[0-9A-HJKMNP-TV-Z]{26}$"}}}});

    auto key = Value::object(
        {{"type", Value{std::string{"object"}}},
         {"description", Value{std::string{"Tonalité. Absente : lue dans les autres lignes du pattern."}}},
         {"properties",
          Value::object({{"tonic", field("string", "Tonique en notation anglaise : A, F#, Bb, C...")},
                         {"mode", oneOf("Majeur ou mineur naturel.", {"major", "minor"})}})},
         {"required", Value::array({Value{std::string{"tonic"}}, Value{std::string{"mode"}}})},
         {"additionalProperties", Value{false}}});

    return make(
        std::string{generationToolName},
        "Écrit une ligne musicale avec le générateur du DAW : accords, mélodie, basse ou rythme, "
        "juste par construction, répétée selon une forme, dans le style appris de l'utilisateur. "
        "Remplace les notes de la ligne dans la plage. À préférer à note.add dès qu'il s'agit "
        "d'écrire de la musique plutôt que des notes dictées une à une. Chaque champ omis est "
        "déduit du contexte.",
        schema({{"clipId", std::move(clipId)},
                {"fromBeats", field("number", "Début de la plage dans le pattern, en temps. Défaut : 0.")},
                {"toBeats", field("number", "Fin de la plage, en temps. Défaut : la fin du pattern.")},
                {"key", std::move(key)},
                {"role", oneOf("Ce que joue la ligne.", {"melody", "bass", "chords", "rhythm"})},
                {"resolution", oneOf("Grille des attaques.", {"1/4", "1/8", "1/16"})},
                {"density", oneOf("Nombre d'attaques.", {"sparse", "medium", "dense"})},
                {"register", oneOf("Registre.", {"low", "mid", "high"})},
                {"form",
                 oneOf("Répétition : boucle stricte, AABA, etc. Omis : choisie selon le rôle.",
                       {"free", "loop", "varied", "aa'", "aab", "aaba", "aaab"})},
                {"variant", integer("Variante, 1 par défaut ; une autre donne d'autres notes.", 1, 16)}},
               {"clipId"}));
}

Tool notesTool()
{
    auto clipId = Value::object(
        {{"type", Value{std::string{"string"}}},
         {"description",
          Value{std::string{"La ligne où écrire : son clipId dans l'état, ou le $new: d'une ligne créée plus "
                            "haut dans la même requête (clip.create_midi ou pattern.add_track)."}}},
         {"pattern", Value{std::string{"^\\$new:[a-z0-9_-]{1,32}$|^[0-9A-HJKMNP-TV-Z]{26}$"}}}});

    auto role = Value::object(
        {{"type", Value{std::string{"string"}}},
         {"description", Value{std::string{"Ce que joue la ligne."}}},
         {"enum",
          Value::array(
              {Value{std::string{"melody"}}, Value{std::string{"bass"}}, Value{std::string{"chords"}}})}});

    auto note = Value::object({{"type", Value{std::string{"array"}}},
                               {"minItems", Value{std::int64_t{4}}},
                               {"maxItems", Value{std::int64_t{4}}},
                               {"items", Value::object({{"type", Value{std::string{"number"}}}})}});

    return make(
        std::string{notesToolName},
        "Écrit les notes que tu as composées sur une ligne, toutes en un seul appel : une mélodie, une "
        "basse ou des accords. Proof vérifie chaque note avant d'écrire, et allonge le pattern en mesures "
        "entières jusqu'à ta dernière note (jamais un pattern dont la longueur a été fixée à la main). Une "
        "batterie ne s'écrit pas ici : pattern.generate avec role rhythm.",
        schema(
            {{"clipId", std::move(clipId)},
             {"role", std::move(role)},
             {"notes",
              arrayOf(std::move(note),
                      "Chaque note : [début en temps depuis le début du pattern, durée en temps, "
                      "hauteur MIDI 0 à 127 (60 = do3), vélocité 1 à 127]. Un temps est une noire.")},
             {"replace",
              field(
                  "boolean",
                  "Vrai (défaut) : les notes de la ligne sont remplacées. Faux : les tiennes s'ajoutent.")}},
            {"clipId", "role", "notes"}));
}

std::vector<Tool> builtinTools()
{
    const auto trackId = identifier("Identifiant de la piste.");
    const auto clipId = identifier("Identifiant de la ligne d'un pattern, telle que l'état la nomme.");
    const auto noteId = identifier("Identifiant de la note.");
    const auto pluginId = identifier("Identifiant de l'instance de plugin.");
    const auto pointId = identifier("Identifiant du point de tempo.");
    const auto patternId = identifier("Identifiant du pattern.");
    const auto placementId = identifier("Identifiant d'un placement, tel que l'état le nomme.");
    const auto laneId = identifier("Identifiant d'une ligne de la playlist, tel que l'état le nomme.");
    const auto optionalLane = identifier("Ligne de la playlist où le bloc est rangé. Facultatif : "
                                         "sans elle, le bloc reste sur sa ligne (ou va sur celle de son "
                                         "pattern). Une ligne range, elle ne change aucun son.");

    std::vector<Tool> tools;

    // --- tracks
    tools.push_back(make(
        "track.add",
        "Ajoute un canal vide à la fin de la liste. Donnez-lui son propre insert (insertId) : un canal neuf "
        "va sur le sien, comme dans FL ; le regrouper avec d'autres reste le geste de la personne.",
        schema(
            {{"trackId", newIdentifier("Identifiant du canal à créer.")},
             {"name", field("string", "Nom du canal.")},
             {"volumeDb",
              number("Volume initial en décibels.", ProjectState::minVolumeDb, ProjectState::maxVolumeDb)},
             {"insertId",
              newIdentifier("Facultatif : l'insert neuf du canal, à son nom, où vont ses effets. Absent, le "
                            "canal sort au master.")}},
            {"trackId", "name", "volumeDb"})));

    tools.push_back(
        make("track.remove",
             "Retire une piste, avec ses plugins et ce qu'elle joue dans chaque pattern. Sa ligne "
             "de playlist part avec elle si elle reste vide et sans nom.",
             schema({{"trackId", trackId}}, {"trackId"})));

    tools.push_back(
        make("track.rename",
             "Renomme une piste.",
             schema({{"trackId", trackId}, {"name", field("string", "Nouveau nom.")}}, {"trackId", "name"})));

    tools.push_back(make("track.reorder",
                         "Déplace une piste à une autre place dans la liste.",
                         schema({{"trackId", trackId},
                                 {"index", integer("Position visée, 0 étant la première piste.", 0, 4096)}},
                                {"trackId", "index"})));

    tools.push_back(make(
        "track.set_volume",
        "Règle le volume d'une piste, en décibels absolus. Pour « monte de 3 dB », lire le "
        "volume actuel dans l'état et envoyer la somme.",
        schema({{"trackId", trackId},
                {"volumeDb",
                 number("Volume visé en décibels.", ProjectState::minVolumeDb, ProjectState::maxVolumeDb)}},
               {"trackId", "volumeDb"})));

    tools.push_back(make("track.set_pan",
                         "Place une piste dans le champ stéréo.",
                         schema({{"trackId", trackId},
                                 {"pan",
                                  number("-1 tout à gauche, 0 au centre, +1 tout à droite.",
                                         ProjectState::minPan,
                                         ProjectState::maxPan)}},
                                {"trackId", "pan"})));

    tools.push_back(
        make("track.set_muted",
             "Coupe ou rétablit une piste. Différent du volume et du contournement d'un plugin.",
             schema({{"trackId", trackId}, {"muted", field("boolean", "Vrai pour couper la piste.")}},
                    {"trackId", "muted"})));

    tools.push_back(
        make("track.set_channel_pitch",
             "Règle la hauteur fixe d'une piste dans le channel rack : la note qu'elle joue quand un "
             "pas est allumé. Ne change aucune note déjà écrite.",
             schema({{"trackId", trackId},
                     {"pitch",
                      integer("Hauteur MIDI, 60 = do central.",
                              ProjectState::lowestChannelPitch,
                              ProjectState::highestChannelPitch)}},
                    {"trackId", "pitch"})));

    // --- the mixer
    //
    // Un bus et le master sont des tranches comme les pistes : volume, pan,
    // coupure, renommage et plugins s'y appliquent avec les commandes des
    // pistes, en donnant l'identifiant du bus ou du master comme trackId.
    const auto busId = identifier("Identifiant d'un bus, tel que l'état le nomme.");

    tools.push_back(
        make("bus.add",
             "Crée un bus : une tranche sans contenu, qui reçoit d'autres pistes (sorties ou envois) "
             "et va au master. Ses volume, pan, coupure et plugins se règlent avec les commandes "
             "des pistes. track.remove le retire.",
             schema({{"busId", newIdentifier("Identifiant du bus à créer.")},
                     {"name", field("string", "Nom du bus, par exemple Batterie ou Réverbe.")}},
                    {"busId", "name"})));

    tools.push_back(
        make("track.set_output",
             "Envoie toute la sortie d'une piste ou d'un bus dans un bus, ou la rend au master "
             "(output vide). Une route qui reviendrait à son point de départ est refusée.",
             schema({{"trackId", trackId},
                     {"output", field("string", "Identifiant du bus visé, ou chaîne vide pour le master.")}},
                    {"trackId", "output"})));

    tools.push_back(
        make("track.set_send",
             "Envoie une partie d'une piste ou d'un bus vers un bus, après son fader : crée l'envoi "
             "ou change son niveau. Pour une réverbe partagée : un bus avec la réverbe, puis un "
             "envoi par piste.",
             schema({{"trackId", trackId},
                     {"busId", busId},
                     {"levelDb",
                      number("Niveau de l'envoi en décibels.",
                             ProjectState::minVolumeDb,
                             ProjectState::maxVolumeDb)}},
                    {"trackId", "busId", "levelDb"})));

    tools.push_back(make("track.remove_send",
                         "Retire l'envoi d'une piste ou d'un bus vers un bus.",
                         schema({{"trackId", trackId}, {"busId", busId}}, {"trackId", "busId"})));

    tools.push_back(
        make("track.set_solo",
             "Met une piste ou un bus en solo, ou l'en sort. En solo, seules s'entendent les tranches en "
             "solo, ce qu'elles reçoivent et les bus par où elles passent. Le master ne se met pas en solo.",
             schema({{"trackId", trackId}, {"soloed", field("boolean", "Vrai pour mettre en solo.")}},
                    {"trackId", "soloed"})));

    tools.push_back(
        make("track.set_role",
             "Donne à une piste son rôle dans le mix : kick, snare, hats, percussion, bass, chords, melody, "
             "vocal ou fx. null rend la décision : le rôle est de nouveau deviné. Ne change aucun son.",
             schema({{"trackId", trackId},
                     {"role",
                      Value::object(
                          {{"type", Value::array({Value{std::string{"string"}}, Value{std::string{"null"}}})},
                           {"enum",
                            Value::array({Value{std::string{"kick"}},
                                          Value{std::string{"snare"}},
                                          Value{std::string{"hats"}},
                                          Value{std::string{"percussion"}},
                                          Value{std::string{"bass"}},
                                          Value{std::string{"chords"}},
                                          Value{std::string{"melody"}},
                                          Value{std::string{"vocal"}},
                                          Value{std::string{"fx"}},
                                          Value{}})},
                           {"description", Value{std::string{"Le rôle, ou null."}}}})}},
                    {"trackId", "role"})));

    // --- patterns, placements and rows
    //
    // Le contenu et la position sont séparés : un pattern porte ce qui se joue,
    // un placement dit où. Modifier un pattern posé huit fois est une seule
    // commande, parce que les huit placements ne portent aucune note.
    tools.push_back(make("pattern.create",
                         "Crée un pattern vide. Un pattern porte le contenu, pas sa position : "
                         "il faut le poser avec pattern.place pour qu'il sonne.",
                         schema({{"patternId", newIdentifier("Identifiant du pattern à créer.")},
                                 {"name",
                                  field("string",
                                        "Nom du pattern. Vide : le DAW le nomme « Pattern N », au plus "
                                        "petit numéro libre, comme FL.")},
                                 {"lengthBeats", field("number", "Longueur du pattern, en temps.")},
                                 {"ownLane",
                                  field("boolean",
                                        "Faux pour ne pas créer de ligne de playlist à ce pattern (il sera "
                                        "posé sur une ligne existante). Vrai par défaut.")}},
                                {"patternId", "name", "lengthBeats"})));

    tools.push_back(make("pattern.place",
                         "Pose un pattern sur la timeline. Le même pattern peut être posé autant de fois que "
                         "voulu : aucune note n'est copiée, et le modifier une fois le change partout.",
                         schema({{"placementId", newIdentifier("Identifiant de ce placement.")},
                                 {"patternId", patternId},
                                 {"startBeats", field("number", "Position sur la timeline, en temps.")},
                                 {"laneId", optionalLane},
                                 {"offsetBeats",
                                  field("number",
                                        "Facultatif : où le bloc commence dans son pattern, en temps (0 par "
                                        "défaut).")},
                                 {"lengthBeats",
                                  field("number",
                                        "Facultatif : combien du pattern le bloc joue, en temps ; absent, "
                                        "jusqu'à la fin du pattern.")},
                                 {"repeats",
                                  field("boolean",
                                        "Facultatif : true, un bloc plus long que son pattern le rejoue ; "
                                        "false par défaut.")}},
                                {"placementId", "patternId", "startBeats"})));

    tools.push_back(
        make("pattern.add_track",
             "Ouvre la ligne d'une piste dans un pattern. La ligne est vide : les notes s'ajoutent "
             "ensuite avec note.add, en nommant le clipId créé ici.",
             schema({{"patternId", patternId},
                     {"clipId", newIdentifier("Identifiant de la ligne à créer.")},
                     {"trackId", trackId}},
                    {"patternId", "clipId", "trackId"})));

    tools.push_back(
        make("pattern.set_length",
             "Change la longueur d'un pattern, en temps. Les notes au-delà sont gardées, "
             "jamais coupées.",
             schema({{"patternId", patternId},
                     {"lengthBeats", field("number", "Nouvelle longueur, en temps.")},
                     {"fixed",
                      field("boolean",
                            "Facultatif : true, la longueur ne suit plus les notes ; false, elle les suit de "
                            "nouveau.")}},
                    {"patternId", "lengthBeats"})));

    tools.push_back(make("pattern.rename",
                         "Renomme un pattern. Un nom vide le fait afficher par son rang.",
                         schema({{"patternId", patternId}, {"name", field("string", "Nouveau nom.")}},
                                {"patternId", "name"})));

    tools.push_back(make("pattern.remove",
                         "Supprime un pattern, ses lignes, et tous ses placements sur la timeline.",
                         schema({{"patternId", patternId}}, {"patternId"})));

    // --- the arrangement
    //
    // Un placement pose un pattern à un temps. Il ne porte pas de piste, et sa
    // longueur est celle du pattern, sauf s'il a été coupé (placement.trim). Le
    // déplacer, le couper ou le retirer ne touche aucune note, et les autres
    // placements du même pattern ne bougent pas.
    tools.push_back(
        make("placement.move",
             "Déplace un placement sur la timeline. Le pattern et ses autres placements ne bougent pas.",
             schema({{"placementId", placementId},
                     {"startBeats", field("number", "Nouvelle position sur la timeline, en temps.")},
                     {"laneId", optionalLane}},
                    {"placementId", "startBeats"})));

    tools.push_back(
        make("placement.trim",
             "Coupe un bloc : il ne joue plus qu'une partie de son pattern. Le pattern et ses autres "
             "placements ne changent pas.",
             schema({{"placementId", placementId},
                     {"startBeats", field("number", "Où le bloc commence sur la timeline, en temps.")},
                     {"offsetBeats", field("number", "Où le bloc commence dans son pattern, en temps.")},
                     {"lengthBeats",
                      field("number",
                            "Facultatif : combien du pattern il joue, en temps ; absent, jusqu'à la fin "
                            "du pattern.")}},
                    {"placementId", "startBeats", "offsetBeats"})));

    tools.push_back(
        make("placement.set_repeat",
             "Dit si un bloc plus long que son pattern le rejoue après sa fin. Un bloc posé ne le rejoue "
             "pas sans qu'on le demande.",
             schema({{"placementId", placementId},
                     {"repeats", field("boolean", "true : le pattern se répète dans le bloc.")}},
                    {"placementId", "repeats"})));

    tools.push_back(make("placement.remove",
                         "Retire un placement de la timeline. Le pattern reste, et ses autres placements "
                         "aussi.",
                         schema({{"placementId", placementId}}, {"placementId"})));

    // --- playlist lines
    //
    // Des lignes libres, comme dans FL : on y range les blocs, elles ne sonnent
    // pas. Ranger un projet, c'est nommer des lignes et y déplacer des blocs.
    tools.push_back(
        make("lane.create",
             "Crée une ligne vide dans la playlist, au rang donné (au-delà de la dernière, "
             "elle s'ajoute en bas).",
             schema({{"laneId", newIdentifier("Identifiant de la ligne à créer.")},
                     {"name", field("string", "Nom de la ligne, par exemple « Basse ». Peut être vide.")},
                     {"index", field("integer", "Rang de la ligne, 0 en haut.")}},
                    {"laneId", "name", "index"})));

    tools.push_back(make("lane.remove",
                         "Supprime une ligne de la playlist, et tous les blocs rangés dessus.",
                         schema({{"laneId", laneId}}, {"laneId"})));

    tools.push_back(
        make("lane.rename",
             "Renomme une ligne de la playlist. Un nom vide l'affiche par son rang.",
             schema({{"laneId", laneId}, {"name", field("string", "Nouveau nom.")}}, {"laneId", "name"})));

    tools.push_back(make("lane.move",
                         "Change le rang d'une ligne de la playlist. Ses blocs la suivent.",
                         schema({{"laneId", laneId}, {"index", field("integer", "Nouveau rang, 0 en haut.")}},
                                {"laneId", "index"})));

    tools.push_back(
        make("lane.set_muted",
             "Coupe ou rend une ligne de la playlist : coupée, ses blocs et ses clips audio ne jouent "
             "plus, dans le morceau comme à l'export ; les canaux continuent de jouer sur les autres "
             "lignes. Pour couper un canal partout, track.set_muted.",
             schema({{"laneId", laneId}, {"muted", field("boolean", "true coupe la ligne, false la rend.")}},
                    {"laneId", "muted"})));

    // --- samples
    //
    // Les octets d'un sample entrent dans le projet par l'application, jamais
    // par le copilote : il ne tient aucun fichier. Poser un sample est donc
    // réservé à l'application ; déplacer ou retirer un clip audio ne demande
    // que son identifiant.
    tools.push_back(
        hidden(make("track.set_sample",
                    "Fait d'une piste un canal sampler sur un sample importé. Réservé à l'application.",
                    schema({{"trackId", trackId}}, {"trackId"}))));

    tools.push_back(
        hidden(make("audio.place",
                    "Pose un clip audio sur la timeline. Réservé à l'application : il faut les octets "
                    "du sample.",
                    schema({{"trackId", trackId}}, {"trackId"}))));

    tools.push_back(hidden(make("sample.edit",
                                "Règle comment un sample est joué (début, fin, fondus, hauteur, étirement). "
                                "Réservé à l'application : la page du sample.",
                                schema({{"trackId", trackId}}, {"trackId"}))));

    tools.push_back(
        make("audio.move",
             "Déplace un clip audio sur la timeline. Il garde sa durée : un sample ne s'étire pas.",
             schema({{"clipId", identifier("Identifiant du clip audio, tel que l'état le nomme.")},
                     {"startBeats", field("number", "Nouvelle position sur la timeline, en temps.")},
                     {"laneId", optionalLane}},
                    {"clipId", "startBeats"})));

    tools.push_back(make(
        "audio.remove",
        "Retire un clip audio de la timeline. Si c'était le dernier de la ligne de sa piste, et que "
        "personne ne l'a nommée, la ligne part avec : ne pas la retirer soi-même.",
        schema({{"clipId", identifier("Identifiant du clip audio, tel que l'état le nomme.")}}, {"clipId"})));

    // --- clips and notes
    tools.push_back(
        make("clip.create_midi",
             "Crée un pattern d'une seule piste et le pose sur la timeline, en une commande. Pour un "
             "pattern à plusieurs pistes, utiliser pattern.create puis pattern.add_track.",
             schema({{"trackId", trackId},
                     {"clipId", newIdentifier("Identifiant de la ligne à créer.")},
                     {"startBeats", field("number", "Position sur la timeline, en temps.")},
                     {"lengthBeats", field("number", "Longueur du pattern, en temps.")}},
                    {"trackId", "clipId", "startBeats", "lengthBeats"})));

    tools.push_back(make(
        "note.add",
        "Ajoute une note dans la ligne d'un pattern. Le payload porte la ligne et la note à plat. "
        "Le début est relatif au pattern, pas à la timeline.",
        schema({{"clipId", clipId},
                {"id", newIdentifier("Identifiant de la note à créer.")},
                {"pitch", integer("Hauteur MIDI, 60 = do central.", Note::lowestPitch, Note::highestPitch)},
                {"velocity", integer("Force de frappe.", Note::lowestVelocity, Note::highestVelocity)},
                {"startBeats", field("number", "Début dans le clip, en temps.")},
                {"lengthBeats", field("number", "Durée, en temps.")},
                {"glide",
                 field("boolean",
                       "Vrai : la note glisse, comme le slide de FL ; elle ne rejoue pas le son, le son qui "
                       "sonne encore va de sa hauteur à celle de la note pendant sa durée. Un son de sample "
                       "glisse ; un synthé ou un plugin, selon lui.")}},
               {"clipId", "id", "pitch", "velocity", "startBeats", "lengthBeats"})));

    tools.push_back(make("note.remove",
                         "Efface une note d'un clip.",
                         schema({{"clipId", clipId}, {"noteId", noteId}}, {"clipId", "noteId"})));

    tools.push_back(
        make("note.move",
             "Déplace une note en hauteur et dans le temps. Sa durée ne change pas.",
             schema({{"clipId", clipId},
                     {"noteId", noteId},
                     {"pitch", integer("Nouvelle hauteur MIDI.", Note::lowestPitch, Note::highestPitch)},
                     {"startBeats", field("number", "Nouveau début, en temps.")}},
                    {"clipId", "noteId", "pitch", "startBeats"})));

    tools.push_back(make("note.resize",
                         "Change la durée d'une note. Son début ne bouge pas.",
                         schema({{"clipId", clipId},
                                 {"noteId", noteId},
                                 {"lengthBeats", field("number", "Nouvelle durée, en temps.")}},
                                {"clipId", "noteId", "lengthBeats"})));

    tools.push_back(make(
        "note.set_velocity",
        "Change la force de frappe d'une note.",
        schema({{"clipId", clipId},
                {"noteId", noteId},
                {"velocity", integer("Nouvelle vélocité.", Note::lowestVelocity, Note::highestVelocity)}},
               {"clipId", "noteId", "velocity"})));

    const auto sungNote = Value::object(
        {{"type", Value{std::string{"object"}}},
         {"properties",
          Value::object({{"noteId", noteId},
                         {"lyric",
                          field("string",
                                "La syllabe que la note chante ; « - » tient la syllabe d'avant ; vide "
                                "pour la retirer.")}})},
         {"required", Value::array({Value{std::string{"noteId"}}, Value{std::string{"lyric"}}})},
         {"additionalProperties", Value{false}}});
    tools.push_back(
        make("note.set_lyrics",
             "Écrit les paroles sous des notes, une syllabe par note, dans l'ordre du temps : lire les "
             "identifiants du clip avant d'appeler. En une seule entrée d'historique.",
             schema({{"clipId", clipId}, {"lyrics", arrayOf(sungNote, "Chaque note et sa syllabe.")}},
                    {"clipId", "lyrics"})));

    tools.push_back(make(
        "note.set_glide",
        "Fait glisser des notes, ou les arrête de glisser, comme le slide de FL : une note qui glisse ne "
        "rejoue pas le son, le son qui sonne encore va de sa hauteur à celle de la note pendant sa durée "
        "(une 808 qui monte ou descend). Un son de sample glisse ; un synthé ou un plugin, selon lui. Lire "
        "les identifiants du clip avant d'appeler. En une seule entrée d'historique.",
        schema(
            {{"clipId", clipId},
             {"noteIds", arrayOf(identifier("Identifiant d'une note du clip."), "Les notes qui glissent.")},
             {"glide", field("boolean", "Vrai pour glisser, faux pour ne plus glisser.")}},
            {"clipId", "noteIds", "glide"})));

    tools.push_back(make(
        "note.quantize",
        "Aligne des notes sur une grille. Les notes sont nommées une à une : lire les "
        "identifiants du clip avant d'appeler. Une double-croche vaut 0.25 temps.",
        schema({{"clipId", clipId},
                {"noteIds", arrayOf(identifier("Identifiant d'une note du clip."), "Les notes à aligner.")},
                {"gridBeats",
                 field("number",
                       "Pas de la grille, en temps. 0.25 pour des "
                       "doubles-croches, 0.5 pour des croches.")}},
               {"clipId", "noteIds", "gridBeats"})));

    tools.push_back(make(
        "note.transpose",
        "Transpose des notes. Une octave vers le bas vaut -12 demi-tons.",
        schema(
            {{"clipId", clipId},
             {"noteIds", arrayOf(identifier("Identifiant d'une note du clip."), "Les notes à transposer.")},
             {"semitones", integer("Nombre de demi-tons, négatif vers le grave.", -127, 127)}},
            {"clipId", "noteIds", "semitones"})));

    // --- plugins
    tools.push_back(make(
        "plugin.insert",
        "Insère un plugin dans la chaîne d'une piste. Un plugin VST3 ou CLAP doit exister sur cette "
        "machine : "
        "lire la liste des plugins disponibles avant d'appeler. Les effets du DAW sont toujours là : "
        "format internal, identifier daw.eq (égaliseur) ou daw.compressor (compresseur). Le piano de "
        "Proof aussi, sans aucun plugin installé : format internal, identifier daw.piano, name Piano, sur "
        "un canal (jamais un insert ni le master), index 0, sans paramètre.",
        schema({{"trackId", trackId},
                {"plugin", pluginSchema()},
                {"index", integer("Place dans la chaîne, 0 en tête.", 0, 4096)}},
               {"trackId", "plugin", "index"})));

    tools.push_back(make(
        "plugin.remove", "Retire un plugin de la chaîne.", schema({{"pluginId", pluginId}}, {"pluginId"})));

    tools.push_back(make(
        "plugin.move",
        "Déplace un plugin dans sa chaîne, ou dans celle d'une autre tranche (trackId) : le même plugin, "
        "son état, ses réglages et son automation restent.",
        schema(
            {{"pluginId", pluginId},
             {"index", integer("Sa place à l'arrivée, 0 en tête.", 0, 4096)},
             {"trackId",
              field("string",
                    "Facultatif : la tranche d'arrivée (un insert, le master) ; absent, sa propre chaîne.")}},
            {"pluginId", "index"})));

    tools.push_back(
        make("plugin.set_bypassed",
             "Contourne un plugin sans le retirer. Différent de couper la piste.",
             schema({{"pluginId", pluginId}, {"bypassed", field("boolean", "Vrai pour contourner.")}},
                    {"pluginId", "bypassed"})));

    tools.push_back(
        make("plugin.set_sidechain",
             "Fait écouter une autre tranche à un compresseur du DAW (sidechain) : le kick qui fait baisser "
             "la 808 à chaque coup. Sans sourceId, le compresseur écoute de nouveau sa propre tranche.",
             schema({{"pluginId", pluginId},
                     {"sourceId", identifier("Identifiant de la tranche écoutée (le kick).")}},
                    {"pluginId"})));

    tools.push_back(make(
        "plugin.set_parameter",
        "Règle un paramètre d'un plugin : de 0 à 1 pour un VST3 ou un CLAP ; dans son unité pour un effet "
        "du DAW. " +
            describeInternalEffects(),
        schema({{"pluginId", pluginId},
                {"paramId",
                 field("string",
                       "Identifiant du paramètre, tel que le "
                       "plugin le nomme.")},
                {"value",
                 field("number",
                       "La valeur : normalisée pour un VST3 ou un CLAP, en unité pour un effet du DAW.")}},
               {"pluginId", "paramId", "value"})));

    tools.push_back(hidden(make(
        "plugin.capture_state",
        "Enregistre l'état interne d'un plugin, nommé par empreinte. Réservé à l'application : "
        "le copilote n'a pas les octets.",
        schema(
            {{"pluginId", pluginId},
             {"state",
              Value::object({{"type", Value{std::string{"object"}}},
                             {"description", Value{std::string{"Référence au contenu, par empreinte."}}}})}},
            {"pluginId", "state"}))));

    // --- tempo
    tools.push_back(
        make("tempo.insert",
             "Ajoute un changement de tempo sur la timeline.",
             schema({{"pointId", newIdentifier("Identifiant du point à créer.")},
                     {"startBeats", field("number", "Position du changement, en temps.")},
                     {"beatsPerMinute",
                      number("Tempo à partir de ce point.", ProjectState::minTempo, ProjectState::maxTempo)}},
                    {"pointId", "startBeats", "beatsPerMinute"})));

    tools.push_back(make("tempo.remove",
                         "Retire un changement de tempo. Le point à l'origine ne peut pas être retiré.",
                         schema({{"pointId", pointId}}, {"pointId"})));

    tools.push_back(make(
        "tempo.set_bpm",
        "Change le tempo d'un point existant. Pour « passe le tempo à 140 », viser le point à "
        "l'origine, que l'état nomme.",
        schema({{"pointId", pointId},
                {"beatsPerMinute", number("Nouveau tempo.", ProjectState::minTempo, ProjectState::maxTempo)}},
               {"pointId", "beatsPerMinute"})));

    tools.push_back(
        make("tempo.move",
             "Déplace un changement de tempo. Le point à l'origine ne bouge pas.",
             schema({{"pointId", pointId}, {"startBeats", field("number", "Nouvelle position, en temps.")}},
                    {"pointId", "startBeats"})));

    tools.push_back(
        make("project.set_time_signature",
             "Change la signature rythmique du projet (3/4, 4/4, 6/8…). Aucune note ne bouge : un temps "
             "reste une noire, seules les barres de mesure changent.",
             schema({{"numerator",
                      integer("Nombre de temps par mesure.",
                              TimeSignature::lowestNumerator,
                              TimeSignature::highestNumerator)},
                     {"denominator", integer("Valeur du temps : 1, 2, 4, 8 ou 16.", 1, 16)}},
                    {"numerator", "denominator"})));

    // --- automation
    //
    // The copilot writes a line in one go: automation.write is what a request
    // like "fade the master out over the last four bars" becomes. The
    // point-by-point verbs are the screen's gestures; they are described,
    // because the table describes the registry, and not offered.
    const auto lineId = identifier("Identifiant de la ligne d'automation, tel que l'état le nomme.");
    const auto automationPointId = identifier("Identifiant du point d'automation.");
    const auto curve =
        number("Forme du segment qui part de ce point : 0 droit, vers -1 ou +1 de plus en plus "
               "courbé (la courbe de Tracktion).",
               AutomationPoint::lowestCurve,
               AutomationPoint::highestCurve);
    const auto target = Value::object(
        {{"type", Value{std::string{"object"}}},
         {"description",
          Value{std::string{
              "Ce que la ligne pilote. kind volume ou pan avec strip (une piste, un bus, ou le master tel "
              "que l'état le nomme) ; kind plugin_parameter avec plugin et paramId (l'identifiant du "
              "paramètre tel que le plugin le nomme), sans strip."}}},
         {"properties",
          Value::object(
              {{"kind",
                Value::object({{"type", Value{std::string{"string"}}},
                               {"enum",
                                Value::array({Value{std::string{"volume"}},
                                              Value{std::string{"pan"}},
                                              Value{std::string{"plugin_parameter"}}})}})},
               {"strip", identifier("La tranche dont on pilote le volume ou le pan.")},
               {"plugin", identifier("L'instance de plugin dont on pilote un paramètre.")},
               {"paramId", field("string", "Identifiant du paramètre, tel que le plugin le nomme.")}})},
         {"required", Value::array({Value{std::string{"kind"}}})},
         {"additionalProperties", Value{false}}});
    const auto writtenPoint = Value::object(
        {{"type", Value{std::string{"object"}}},
         {"properties",
          Value::object({{"id", newIdentifier("Identifiant du point à créer.")},
                         {"beats", field("number", "Position du point, en temps depuis le début.")},
                         {"value",
                          field("number",
                                "Valeur à ce point : décibels pour un volume (-100 à +6), -1 à +1 pour un "
                                "pan, 0 à 1 pour un paramètre de plugin.")},
                         {"curve", curve}})},
         {"required",
          Value::array({Value{std::string{"id"}}, Value{std::string{"beats"}}, Value{std::string{"value"}}})},
         {"additionalProperties", Value{false}}});

    tools.push_back(make(
        "automation.write",
        "Écrit une automation : remplace tous les points de la ligne de la cible entre fromBeats et toBeats "
        "(inclus) par les points donnés, qui doivent tous être dans cette plage. Crée la ligne si la cible "
        "n'en a pas. L'automation est absolue sur la timeline de la chanson. Une seule entrée d'historique. "
        "Pour un fondu de sortie sur les quatre dernières mesures, poser un point à la valeur actuelle au "
        "début des quatre mesures et un point à -100 dB à la fin du morceau.",
        schema({{"lineId", newIdentifier("Identifiant de la ligne, utilisé seulement si elle est créée.")},
                {"target", target},
                {"fromBeats", field("number", "Début de la plage remplacée, en temps.")},
                {"toBeats", field("number", "Fin de la plage remplacée, en temps.")},
                {"points", arrayOf(writtenPoint, "Les points, dans la plage.")}},
               {"lineId", "target", "fromBeats", "toBeats", "points"})));

    tools.push_back(
        make("automation.remove_line",
             "Supprime une ligne d'automation et tous ses points : la cible revient à sa valeur fixe.",
             schema({{"lineId", lineId}}, {"lineId"})));

    tools.push_back(hidden(
        make("automation.create_line",
             "Crée une ligne d'automation vide sur une cible. Geste de l'écran.",
             schema({{"lineId", newIdentifier("Identifiant de la ligne à créer.")}, {"target", target}},
                    {"lineId", "target"}))));

    tools.push_back(hidden(make("automation.add_point",
                                "Pose un point sur une ligne. Geste de l'écran.",
                                schema({{"lineId", lineId},
                                        {"pointId", newIdentifier("Identifiant du point à créer.")},
                                        {"beats", field("number", "Position, en temps.")},
                                        {"value", field("number", "Valeur, dans l'unité de la cible.")},
                                        {"curve", curve}},
                                       {"lineId", "pointId", "beats", "value"}))));

    tools.push_back(hidden(make("automation.move_point",
                                "Déplace un point, en temps et en valeur. Geste de l'écran.",
                                schema({{"lineId", lineId},
                                        {"pointId", automationPointId},
                                        {"beats", field("number", "Nouvelle position, en temps.")},
                                        {"value", field("number", "Nouvelle valeur.")}},
                                       {"lineId", "pointId", "beats", "value"}))));

    tools.push_back(
        hidden(make("automation.remove_point",
                    "Retire un point d'une ligne. Geste de l'écran.",
                    schema({{"lineId", lineId}, {"pointId", automationPointId}}, {"lineId", "pointId"}))));

    tools.push_back(hidden(make("automation.set_curve",
                                "Règle la courbe du segment qui part d'un point. Geste de l'écran.",
                                schema({{"lineId", lineId}, {"pointId", automationPointId}, {"curve", curve}},
                                       {"lineId", "pointId", "curve"}))));

    // --- transport
    tools.push_back(make("transport.play", "Lance la lecture.", schema({}, {})));
    tools.push_back(make("transport.stop", "Arrête la lecture et ramène la tête au début.", schema({}, {})));

    tools.push_back(
        make("transport.set_position",
             "Déplace la tête de lecture.",
             schema({{"positionBeats", field("number", "Position visée, en temps.")}}, {"positionBeats"})));

    tools.push_back(make("transport.set_loop",
                         "Fait boucler la lecture sur une plage, ou arrête la boucle.",
                         schema({{"looping", field("boolean", "Vrai pour boucler.")},
                                 {"startBeats", field("number", "Début de la boucle, en temps.")},
                                 {"endBeats", field("number", "Fin de la boucle, en temps.")}},
                                {"looping", "startBeats", "endBeats"})));

    tools.push_back(make(
        "transport.set_mode",
        "Bascule entre le mode pattern (un seul pattern, seul, en boucle depuis le début) et le mode "
        "chanson (la timeline entière, tous les placements). Ramène la tête au début.",
        schema(
            {{"mode",
              Value::object(
                  {{"type", Value{std::string{"string"}}},
                   {"enum", Value::array({Value{std::string{"pattern"}}, Value{std::string{"song"}}})},
                   {"description", Value{std::string{"pattern ou song."}}}})},
             {"patternId",
              field("string",
                    "En mode pattern, l'identifiant du pattern à jouer. En mode chanson, une chaîne vide.")}},
            {"mode", "patternId"})));

    // --- the direction by references
    tools.push_back(
        make("direction.set",
             "Remplace la direction du projet, en entier : ses références (lues en nombres par le DAW, "
             "jamais écrites à la main), les corrections de la personne (tempo, tonalité) et la part de "
             "direction, de 0 à 1. Pour corriger un tempo ou une tonalité, reprends la direction telle que "
             "l'état du projet la donne et change seulement corrections. Une direction sans référence ni "
             "correction retire la direction.",
             schema({{"direction",
                      Value::object(
                          {{"type", Value{std::string{"object"}}},
                           {"description",
                            Value{std::string{"{references: [...], corrections: {bpm?, key?: {tonic, mode}}, "
                                              "amount}"}}}})}},
                    {"direction"})));

    return tools;
}

namespace
{

Value oneOfStrings(std::string description, const std::vector<std::string>& values)
{
    Value::Array items;
    for (const auto& value : values)
        items.push_back(Value{value});
    return Value::object({{"type", Value{std::string{"string"}}},
                          {"description", Value{std::move(description)}},
                          {"enum", Value::array(std::move(items))}});
}

// An identifier of the door: one of the state's, or the $new: of something created earlier in the list.
Value doorIdentifier(std::string description)
{
    return Value::object(
        {{"type", Value{std::string{"string"}}},
         {"description",
          Value{std::move(description) +
                " Celui de l'état, ou le $new:nom d'une chose créée plus haut dans la "
                "même liste."}},
         {"pattern", Value{std::string{"^\\$new:[a-z0-9_-]{1,32}$|^[0-9A-HJKMNP-TV-Z]{26}$"}}}});
}

// Every identifier of a schema opened to a $new: of the same list.
Value opened(const Value& schema)
{
    if (const auto* members = schema.asObject(); members != nullptr)
    {
        const auto length = schema.intAt("minLength");
        const auto most = schema.intAt("maxLength");
        if (length && most && length.value() == static_cast<std::int64_t>(Ulid::textLength) &&
            most.value() == length.value())
        {
            const auto said = schema.stringAt("description");
            return doorIdentifier(said ? said.value() : std::string{});
        }
        Value::Object out;
        for (const auto& [key, value] : *members)
            out.emplace_back(key, opened(value));
        return Value::object(std::move(out));
    }
    if (const auto* items = schema.asArray(); items != nullptr)
    {
        Value::Array out;
        for (const auto& item : *items)
            out.push_back(opened(item));
        return Value::array(std::move(out));
    }
    return schema;
}

} // namespace

std::vector<Tool> doorTools()
{
    std::vector<Tool> tools;
    const auto sample =
        field("string",
              "Le chemin complet d'un son, tel que samples.search le rend : un son d'un dossier "
              "du navigateur de Proof ou un son de Proof, jamais un autre.");

    tools.push_back(make(
        std::string{samplerAddName},
        "Ajoute un canal sampler qui joue un son, comme un son glissé sous le rack : le canal, son insert, "
        "le son. "
        "Pour qu'il joue, mets-le dans un pattern (pattern.add_track) et écris ses coups (drums.write).",
        schema({{"trackId", newIdentifier("Le canal à créer.")},
                {"sample", sample},
                {"name", field("string", "Le nom du canal. Absent : le nom du fichier, sans extension.")},
                {"role",
                 oneOfStrings("Ce que joue le canal, lu par drums.style et le mixage.",
                              {"kick", "snare", "clap", "hats", "openhat", "perc", "808"})},
                {"insertId",
                 doorIdentifier("L'insert où va le canal : un insert de l'état (plusieurs canaux peuvent le "
                                "partager), ou un $new: pour le sien. Absent : un insert à lui.")}},
               {"trackId", "sample"})));

    tools.push_back(
        make(std::string{samplerReplaceName},
             "Remplace le son d'un canal sampler, comme « Remplacer ce son » : le nom du canal suit le "
             "son s'il portait celui de l'ancien, et un son accordé est accordé sur la même note.",
             schema({{"trackId", doorIdentifier("Le canal.")}, {"sample", sample}}, {"trackId", "sample"})));

    tools.push_back(
        make(std::string{sampleSetName},
             "Règle le son d'un canal sampler (trackId) ou d'un clip audio (clipId), comme la page du sample "
             ": chaque "
             "champ donné change, les autres restent.",
             schema({{"trackId", doorIdentifier("Le canal sampler.")},
                     {"clipId", doorIdentifier("Le clip audio, à la place d'un canal.")},
                     {"semitones", integer("Hauteur, en demi-tons.", -24, 24)},
                     {"cents", number("Hauteur fine, en cents.", -100.0, 100.0)},
                     {"startSeconds", number("Début de la part gardée, en secondes.", 0.0, 3600.0)},
                     {"endSeconds",
                      number("Fin de la part gardée, en secondes ; 0 : la fin du fichier.", 0.0, 3600.0)},
                     {"fadeInSeconds", number("Fondu d'entrée, en secondes.", 0.0, 60.0)},
                     {"fadeOutSeconds", number("Fondu de sortie, en secondes.", 0.0, 60.0)},
                     {"reverse", field("boolean", "Joué à l'envers.")},
                     {"normalize", field("boolean", "Normalisé.")},
                     {"stretch",
                      oneOfStrings("Étirement : aucun, au tempo du projet, ou d'un rapport.",
                                   {"none", "tempo", "ratio"})},
                     {"ratio", number("Le rapport d'étirement, avec stretch ratio.", 0.25, 4.0)},
                     {"sampleBpm", number("Le tempo du son, avec stretch tempo.", 20.0, 999.0)}},
                    {})));

    tools.push_back(
        make(std::string{sampleTuneName},
             "Accorde le son d'un canal sampler sur une note, comme « Accorder en do » : Proof mesure sa "
             "note, puis règle sa hauteur. Rend la note mesurée. Un son sans note (un hat) est refusé.",
             schema({{"trackId", doorIdentifier("Le canal sampler.")},
                     {"target",
                      field("string",
                            "La note visée : « tonique » (celle de la Direction), ou un nom de note "
                            "(do, do#, réb… ou C, C#, Db…).")}},
                    {"trackId", "target"})));

    auto hit = Value::object({{"type", Value{std::string{"array"}}},
                              {"minItems", Value{std::int64_t{2}}},
                              {"maxItems", Value{std::int64_t{2}}},
                              {"items", Value::object({{"type", Value{std::string{"number"}}}})}});
    tools.push_back(make(
        std::string{drumsWriteName},
        "Écrit les coups d'une ligne de batterie (un canal sampler : la hauteur est celle du canal). Proof "
        "vérifie "
        "chaque coup avant d'écrire. Soit steps, soit hits.",
        schema(
            {{"clipId", doorIdentifier("La ligne du pattern où écrire.")},
             {"steps",
              field(
                  "string",
                  "Une case par pas de la grille : x accent, o coup, - fantôme, r deux triples-croches, t un "
                  "triolet de triples-croches, . rien ; | entre les mesures. 16 cases par mesure au 1/16, 24 "
                  "au 1/16T. Exemple : x.......x.x.....|x.....x.....x...")},
             {"hits",
              arrayOf(std::move(hit),
                      "Chaque coup : [début en temps depuis le début du pattern, vélocité 1 à 127].")},
             {"grid", oneOfStrings("La grille de steps. Défaut : 1/16.", {"1/16", "1/16T"})},
             {"swing", number("Le retard des contretemps de steps, en part d'un pas. Défaut : 0.", 0.0, 0.5)},
             {"bars", integer("Mesures à remplir en répétant steps. Défaut : celles de steps.", 1, 32)},
             {"pitch", integer("Hauteur MIDI des coups. Défaut : celle du canal.", 0, 127)},
             {"replace",
              field("boolean",
                    "Vrai (défaut) : les coups de la ligne sont remplacés. Faux : ils s'ajoutent.")}},
            {"clipId"})));

    tools.push_back(make(
        std::string{drumsStyleName},
        "Écrit une batterie d'un style, prise dans la table écrite à la main de Proof (swing, roulements et "
        "triolets compris) : chaque partie (kick, snare, hats, charley ouvert, perc) va sur la ligne du "
        "pattern "
        "dont le canal la joue, lue par son rôle (sampler.add role) ou son nom. Une ligne sans partie n'est "
        "pas "
        "touchée.",
        schema(
            {{"patternId", doorIdentifier("Le pattern.")},
             {"style", oneOfStrings("Le style.", drumStyles())},
             {"variant", integer("La batterie du style : 1 (couplet) ou 2 (plus chargée).", 1, 2)},
             {"bars", integer("Mesures à remplir. Défaut : celles de la batterie.", 1, 32)},
             {"swing", number("Le swing, en part d'une double-croche. Défaut : celui du style.", 0.0, 0.5)}},
            {"patternId", "style"})));

    tools.push_back(
        make(std::string{notesHumanizeName},
             "Humanise les notes d'une ligne (clipId) ou de tout un pattern (patternId), comme Ctrl+H : les "
             "attaques "
             "décalées de quelques millisecondes et les vélocités nuancées selon le rôle. La longueur du "
             "pattern ne "
             "change pas.",
             schema({{"clipId", doorIdentifier("La ligne.")},
                     {"patternId", doorIdentifier("Le pattern, à la place d'une ligne.")},
                     {"amount", number("La force, de 0 à 1. Défaut : 0,25.", 0.0, 1.0)},
                     {"feel",
                      oneOfStrings("Le jeu. Absent : lu dans la ligne.",
                                   {"kick", "snare", "hats", "percussion", "bass", "chords", "melody"})}},
                    {})));
    return tools;
}

bool isDoorTool(std::string_view type) noexcept
{
    for (const auto name : {samplerAddName,
                            samplerReplaceName,
                            sampleSetName,
                            sampleTuneName,
                            drumsWriteName,
                            drumsStyleName,
                            notesHumanizeName})
        if (type == name)
            return true;
    return false;
}

Value doorTable(const Value& tools)
{
    auto out = opened(tools);
    if (out.isArray())
        for (const auto& tool : doorTools())
            static_cast<void>(out.push(tool.toValue()));
    return out;
}

Result<std::vector<Tool>> toolsFor(const CommandRegistry& registry)
{
    auto tools = builtinTools();

    for (const auto& type : registry.types())
    {
        const auto found =
            std::find_if(tools.begin(), tools.end(), [&type](const Tool& tool) { return tool.name == type; });
        if (found == tools.end())
            return fail(ErrorCode::notFound, "no tool describes the command " + type);
    }

    for (const auto& tool : tools)
    {
        if (!registry.contains(tool.name))
            return fail(ErrorCode::notFound, "the tool " + tool.name + " describes no command");
    }

    return tools;
}

} // namespace daw::domain::copilot
