// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/Guide.h"

#include "daw/domain/Tr.h"
#include "daw/ui/model/Gestures.h"

#include <algorithm>
#include <array>
#include <map>
#include <set>

namespace daw::ui::guide
{

namespace
{

using enum Done;

// Each gesture is F1's, word for word: GuideTests holds it to Gestures.cpp.
const std::vector<Target> table{
    // --- the bar
    {"transport.play",
     "transport",
     trKey("Espace"),
     trKey("lancer ou arrêter la lecture"),
     "transport",
     "play",
     command,
     "transport.play"},
    {"transport.record",
     "transport",
     "Ctrl+T, Ctrl+R",
     trKey("enregistrer une prise, le micro si un canal est armé"),
     "transport",
     "record",
     state,
     "recording"},
    {"transport.mode",
     "transport",
     "PAT, SONG",
     trKey("jouer le pattern seul, ou tout le morceau"),
     "transport",
     "mode",
     command,
     "transport.set_mode"},
    // SONG itself, seen by its state: PAT clicked is not the step, and SONG already on passes it.
    {"transport.song",
     "transport",
     "PAT, SONG",
     trKey("passer en SONG : tout le morceau joue"),
     "transport",
     "song",
     state,
     "song"},
    // The song heard, by its state: already playing when SONG is clicked, the step is there; Espace that
    // stops is not it.
    {"transport.listen",
     "transport",
     trKey("Espace"),
     trKey("écouter tout le morceau"),
     "transport",
     "play",
     state,
     "playing_song"},
    {"transport.new_pattern",
     "transport",
     trKey("« + Pattern »"),
     trKey("un pattern neuf, pour le canal choisi"),
     "transport",
     "new_pattern",
     command,
     "pattern.create"},
    {"transport.tempo",
     "transport",
     trKey("molette sur le tempo, la mesure ; double-clic ; clic droit sur le tempo"),
     trKey("changer le tempo du morceau"),
     "transport",
     "tempo",
     command,
     "tempo.set_bpm"},
    {"transport.windows",
     "transport",
     trKey("« Fenêtres », près de « Fichier »"),
     trKey("ouvrir une page : la toile, le rack, le Mixer, le navigateur"),
     "title",
     "windows",
     page,
     "",
     Subject::page},
    {"transport.undo",
     "transport",
     "Ctrl+Z, Ctrl+Y",
     trKey("annuler, rétablir"),
     "transport",
     "undo",
     undo,
     ""},
    // --- the canvas
    {"canvas.tool",
     "canvas",
     "P, B, C, E",
     trKey("les outils de la toile : crayon, pinceau, couper, sélection"),
     "canvas",
     "tool",
     state,
     "tool",
     Subject::tool},
    {"canvas.line_name",
     "canvas",
     trKey("clic sur le nom d'une ligne"),
     trKey("déplier le piano-roll d'une ligne, pour écrire ses notes"),
     "canvas",
     "line_name",
     state,
     "roll",
     Subject::line},
    {"canvas.pencil",
     "canvas",
     trKey("crayon : clic sur une ligne"),
     trKey("poser un pattern dans le morceau"),
     "canvas",
     "line",
     command,
     "pattern.place",
     Subject::line},
    {"canvas.blocks4",
     "canvas",
     trKey("crayon : clic sur une ligne"),
     trKey("quatre blocs dans le morceau : quatre mesures qui sonnent"),
     "canvas",
     "line",
     state,
     "blocks:4",
     Subject::line},
    {"canvas.duplicate",
     "canvas",
     trKey("Maj + glisser un bloc"),
     trKey("dupliquer un bloc"),
     "canvas",
     "block",
     command,
     "pattern.place",
     Subject::block},
    {"canvas.remove_block",
     "canvas",
     trKey("clic droit sur un bloc"),
     trKey("retirer un bloc"),
     "canvas",
     "block",
     command,
     "placement.remove",
     Subject::block},
    {"canvas.stems",
     "canvas",
     trKey("Alt + clic droit sur un bloc"),
     trKey("séparer un clip audio en stems, par son menu"),
     "canvas",
     "clip",
     state,
     "separating",
     Subject::clip},
    {"canvas.zoom",
     "canvas",
     trKey("Ctrl + molette"),
     trKey("zoomer la toile jusqu'aux notes"),
     "canvas",
     "grid",
     state,
     "zoomed"},
    {"canvas.loop",
     "canvas",
     trKey("règle : clic droit glissé"),
     trKey("boucler des mesures"),
     "canvas",
     "ruler",
     command,
     "transport.set_loop"},
    {"canvas.new_line",
     "canvas",
     trKey("clic sur « + Nouvelle ligne »"),
     trKey("une ligne neuve dans la toile"),
     "canvas",
     "new_line",
     command,
     "lane.create"},
    {"canvas.write_note",
     "canvas",
     trKey("piano-roll : clic, glisser une note"),
     trKey("écrire une note dans le piano-roll"),
     "canvas",
     "roll",
     command,
     "note.add"},
    // The first melody: the notes of the line asked for, counted, whatever else is written.
    {"canvas.note1",
     "canvas",
     trKey("piano-roll : clic, glisser une note"),
     trKey("écrire la première note d'une mélodie"),
     "canvas",
     "roll_notes",
     state,
     "notes:1",
     Subject::line,
     true},
    {"canvas.notes4",
     "canvas",
     trKey("piano-roll : clic, glisser une note"),
     trKey("quatre notes dans une mélodie"),
     "canvas",
     "roll_notes",
     state,
     "notes:4",
     Subject::line,
     true},
    {"canvas.move_note",
     "canvas",
     trKey("piano-roll : clic, glisser une note"),
     trKey("déplacer une note dans le piano-roll"),
     "canvas",
     "roll_notes",
     command,
     "note.move",
     Subject::line,
     true},
    {"canvas.suite",
     "canvas",
     trKey("une pause d'une seconde et demie après une note écrite à la main, piano-roll déplié ou grande "
           "fenêtre"),
     trKey("laisser Proof proposer la suite d'une mélodie, en gris"),
     "canvas",
     "roll",
     state,
     "second_bar",
     Subject::line,
     true},
    {"canvas.choose_all",
     "canvas",
     trKey("Ctrl+A, Ctrl+C, Ctrl+X, Ctrl+V, Ctrl+B, Suppr"),
     trKey("tout choisir, copier, couper, coller, dupliquer, retirer"),
     "canvas",
     "grid",
     state,
     "chosen"},
    {"canvas.humanize",
     "canvas",
     trKey("Ctrl+H, ou Alt + clic droit > « Humaniser les notes choisies »"),
     trKey("humaniser des notes : les décaler de la grille, nuancer leurs vélocités"),
     "canvas",
     "roll",
     state,
     "humanizing"},
    {"canvas.detach",
     "canvas",
     trKey("« Détacher », l'icône au bout de la rangée d'outils, piano-roll déplié (son nom en infobulle)"),
     trKey("le piano-roll en grand, dans une fenêtre à lui"),
     "canvas",
     "detach",
     state,
     "detached"},
    // --- the rack
    {"rack.add_sample",
     "channel_rack",
     trKey("« + Sample », « + Instrument »"),
     trKey("ajouter un canal qui joue un sample"),
     "channel_rack",
     "add_sample",
     command,
     "track.add"},
    {"rack.add_instrument",
     "channel_rack",
     trKey("« + Sample », « + Instrument »"),
     trKey("ajouter un canal qui joue un instrument"),
     "channel_rack",
     "add_instrument",
     command,
     "track.add"},
    {"rack.add_audio",
     "channel_rack",
     trKey("« + Audio »"),
     trKey("un canal pour enregistrer le micro"),
     "channel_rack",
     "add_audio",
     command,
     "track.add"},
    {"rack.volume",
     "channel_rack",
     trKey("volume, pan : glisser à droite ou vers le haut"),
     trKey("régler le volume ou le pan d'un canal"),
     "channel_rack",
     "volume",
     command,
     "track.set_volume",
     Subject::channel},
    {"rack.steps",
     "channel_rack",
     trKey("pas d'un canal sampler"),
     trKey("écrire les pas d'un canal de batterie"),
     "channel_rack",
     "steps",
     command,
     "note.add",
     Subject::channel},
    // « Ton premier beat »: the step is done when the row has its notes, not at the first click.
    {"rack.steps4",
     "channel_rack",
     trKey("pas d'un canal sampler"),
     trKey("quatre pas d'un canal de batterie : une case allumée, un coup"),
     "channel_rack",
     "steps",
     state,
     "steps:4",
     Subject::channel},
    {"rack.steps2",
     "channel_rack",
     trKey("pas d'un canal sampler"),
     trKey("deux pas d'un canal de batterie : une case allumée, un coup"),
     "channel_rack",
     "steps",
     state,
     "steps:2",
     Subject::channel},
    // --- the Mixer, on its flux
    {"flux.add_effect",
     "flux",
     trKey("« ＋ » au survol d'un lien, ou au bout d'une chaîne, d'un insert ou du Master"),
     trKey("poser un effet (réverbe, égaliseur, compresseur…) sur un insert"),
     "mixer",
     "add_effect",
     command,
     "plugin.insert",
     Subject::insert},
    {"mixer.mix_song",
     "mixer",
     trKey("« Mixer le morceau »"),
     trKey("le mixage par Proof : mesure, proposition, avant et après"),
     "mixer",
     "mix_song",
     state,
     "mixing"},
    // --- the browser and the Proof panel
    {"browser.search",
     "browser",
     trKey("taper dans la recherche"),
     trKey("chercher un son : « kick sombre court »"),
     "browser",
     "search",
     state,
     "searching"},
    {"copilot.speak",
     "copilot",
     trKey("tenir Ctrl droit, ou le micro au pied du panneau ; sans la voix, « Installer (641 Mo) »"),
     trKey("parler à Proof, à la voix"),
     "copilot",
     "speak",
     state,
     "speaking"},
    // --- the Kit and the Audio: their buttons, found by their words
    {"kit.compose",
     "kit",
     trKey("« Composer un kit »"),
     trKey("un son par rôle choisi dans tes samples mesurés"),
     "kit",
     trKey("Composer un kit"),
     state,
     "kit_composed"},
    {"kit.pose",
     "kit",
     trKey("« Poser le kit » ; « Poser kit et batterie », venu de « Partir d'un kit »"),
     trKey("le kit dans le projet : un canal par son"),
     "kit",
     trKey("Poser le kit"),
     command,
     "track.add"},
    {"audio.test",
     "audio",
     trKey("« Tester ma carte (≈ 30 s, son coupé) » ; « Annuler l'essai »"),
     trKey("essayer chaque réglage de la carte son, puis dire le meilleur"),
     "audio",
     trKey("Tester ma carte (≈ 30 s, son coupé)"),
     state,
     "audio_testing"},
};

// Lower case and without accents, as a search compares.
std::string folded(std::string_view text)
{
    static const std::array<std::pair<std::string_view, char>, 16> accents{{{"é", 'e'},
                                                                            {"è", 'e'},
                                                                            {"ê", 'e'},
                                                                            {"ë", 'e'},
                                                                            {"à", 'a'},
                                                                            {"â", 'a'},
                                                                            {"î", 'i'},
                                                                            {"ï", 'i'},
                                                                            {"ô", 'o'},
                                                                            {"û", 'u'},
                                                                            {"ù", 'u'},
                                                                            {"ç", 'c'},
                                                                            {"É", 'e'},
                                                                            {"È", 'e'},
                                                                            {"À", 'a'},
                                                                            {"Ç", 'c'}}};
    std::string out;
    for (std::size_t at = 0; at < text.size();)
    {
        auto matched = false;
        for (const auto& [accented, plain] : accents)
        {
            if (text.substr(at, accented.size()) == accented)
            {
                out += plain;
                at += accented.size();
                matched = true;
                break;
            }
        }
        if (matched)
            continue;
        const auto c = static_cast<unsigned char>(text[at]);
        out += c < 0x80 ? static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c) : ' ';
        ++at;
    }
    return out;
}

// Words that say nothing of what to show.
const std::set<std::string, std::less<>> quiet{
    "montre", "moi",      "comment", "je", "j",    "on",       "le",   "la",    "les",   "l",    "un",
    "une",    "des",      "de",      "du", "d",    "a",        "au",   "aux",   "en",    "et",   "ou",
    "sur",    "dans",     "mon",     "ma", "mes",  "ton",      "ta",   "tes",   "faire", "fais", "fait",
    "est",    "ce",       "que",     "qu", "quoi", "pour",     "avec", "il",    "elle",  "y",    "apprends",
    "guide",  "explique", "peux",    "tu", "veux", "voudrais", "se",   "s",     "me",    "m",    "t",
    "par",    "plus",     "c",       "ca", "cela", "proof",    "dis",  "where", "ou",    "est"};

const std::set<std::string, std::less<>> quietInEnglish{
    "show", "me",   "how",     "do",    "i",     "the",    "an",   "my",      "to",   "in",   "of",   "it",
    "is",   "are",  "can",     "what",  "teach", "and",    "or",   "for",     "with", "this", "that", "you",
    "your", "want", "explain", "would", "like",  "please", "walk", "through", "does", "find"};

// The words of a target's F1 line a search compares: its gesture and what it does.
std::vector<std::string> f1WordsOf(const Target& target)
{
    std::string text{tr(target.gesture)};
    for (const auto& line : gestures::of(target.page))
    {
        if (line.gesture == target.gesture)
        {
            text += ' ';
            text += tr(line.effect).view();
        }
    }
    return words(text);
}

// Two words are the same for a search when one starts the other and both have four letters or
// more (« zoomer », « zoome »), or when they are equal.
bool alike(const std::string& a, const std::string& b)
{
    if (a == b)
        return true;
    const auto shorter = std::min(a.size(), b.size());
    return shorter >= 4 && a.compare(0, shorter, b, 0, shorter) == 0;
}

bool mentions(const std::vector<std::string>& said, std::initializer_list<std::string_view> any)
{
    return std::any_of(said.begin(),
                       said.end(),
                       [&any](const std::string& word)
                       {
                           return std::any_of(any.begin(),
                                              any.end(),
                                              [&word](std::string_view wanted)
                                              { return alike(word, std::string{wanted}); });
                       });
}

} // namespace

