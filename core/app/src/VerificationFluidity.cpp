// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "DisplayMode.h"
#include "StallWatch.h"
#include "Verification.h"
#include "VerificationTiming.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/AutomationCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/ui/FrameTicker.h"
#include "daw/ui/Glass.h"
#include "daw/ui/PageWindow.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/MixerPanel.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace daw::app
{
namespace
{

// The project the measure is made on: what a beat half-way through looks
// like, not an empty screen.
constexpr int trackCount = 16;
constexpr int patternCount = 8;
constexpr int layingsPerPattern = 5;
constexpr int openNotes = 200;
constexpr int otherNotes = 16;
constexpr double patternBeats = 16.0;
constexpr int automationPoints = 8;

// Repaints kept per measure, after the ones thrown away: the first paints of
// a surface fill the glyph and gradient caches, and they are not what a
// person feels on the hundredth.
constexpr int warmUps = 5;
constexpr int samples = 60;

// The internal window's drag: 60 images, half one way and half back, a few
// pixels each, the pace of a hand.
constexpr int moveFrames = 60;
constexpr int moveStepPx = 5;

// A drag of a block, a note or a band: twenty images, there and back.
constexpr int dragFrames = 20;

// The target: a whole repaint of the playlist fits in one image at
// 120 Hz.
constexpr double targetMs = 8.0;
constexpr double placeTargetMs = 16.0; // an image of the song playing

// Every page of the beatmaker workspace.
constexpr const char* pageIds[] = {
    "browser", "canvas", "channel_rack", "plugin_chain", "mixer", "tracks", "history", "copilot"};

using timing::describe;
using timing::paintMs;
using timing::Timing;

[[nodiscard]] Timing timingOf(std::vector<double> ms)
{
    return timing::of(std::move(ms));
}

[[nodiscard]] Timing measure(juce::Component& component, const juce::ImageType& type)
{
    return timing::measure(component, type, warmUps, samples);
}

// A drag, image by image, each image being the move of the hand and the
// repaint of what it invalidated. The window is on the software renderer for
// the time of the measure: its peer paints the invalidated region when asked,
// where Direct2D waits for the next vertical blank. The project's change
// message, if the move sent one, is handed over within the image, as the
// message loop would hand it over before the next move.
struct DragTiming
{
    Timing frame;
    Timing paint; // the part spent in the peer's repaint
};

[[nodiscard]] DragTiming dragTiming(juce::Component& target,
                                    juce::Point<int> from,
                                    juce::Point<int> step,
                                    juce::ModifierKeys held,
                                    ui::ProjectObserver* project)
{
    auto* peer = target.getPeer();
    if (peer == nullptr)
        return {};

    // The whole drag is played in one turn of the message loop: the measure's own work for the sentinel,
    // each image being timed here.
    struct Excused
    {
        Excused() { StallWatch::excuse(true); }
        ~Excused() { StallWatch::excuse(false); }
        Excused(const Excused&) = delete;
        Excused& operator=(const Excused&) = delete;
    } excused;

    const auto engine = peer->getCurrentRenderingEngine();
    peer->setCurrentRenderingEngine(
        std::max(0, peer->getAvailableRenderingEngines().indexOf("Software Renderer")));

    auto source = juce::Desktop::getInstance().getMainMouseSource();
    const auto now = juce::Time::getCurrentTime();
    const auto event = [&](juce::Point<int> at, juce::ModifierKeys mods, bool dragged)
    {
        return juce::MouseEvent{source,
                                at.toFloat(),
                                mods,
                                juce::MouseInputSource::defaultPressure,
                                0.0f,
                                0.0f,
                                0.0f,
                                0.0f,
                                &target,
                                &target,
                                now,
                                from.toFloat(),
                                now,
                                1,
                                dragged};
    };
    double painting = 0.0;
    const auto settle = [&]
    {
        if (project != nullptr)
            project->dispatchPendingMessages();
        const auto started = juce::Time::getMillisecondCounterHiRes();
        peer->performAnyPendingRepaintsNow();
        painting = juce::Time::getMillisecondCounterHiRes() - started;
    };

    settle();
    target.mouseDown(event(from, held, false));
    settle();

    std::vector<double> ms;
    std::vector<double> paints;
    auto at = from;
    for (int frame = 0; frame < dragFrames; ++frame)
    {
        at += frame < dragFrames / 2 ? step : -step;
        const auto started = juce::Time::getMillisecondCounterHiRes();
        target.mouseDrag(event(at, held, true));
        settle();
        ms.push_back(juce::Time::getMillisecondCounterHiRes() - started);
        paints.push_back(painting);
    }

    target.mouseUp(event(at, held.withoutMouseButtons(), true));
    settle();
    peer->setCurrentRenderingEngine(engine);
    return {timingOf(std::move(ms)), timingOf(std::move(paints))};
}

[[nodiscard]] std::string describe(const DragTiming& timing)
{
    return describe(timing.frame) + " ; dont repeint : médiane " +
           juce::String(timing.paint.median, 2).toStdString() + " ms, 95e centile " +
           juce::String(timing.paint.p95, 2).toStdString() + " ms";
}

} // namespace

// How long the interface takes to paint, on a project with something
// in it. Repaints are timed, not counted: a repaint() that was asked for says
// nothing of what the frame cost. Each surface is painted whole, the way the
// peer paints it after an invalidation, and the internal window is dragged the
// way the hand drags it, each image repainting what it uncovered and covered.
void Verification::buildFluidity()
{
    struct Measures
    {
        domain::PatternId opened{};
        domain::TrackId openedTrack{};
        domain::ClipId openedClip{};
        std::vector<std::pair<std::string, Timing>> rows;
        // The table of the places a hand visits.
        std::vector<std::pair<std::string, Timing>> places;

        // A line of automation on the master's volume, and the point the
        // hand drags (not measured).
        domain::AutomationLineId line{};
        domain::AutomationPoint dragged{};

        // Which pages were open before: the machine remembers them, and a
        // measure must leave the person's screen as it found it.
        std::vector<std::pair<const char*, bool>> pagesBefore;

        // The images the display showed while the song played, and the
        // playhead's moves meanwhile.
        std::unique_ptr<juce::VBlankAttachment> vblank;
        std::size_t images{0};
        std::size_t movesAtStart{0};
        std::size_t imagesAtStart{0};
        double playedFromMs{0.0};
        double beatsAtPlay{0.0};

        // The machine's display setting before the run touched it.
        bool wasLight{false};

        // The zoom and the fade, at once and after.
        int barBefore{0};
        int barAtOnce{0};
        float alphaAtOnce{-1.0f};
    };
    auto measures = std::make_shared<Measures>();

    add("un projet rempli : 16 pistes, 8 patterns, 40 blocs, un pattern de 200 notes",
        [this, measures]
        {
            check(state_.tracks().empty() && state_.patterns().empty(),
                  "le projet de départ est vide : la mesure porte sur ce qu'elle a construit");

            // Through the bus, in one entry: the rack and the playlist are not
            // what is verified here, their repaints are.
            std::vector<std::unique_ptr<domain::Command>> commands;
            std::vector<domain::TrackId> tracks;
            for (int index = 0; index < trackCount; ++index)
            {
                tracks.push_back(domain::TrackId::generate());
                commands.push_back(std::make_unique<domain::AddTrack>(
                    tracks.back(), "Piste " + std::to_string(index + 1), 0.0));
            }

            for (int pattern = 0; pattern < patternCount; ++pattern)
            {
                const auto patternId = domain::PatternId::generate();
                commands.push_back(std::make_unique<domain::CreatePattern>(
                    patternId, "Motif " + std::to_string(pattern + 1), patternBeats));

                // Two channels a pattern; the first pattern's first channel
                // holds the notes the hand drags on the canvas.
                for (int row = 0; row < 2; ++row)
                {
                    const auto trackId = tracks[static_cast<std::size_t>((pattern * 2 + row) % trackCount)];
                    const auto clipId = domain::ClipId::generate();
                    commands.push_back(std::make_unique<domain::AddPatternTrack>(patternId, clipId, trackId));

                    const auto opened = pattern == 0 && row == 0;
                    const auto count = opened ? openNotes : otherNotes;
                    for (int index = 0; index < count; ++index)
                    {
                        domain::Note note{};
                        note.id = domain::NoteId::generate();
                        note.pitch = 48 + (index * 7) % 36;
                        note.velocity = 100;
                        note.startBeats =
                            patternBeats * static_cast<double>(index) / static_cast<double>(count);
                        note.lengthBeats = patternBeats / static_cast<double>(count);
                        commands.push_back(std::make_unique<domain::AddNote>(clipId, note));
                    }

                    if (opened)
                    {
                        measures->opened = patternId;
                        measures->openedTrack = trackId;
                        measures->openedClip = clipId;
                    }
                }

                for (int laying = 0; laying < layingsPerPattern; ++laying)
                    commands.push_back(std::make_unique<domain::PlacePattern>(
                        domain::PlacementId::generate(), patternId, patternBeats * laying));
            }

            // Eight points down the song on the master's volume, the shape
            // of a fade: the lane shows under the blocks' lines.
            measures->line = domain::AutomationLineId::generate();
            commands.push_back(std::make_unique<domain::CreateAutomationLine>(
                measures->line, domain::AutomationTarget::volumeOf(domain::ProjectState::masterTrackId())));
            for (int index = 0; index < automationPoints; ++index)
            {
                domain::AutomationPoint point{};
                point.id = domain::AutomationPointId::generate();
                point.beats = patternBeats * layingsPerPattern * static_cast<double>(index) /
                              static_cast<double>(automationPoints - 1);
                point.value = -1.5 * static_cast<double>(index);
                commands.push_back(std::make_unique<domain::AddAutomationPoint>(measures->line, point));
                if (index == automationPoints / 2)
                    measures->dragged = point;
            }

            const auto built =
                bus_.executeGroup(std::move(commands), domain::GroupOptions{"verif : fluidité", {}});
            check(static_cast<bool>(built), "le projet est construit");
            check(state_.tracks().size() == trackCount, "16 pistes");
            check(state_.arrangement().size() == patternCount * layingsPerPattern, "40 blocs posés");

            // The pattern and its channel are chosen as a click in the rack
            // chooses them; the pages as F-keys open them, the mixer last so
            // it is in front.
            selection_.selectPattern(measures->opened);
            selection_.selectClip(measures->openedTrack, measures->openedClip);

            for (const auto* id : pageIds)
                measures->pagesBefore.emplace_back(id, panel(id) != nullptr && panel(id)->isShowing());

            for (const auto* id : {"browser", "channel_rack", "history", "copilot", "plugin_chain", "tracks"})
                static_cast<void>(view_.showPage(id, false));
            for (const auto* id : {"canvas", "mixer"})
                static_cast<void>(view_.showPage(id, true));

            for (const auto* id : {"canvas", "mixer"})
                check(panel(id) != nullptr && panel(id)->isShowing(),
                      std::string{"la page "} + id + " est ouverte");

            const auto* pattern = state_.findPattern(measures->opened);
            const auto* clip =
                pattern != nullptr ? pattern->findClipForTrack(measures->openedTrack) : nullptr;
            check(clip != nullptr && clip->notes.size() == openNotes, "200 notes dans le pattern ouvert");
        });

    const auto surface = [this, measures](std::string title, const char* id)
    {
        add(title,
            [this, measures, title, id]
            {
                auto* shown = panel(id);
                if (shown == nullptr || !shown->isShowing())
                {
                    check(false, std::string{"la page "} + id + " n'est pas à l'écran");
                    return;
                }

                const auto scale = juce::Component::getApproximateScaleFactorForComponent(shown);
                note(std::to_string(shown->getWidth()) + " × " + std::to_string(shown->getHeight()) +
                     " px, échelle " + juce::String(scale, 2).toStdString());

                const auto direct2d = measure(*shown, juce::NativeImageType{});
                const auto software = measure(*shown, juce::SoftwareImageType{});
                note("Direct2D : " + describe(direct2d));
                note("logiciel : " + describe(software));
                measures->rows.emplace_back(title + " (Direct2D)", direct2d);
                measures->rows.emplace_back(title + " (logiciel)", software);
            });
    };

    surface("repeint complet de la toile", "canvas");
    add("un défilement de la playlist ne reconstruit rien, un changement du projet reconstruit une fois",
        [this, measures]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
            {
                check(false, "pas de playlist");
                return;
            }

            // The view moves the way a hand moves it: Ctrl + wheel zooms,
            // Shift + wheel scrolls. Each move is painted.
            const auto before = playlist->contentBuilds();
            const auto centre = playlist->getLocalBounds().getCentre();
            wheel(*playlist, centre, 0.5f, false, true);
            static_cast<void>(paintMs(*playlist, playlist->getLocalBounds(), juce::NativeImageType{}));
            wheel(*playlist, centre, -0.25f, true);
            static_cast<void>(paintMs(*playlist, playlist->getLocalBounds(), juce::NativeImageType{}));
            wheel(*playlist, centre, -0.25f, false, true);
            static_cast<void>(paintMs(*playlist, playlist->getLocalBounds(), juce::NativeImageType{}));
            check(playlist->contentBuilds() == before,
                  "zoom et défilement : " + std::to_string(playlist->contentBuilds() - before) +
                      " reconstruction du contenu");

            static_cast<void>(
                bus_.execute(std::make_unique<domain::RenamePattern>(measures->opened, "Motif ouvert")));
            static_cast<void>(paintMs(*playlist, playlist->getLocalBounds(), juce::NativeImageType{}));
            static_cast<void>(paintMs(*playlist, playlist->getLocalBounds(), juce::NativeImageType{}));
            check(playlist->contentBuilds() == before + 1,
                  "un pattern renommé : " + std::to_string(playlist->contentBuilds() - before) +
                      " reconstruction, au premier repeint qui suit");
        });

    surface("repeint complet du mixer", "mixer");

    add("60 images d'un déplacement de la fenêtre du mixer au-dessus de la toile",
        [this, measures]
        {
            auto* mixer = panel("mixer");
            auto* page = mixer != nullptr ? mixer->findParentComponentOfClass<ui::PageWindow>() : nullptr;
            if (page == nullptr)
            {
                check(false, "la fenêtre du mixer n'est pas trouvée");
                return;
            }

            // A hand on the window's title: the real pointer moves, since JUCE
            // drags after it.
            auto source = juce::Desktop::getInstance().getMainMouseSource();
            const auto pointerWas = juce::Desktop::getMousePosition();
            const auto now = juce::Time::getCurrentTime();
            const auto held = juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier};
            const auto grip =
                juce::Point<int>{page->getWidth() / 2, tokens_.integer("metric.page.titleHeight") / 2};
            const auto onScreen = page->localPointToGlobal(grip);

            const auto event = [&](juce::Point<int> screen, int clicks)
            {
                source.setScreenPosition(screen.toFloat());
                return juce::MouseEvent{source,
                                        page->getLocalPoint(nullptr, screen).toFloat(),
                                        held,
                                        juce::MouseInputSource::defaultPressure,
                                        0.0f,
                                        0.0f,
                                        0.0f,
                                        0.0f,
                                        page,
                                        page,
                                        now,
                                        grip.toFloat(),
                                        now,
                                        clicks,
                                        clicks == 0};
            };

            const auto startedAt = page->getPosition();
            page->mouseDown(event(onScreen, 1));

            std::vector<double> direct2d;
            juce::Point<int> offset;
            for (int frame = 0; frame < moveFrames; ++frame)
            {
                offset.x += frame < moveFrames / 2 ? moveStepPx : -moveStepPx;

                // One image: the event moves the window, and what it left and
                // what it now covers are painted, from the top of the window
                // down, as the peer would.
                const auto started = juce::Time::getMillisecondCounterHiRes();
                const auto before = shell_.getLocalArea(page, page->getLocalBounds());
                page->mouseDrag(event(onScreen + offset, 0));
                const auto after = shell_.getLocalArea(page, page->getLocalBounds());
                static_cast<void>(paintMs(shell_, before.getUnion(after), juce::NativeImageType{}));
                direct2d.push_back(juce::Time::getMillisecondCounterHiRes() - started);
            }

            page->mouseUp(event(onScreen + offset, 0));
            juce::Desktop::setMousePosition(pointerWas);

            check(page->getPosition() == startedAt, "la fenêtre est revenue à sa place");
            const auto timing = timingOf(std::move(direct2d));
            note("Direct2D, déplacement et repeint par image : " + describe(timing));
            measures->rows.emplace_back("déplacement de fenêtre interne, par image (Direct2D)", timing);
        });

    add("glisser un bloc, une note, une bande : chaque image, et ce qu'elle repeint",
        [this, measures]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            const auto* pattern = state_.findPattern(measures->opened);
            const auto* clip =
                pattern != nullptr ? pattern->findClipForTrack(measures->openedTrack) : nullptr;
            const auto laid = state_.placementsOf(measures->opened);
            if (playlist == nullptr || clip == nullptr || clip->notes.empty() || laid.empty())
            {
                check(false, "la toile, le pattern posé ou ses notes manquent");
                return;
            }

            // The canvas in front, in SONG, the whole song: blocks, then the
            // notes of one block at their scale, each dragged where the hand
            // sees it.
            static_cast<void>(view_.showPage("canvas", true));
            press("SONG");
            settle();
            playlist->showWholeSong();
            const auto left = juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier};
            const auto bar = playlist->pointFor(0, state_.beatsPerBar()) - playlist->pointFor(0, 0.0);
            const auto lane = playlist->pointFor(1, 0.0) - playlist->pointFor(0, 0.0);

            const auto depthBefore = depth();
            // Taken by its middle: Its edges crop it.
            const auto block = dragTiming(
                *playlist, playlistBeat(0, patternBeats / 2.0), juce::Point<int>{bar.x, 0}, left, project_);
            const auto afterBlock = depth();
            // Past the song, where no block is: Ctrl there draws a band.
            const auto band = dragTiming(*playlist,
                                         playlistBeat(2, patternBeats * layingsPerPattern + 2.0),
                                         juce::Point<int>{bar.x / 2, lane.y / 2},
                                         left.withFlags(juce::ModifierKeys::ctrlModifier),
                                         project_);

            // One block of the opened pattern framed at the scale of notes.
            const auto placement = laid.front()->id;
            playlist->frameBlock(placement);
            // Its short notes wide enough to be taken by their body, not by
            // the grip that lengthens them.
            playlist->zoomAround(playlist->timelineArea().getPosition(), 3.0);

            // A note well inside what the canvas shows, room around it for the
            // drag and the band. The notes follow each other, one at a time:
            // the row above a note, at its start, is empty, and a band starts
            // there.
            const auto middle = playlist->timelineArea().reduced(playlist->timelineArea().getWidth() / 8, 24);
            const auto shown = std::find_if(clip->notes.begin(),
                                            clip->notes.end(),
                                            [playlist, placement, middle](const domain::Note& candidate)
                                            {
                                                const auto bounds =
                                                    playlist->noteBoundsIn(placement, candidate.id);
                                                return bounds.has_value() && bounds->getWidth() > 6 &&
                                                       middle.contains(bounds->getCentre());
                                            });
            if (shown == clip->notes.end())
            {
                auto withBounds = 0;
                std::string first = "aucune";
                for (const auto& candidate : clip->notes)
                {
                    if (const auto bounds = playlist->noteBoundsIn(placement, candidate.id);
                        bounds.has_value())
                    {
                        if (withBounds++ == 0)
                            first = bounds->toString().toStdString();
                    }
                }
                note("notes : " + std::to_string(clip->notes.size()) +
                     ", à l'écran : " + std::to_string(withBounds) + ", la première " + first + ", milieu " +
                     middle.toString().toStdString() + ", en PAT " +
                     (playlist->showsPattern() ? "oui" : "non"));
                check(false, "aucune note bien dans la toile");
                return;
            }
            const auto grabbed = *shown;
            const auto bounds = *playlist->noteBoundsIn(placement, grabbed.id);
            const auto row = std::max(2, bounds.getHeight());
            const auto imagesBefore = playlist->imageBuilds();
            const auto noteDrag =
                dragTiming(*playlist, {bounds.getX() + 1, bounds.getCentreY()}, {0, -row}, left, project_);
            const auto imagesDrawn = playlist->imageBuilds() - imagesBefore;
            const auto noteBand = dragTiming(*playlist,
                                             {bounds.getX() + 2, bounds.getCentreY() - row},
                                             juce::Point<int>{row * 2, row / 2},
                                             left.withFlags(juce::ModifierKeys::ctrlModifier),
                                             project_);
            playlist->showWholeSong();

            note("bloc de la toile : " + describe(block));
            note("bande de blocs de la toile : " + describe(band));
            note("note de la toile : " + describe(noteDrag));
            // In the software engine, each command repaints what shows between the pages: blended pixel by
            // pixel, that doubled this repaint.
            check(noteDrag.paint.median < 40.0, "glisser une note, en logiciel : le repeint sous 40 ms");
            // The pictures of the blocks are made once without the held note,
            // then once more when it is let go: never at each step.
            check(imagesDrawn <= 4,
                  "le glissé de la note ne redessine pas les blocs à chaque pas : " +
                      std::to_string(imagesDrawn) + " images pour 20 pas");
            note("bande de notes de la toile : " + describe(noteBand));
            measures->rows.emplace_back("glisser un bloc, par image (logiciel)", block.frame);
            measures->rows.emplace_back("bande de sélection de blocs, par image (logiciel)", band.frame);
            measures->rows.emplace_back("glisser une note, par image (logiciel)", noteDrag.frame);
            measures->rows.emplace_back("bande de sélection de notes, par image (logiciel)", noteBand.frame);

            // There and back: the block where it was, the note at its pitch;
            // the note's drag is one entry, the block's none.
            check(
                depth() == depthBefore + 1,
                "le glissé de la note est une entrée, celui du bloc aucune (bloc " +
                    std::to_string(static_cast<long long>(afterBlock) - static_cast<long long>(depthBefore)) +
                    ", en tout " +
                    std::to_string(static_cast<long long>(depth()) - static_cast<long long>(depthBefore)) +
                    ")");
            static_cast<void>(bus_.undo());

            // A point of the automation line, dragged up and back by the
            // hand: what it repaints is its lane.
            static_cast<void>(view_.showPage("canvas", true));
            const auto automationLane = playlist->laneOfAutomation(measures->line);
            if (!automationLane.has_value())
            {
                check(false, "la ligne d'automation a sa bande dans la playlist");
                return;
            }
            static_cast<void>(playlistBeat(*automationLane, measures->dragged.beats));
            const auto handle = playlist->automationPointFor(
                measures->line, measures->dragged.beats, measures->dragged.value);
            if (!handle.has_value())
            {
                check(false, "le point d'automation est à l'écran");
                return;
            }
            const auto entriesBefore = depth();
            const auto pointDrag = dragTiming(*playlist, *handle, {0, -1}, left, project_);
            note("point d'automation de la playlist : " + describe(pointDrag));
            measures->rows.emplace_back("glisser un point d'automation, par image (logiciel)",
                                        pointDrag.frame);
            check(depth() == entriesBefore + 1, "le glissé du point est une entrée");
            static_cast<void>(bus_.undo());
        });

    // The playhead, zoomed in so it crosses pixels faster than the display
    // shows images: it should move once per image, whatever the display.
    add(
        "la lecture, deux secondes, la playlist zoomée",
        [this, measures]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;

            static_cast<void>(view_.showPage("canvas", true));
            for (int notch = 0; notch < 4; ++notch)
                wheel(*playlist, playlist->getLocalBounds().getCentre(), 1.0f, false, true);

            press("SONG");
            measures->beatsAtPlay = clock_.positionBeats();
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));

            measures->vblank =
                std::make_unique<juce::VBlankAttachment>(&shell_, [measures] { ++measures->images; });
            measures->playedFromMs = 0.0;
        },
        [this, measures]
        {
            // Counted from the moment the engine plays: before it, the
            // playhead has nowhere to go. Playing is not enough: the engine
            // says it plays ~200 ms before its device gives the first block,
            // and those images were counted as missed moves in earlier versions.
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (measures->playedFromMs == 0.0)
            {
                if (playlist == nullptr || !clock_.isPlaying() ||
                    clock_.positionBeats() == measures->beatsAtPlay)
                    return false;
                measures->movesAtStart = playlist->playheadMoves();
                measures->imagesAtStart = measures->images;
                measures->playedFromMs = juce::Time::getMillisecondCounterHiRes();
            }
            return juce::Time::getMillisecondCounterHiRes() - measures->playedFromMs > 2000.0;
        },
        4000.0);

    add("la tête de lecture avance à chaque image de l'écran",
        [this, measures]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            const auto seconds = (juce::Time::getMillisecondCounterHiRes() - measures->playedFromMs) / 1000.0;
            const auto images = measures->images - measures->imagesAtStart;
            const auto moves = playlist != nullptr ? playlist->playheadMoves() - measures->movesAtStart : 0;
            measures->vblank.reset();
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));

            if (playlist != nullptr)
                for (int notch = 0; notch < 4; ++notch)
                    wheel(*playlist, playlist->getLocalBounds().getCentre(), -1.0f, false, true);

            const auto rate = [seconds](std::size_t count)
            { return juce::String(static_cast<double>(count) / std::max(seconds, 1e-3), 1).toStdString(); };
            note("en " + juce::String(seconds, 2).toStdString() + " s : " + std::to_string(images) +
                 " images de l'écran (" + rate(images) + " par seconde), " + std::to_string(moves) +
                 " déplacements de la tête de lecture (" + rate(moves) + " par seconde)");
            check(images > 0 && static_cast<double>(moves) >= 0.9 * static_cast<double>(images),
                  "un déplacement par image, à 10 % près");
        });

    // The fluid mode's movements, let go for this step: the zoom reaches where
    // the wheel aimed it over a few images, not at once; a page opened by the
    // hand fades in.
    add(
        "fluide : le zoom glisse, une fenêtre ouverte apparaît en fondu",
        [this, measures]
        {
            ui::FrameTicker::holdStill(false);
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;
            static_cast<void>(view_.showPage("canvas", true));
            static_cast<void>(view_.showPage("tracks", false));

            const auto bar = [this, playlist]
            { return playlist->pointFor(0, state_.beatsPerBar()).x - playlist->pointFor(0, 0.0).x; };
            measures->barBefore = bar();
            wheel(*playlist, playlist->getLocalBounds().getCentre(), 1.0f, false, true);
            measures->barAtOnce = bar();

            static_cast<void>(view_.showPage("tracks", true));
            auto* tracks = panel("tracks");
            auto* page = tracks != nullptr ? tracks->findParentComponentOfClass<ui::PageWindow>() : nullptr;
            measures->alphaAtOnce = page != nullptr ? page->getAlpha() : -1.0f;
            measures->playedFromMs = juce::Time::getMillisecondCounterHiRes();
        },
        [measures] { return juce::Time::getMillisecondCounterHiRes() - measures->playedFromMs > 500.0; },
        2000.0);

    add("fluide : ce que le zoom et le fondu sont devenus",
        [this, measures]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            auto* tracks = panel("tracks");
            auto* page = tracks != nullptr ? tracks->findParentComponentOfClass<ui::PageWindow>() : nullptr;
            const auto barAfter = playlist != nullptr ? playlist->pointFor(0, state_.beatsPerBar()).x -
                                                            playlist->pointFor(0, 0.0).x
                                                      : 0;

            note("largeur d'une mesure : " + std::to_string(measures->barBefore) + " px avant, " +
                 std::to_string(measures->barAtOnce) + " px au cran, " + std::to_string(barAfter) +
                 " px une demi-seconde après");
            check(measures->barAtOnce < barAfter && barAfter > measures->barBefore,
                  "le zoom n'est pas atteint au cran, il l'est ensuite");
            check(measures->alphaAtOnce >= 0.0f && measures->alphaAtOnce < 0.5f,
                  "la fenêtre ouverte commence transparente : " +
                      juce::String(measures->alphaAtOnce, 2).toStdString());
            // A raised page has another page behind its round corners; one on the desktop lays what
            // is behind it, and stays opaque: a repaint inside it never climbs to the desktop.
            check(page != nullptr && page->getAlpha() == 1.0f && page->isOpaque() != page->isRaised(),
                  "puis opaque de nouveau, sauf levée au-dessus d'une autre page");

            if (playlist != nullptr)
                wheel(*playlist, playlist->getLocalBounds().getCentre(), -1.0f, false, true);
            static_cast<void>(view_.showPage("tracks", false));
            ui::FrameTicker::holdStill(true);
        });

    // Fichier > Affichage > Léger, through the menu's own item: the software
    // renderer, thirty images a second, applied without a restart. Then the
    // machine's setting as it was.
    add(
        "Affichage > Léger : moteur logiciel, et la lecture",
        [this, measures]
        {
            measures->wasLight = ui::FrameTicker::pace() == ui::FrameTicker::Pace::light;
            titleBar_.runMenuItem(ui::TitleBarView::lightDisplayItem);

            auto* peer = window_.getPeer();
            check(ui::FrameTicker::pace() == ui::FrameTicker::Pace::light, "le rythme léger est pris");
            check(!ui::FrozenGlass::active(), "en léger, aucun verre : un voile plein de la même forme");
            check(peer != nullptr && display::rendererOf(*peer) != "Direct2D",
                  "la fenêtre dessine avec : " +
                      (peer != nullptr ? display::rendererOf(*peer).toStdString() : ""));

            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (playlist == nullptr)
                return;
            for (int notch = 0; notch < 4; ++notch)
                wheel(*playlist, playlist->getLocalBounds().getCentre(), 1.0f, false, true);
            measures->beatsAtPlay = clock_.positionBeats();
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
            measures->playedFromMs = 0.0;
        },
        [this, measures]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (measures->playedFromMs == 0.0)
            {
                if (playlist == nullptr || !clock_.isPlaying() ||
                    clock_.positionBeats() == measures->beatsAtPlay)
                    return false;
                measures->movesAtStart = playlist->playheadMoves();
                measures->playedFromMs = juce::Time::getMillisecondCounterHiRes();
            }
            return juce::Time::getMillisecondCounterHiRes() - measures->playedFromMs > 2000.0;
        },
        4000.0);

    add("Affichage > Léger : trente images par seconde ; puis le réglage d'avant",
        [this, measures]
        {
            auto* playlist = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            const auto seconds = (juce::Time::getMillisecondCounterHiRes() - measures->playedFromMs) / 1000.0;
            const auto moves = playlist != nullptr ? playlist->playheadMoves() - measures->movesAtStart : 0;
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            if (playlist != nullptr)
                for (int notch = 0; notch < 4; ++notch)
                    wheel(*playlist, playlist->getLocalBounds().getCentre(), -1.0f, false, true);

            const auto wanted = static_cast<double>(tokens_.integer("motion.light.framesPerSecond"));
            const auto rate = static_cast<double>(moves) / std::max(seconds, 1e-3);
            check(rate > wanted * 0.8 && rate < wanted * 1.2,
                  "déplacements de la tête de lecture par seconde : " + juce::String(rate, 1).toStdString());

            titleBar_.runMenuItem(measures->wasLight ? ui::TitleBarView::lightDisplayItem
                                                     : ui::TitleBarView::fluidDisplayItem);
            auto* peer = window_.getPeer();
            if (!measures->wasLight)
                check(ui::FrameTicker::pace() == ui::FrameTicker::Pace::fluid && peer != nullptr &&
                          display::rendererOf(*peer) == "Direct2D",
                      "Fluide de nouveau, Direct2D de nouveau");
        });

    // A machine's first launch, never chosen. Settings of the step's own.
    add("un PC modeste s'ouvre en léger, une fois ; un choix fait n'est jamais refait",
        [this]
        {
            juce::PropertySet modestOne;
            check(display::chooseForMachine(&modestOne, 7000, 8) && display::isLight(&modestOne),
                  "7 Go comptés : léger, et dit");
            check(!display::chooseForMachine(&modestOne, 7000, 8), "au lancement suivant, rien n'est redit");
            juce::PropertySet twoThreads;
            check(display::chooseForMachine(&twoThreads, 16384, 2), "deux fils : léger");
            juce::PropertySet strong;
            check(!display::chooseForMachine(&strong, 7800, 4) && !strong.containsKey("display.light"),
                  "8 Go et quatre fils : rien de choisi, la machine reste en fluide");
            juce::PropertySet chosen;
            display::setLight(&chosen, false);
            check(!display::chooseForMachine(&chosen, 4096, 2) && !display::isLight(&chosen),
                  "la personne a choisi fluide : jamais repris");
        });

    // « Verre »: off by its menu item, every piece lays the plain veil; a modest machine never
    // chosen has none; a choice made is kept.
    add("Affichage > Verre : éteint, un voile plein ; rallumé ; éteint sur un PC modeste",
        [this]
        {
            const auto was = ui::FrozenGlass::active();
            titleBar_.runMenuItem(ui::TitleBarView::glassItem);
            check(ui::FrozenGlass::active() != was, "le verre change par l'article du menu");
            titleBar_.runMenuItem(ui::TitleBarView::glassItem);
            check(ui::FrozenGlass::active() == was, "et revient comme il était");

            ui::FrozenGlass glass;
            if (was)
            {
                ui::FrozenGlass::setOn(false);
                glass.freeze(window_, {0.0f, 0.0f, 200.0f, 120.0f}, 8.0f, tokens_);
                check(!glass.frozen(), "éteint, rien n'est figé : le voile plein de la même forme");
                ui::FrozenGlass::setOn(true);
            }
            juce::PropertySet modest;
            check(!display::isGlass(&modest, 7000, 8), "7 Go comptés, jamais choisi : pas de verre");
            check(display::isGlass(&modest, 16384, 8), "16 Go et huit fils : le verre");
            display::setGlass(&modest, true);
            check(display::isGlass(&modest, 7000, 8), "allumé à la main sur un PC modeste : gardé");
        });

    // --- the table of the places a hand visits: each, an image
    // as the screen paints it (Direct2D), the song playing
    // where a song plays there; the target, 16 ms at the 95th percentile.
    const auto keep = [measures](const std::string& title, const Timing& timed)
    {
        measures->rows.emplace_back(title + " (Direct2D)", timed);
        measures->places.emplace_back(title, timed);
    };
    const auto playing = [this, keep](std::string title, const char* id, std::function<void()> prepare)
    {
        add(title,
            [this, keep, title, id, prepare]
            {
                static_cast<void>(view_.showPage(id, true));
                if (prepare)
                    prepare();
                if (!clock_.isPlaying())
                    static_cast<void>(bus_.execute(std::make_unique<domain::TransportPlay>()));
                settle();
                auto* shown = panel(id);
                if (shown == nullptr || !shown->isShowing())
                {
                    check(false, std::string{"la page "} + id + " est à l'écran");
                    return;
                }
                const auto timed = measure(*shown, juce::NativeImageType{});
                note("Direct2D : " + describe(timed));
                keep(title, timed);
            });
    };
    const auto mixerView = [this](ui::MixerPanel::View shown)
    {
        if (auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer")); mixer != nullptr)
            mixer->showView(shown);
    };
    playing("en lecture : la toile", "canvas", {});
    playing("en lecture : le rack", "channel_rack", {});
    playing(
        "en lecture : le Mixer, vue Flux", "mixer", [mixerView] { mixerView(ui::MixerPanel::View::flux); });
    playing("en lecture : le Mixer, vue Tranches",
            "mixer",
            [mixerView] { mixerView(ui::MixerPanel::View::strips); });

    // A change of page: the key, then the page painted, as the next image shows it.
    add("changer de page : touche F, puis la page peinte",
        [this, keep]
        {
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            settle();
            std::vector<double> ms;
            for (int turn = 0; turn < 20; ++turn)
            {
                const auto toMixer = turn % 2 == 0;
                const auto started = juce::Time::getMillisecondCounterHiRes();
                key(juce::KeyPress{toMixer ? juce::KeyPress::F10Key : juce::KeyPress::F5Key});
                if (auto* shown = panel(toMixer ? "mixer" : "canvas"); shown != nullptr && shown->isShowing())
                    static_cast<void>(shown->createComponentSnapshot(shown->getLocalBounds(), true, 1.0f));
                ms.push_back(juce::Time::getMillisecondCounterHiRes() - started);
            }
            const auto timed = timing::of(ms);
            note("Direct2D : " + describe(timed));
            keep("changer de page (touche F)", timed);
            static_cast<void>(view_.showPage("canvas", true));
            static_cast<void>(view_.showPage("mixer", true));
        });

    // Scrolling and zooming the canvas: a notch of the wheel, then the image.
    add("défiler et zoomer la toile : un cran de molette, puis l'image",
        [this, keep]
        {
            auto* canvas = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (canvas == nullptr || !canvas->isShowing())
            {
                check(false, "la toile est à l'écran");
                return;
            }
            for (const auto& [title, shift, ctrl] :
                 {std::tuple{"défiler la toile (Maj + molette)", true, false},
                  std::tuple{"zoomer la toile (Ctrl + molette)", false, true}})
            {
                std::vector<double> ms;
                for (int notch = 0; notch < 20; ++notch)
                {
                    const auto started = juce::Time::getMillisecondCounterHiRes();
                    wheel(*canvas,
                          canvas->getLocalBounds().getCentre(),
                          notch < 10 ? 1.0f : -1.0f,
                          shift,
                          ctrl);
                    static_cast<void>(canvas->createComponentSnapshot(canvas->getLocalBounds(), true, 1.0f));
                    ms.push_back(juce::Time::getMillisecondCounterHiRes() - started);
                }
                const auto timed = timing::of(ms);
                note(std::string{title} + ", Direct2D : " + describe(timed));
                keep(title, timed);
            }
        });

    // The piano-roll unfolded over the 200 notes, the whole canvas painted.
    add("le piano-roll en grand, sur 200 notes",
        [this, measures, keep]
        {
            auto* canvas = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            const auto laid = state_.placementsOf(measures->opened);
            if (canvas == nullptr || laid.empty())
            {
                check(false, "la toile et le pattern ouvert");
                return;
            }
            canvas->frameBlock(laid.front()->id);
            settle();
            const auto opened = writePoint(*canvas, laid.front()->id, measures->openedTrack, 1.0, 60);
            check(opened.has_value() && canvas->rollOpen(), "le piano-roll est déplié");
            settle();
            const auto timed = measure(*canvas, juce::NativeImageType{});
            note("Direct2D : " + describe(timed));
            keep("le piano-roll en grand (200 notes)", timed);

            // The glass of a menu over that canvas: what its opening costs, a snapshot of the
            // window beneath and its blur, and what it costs at each image while it is open, its frozen
            // picture laid.
            // A piece at the screen's origin whose centre is the canvas's: the island of a 240 × 320 menu
            // there, in the piece's coordinates, which are the screen's.
            const auto centre = canvas->localPointToGlobal(canvas->getLocalBounds().getCentre());
            juce::Component piece;
            piece.setSize(centre.x * 2, centre.y * 2);
            const auto island = juce::Rectangle<int>{240, 320}.withCentre(centre).toFloat();
            ui::FrozenGlass glass;
            std::vector<double> freezes;
            for (int round = 0; round < 20; ++round)
            {
                const auto started = juce::Time::getMillisecondCounterHiRes();
                glass.freeze(piece, island, tokens_.number("radius.lg"), tokens_);
                freezes.push_back(juce::Time::getMillisecondCounterHiRes() - started);
            }
            check(glass.frozen(), "le verre est figé sur la toile");
            const auto frozenTimed = timing::of(freezes);
            note("figer le verre d'un menu, Direct2D : " + describe(frozenTimed));
            keep("figer le verre d'un menu (roll déplié)", frozenTimed);

            juce::Image laidOn{juce::Image::ARGB,
                               juce::roundToInt(island.getWidth()),
                               juce::roundToInt(island.getHeight()),
                               true};
            std::vector<double> lays;
            for (int round = 0; round < 60; ++round)
            {
                const auto started = juce::Time::getMillisecondCounterHiRes();
                {
                    juce::Graphics g{laidOn};
                    g.setOrigin(-island.getPosition().roundToInt());
                    glass.paint(g, tokens_);
                }
                lays.push_back(juce::Time::getMillisecondCounterHiRes() - started);
            }
            const auto laidTimed = timing::of(lays);
            note("poser le verre figé, par image, Direct2D : " + describe(laidTimed));
            keep("poser le verre figé d'un menu, par image", laidTimed);
            canvas->closeRoll();
            settle();
        });

    // Opening a project: from initialise() to the window ready, as the log
    // says it (the process's own start, before initialise(), is not counted).
    add("ouvrir un projet : d'initialise() à la fenêtre prête",
        [this, keep]
        {
            const auto log = settings_.getChildFile("daw.log");
            juce::StringArray lines;
            lines.addLines(log.loadFileAsString());
            // The last launch: daw.log keeps the ones before.
            for (auto index = lines.size() - 1; index >= 0; --index)
            {
                const auto& line = lines[index];
                if (!line.contains(juce::String::fromUTF8("fenêtre prête en")))
                    continue;
                const auto ms = line.fromLastOccurrenceOf("en ", false, false).getDoubleValue();
                note("lu dans daw.log : « " + line.toStdString() + " »");
                keep("ouvrir un projet (d'initialise() à la fenêtre prête, une fois)", timing::of({ms}));
                return;
            }
            check(false, "daw.log dit quand la fenêtre est prête");
        });

    add("les pages comme elles étaient",
        [this, measures]
        {
            for (const auto& [id, open] : measures->pagesBefore)
                static_cast<void>(view_.showPage(id, open));
            for (const auto& [id, open] : measures->pagesBefore)
                check(panel(id) == nullptr || panel(id)->isShowing() == open,
                      std::string{"la page "} + id + (open ? " rouverte" : " refermée"));
        });

    add("les chiffres",
        [this, measures]
        {
#if JUCE_DEBUG
            note("build : Debug — les chiffres de référence sont ceux d'un build Release");
#else
            note("build : Release");
#endif
            report_.add({});
            report_.add(juce::String::fromUTF8("| mesure | médiane (ms) | 95e centile (ms) | pire (ms) |"));
            report_.add("|---|---|---|---|");
            for (const auto& [title, timing] : measures->rows)
                report_.add("| " + juce::String::fromUTF8(title.c_str()) + " | " +
                            juce::String(timing.median, 2) + " | " + juce::String(timing.p95, 2) + " | " +
                            juce::String(timing.worst, 2) + " |");
            report_.add({});

            // The places a hand visits, against 16 ms.
            report_.add(
                juce::String::fromUTF8("Les endroits visités, Direct2D, cible 16 ms au 95e centile :"));
            report_.add({});
            report_.add(
                juce::String::fromUTF8("| où | médiane (ms) | 95e centile (ms) | pire (ms) | sous 16 ms |"));
            report_.add("|---|---|---|---|---|");
            for (const auto& [title, timing] : measures->places)
                report_.add("| " + juce::String::fromUTF8(title.c_str()) + " | " +
                            juce::String(timing.median, 2) + " | " + juce::String(timing.p95, 2) + " | " +
                            juce::String(timing.worst, 2) + " | " +
                            juce::String::fromUTF8(title.rfind("ouvrir un projet", 0) == 0 ? "—"
                                                   : timing.p95 < placeTargetMs            ? "oui"
                                                                                           : "**non**") +
                            " |");
            report_.add({});
            for (const auto& [title, timing] : measures->places)
                if (title.rfind("ouvrir un projet", 0) != 0)
                    check(timing.p95 < placeTargetMs,
                          title + " : " + juce::String(timing.p95, 2).toStdString() + " ms au 95e centile");

            for (const auto& [title, timing] : measures->rows)
            {
                if (title == "repeint complet de la playlist (Direct2D)")
                    check(timing.p95 < targetMs,
                          "playlist entière sous 8 ms au 95e centile : " +
                              juce::String(timing.p95, 2).toStdString() + " ms");
            }
        });
}

} // namespace daw::app
