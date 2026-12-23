// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "BusSession.h"
#include "DirectionSession.h"
#include "KitSession.h"
#include "LivePlay.h"
#include "MixSession.h"
#include "StemSession.h"
#include "Verification.h"
#include "VoiceInput.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/direction/Direction.h"
#include "daw/domain/live/Router.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/domain/serialization/Json.h"
#include "daw/domain/voice/PushToTalk.h"
#include "daw/ui/PageWindow.h"
#include "daw/ui/panels/AboutPanel.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/FluxPanel.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

// --verify-demo: Played by the
// machine, on the application as installed, without a key.
//
// The project is a copy of the one the installer ships (demo/demo.dawproj),
// given by --project. Its sounds are beside the executable (demo/sons). The
// copilot answers from a table this run writes; the separator is the CI's
// (band filters, no model); the voice replays what the model heard on the
// test set, whose files come from --materiel (the repository's
// services/tests/voix: nothing of it is shipped). One step, or a few, per
// line of the walk; each checks what the screen and the project show.

namespace daw::app
{
namespace
{

constexpr int sim = domain::live::Router::simulation;
constexpr float heardDb = -60.0f;
constexpr double longMs = 240000.0;

std::vector<float> readPhrase(const juce::File& material, const std::string& id)
{
    std::vector<float> samples;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader{
        formats.createReaderFor(material.getChildFile("synthese").getChildFile(id + ".wav"))};
    if (reader == nullptr)
        return samples;
    juce::AudioBuffer<float> buffer{1, static_cast<int>(reader->lengthInSamples)};
    reader->read(&buffer, 0, buffer.getNumSamples(), 0, true, false);
    samples.assign(buffer.getReadPointer(0), buffer.getReadPointer(0) + buffer.getNumSamples());
    return samples;
}

} // namespace

void Verification::buildDemoWalk()
{
    struct Walk
    {
        domain::TrackId lead, accords, song;
        domain::PatternId leadPattern;
        domain::AudioClipId clip;
        std::size_t depth{0};
        std::size_t tracks{0};
        std::size_t notes{0};
        std::size_t lines{0};
        double releaseAt{0.0};
    };
    auto walk = std::make_shared<Walk>();
    const auto sons = juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                          .getSiblingFile("demo")
                          .getChildFile("sons");
    // The song to separate and to take as a reference: an installer may be built without it, and may open
    // the demonstration of an older one that had it. Its file is asked for beside the program, its clip in
    // the project.
    const auto hasSong = sons.getChildFile("morceau.wav").existsAsFile();
    const auto tracksShipped = [this]
    { return state_.audioClips().empty() ? std::size_t{6} : std::size_t{7}; };
    const auto trackNamed = [this](const std::string& name) -> domain::TrackId
    {
        for (const auto& track : state_.tracks())
            if (track.name == name)
                return track.id;
        return {};
    };

    // --- 1. the project ------------------------------------------------------------
    add("1. la démonstration ouverte : la toile, ses pistes, seize mesures",
        [this, walk, trackNamed, sons, hasSong, tracksShipped]
        {
            walk->lead = trackNamed("Lead");
            walk->accords = trackNamed("Chords");
            if (walk->accords.isNil()) // a demonstration made in French
                walk->accords = trackNamed("Accords");
            walk->song = trackNamed("morceau");
            for (const auto& pattern : state_.patterns())
                if (pattern.name == "Lead")
                    walk->leadPattern = pattern.id;
            if (!state_.audioClips().empty())
                walk->clip = state_.audioClips().front().id;
            check(state_.tracks().size() == tracksShipped(),
                  std::to_string(state_.tracks().size()) + " pistes");
            check(state_.patterns().size() == 4 && state_.arrangement().size() == 12,
                  std::to_string(state_.patterns().size()) + " patterns, " +
                      std::to_string(state_.arrangement().size()) + " poses");
            check(state_.audioClips().size() <= 1 && (!hasSong || !walk->clip.isNil()),
                  "le clip « morceau », là où il est livré");
            check(!walk->lead.isNil() && !walk->accords.isNil() && !walk->leadPattern.isNil(),
                  "Lead, Accords, et le pattern Lead");
            // The shipped kit is that of assets/sons-livres: the two sounds «
            // Ton premier beat » asks for by name, not a count of the synthesised ones.
            check(sons.getChildFile("batterie").getChildFile("Kick.wav").existsAsFile() &&
                      sons.getChildFile("batterie")
                          .getChildFile(juce::String::fromUTF8("Caisse claire.wav"))
                          .existsAsFile(),
                  "les sons de la démonstration et le kit livré à côté du programme : " +
                      sons.getFullPathName().toStdString());
            if (auto* shown = panel("canvas"); shown == nullptr || !shown->isShowing())
                key(juce::KeyPress{juce::KeyPress::F5Key});

            // What the first look shows: the whole song, and
            // no window over another at the first launch.
            check(state_.transport().mode == domain::PlayMode::song,
                  "ouverte en SONG : la toile montre tout le morceau");
            const auto windowOf = [this](const char* id)
            {
                auto* shown = panel(id);
                return shown != nullptr ? shown->findParentComponentOfClass<ui::PageWindow>() : nullptr;
            };
            auto* browser = windowOf("browser");
            auto* canvas = windowOf("canvas");
            check(browser != nullptr && canvas != nullptr &&
                      !browser->getBounds().intersects(canvas->getBounds()),
                  "le navigateur et la toile côte à côte, sans se couvrir");

            // At 1280 px, the thirteen tabs ran past the
            // window and the copilot's could no longer be clicked.:
            // the tab row is hidden; the copilot is
            // reached by the page badge and the wheel, and by « Fenêtres ».
            const auto window = view_.getLocalBounds();
            auto& badge = view_.pageBadge();
            check(badge.isShowing() && window.contains(badge.getBounds()),
                  "la pastille de la page, dans la fenêtre (" + badge.getBounds().toString().toStdString() +
                      " dans " + window.toString().toStdString() + ")");
            auto& windows = titleBar_.windowsButton();
            check(windows.isShowing() && titleBar_.getLocalBounds().contains(windows.getBounds()),
                  "« Fenêtres » dans la barre de titre");
            const auto pages = view_.windowsMenuPanels();
            check(std::find(pages.begin(), pages.end(), "copilot") != pages.end(),
                  "« Fenêtres » mène à Proof");
        });

    // A Ctrl+Z too many, at the end of the walk, took the
    // whole song away. Opened, the song is where the history starts.
    add("1. l'historique commence au morceau : un Ctrl+Z de trop ne le retire pas",
        [this, tracksShipped]
        {
            check(depth() == 0, "aucune entrée à défaire à l'ouverture (" + std::to_string(depth()) + ")");
            const auto poses = state_.arrangement().size();
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(state_.arrangement().size() == poses && state_.tracks().size() == tracksShipped(),
                  "après Ctrl+Z, le morceau est là : " + std::to_string(state_.arrangement().size()) +
                      " poses");
        });

    // Rendered offline, without the sound card: a machine with no output
    // still proves the song is not silent.
    add("1. rendu hors ligne : le morceau n'est pas muet",
        [this]
        {
            press("SONG");
            const auto heard = listen("demonstration", 107.0);
            // Sixteen bars last 35.9 s; the clip to separate, when there is one, comes after them.
            const auto alone = state_.audioClips().empty();
            check(heard.seconds > (alone ? 35.0 : 60.0), "il dure " + std::to_string(heard.seconds) + " s");
            check(heard.onsets.size() > (alone ? 16u : 50u),
                  std::to_string(heard.onsets.size()) + " attaques");
        });

    // --- 2. it plays ------------------------------------------------------------------
    add(
        "2. Espace en SONG : le morceau joue, les vu-mètres bougent",
        [this]
        {
            press("SONG");
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetPosition>(16.0)));
            key(juce::KeyPress{juce::KeyPress::spaceKey});
        },
        [this] { return clock_.isPlaying() && levelOf("master").peakDb > -40.0f; },
        8000.0);
    add(
        "2. Espace l'arrête",
        [this] { key(juce::KeyPress{juce::KeyPress::spaceKey}); },
        [this] { return !clock_.isPlaying(); },
        3000.0);

    // --- 3. the flux -----------------------------------------------------------------
    add(
        "3. F3 : le flux audio, chaque piste et le master",
        [this] { key(juce::KeyPress{juce::KeyPress::F3Key}); },
        [this] { return fluxPanel() != nullptr && fluxPanel()->isShowing(); },
        4000.0);
    add("3. le graphe montre le routage réel",
        [this]
        {
            auto* flux = fluxPanel();
            if (flux == nullptr)
                return check(false, "la page du flux");
            check(flux->graph().nodes.size() >= state_.tracks().size(),
                  std::to_string(flux->graph().nodes.size()) + " nœuds");
            key(juce::KeyPress{juce::KeyPress::F3Key});
        });

    // --- 4. playing ------------------------------------------------------------------
    add(
        "4. Lead choisie, le clavier la joue",
        [this, walk]
        {
            walk->depth = depth();
            selection_.selectTrack(walk->lead);
            selection_.selectPattern(walk->leadPattern);
            static_cast<void>(bus_.execute(
                std::make_unique<domain::TransportSetMode>(domain::PlayMode::pattern, walk->leadPattern)));
            if (live_ != nullptr)
                live_->follow();
        },
        [this, walk] { return live_ != nullptr && live_->target() == walk->lead.toString(); },
        4000.0);
    add(
        "4. un la joué : il s'entend sur Lead, rien n'est écrit",
        [this]
        {
            if (router_ != nullptr)
                check(router_->noteOn(sim, 1, 69, 100, domain::live::now()), "la note part");
        },
        [this, walk] { return levelOf(walk->lead.toString()).peakDb > heardDb; },
        3000.0);
    add("4. relâché",
        [this, walk]
        {
            if (router_ != nullptr)
                static_cast<void>(router_->noteOff(sim, 1, 69, domain::live::now()));
            check(depth() == walk->depth, "aucune entrée d'historique");
        });

    // --- 5. a take -------------------------------------------------------------------
    add(
        "5. Ctrl+R : enregistrer une prise",
        [this, walk]
        {
            const auto* pattern = state_.findPattern(walk->leadPattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(walk->lead) : nullptr;
            walk->notes = row != nullptr ? row->notes.size() : 0;
            if (live_ != nullptr)
                live_->setCountIn(false);
            key(juce::KeyPress{'r', juce::ModifierKeys::ctrlModifier, 0});
        },
        [this] { return live_ != nullptr && live_->recording() == ui::LiveHost::Recording::recording; },
        8000.0);
    add(
        "5. trois notes jouées",
        [this]
        {
            if (router_ == nullptr)
                return;
            const auto now = domain::live::now();
            for (int index = 0; index < 3; ++index)
            {
                static_cast<void>(router_->noteOn(sim, 1, 64 + 3 * index, 90, now + 0.3 + 0.4 * index));
                static_cast<void>(router_->noteOff(sim, 1, 64 + 3 * index, now + 0.5 + 0.4 * index));
            }
        },
        [this] { return live_ != nullptr && live_->takeNotes().size() >= 3; },
        10000.0);
    add(
        "5. Ctrl+R : la prise écrite, en un groupe",
        [this] { key(juce::KeyPress{'r', juce::ModifierKeys::ctrlModifier, 0}); },
        [this] { return live_ != nullptr && live_->recording() == ui::LiveHost::Recording::idle; },
        4000.0);
    add("5. trois notes de plus dans le pattern Lead",
        [this, walk]
        {
            const auto* pattern = state_.findPattern(walk->leadPattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(walk->lead) : nullptr;
            const auto now = row != nullptr ? row->notes.size() : 0;
            check(now >= walk->notes + 3, std::to_string(now - walk->notes) + " notes de plus");
            check(depth() == walk->depth + 1, "une entrée d'historique");
        });

    // --- 6. the generation -----------------------------------------------------------
    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };
    add(
        "6. la main sur la bande Lead d'un bloc du pattern Lead, Ctrl+G : la fenêtre de la génération",
        [this, canvas, walk]
        {
            if (canvas() == nullptr || !canvas()->isShowing())
                key(juce::KeyPress{juce::KeyPress::F5Key});
            settle();
            auto* view = canvas();
            if (view == nullptr)
                return;
            // The canvas keeps the song in PAT: the hand
            // frames the first block of the pattern, at the scale of notes.
            if (view->showsPattern())
                view->frameBlock(view->patternBlock());
            settle();
            const auto at = bandPoint(*view, walk->lead, 0.5);
            check(view->showsPattern() && at.has_value(), "la toile montre un bloc Lead et sa bande");
            if (!at.has_value())
                return;
            hoverAt(*view, *at);
            static_cast<void>(view->keyPressed(juce::KeyPress{'g', juce::ModifierKeys::ctrlModifier, 0}));
        },
        [canvas] { return canvas() != nullptr && canvas()->generationOpen(); },
        4000.0);
    add(
        "6. « une mélodie sombre en la mineur », Entrée : des notes proposées",
        [this, canvas, walk]
        {
            walk->depth = depth();
            if (auto* view = canvas(); view != nullptr)
                prompt(view->generationBar(), juce::String::fromUTF8("une mélodie sombre en la mineur"));
        },
        [canvas] { return canvas() != nullptr && canvas()->proposing(); },
        30000.0);
    add("6. Tab : les notes écrites, une entrée du générateur",
        [this, canvas, walk]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            note("phrase : « " + view->proposalSentence().toStdString() + " »");
            static_cast<void>(view->keyPressed(juce::KeyPress{juce::KeyPress::tabKey}));
            check(depth() == walk->depth + 1, "une entrée d'historique");
        });

    // Since the canvas keeps the song in PAT, the playhead
    // was drawn nowhere while the pattern played. It runs in its blocks.
    const auto wasSong = std::make_shared<bool>(false);
    add(
        "6. PAT sur le pattern Lead",
        [this, walk, wasSong]
        {
            *wasSong = state_.transport().mode == domain::PlayMode::song;
            // The take of step 5 leaves the song playing: Space would stop it.
            if (clock_.isPlaying())
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            selection_.selectPattern(walk->leadPattern);
            press("PAT");
            check(state_.transport().mode == domain::PlayMode::pattern, "en PAT");
        },
        [this] { return !clock_.isPlaying(); },
        4000.0);
    add(
        "6. Espace : la barre de lecture court dans les blocs du pattern Lead",
        [this] { key(juce::KeyPress{juce::KeyPress::spaceKey}); },
        [this, canvas]
        {
            return clock_.isPlaying() && clock_.displayBeats() > 0.5 && canvas() != nullptr &&
                   !canvas()->playheadBars().empty();
        },
        8000.0);
    add(
        "6. la barre au rendu, puis Espace l'arrête",
        [this, canvas, wasSong]
        {
            if (auto* view = canvas(); view != nullptr)
            {
                check(clock_.isPlaying(),
                      "la lecture tourne, au temps " + std::to_string(clock_.displayBeats()));
                const auto bars = view->playheadBars();
                check(!bars.empty(), std::to_string(bars.size()) + " barres dans les blocs Lead");
                if (!bars.empty())
                {
                    const auto image = view->createComponentSnapshot(view->getLocalBounds(), false, 1.0f);
                    // The playhead moves between the question and the
                    // render: looked for a few pixels around.
                    const auto centre = bars.front().getCentre();
                    // In PAT, the accent: white across the block read as a cut.
                    const auto live = tokens_.colour("color.accent.primary");
                    auto found = false;
                    for (auto x = centre.getX() - 6; x <= centre.getX() + 6 && !found; ++x)
                    {
                        const auto drawn = image.getPixelAt(x, centre.getY());
                        found = std::abs(drawn.getRed() - live.getRed()) +
                                    std::abs(drawn.getGreen() - live.getGreen()) +
                                    std::abs(drawn.getBlue() - live.getBlue()) <
                                30;
                    }
                    check(found,
                          "au rendu, la barre dans le bloc Lead, en " + centre.toString().toStdString());
                }
                snapshot("6-pat-barre-de-lecture");
            }
            key(juce::KeyPress{juce::KeyPress::spaceKey});
            if (*wasSong)
                press("SONG");
        },
        [this] { return !clock_.isPlaying(); },
        8000.0);

    // --- 7. the direction ------------------------------------------------------------
    if (hasSong)
    {
        add(
            "7. F11, une référence : « morceau »",
            [this, sons, walk]
            {
                walk->depth = depth();
                if (direction_ == nullptr)
                    return check(false, "la direction");
                direction_->addReference(sons.getChildFile("morceau.wav").getFullPathName().toStdString());
            },
            [this]
            { return direction_ == nullptr || direction_->stage() != ui::DirectionHost::Stage::reading; },
            longMs);
        add("7. lue : le tempo, la tonalité ou ses candidates, des nombres seulement",
            [this, walk]
            {
                if (direction_ == nullptr)
                    return;
                note(direction_->status());
                check(depth() == walk->depth + 1, "une entrée d'historique");
                const auto combined = domain::direction::combine(state_.direction());
                const auto keyText = [](const domain::generation::Key& key) {
                    return std::to_string(key.tonic) +
                           (key.mode == domain::generation::Mode::minor ? " mineur" : " majeur");
                };
                std::string candidates;
                for (const auto& key : combined.keyCandidates)
                    candidates += " " + keyText(key);
                note("tempo : " + (combined.bpm ? std::to_string(*combined.bpm) : std::string{"aucun"}) +
                     " ; tonalité : " + (combined.key ? keyText(*combined.key) : std::string{"aucune"}) +
                     " ; candidates :" + candidates);

                // The band filters of the CI read no tempo worth trusting; a
                // model reads « morceau » at 107 BPM. Either way nothing wrong
                // is guessed.
                const auto tempoRight = combined.bpm.has_value() && std::abs(*combined.bpm - 107.0) < 2.0;
                if (direction_->byModel())
                    check(tempoRight, "le tempo, 107 BPM");
                else
                    check(!combined.bpm.has_value() || tempoRight,
                          "aucun tempo deviné par les filtres de la CI");

                // A minor, or none taken for sure: « morceau » is tuned about
                // 47 cents above A 440, between A and B flat, and the reading
                // does not measure the tuning; its candidates
                // are offered and the person chooses at the panel, next step.
                const auto aMinor = combined.key.has_value() && combined.key->tonic == 9 &&
                                    combined.key->mode == domain::generation::Mode::minor;
                check(!combined.key.has_value() || aMinor, "aucune autre tonalité prise pour sûre");
            });
        add("7. la tonalité choisie au panneau : la mineur, une entrée",
            [this, walk]
            {
                if (direction_ == nullptr)
                    return;
                walk->depth = depth();
                direction_->correctKey(domain::generation::Key{9, domain::generation::Mode::minor});
                const auto combined = domain::direction::combine(state_.direction());
                check(combined.key.has_value() && combined.key->tonic == 9 &&
                          combined.key->mode == domain::generation::Mode::minor,
                      "la mineur");
                check(depth() == walk->depth + 1, "une entrée d'historique");
            });
    }

    // --- 8. the stems ----------------------------------------------------------------
    add(
        "8. « Séparer en stems » sur « morceau »",
        [this, walk]
        {
            walk->tracks = state_.tracks().size();
            if (stems_ != nullptr && !walk->clip.isNil())
                stems_->separate(walk->clip, ui::StemHost::Quality::fast);
        },
        [this, walk]
        {
            return stems_ == nullptr || walk->clip.isNil() || stems_->lastLaid().has_value() ||
                   stems_->stage() == ui::StemHost::Stage::failed;
        },
        longMs);
    add("8. quatre pistes, le clip parti",
        [this, walk]
        {
            if (walk->clip.isNil())
                return note("sans morceau à séparer");
            check(state_.tracks().size() == walk->tracks + 4,
                  std::to_string(state_.tracks().size() - walk->tracks) + " pistes de plus");
            check(state_.audioClips().size() >= 4, std::to_string(state_.audioClips().size()) + " clips");
        });

    // --- 9. the buses ---------------------------------------------------------------
    add(
        "9. « Bus », « Chercher »",
        [this, walk]
        {
            walk->depth = depth();
            if (busSession_ != nullptr)
                busSession_->propose();
        },
        [] { return true; },
        2000.0);
    add(
        "9. « Essayer à blanc » la première proposition",
        [this]
        {
            if (busSession_ == nullptr)
                return;
            note(busSession_->status());
            check(!busSession_->proposals().empty(), "au moins une proposition");
            if (!busSession_->proposals().empty())
                busSession_->tryOut(0);
        },
        [this]
        {
            return busSession_ == nullptr || busSession_->proposals().empty() ||
                   busSession_->stage() != ui::BusHost::Stage::trying;
        },
        longMs);
    add("9. « Garder » : une entrée d'historique",
        [this, walk]
        {
            if (busSession_ == nullptr || busSession_->proposals().empty())
                return;
            check(busSession_->keep(), "gardé");
            check(depth() == walk->depth + 1, "en une entrée");
        });

    // --- 10. the mix ------------------------------------------------------------------
    add(
        "10. F10, « Mixer » : la mesure, puis la proposition (par les règles, sans clé)",
        [this, walk]
        {
            walk->depth = depth();
            if (mix_ != nullptr)
                mix_->start();
        },
        [this]
        {
            return mix_ == nullptr || mix_->stage() == ui::MixHost::Stage::ready ||
                   mix_->stage() == ui::MixHost::Stage::failed;
        },
        longMs);
    add("10. « Garder » : une entrée d'historique",
        [this, walk]
        {
            if (mix_ == nullptr)
                return;
            note(mix_->status());
            check(mix_->stage() == ui::MixHost::Stage::ready, "une proposition");
            mix_->accept();
            check(depth() == walk->depth + 1, "gardée en une entrée");
        });

    // --- 11. the kit -----------------------------------------------------------------
    add(
        "11. le dossier des sons au navigateur, « Mesurer mes samples »",
        [this, sons, walk]
        {
            walk->depth = depth();
            samples_.addFolder(sons.getChildFile("batterie"));
            if (kitSession_ != nullptr)
                kitSession_->index();
        },
        [this] { return kitSession_ == nullptr || kitSession_->stage() != ui::KitHost::Stage::indexing; },
        longMs);
    add("11. « Composer un kit », « Poser le kit »",
        [this, sons, walk]
        {
            if (kitSession_ == nullptr)
                return;
            kitSession_->choose(domain::kit::Axes{});
            note(kitSession_->status());
            check(kitSession_->kit() != nullptr && !kitSession_->kit()->picks.empty(), "un kit choisi");
            // « Ton premier beat » asks for the kick of this kit: the shipped sounds gave none
            // until then.
            check(kitSession_->kit() != nullptr &&
                      std::any_of(kitSession_->kit()->picks.begin(),
                                  kitSession_->kit()->picks.end(),
                                  [](const domain::kit::Pick& pick)
                                  { return pick.role == domain::kit::Role::kick; }),
                  "un kick dans le kit des sons de Proof : « Ton premier beat » le demande");
            check(kitSession_->pose(), "posé");
            check(depth() == walk->depth + 1, "en une entrée");
            samples_.removeFolder(sons.getChildFile("batterie"));
        });

    // --- 12. the copilot, from its table ---------------------------------------------
    add(
        "12. « Mets un compresseur sur les accords »",
        [this, walk]
        {
            // The table the copilot answers from: this request, this command.
            domain::PluginInstance compressor{};
            compressor.id = domain::PluginId::generate();
            compressor.ref = domain::PluginRef{std::string{domain::PluginRef::internalFormat},
                                               std::string{domain::internal::compressor},
                                               "Compresseur"};
            const auto payload = domain::InsertPlugin(walk->accords, compressor, 0).payload();
            const auto table = juce::String::fromUTF8(
                (R"({"Mets un compresseur sur les accords.": [{"name": "plugin.insert", "arguments": )" +
                 domain::json::write(payload) + "}]}")
                    .c_str());
            check(folder_.getChildFile("copilote-table.json").replaceWithText(table), "la table du copilote");

            walk->depth = depth();
            walk->lines = copilot_.transcript().size();
            copilot_.ask("Mets un compresseur sur les accords.");
        },
        [this, walk]
        {
            return copilot_.transcript().size() > walk->lines + 1 &&
                   copilot_.status() != ui::CopilotHost::Status::working;
        },
        60000.0);
    add("12. un compresseur sur Accords, une entrée du copilote",
        [this, walk]
        {
            const auto* track = state_.findTrack(walk->accords);
            const auto found = track != nullptr &&
                               std::any_of(track->plugins.begin(),
                                           track->plugins.end(),
                                           [](const auto& plugin)
                                           { return plugin.ref.identifier == domain::internal::compressor; });
            check(found, "« " + copilot_.transcript().back().text + " »");
            check(depth() == walk->depth + 1, "une entrée d'historique");
        });

    // --- 13. the voice ---------------------------------------------------------------
    add(
        "13. Ctrl droit tenu : « Mets un compresseur sur la 808 »",
        [this, walk]
        {
            if (voice_ == nullptr)
                return check(false, "la voix");
            // As in --verify-voix: the person using another application
            // during the run must not end the phrase.
            voice_->inFront = [] { return true; };
            voice_->microphoneDevice().injectForTest(readPhrase(material_, "c01"));
            voice_->keyForTest(domain::voice::PushToTalk::keyScanCode, true, true);
            walk->releaseAt = domain::live::now() + 4.0;
        },
        [walk] { return domain::live::now() >= walk->releaseAt; },
        30000.0);
    add(
        "13. relâché : la phrase entendue",
        [this]
        {
            if (voice_ != nullptr)
                voice_->keyForTest(domain::voice::PushToTalk::keyScanCode, true, false);
        },
        [this]
        {
            return voice_ == nullptr || voice_->stage() == ui::VoiceHost::Stage::idle ||
                   voice_->stage() == ui::VoiceHost::Stage::failed;
        },
        60000.0);
    add("13. ce qui a été entendu",
        [this]
        {
            if (voice_ == nullptr)
                return;
            // Where it goes, the field of the terminal's AI, is the voice check's own (--verify-voix): this
            // machine may have no AI.
            const auto& heard = voice_->lastHeard();
            const auto said = heard.has_value() ? heard->text : std::string{};
            check(juce::String::fromUTF8(said.c_str()).containsIgnoreCase("compresseur"),
                  "entendu : « " + said + " »");
            const auto master = edit_.getMasterVolumePlugin();
            check(master != nullptr && std::abs(master->getVolumeDb()) < 0.01f, "le morceau rendu à 0 dB");
        });

    // --- 14. undo --------------------------------------------------------------------
    add("14. Ctrl+Z défait le dernier geste d'un coup",
        [this]
        {
            const auto before = depth();
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(depth() + 1 == before, "une entrée défaite");
        });

    // --- 15. about -------------------------------------------------------------------
    add(
        "15. À propos",
        [this] { static_cast<void>(view_.showPage("about", true)); },
        [this] { return panel("about") != nullptr && panel("about")->isShowing(); },
        3000.0);
    add("15. la version et les mentions",
        [this]
        {
            if (const auto* about = dynamic_cast<ui::AboutPanel*>(panel("about")); about != nullptr)
            {
                check(about->heading().contains(DAW_VERSION_LABEL), about->heading().toStdString());
                check(about->mentions().contains("Powered by Tracktion Engine"), "Tracktion");
                check(about->licences().length() > 1000, "les licences");
            }
            static_cast<void>(view_.showPage("about", false));
        });

    // --- 16. a plugin of the person's, isolated, plays ---------------------
    // The blank machine's test gives the repository's CLAP plugin (--plugin-essai): the plugin host was
    // once missing from the installer, and a check of the file alone never saw it.
    if (testPlugin_ != juce::File{} && testPlugin_.existsAsFile() && rack_ != nullptr)
        static_cast<void>(addTestPluginPlaying());
}

} // namespace daw::app