const std::vector<Target>& targets()
{
    return table;
}

const Target* find(std::string_view id)
{
    const auto found =
        std::find_if(table.begin(), table.end(), [id](const Target& target) { return target.id == id; });
    return found != table.end() ? &*found : nullptr;
}

std::string_view pageTitle(std::string_view panel)
{
    static const std::map<std::string_view, std::string_view, std::less<>> titles{
        {"canvas", trKey("la toile")},
        {"channel_rack", trKey("le rack")},
        {"mixer", trKey("le Mixer")},
        {"browser", trKey("le navigateur")},
        {"copilot", trKey("le panneau Proof")},
        {"direction", trKey("la Direction")},
        {"kit", trKey("le Kit")},
        {"audio", trKey("l'Audio")}};
    const auto found = titles.find(panel);
    return found != titles.end() ? tr(found->second).view() : std::string_view{};
}

std::vector<std::string> words(std::string_view text)
{
    std::vector<std::string> out;
    std::string word;
    for (const auto c : folded(text))
    {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
        {
            word += c;
            continue;
        }
        if (!word.empty())
            out.push_back(std::move(word));
        word.clear();
    }
    if (!word.empty())
        out.push_back(std::move(word));
    return out;
}

bool asksToBeShown(std::string_view request)
{
    const auto said = folded(request);
    for (const auto* start :
         {"montre",   "apprends",        "guide-moi",  "guide moi",  "explique-moi", "comment ",
          "ou est",   "ou se trouve",    "ou je ",     "ou trouver", "show me",      "teach me",
          "guide me", "walk me through", "explain",    "how do i",   "how can i",    "how to ",
          "where is", "where are",       "where do i", "where can i"})
    {
        if (said.find(start) != std::string::npos)
            return true;
    }
    return false;
}

