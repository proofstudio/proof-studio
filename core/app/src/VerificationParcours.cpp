// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "LivePlay.h"
#include "Verification.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/DirectionCommands.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/direction/Arrangement.h"
#include "daw/domain/project/PatternNames.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/model/PatternFit.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/ChannelRackPanel.h"
#include "daw/ui/panels/TransportPanel.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace daw::app
{

// The width of a page that says TOILE in its own title bar, with a Mixer beside it.
constexpr int narrowPage = 675;

// The journey of a song made from nothing:
// each proposal of that page, played the way a person does
// it, on whatever project is open.
void Verification::addParcoursSteps()
{
    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };

    struct Journey
    {
        domain::TrackId track{};
        domain::TrackId hat{};
        domain::PatternId pattern{};
        domain::PlacementId placement{};
        domain::LaneId lane{};
        domain::TrackId voice{};
        std::size_t voiceDepth{0};
        double voiceStart{0.0};
        std::size_t depth{0};
        std::string before;
    };
    auto journey = std::make_shared<Journey>();

    add("Parcours P2 : « + Pattern » en SONG passe en PAT ; la toile garde le morceau",
        [this, canvas, journey]
        {
            if (clock_.isPlaying())
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            press("SONG");
            journey->before = domain::json::write(state_.toValue());
            journey->depth = depth();

            journey->track = domain::TrackId::generate();
            static_cast<void>(
                bus_.execute(std::make_unique<domain::AddTrack>(journey->track, "Parcours", 0.0)));
            press("+ Pattern");
            settle();

            journey->pattern = selection_.pattern();
            const auto* made = state_.findPattern(journey->pattern);
            // It holds the chosen channel's row: empty means no note.
            check(made != nullptr && std::all_of(made->clips.begin(),
                                                 made->clips.end(),
                                                 [](const domain::Clip& row) { return row.notes.empty(); }),
                  "un pattern neuf, vide, choisi");
            check(state_.transport().mode == domain::PlayMode::pattern, "le transport est passé en PAT");
            auto* view = canvas();
            // As in FL: nothing of the new pattern in the
            // canvas until it is laid.
            check(view != nullptr && !view->showsPattern(),
                  "la toile garde le morceau, le pattern neuf pas encore posé");
        });

    add("Parcours P2 : en SONG, le pattern vide posé a une bande ; un clic y écrit, une entrée",
        [this, canvas, journey]
        {
            auto* view = canvas();
            if (view == nullptr || journey->pattern.isNil())
                return;

            press("SONG");
            double end = 0.0;
            for (const auto& placement : state_.arrangement())
            {
                if (const auto* pattern = state_.findPattern(placement.patternId); pattern != nullptr)
                    end = std::max(end, placement.startBeats + pattern->lengthBeats);
            }
            const auto lane = domain::LaneId::generate();
            journey->lane = lane;
            journey->placement = domain::PlacementId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::CreateLane>(lane, "Parcours", state_.lanes().size()));
            commands.push_back(std::make_unique<domain::PlacePattern>(
                journey->placement, journey->pattern, std::ceil(end / 4.0) * 4.0 + 4.0, lane));
            domain::GroupOptions group{};
            group.label = "parcours : le pattern vide posé";
            check(bus_.executeGroup(std::move(commands), group).ok(),
                  "le pattern vide est posé sur sa ligne");
            selection_.selectTrack(journey->track);
            settle();

            const auto* track = state_.findTrack(journey->track);
            if (track == nullptr)
                return;
            view->frameBlock(journey->placement);
            const auto depthBefore = depth();
            const auto at = writePoint(*view, journey->placement, journey->track, 0.5, track->channelPitch);
            check(at.has_value(), "la ligne du pattern vide a une bande pour la piste choisie");
            if (!at.has_value())
                return;
            click(*view, *at);
            view->closeRoll();

            const auto* pattern = state_.findPattern(journey->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(journey->track) : nullptr;
            check(row != nullptr && row->notes.size() == 1, "la rangée s'ouvre et la note s'écrit");
            check(depth() == depthBefore + 1, "une entrée d'historique");
        });

    // The length of a pattern is its notes': one bar until a note goes
    // further, then the raw end of the last one.
    add("Parcours P4 : le pattern neuf dure une mesure ; une note écrite après la fin de son bloc, dans le "
        "piano-roll déplié, le fait durer jusqu'à sa fin, une entrée ; Ctrl+Z rend les deux",
        [this, canvas, journey]
        {
            auto* view = canvas();
            const auto* track = state_.findTrack(journey->track);
            const auto* made = state_.findPattern(journey->pattern);
            if (view == nullptr || track == nullptr || made == nullptr)
                return;
            const auto bar = state_.beatsPerBar();
            check(made->lengthBeats == bar, "le pattern neuf dure une mesure");

            view->frameBlock(journey->placement);
            settle();
            const auto inside =
                writePoint(*view, journey->placement, journey->track, 1.0, track->channelPitch);
            const auto past =
                writePoint(*view, journey->placement, journey->track, bar + 1.0, track->channelPitch + 2);
            check(inside.has_value() && past.has_value() && view->timelineArea().contains(*past),
                  "le piano-roll déplié montre la place après la fin du bloc");
            if (!past.has_value())
                return;
            const auto depthBefore = depth();
            snapshot("parcours-p4-une-mesure");
            click(*view, *past);
            settle();
            snapshot("parcours-p4-deux-mesures");

            const auto* pattern = state_.findPattern(journey->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(journey->track) : nullptr;
            check(row != nullptr && row->notes.size() == 2, "la note s'écrit après la fin du bloc");
            check(pattern != nullptr && pattern->lengthBeats > bar &&
                      pattern->lengthBeats == ui::patternFit::fittedLength(*pattern, bar),
                  "le pattern dure jusqu'à la fin de cette note : " +
                      std::to_string(pattern != nullptr ? pattern->lengthBeats : 0.0));
            check(depth() == depthBefore + 1, "une entrée d'historique");

            check(bus_.undo().ok(), "Ctrl+Z");
            settle();
            pattern = state_.findPattern(journey->pattern);
            row = pattern != nullptr ? pattern->findClipForTrack(journey->track) : nullptr;
            check(pattern != nullptr && pattern->lengthBeats == bar && row != nullptr &&
                      row->notes.size() == 1,
                  "une mesure et une note, comme avant");
            view->closeRoll();
        });

    add("Parcours P3 : un sample déposé au rack, puis en PAT un glisser le long de sa bande peint seize pas, "
        "une entrée",
        [this, canvas, journey]
        {
            auto* view = canvas();
            auto* rack = dynamic_cast<juce::DragAndDropTarget*>(panel("channel_rack"));
            auto* rackPanel = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
            if (view == nullptr || rack == nullptr || rackPanel == nullptr)
                return;

            const auto kit = folder_.getChildFile("parcours");
            static_cast<void>(kit.createDirectory());
            writeHit(kit.getChildFile("Charley.wav"), 0.1);
            const auto below =
                rackPanel->channelBounds(static_cast<int>(state_.tracks().size()) + 2).getCentre();
            rack->itemDropped(
                {"sample:" + kit.getChildFile("Charley.wav").getFullPathName(), panel("browser"), below});
            settle();
            const auto& hat = state_.tracks().back();
            check(hat.sample.has_value(), "un canal sampler « Charley »");
            journey->hat = hat.id;

            selection_.selectPattern(journey->pattern);
            press("PAT");
            settle();
            // In PAT the canvas keeps the song: the hand frames the block.
            view->frameBlock(view->patternBlock());
            settle();
            const auto from = noteInSight(*view, view->patternBlock(), hat.id, 0.0, hat.channelPitch);
            const auto to = view->notePointIn(view->patternBlock(), hat.id, 3.75, hat.channelPitch);
            check(from.has_value() && to.has_value() && view->timelineArea().contains(*from) &&
                      view->timelineArea().contains(*to),
                  "la bande Charley est à l'écran, sans piano-roll déplié");
            if (!from.has_value() || !to.has_value())
                return;

            const auto depthBefore = depth();
            drag(*view, *from, *to);
            const auto* pattern = state_.findPattern(journey->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(hat.id) : nullptr;
            check(row != nullptr && row->notes.size() == 16,
                  "seize pas peints : " + std::to_string(row != nullptr ? row->notes.size() : 0));
            check(depth() == depthBefore + 1, "une entrée d'historique pour le trait");
            check(!view->rollOpen(), "aucun piano-roll déplié");
            snapshot("parcours-pinceau");
        });

    add("Parcours P3 : un glisser du bouton droit sur le deuxième temps efface ses quatre pas, une entrée",
        [this, canvas, journey]
        {
            auto* view = canvas();
            const auto* hat = state_.findTrack(journey->hat);
            if (view == nullptr || hat == nullptr)
                return;
            const auto from = noteInSight(*view, view->patternBlock(), hat->id, 1.0, hat->channelPitch);
            const auto to = view->notePointIn(view->patternBlock(), hat->id, 1.75, hat->channelPitch);
            if (!from.has_value() || !to.has_value())
                return;
            const auto depthBefore = depth();
            drag(*view, *from, *to, false, false, false, false, true);
            const auto* pattern = state_.findPattern(journey->pattern);
            const auto* row = pattern != nullptr ? pattern->findClipForTrack(hat->id) : nullptr;
            auto secondBeat = 0;
            for (const auto& note : row != nullptr ? row->notes : std::vector<domain::Note>{})
                secondBeat += note.startBeats >= 1.0 && note.startBeats < 2.0 ? 1 : 0;
            check(row != nullptr && row->notes.size() == 12 && secondBeat == 0,
                  "douze pas restent, aucun sur le deuxième temps");
            check(depth() == depthBefore + 1, "une entrée d'historique pour le trait");
        });

    add("Parcours P6 : « Cloner » au bas du sélecteur de patterns : la copie, en PAT, les mêmes notes, une "
        "entrée",
        [this, journey]
        {
            auto* transport = panel("transport");
            juce::ComboBox* chooser = nullptr;
            for (auto* child :
                 transport != nullptr ? transport->getChildren() : juce::Array<juce::Component*>{})
                chooser = chooser != nullptr ? chooser : dynamic_cast<juce::ComboBox*>(child);
            if (chooser == nullptr)
            {
                check(false, "le sélecteur de patterns est dans le transport");
                return;
            }
            selection_.selectPattern(journey->pattern);
            settle();
            const auto last = chooser->getItemId(chooser->getNumItems() - 1);
            check(chooser->getItemText(chooser->getNumItems() - 1)
                      .startsWith(juce::String::fromUTF8(u8"Cloner « ")),
                  "la dernière entrée du sélecteur est « Cloner « … » »");

            const auto* source = state_.findPattern(journey->pattern);
            const auto notes = [](const domain::Pattern& pattern)
            {
                std::size_t count = 0;
                for (const auto& clip : pattern.clips)
                    count += clip.notes.size();
                return count;
            };
            // Counted now: cloning adds a pattern, and the list may move.
            const auto sourceNotes = source != nullptr ? notes(*source) : 0;
            const auto depthBefore = depth();
            const auto free = domain::freePatternName(domain::shownNames(state_));
            chooser->setSelectedId(last, juce::sendNotificationSync);
            settle();

            const auto* clone = state_.findPattern(selection_.pattern());
            check(clone != nullptr && clone->id != journey->pattern && clone->name == free,
                  "un pattern « " + free + " » choisi : « " + (clone != nullptr ? clone->name : "") + " »");
            check(clone != nullptr && notes(*clone) == sourceNotes && sourceNotes > 0, "les mêmes notes");
            check(state_.transport().mode == domain::PlayMode::pattern, "montré en PAT");
            check(depth() == depthBefore + 1, "une entrée d'historique");
        });

    add("Parcours P6 : « Rendre unique » sur un bloc : il joue une copie, à la même place, une entrée",
        [this, canvas, journey]
        {
            auto* view = canvas();
            const auto* block = state_.findPlacement(journey->placement);
            if (view == nullptr || block == nullptr)
                return;
            press("SONG");
            const auto start = block->startBeats;
            const auto lane = block->laneId;
            const auto depthBefore = depth();
            const auto free = domain::freePatternName(domain::shownNames(state_));
            view->makeBlockUnique(journey->placement);

            check(state_.findPlacement(journey->placement) == nullptr, "le bloc d'origine est retiré");
            const auto* copy = state_.findPattern(selection_.pattern());
            const auto laid =
                copy != nullptr ? state_.placementsOf(copy->id) : std::vector<const domain::Placement*>{};
            check(copy != nullptr && copy->id != journey->pattern && laid.size() == 1 &&
                      laid.front()->startBeats == start && laid.front()->laneId == lane,
                  "une copie du pattern posée à sa place, sur sa ligne");
            // Named as « + Pattern » names, the smallest free number.
            check(copy != nullptr && copy->name == free,
                  "la copie s'appelle « " + free + " » : « " + (copy != nullptr ? copy->name : "") + " »");
            check(depth() == depthBefore + 1, "une entrée d'historique");
        });

    add("Parcours P7 : en SONG, un glisser sur une ligne vide pose le pattern deux fois bout à bout, une "
        "entrée",
        [this, canvas, journey]
        {
            auto* view = canvas();
            const auto lane = state_.laneIndex(journey->lane);
            const auto* pattern = state_.findPattern(journey->pattern);
            if (view == nullptr || !lane || pattern == nullptr)
                return;
            press("SONG");
            selection_.selectPattern(journey->pattern);
            settle();

            double end = 0.0;
            for (const auto& placement : state_.arrangement())
            {
                if (const auto* laid = state_.findPattern(placement.patternId); laid != nullptr)
                    end = std::max(end, placement.startBeats + laid->lengthBeats);
            }
            const auto from = std::ceil(end / 4.0) * 4.0;
            const auto length = pattern->lengthBeats;
            const auto row = static_cast<int>(lane.value());
            const auto before = state_.placementsOf(journey->pattern).size();
            const auto depthBefore = depth();
            view->zoomAround(view->timelineArea().getCentre(), 0.25);
            // Laying end to end is the brush's, as in FL:
            // the pencil lays one block and slides it.
            click(*view, view->toolArea(1).getCentre());
            const auto stop = playlistBeat(row, from + length + 1.0);
            const auto start = view->pointFor(row, from + 0.5);
            check(view->timelineArea().contains(start) && view->timelineArea().contains(stop),
                  "le départ et l'arrivée du glisser sont à l'écran");
            drag(*view, start, stop);
            settle();

            const auto laid = state_.placementsOf(journey->pattern);
            check(laid.size() == before + 2, "deux blocs de plus : " + std::to_string(laid.size() - before));
            auto endToEnd = true;
            for (const auto offset : {0.0, length})
                endToEnd = endToEnd &&
                           std::any_of(laid.begin(),
                                       laid.end(),
                                       [&](const domain::Placement* placement)
                                       { return std::abs(placement->startBeats - from - offset) < 1e-9; });
            check(endToEnd, "bout à bout, à partir de la mesure visée");
            check(depth() == depthBefore + 1, "une entrée d'historique");
            click(*view, view->toolArea(0).getCentre());
            view->showWholeSong();
        });

    add("Parcours P5 : la direction en ré majeur, le piano-roll déplié grise les rangées hors gamme",
        [this, canvas, journey]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            auto direction = state_.direction();
            direction.corrections.key = domain::generation::Key{2, domain::generation::Mode::major};
            check(bus_.execute(std::make_unique<domain::SetDirection>(direction)).ok(),
                  "la tonalité choisie : ré majeur");

            selection_.selectPattern(journey->pattern);
            selection_.selectTrack(journey->track);
            press("PAT");
            settle();
            view->frameBlock(view->patternBlock());
            settle();
            const auto opened = writePoint(*view, view->patternBlock(), journey->track, 3.0, 62);
            const auto outside = view->notePointIn(view->patternBlock(), journey->track, 3.0, 60);
            const auto inside = view->notePointIn(view->patternBlock(), journey->track, 3.0, 62);
            check(opened.has_value() && view->rollOpen() && outside.has_value() && inside.has_value(),
                  "le piano-roll de la piste est déplié, do et ré à l'écran");
            if (!outside.has_value() || !inside.has_value())
                return;

            const auto image = view->createComponentSnapshot(view->getLocalBounds(), true, 1.0f);
            const auto shade = [&image](juce::Point<int> at)
            {
                const auto colour = image.getPixelAt(at.getX(), at.getY());
                return colour.getRed() + colour.getGreen() + colour.getBlue();
            };
            check(shade(*outside) < shade(*inside),
                  "la rangée do, hors de ré majeur, est plus sombre que la rangée ré : " +
                      std::to_string(shade(*outside)) + " contre " + std::to_string(shade(*inside)));
            snapshot("parcours-gamme");
            view->closeRoll();
        });

    add("Parcours P10 : F1 montre les gestes d'une page ouverte, F1 de nouveau les retire",
        [this]
        {
            const auto panels = {
                "canvas", "channel_rack", "browser", "history", "copilot", "transport", "mixer"};
            const auto showing = [this, panels]
            {
                int count = 0;
                for (const auto* panel : panels)
                    count += view_.showsGestures(panel) ? 1 : 0;
                return count;
            };
            check(showing() == 0, "aucune page ne montre ses gestes avant F1");
            key(juce::KeyPress{juce::KeyPress::F1Key});
            check(showing() == 1, "F1 : une page, celle sous le pointeur ou devant, montre ses gestes");
            snapshot("parcours-gestes");
            key(juce::KeyPress{juce::KeyPress::F1Key});
            check(showing() == 0, "F1 de nouveau : plus aucune");
        });

    add(
        "Parcours P8 : « + Audio » arme un canal « Voix » ; Ctrl+R enregistre le micro (un signal joué à sa "
        "place), en SONG, après une mesure de décompte",
        [this, journey]
        {
            if (live_ == nullptr)
            {
                check(false, "le jeu en direct est branché");
                return;
            }
            if (clock_.isPlaying())
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            press("+ Audio");
            settle();
            const auto& voice = state_.tracks().back();
            check(voice.name == "Voix", "un canal « Voix »");
            check(live_->armedTrack() == voice.id, "armé pour le micro");
            journey->voice = voice.id;

            // Eight seconds at 48 kHz: a burst of 20 ms every half second,
            // what a microphone would hand, block by block.
            std::vector<float> signal(48000 * 8, 0.0f);
            for (std::size_t at = 0; at < signal.size(); at += 24000)
                for (std::size_t index = 0; index < 960 && at + index < signal.size(); ++index)
                    signal[at + index] = 0.5f * std::sin(static_cast<float>(index) * 0.13f);
            live_->audioTake().injectForTest(std::move(signal), 48000.0);

            double end = 0.0;
            for (const auto& placement : state_.arrangement())
                if (const auto* laid = state_.findPattern(placement.patternId); laid != nullptr)
                    end = std::max(end, placement.startBeats + laid->lengthBeats);
            journey->voiceStart = std::ceil(end / 4.0) * 4.0 + 4.0;
            // The playhead is placed in SONG, as a person does: from PAT, ●
            // goes to SONG, which starts at the top of the song.
            press("SONG");
            static_cast<void>(
                bus_.execute(std::make_unique<domain::TransportSetPosition>(journey->voiceStart)));
            journey->voiceDepth = depth();
            key(juce::KeyPress{'r', juce::ModifierKeys::ctrlModifier, 0});
            check(live_->recordingAudio(), "la prise est celle du micro");
            check(state_.transport().mode == domain::PlayMode::song, "en SONG");
        },
        [this] { return live_ != nullptr && live_->audioTake().seconds() > 5.0; },
        20000.0);

    add("Parcours P8 : Ctrl+R de nouveau : la prise devient un clip de « Voix », à la mesure visée, une "
        "entrée",
        [this, journey]
        {
            if (live_ == nullptr || journey->voice.isNil())
                return;
            key(juce::KeyPress{'r', juce::ModifierKeys::ctrlModifier, 0});
            settle();
            check(!live_->recordingAudio(), "la prise est finie");
            note(live_->recordingSaid());

            const domain::AudioClip* clip = nullptr;
            for (const auto& candidate : state_.audioClips())
                if (candidate.trackId == journey->voice)
                    clip = &candidate;
            check(clip != nullptr, "un clip audio sur « Voix »");
            if (clip == nullptr)
                return;
            note("le clip commence au temps " + std::to_string(clip->startBeats) + ", la prise visait " +
                 std::to_string(journey->voiceStart));
            check(std::abs(clip->startBeats - journey->voiceStart) < 0.05,
                  "il commence à la mesure où la prise a commencé, le décompte coupé");
            check(depth() == journey->voiceDepth + 1, "une entrée d'historique");
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            live_->setArmedTrack({});
        });

    // The take was written out of the view (the audit's `parcours-clair-prise-hors-vue`).
    add("Parcours P8 : la toile montre la prise qu'elle vient d'écrire, sa ligne et sa mesure",
        [this, canvas, journey]
        {
            auto* view = canvas();
            const domain::AudioClip* clip = nullptr;
            for (const auto& candidate : state_.audioClips())
                if (candidate.trackId == journey->voice)
                    clip = &candidate;
            std::optional<std::size_t> lane;
            if (clip != nullptr)
                if (const auto found = state_.laneIndex(clip->laneId); found)
                    lane = found.value();
            if (view == nullptr || !lane.has_value())
            {
                check(false, "la toile et la ligne de la prise");
                return;
            }
            const auto at = view->pointFor(static_cast<int>(lane.value()), clip->startBeats + 0.5);
            note("le début de la prise en " + std::to_string(at.getX()) + ", " + std::to_string(at.getY()));
            check(view->timelineArea().contains(at), "le début de la prise est dans la vue");
        });

    // « Arranger comme la référence »:
    // three channels and a reference whose sections are known, the
    // button of the canvas pressed by the hand, refused, then kept.
    struct Arranging
    {
        domain::PatternId kick = domain::PatternId::generate();
        std::string before;
        std::size_t depth{0};
        std::ptrdiff_t laid{0}; // the kick's blocks, as the domain's rules lay them
    };
    auto arranging = std::make_shared<Arranging>();

    add("Arranger comme la référence : trois canaux, une référence aux sections connues ; la règle les "
        "montre "
        "au survol",
        [this, canvas, arranging]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            // The arrangement lays no pattern without a note, and one drum pattern, the
            // densest: the kick plays 24 thirty-seconds, denser than the sampler painted by P3 (12 a bar),
            // its second beat left free for the note the hand writes further on.
            const auto channel = [this](const char* name,
                                        domain::PatternId pattern,
                                        double length,
                                        int pitch,
                                        const std::vector<double>& starts,
                                        double noteLength)
            {
                const auto track = domain::TrackId::generate();
                const auto clip = domain::ClipId::generate();
                std::vector<std::unique_ptr<domain::Command>> commands;
                commands.push_back(std::make_unique<domain::AddTrack>(track, name));
                commands.push_back(std::make_unique<domain::CreatePattern>(pattern, name, length));
                commands.push_back(std::make_unique<domain::AddPatternTrack>(pattern, clip, track));
                for (const auto start : starts)
                {
                    domain::Note note{};
                    note.id = domain::NoteId::generate();
                    note.pitch = pitch;
                    note.startBeats = start;
                    note.lengthBeats = noteLength;
                    commands.push_back(std::make_unique<domain::AddNote>(clip, note));
                }
                domain::GroupOptions group{};
                group.label = std::string{"un canal « "} + name + " »";
                return bus_.executeGroup(std::move(commands), group).ok();
            };
            std::vector<double> kicks;
            for (int i = 0; i < 32; ++i)
                if (i < 8 || i >= 16)
                    kicks.push_back(i * 0.125);
            check(channel("Kick", arranging->kick, 4.0, 36, kicks, 0.125) &&
                      channel("Basse", domain::PatternId::generate(), 8.0, 33, {0.0}, 1.0) &&
                      channel("Accords", domain::PatternId::generate(), 16.0, 60, {0.0}, 1.0),
                  "trois canaux : Kick, Basse, Accords");

            // 120 BPM: A drums and the rest, B everything, A, C quiet.
            domain::direction::Reference reference;
            reference.reading.name = "reference.wav";
            reference.reading.digest = std::string(64, 'e');
            reference.reading.seconds = 54.0;
            reference.reading.bpm = 120.0;
            const auto section =
                [&reference](double from, double to, char label, std::array<double, 4> plays, double db)
            {
                domain::direction::Section made;
                made.fromSeconds = from;
                made.toSeconds = to;
                made.label = label;
                made.activity = plays;
                made.loudnessDb = db;
                reference.reading.sections.push_back(made);
            };
            section(0.0, 16.0, 'A', {0.0, 1.0, 0.0, 1.0}, -10.0);
            section(16.0, 32.0, 'B', {1.0, 1.0, 1.0, 1.0}, -8.0);
            section(32.0, 48.0, 'A', {0.0, 1.0, 0.0, 1.0}, -10.0);
            section(48.0, 54.0, 'C', {0.0, 1.0, 1.0, 1.0}, -20.0);
            auto direction = state_.direction();
            direction.references = {reference};
            check(bus_.execute(std::make_unique<domain::SetDirection>(direction)).ok(), "la référence");

            press("SONG");
            view->showWholeSong();
            settle();
            check(!view->arrangeButton().isEmpty(),
                  "« Arranger comme la référence » dans l'en-tête de la toile");
            handMove(*view, view->ruler().getCentre());
            settle();
            check(view->rulerShowsSections(),
                  "le pointeur sur la règle : les sections de la référence en bandeau");
            snapshot("arrangement-regle");
            handMove(*view, view->getLocalBounds().getCentre());
            settle();
            check(!view->rulerShowsSections(), "le pointeur ailleurs : plus de bandeau");
        });

    add("Arranger comme la référence : le bouton, par la main ; l'arrangement posé et joué, « Garder » et "
        "« Refuser » à sa place",
        [this, canvas, arranging]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            arranging->before = domain::json::write(state_.toValue());
            arranging->depth = depth();
            // A, B, A: eight bars each, a kick of one bar. C, quieter, gives up half of what plays, the
            // lowest first: with one drum pattern, the kick goes with the bass. The count is
            // the domain's rules (their own tests), the hand must lay what they say.
            const auto rules = domain::direction::arrangeLikeReference(state_);
            arranging->laid = std::count_if(rules.laid.begin(),
                                            rules.laid.end(),
                                            [&arranging](const domain::direction::Laying& laying)
                                            { return laying.pattern == arranging->kick; });
            handClick(*view, view->arrangeButton().getCentre());
            settle();
            const auto laid = static_cast<std::ptrdiff_t>(state_.placementsOf(arranging->kick).size());
            check(arranging->laid >= 24 && laid == arranging->laid,
                  "le kick posé sur A, B, A au moins, comme le disent les règles : " + std::to_string(laid) +
                      " sur " + std::to_string(arranging->laid));
            check(depth() == arranging->depth + 1, "une entrée d'historique");
            check(!view->arrangeKeepButton().isEmpty() && !view->arrangeRefuseButton().isEmpty() &&
                      view->arrangeButton().isEmpty(),
                  "« Garder » et « Refuser » à la place du bouton");
            snapshot("arrangement-propose");
        });

    // A proposal waiting must not push the roll's bar, nor the
    // tools, out of the row. The canvas is a titled page of 675 px (its width is read,
    // not set: a wider canvas would overflow its page and the hand would miss its
    // buttons); « on screen » is what the hand reaches, not the canvas's own bounds.
    add("Arranger comme la référence : une proposition en attente, le roll déplié à 675 px : outils entiers, "
        "barre, « Garder » et « Refuser » ; « Refuser » ne replie pas le roll",
        [this, canvas, arranging]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            const auto placements = state_.placementsOf(arranging->kick);
            const auto* pattern = state_.findPattern(arranging->kick);
            if (placements.empty() || pattern == nullptr || pattern->clips.empty())
                return check(false, "le kick posé par la proposition");
            const auto track = pattern->clips.front().trackId;
            // The canvas opens wider: its page is narrowed for this step,
            // then given back.
            auto* page = view_.pageWindow("canvas");
            if (page == nullptr)
                return check(false, "la page de la toile");
            const auto pageWidth = page->getWidth();
            page->setSize(page->getWidth() - (view->getWidth() - narrowPage), page->getHeight());
            settle();
            check(view->getWidth() == narrowPage,
                  "la toile est une page de " + std::to_string(narrowPage) +
                      " px : " + std::to_string(view->getWidth()));
            view->frameBlock(placements.front()->id);
            settle();
            // The kick's own pitch: The roll opens framed on the block's notes.
            const auto at = writePoint(*view, placements.front()->id, track, 1.0, 36);
            check(at.has_value() && view->rollOpen() && view->rollTrack() == track,
                  "le roll du kick est déplié, la proposition en attente");
            check(!view->arrangeKeepButton().isEmpty() && !view->arrangeRefuseButton().isEmpty(),
                  "« Garder » et « Refuser » sont là");
            const auto chevron = view->channelButtonBounds();
            const auto gamme = view->scaleButtonBounds();
            check(chevron.has_value() && !chevron->isEmpty() && gamme.has_value() && !gamme->isEmpty(),
                  "la barre du roll n'est pas vide");
            // On screen as the hand sees it: the canvas is what lies under each centre.
            const auto reached = [this, view](juce::Rectangle<int> area)
            { return !area.isEmpty() && underHand(*view, area.getCentre()) == view; };
            check(reached(view->arrangeKeepButton()) && reached(view->arrangeRefuseButton()),
                  "Garder et Refuser sont sous la main");
            check(chevron.has_value() && gamme.has_value() && reached(*chevron) && reached(*gamme),
                  "la barre est sous la main");
            check(chevron.has_value() && chevron->getRight() <= view->arrangeKeepButton().getX(),
                  "la barre ne recouvre pas « Garder »");
            snapshot("arrangement-propose-roll-675");
            parkPointer();
            handClick(*view, view->arrangeRefuseButton().getCentre());
            settle();
            check(view->arrangeKeepButton().isEmpty() && view->arrangeRefuseButton().isEmpty(),
                  "« Refuser » a conclu la proposition");
            check(view->rollOpen() && view->rollTrack() == track, "le roll n'a pas été replié");
            check(domain::json::write(state_.toValue()) == arranging->before, "le projet à l'octet");
            // Back as the next steps expect it: the page at its width, the song shown, the
            // proposal made again by the hand.
            page->setSize(pageWidth, page->getHeight());
            view->closeRoll();
            view->showWholeSong();
            settle();
            check(!view->arrangeButton().isEmpty(), "« Arranger » est revenu");
            handClick(*view, view->arrangeButton().getCentre());
            settle();
            check(!view->arrangeKeepButton().isEmpty() && !view->arrangeRefuseButton().isEmpty(),
                  "la proposition est refaite");
        });

    add("Arranger comme la référence : « Refuser » rend le projet à l'octet",
        [this, canvas, arranging]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            handClick(*view, view->arrangeRefuseButton().getCentre());
            settle();
            check(domain::json::write(state_.toValue()) == arranging->before, "le projet à l'octet");
            check(view->arrangeKeepButton().isEmpty() && !view->arrangeButton().isEmpty(),
                  "le bouton revient");
        });

    // Ctrl+Z down to a depth, and no further; one that does not move the history is
    // said and stops the loop, which would otherwise never end.
    const auto undoTo = [this](std::size_t target)
    {
        while (depth() > target)
        {
            const auto before = depth();
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            if (depth() >= before)
            {
                check(false, "un Ctrl+Z n'a rien défait : l'historique reste à " + std::to_string(before));
                return;
            }
        }
    };

    add("Arranger comme la référence : de nouveau, « Garder » ; un Ctrl+Z le défait à l'octet",
        [this, canvas, arranging, undoTo]
        {
            auto* view = canvas();
            if (view == nullptr)
                return;
            handClick(*view, view->arrangeButton().getCentre());
            settle();
            handClick(*view, view->arrangeKeepButton().getCentre());
            settle();
            check(view->arrangeKeepButton().isEmpty() &&
                      static_cast<std::ptrdiff_t>(state_.placementsOf(arranging->kick).size()) ==
                          arranging->laid,
                  "gardé : les blocs restent, le bouton revient");
            check(depth() == arranging->depth + 1, "une seule entrée d'historique");
            undoTo(arranging->depth);
            check(domain::json::write(state_.toValue()) == arranging->before, "Ctrl+Z : le projet à l'octet");
        });

    add("Parcours P2 : défaire tout le parcours rend le projet à l'octet",
        [this, journey, undoTo]
        {
            undoTo(journey->depth);
            press("SONG");
            check(domain::json::write(state_.toValue()) == journey->before, "Ctrl+Z : le projet à l'octet");
            // The audit's `parcours-clair-statut-reste`: the take undone, its sentence too.
            check(live_ == nullptr || live_->recordingSaid().empty(),
                  "le transport ne dit plus la prise défaite : « " +
                      (live_ != nullptr ? live_->recordingSaid() : std::string{}) + " »");
        });
}

} // namespace daw::app