bool asksToResume(std::string_view request)
{
    // The bare word, or « reprends le guide »: « continue la mélodie » is a request of its own.
    std::vector<std::string> said;
    for (auto& word : words(request))
    {
        if (word != "le" && word != "la" && word != "l" && word != "moi" && word != "the")
            said.push_back(std::move(word));
    }
    return !said.empty() && said.size() <= 2 &&
           mentions({said.front()},
                    {"reprends", "reprendre", "reprend", "continue", "continuer", "resume"}) &&
           (said.size() == 1 || mentions({said.back()}, {"guide", "montre", "etape"}));
}

std::optional<Plan> route(std::string_view request)
{
    const auto said = words(request);
    const auto step = [](std::string_view target, std::string subject, std::string phrase)
    { return Step{std::string{target}, std::move(subject), std::move(phrase)}; };

    // « Ton premier beat »: from a new Proof to four bars that play, without a key. It replaces
    // « un beat de zéro », whose steps of the rack it keeps. The kit is
    // no longer composed here: the departure lays the shipped sounds and a pattern.
    if (mentions(said, {"beat", "batterie", "rythme", "drums", "rhythm"}) && mentions(said,
                                                                                      {"zero",
                                                                                       "debut",
                                                                                       "commencer",
                                                                                       "faire",
                                                                                       "creer",
                                                                                       "premier",
                                                                                       "scratch",
                                                                                       "start",
                                                                                       "make",
                                                                                       "create",
                                                                                       "first"}))
        return Plan{
            // The rack said in words a beginner reads:
            // what a step is, where to click, what it does.
            {step("rack.steps4",
                  "Kick",
                  tr("Le kick : dans sa rangée du rack, clique les cases 1, 5, 9 et 13. Chaque case est un "
                     "pas ; "
                     "allumée, le kick frappe à cet endroit")),
             step(
                 "rack.steps2",
                 tr("Caisse claire"),
                 tr("La caisse claire : dans sa rangée du rack, clique les cases 5 et 13, entre deux kicks")),
             step("transport.play", "", tr("Écoute ton pattern : Espace, et Espace encore pour l'arrêter")),
             step("canvas.pencil",
                  "",
                  tr("Mets ce pattern dans le morceau : sur la toile, un clic dans la ligne entourée pose un "
                     "bloc")),
             step("canvas.blocks4", "", tr("Pose-le encore, un clic par mesure, jusqu'à la mesure 4")),
             // Proof stays in PAT, which plays the pattern alone: the person passes to SONG themselves.
             step(
                 "transport.song", "", tr("Passe en SONG : un clic sur SONG, pour entendre tout le morceau")),
             step("transport.listen", "", tr("Écoute tes quatre mesures : Espace"))},
            // The melody is next, offered by the card: « montre-moi la suite du beat » asked for
            // what Proof cannot show without a key.
            {},
            Offer::melody};
    if (mentions(said, {"melodie", "notes", "ecrire", "melody", "write"}))
        return Plan{
            {step("canvas.line_name", "", tr("Déplie le piano-roll : clique sur le nom de la ligne")),
             step("canvas.write_note", "", tr("Écris une note : un clic dans le roll, sur une rangée"))},
            {}};
    if (mentions(said, {"piano", "deplier", "deplie", "unfold"}))
        return Plan{
            {step("canvas.line_name", "", tr("Clique sur le nom de la ligne : son piano-roll se déplie"))},
            {}};
    if (mentions(
            said,
            {"enregistrer", "enregistre", "prise", "micro", "voix", "record", "microphone", "mic", "voice"}))
        return Plan{{step("rack.add_audio", "", tr("Ajoute un canal pour le micro : « + Audio »")),
                     step("transport.record", "", tr("Enregistre : ● ou Ctrl+R, puis chante"))},
                    {}};
    if (mentions(said,
                 {"effet",
                  "reverbe",
                  "reverb",
                  "egaliseur",
                  "compresseur",
                  "echo",
                  "delay",
                  "effects",
                  "equalizer",
                  "eq",
                  "compressor"}))
        return Plan{
            {step("flux.add_effect", "", tr("Pose l'effet au bout de la chaîne de l'insert : « ＋ »"))}, {}};
    if (mentions(said, {"mixage", "mixing"}) ||
        (mentions(said, {"mixer", "mixe", "mix"}) && mentions(said, {"morceau", "son", "song"})))
        return Plan{{step("mixer.mix_song", "", tr("Lance le mixage par Proof : « Mixer le morceau »"))}, {}};
    if (mentions(said,
                 {"ouvrir", "ouvre", "afficher", "affiche", "page", "fenetre", "open", "display", "window"}))
    {
        for (const auto& [word, panel] :
             std::array<std::pair<std::string_view, std::string_view>, 10>{{{"mixer", "mixer"},
                                                                            {"toile", "canvas"},
                                                                            {"rack", "channel_rack"},
                                                                            {"navigateur", "browser"},
                                                                            {"proof", "copilot"},
                                                                            {"direction", "direction"},
                                                                            {"kit", "kit"},
                                                                            {"audio", "audio"},
                                                                            {"canvas", "canvas"},
                                                                            {"browser", "browser"}}})
        {
            if (std::find(said.begin(), said.end(), word) != said.end())
                return Plan{{step("transport.windows", std::string{panel}, {})}, {}};
        }
    }
    return std::nullopt;
}

std::vector<std::string> search(std::string_view request, std::size_t count)
{
    std::vector<std::string> asked;
    for (auto& word : words(request))
    {
        if (!quiet.contains(word) && (language() == Language::french || !quietInEnglish.contains(word)))
            asked.push_back(std::move(word));
    }

    std::vector<std::pair<int, std::string>> scored;
    const auto has = [](const std::vector<std::string>& known, const std::string& word) {
        return std::any_of(
            known.begin(), known.end(), [&word](const std::string& k) { return alike(word, k); });
    };
    for (const auto& target : table)
    {
        // A word of what the target is weighs twice a word of its F1 line: « + Sample » and
        // « + Instrument » share their line, not their words.
        const auto own = words(tr(target.what));
        const auto line = f1WordsOf(target);
        auto score = 0;
        for (const auto& word : asked)
            score += has(own, word) ? 2 : has(line, word) ? 1 : 0;
        // A page to open says nothing of which one: the search never offers it alone.
        if (score > 0 && target.subject != Subject::page && !target.routeOnly)
            scored.emplace_back(score, std::string{target.id});
    }
    // The best first; between equals, the table's order, which is the order a person meets them.
    std::stable_sort(
        scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first > b.first; });

    std::vector<std::string> out;
    for (auto& [score, id] : scored)
    {
        if (out.size() == count)
            break;
        out.push_back(std::move(id));
    }
    return out;
}

} // namespace daw::ui::guide
