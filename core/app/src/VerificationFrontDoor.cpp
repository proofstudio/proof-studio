// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "BaseSession.h"
#include "GuideView.h"
#include "StemSession.h"
#include "Verification.h"
#include "daw/domain/base/Base.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/direction/Reading.h"
#include "daw/domain/generation/Constraints.h"
#include "daw/domain/serialization/Json.h"
#include "daw/engine/SampleIndex.h"
#include "daw/ui/model/Guide.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/ChannelRackPanel.h"
#include "daw/ui/panels/CopilotPanel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

// The front door in --verify-proof,
// on the empty project the run starts with, before it builds its own: the
// three departures, asked for (a verification never sees them otherwise); a
// song of known numbers dropped on the canvas and read by the CI's filters
// (--stems-model fake); the card's boxes, one unchecked; « Préparer ma base »,
// « Refaire », Ctrl+Z to the byte, « Garder », the door of the panel,
// « Fermer », « Refuser »; a render of the base whose tempo and key are
// measured from the file; and every starting drum heard once. The project is
// left as it was found, its history empty.

namespace daw::app
{
namespace
{

constexpr double songBpm = 140.0;
constexpr int songBars = 24;

double hertzOf(int midi)
{
    return 440.0 * std::pow(2.0, (midi - 69) / 12.0);
}

// A song of known numbers: 140 BPM in A minor (Am Dm E Am, the G sharp of E
// saying minor); eight bars of drums, then the bass and the chords, then a
// melody on top. Made for the CI's filters (--stems-model fake: bass under
// 150 Hz, vocals 300 Hz to 3.4 kHz, drums above): the strokes are partials
// over 3.4 kHz (the kick's body under 150 Hz), the chords between 150 and
// 300 Hz, the melody over 300 Hz, so that each part changes a stem; tried
// against a port of the reading before (tempo trusted at 0.57).
void writeKnownSong(const juce::File& file)
{
    constexpr double rate = 44100.0;
    const auto beatFrames = static_cast<int>(rate * 60.0 / songBpm);
    const auto barFrames = 4 * beatFrames;
    juce::AudioBuffer<float> buffer{2, barFrames * songBars};
    buffer.clear();
    const std::vector<std::vector<int>> chords{{52, 57, 60}, {53, 57, 62}, {52, 56, 59}, {52, 57, 60}};
    const std::vector<int> roots{33, 38, 40, 33};
    const std::vector<int> melody{69, 72, 76, 72, 69, 68, 71, 69, 69, 71, 72, 76, 74, 72, 71, 69};
    std::mt19937 random{7};
    std::uniform_real_distribution<double> phase{0.0, 2.0 * std::numbers::pi};
    const auto add = [&buffer](int at, double value)
    {
        if (at < buffer.getNumSamples())
            for (int channel = 0; channel < 2; ++channel)
                buffer.addSample(channel, at, static_cast<float>(value));
    };
    // A stroke: partials together, decaying.
    const auto stroke = [&](int at, std::vector<double> partials, double level, double decay, double seconds)
    {
        std::vector<double> phases;
        for (std::size_t index = 0; index < partials.size(); ++index)
            phases.push_back(phase(random));
        for (int i = 0; i < static_cast<int>(seconds * rate); ++i)
        {
            const auto t = static_cast<double>(i) / rate;
            double sum = 0.0;
            for (std::size_t index = 0; index < partials.size(); ++index)
                sum += std::sin(2.0 * std::numbers::pi * partials[index] * t + phases[index]);
            add(at + i, level * sum / static_cast<double>(partials.size()) * std::exp(-t / decay));
        }
    };
    const std::vector<double> hat{7000.0, 8500.0, 10200.0, 12000.0};
    for (int bar = 0; bar < songBars; ++bar)
    {
        const auto& chord = chords[static_cast<std::size_t>(bar) % chords.size()];
        for (int beat = 0; beat < 4; ++beat)
        {
            const auto start = bar * barFrames + beat * beatFrames;
            if (beat % 2 == 0)
            {
                for (int i = 0; i < static_cast<int>(0.25 * rate); ++i)
                {
                    const auto t = static_cast<double>(i) / rate;
                    add(start + i, 0.8 * std::sin(2.0 * std::numbers::pi * 55.0 * t) * std::exp(-t / 0.08));
                }
                stroke(start, {4200.0, 5100.0, 6300.0}, 0.5, 0.015, 0.1);
            }
            else
                stroke(start, {3700.0, 4600.0, 5900.0, 7400.0, 9100.0}, 0.5, 0.015, 0.3);
            stroke(start, hat, 0.12, 0.008, 0.05);
            stroke(start + beatFrames / 2, hat, 0.12, 0.008, 0.05);
            for (int i = 0; i < beatFrames; ++i)
            {
                const auto t = static_cast<double>(i) / rate;
                if (bar >= 8)
                {
                    add(start + i,
                        0.3 *
                            std::sin(2.0 * std::numbers::pi *
                                     hertzOf(roots[static_cast<std::size_t>(bar) % 4]) * t) *
                            std::exp(-t / 0.4));
                    double tone = 0.0;
                    for (const auto note : chord)
                        tone += std::sin(2.0 * std::numbers::pi * hertzOf(note) * t);
                    add(start + i, 0.08 * tone * std::exp(-t / 0.6));
                }
                if (bar >= 16)
                {
                    const auto note = melody[static_cast<std::size_t>(bar * 4 + beat) % melody.size()];
                    add(start + i,
                        0.15 * std::sin(2.0 * std::numbers::pi * hertzOf(note) * t) *
                            std::min(1.0, t / 0.02));
                }
            }
        }
    }
    buffer.applyGain(0.7f / std::max(0.001f, buffer.getMagnitude(0, buffer.getNumSamples())));

    static_cast<void>(file.deleteFile());
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(
        stream,
        juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(2).withBitsPerSample(16));
    if (writer != nullptr)
        static_cast<void>(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
}

// A one-shot of 0.4 s: a kick, shorter than a song (CanvasPanel::shortestSongSeconds).
void writeOneShot(const juce::File& file)
{
    constexpr double rate = 44100.0;
    juce::AudioBuffer<float> buffer{2, static_cast<int>(0.4 * rate)};
    for (int i = 0; i < buffer.getNumSamples(); ++i)
    {
        const auto t = static_cast<double>(i) / rate;
        const auto value =
            static_cast<float>(0.8 * std::sin(2.0 * std::numbers::pi * 55.0 * t) * std::exp(-t / 0.08));
        buffer.setSample(0, i, value);
        buffer.setSample(1, i, value);
    }
    static_cast<void>(file.deleteFile());
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(
        stream,
        juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(2).withBitsPerSample(16));
    if (writer != nullptr)
        static_cast<void>(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
}

std::vector<float> monoOf(const juce::AudioBuffer<float>& audio)
{
    std::vector<float> mono(static_cast<std::size_t>(audio.getNumSamples()), 0.0f);
    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        for (int index = 0; index < audio.getNumSamples(); ++index)
            mono[static_cast<std::size_t>(index)] += audio.getSample(channel, index) / audio.getNumChannels();
    return mono;
}

// « 140 BPM · La mineur » of « 140 BPM · La mineur · trap… · 6 canaux · 8 mesures ».
std::string numbersOf(const std::string& said)
{
    const auto first = said.find(" · ");
    return first == std::string::npos ? said : said.substr(0, said.find(" · ", first + 3));
}

struct FrontDoorRun
{
    juce::File song;
    std::string before;                     // the project, written, as the run found it
    std::string first;                      // the base of the first seed, written
    std::string structure;                  // the boxes' text, read on the card
    std::vector<domain::base::Sound> drums; // Proof's sounds, imported, a sound a role
    std::vector<juce::File> folders;        // the samples' folders of these throwaway settings
    std::size_t depth = 0;                  // the history's depth as the run found it
};

} // namespace

void Verification::addFrontDoorSteps()
{
    auto run = std::make_shared<FrontDoorRun>();
    const auto proofPanel = [this] { return dynamic_cast<ui::CopilotPanel*>(panel("copilot")); };
    const auto canvas = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };
    const auto written = [this] { return domain::json::write(state_.toValue()); };
    const auto clickButton = [this](juce::Button& button, const std::string& what)
    {
        // A click on a button that is not there would land on whatever is.
        const auto there = button.isShowing() && button.isEnabled();
        check(there, "« " + what + " » est à l'écran, actif");
        if (!there)
            return;
        // The hand's point on the button, nothing of the window in front of it.
        auto* hit = underHand(button, button.getLocalBounds().getCentre());
        check(hit == &button || button.isParentOf(hit), "la main sur « " + what + " » le touche");
        handClick(button, button.getLocalBounds().getCentre());
        settle();
    };
    const auto offerDepartures = [this, canvas]
    {
        frontDoor_->offerDepartures(true);
        settle();
        auto* view = canvas();
        check(view != nullptr && view->departuresShown(), "les départs sont offerts");
        if (view != nullptr)
            for (std::size_t which = 0; which < view->departureCount(); ++which)
                check(view->departureButton(which).isShowing(),
                      "« " + view->departureButton(which).getButtonText().toStdString() + " » est à l'écran");
    };

    add(
        "la porte d'entrée : un projet vide, le panneau Proof à l'écran ; aucun départ sans qu'on les "
        "demande",
        [this, run, written]
        {
            run->before = written();
            run->depth = depth();
            // No sample of the person measured: the card says so and takes
            // Proof's sounds. The folders live in the layout, the run's own
            // file (--layout, or one in its folder); they come back at the end.
            run->folders = samples_.folders();
            for (const auto& folder : run->folders)
                samples_.removeFolder(folder);
            check(frontDoor_ != nullptr, "la porte d'entrée est branchée");
            check(frontDoor_ != nullptr && !frontDoor_->departures(),
                  "une vérification ne voit pas les départs sans les demander");
            run->song = folder_.getChildFile("morceau-connu.wav");
            writeKnownSong(run->song);
            static_cast<void>(view_.showPage("copilot", true));
            static_cast<void>(view_.showPage("canvas", true));
            settle();
        },
        [this, proofPanel, canvas]
        {
            return proofPanel() != nullptr && proofPanel()->isShowing() && canvas() != nullptr &&
                   canvas()->isShowing() && copilot_.status() != ui::CopilotHost::Status::starting;
        },
        60000.0);
    if (frontDoor_ == nullptr)
        return;

    add("les trois départs, demandés : « Page blanche » les retire, rien n'est écrit",
        [this, run, canvas, offerDepartures, clickButton, written]
        {
            offerDepartures();
            if (auto* view = canvas(); view != nullptr)
                clickButton(view->departureButton(2), "Page blanche");
            check(canvas() != nullptr && !canvas()->departuresShown(), "les départs sont partis");
            check(!frontDoor_->departures(), "pour tout ce lancement");
            check(written() == run->before, "rien n'est écrit");
        });

    add("les départs, demandés : un clic dans la toile (l'outil Sélection), le premier geste, les retire",
        [this, run, canvas, offerDepartures, written]
        {
            offerDepartures();
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile est là");
            // On the « Sélection » tool, in the canvas: a click that lays nothing.
            handClick(*view, view->toolArea(3).getCentre());
            settle();
            check(!view->departuresShown(), "les départs sont partis au premier geste");
            check(written() == run->before, "rien n'est écrit");
        });

    add(
        "« Partir d'un kit » : la page Kit est demandée, les départs partent, rien n'est écrit",
        [this, run, canvas, offerDepartures, clickButton, written]
        {
            offerDepartures();
            const auto asked = proof_ != nullptr ? proof_->pageRequests() : 0;
            if (auto* view = canvas(); view != nullptr)
                clickButton(view->departureButton(1), "Partir d'un kit");
            check(proof_ != nullptr && proof_->pageRequests() == asked + 1 && proof_->page() == "kit",
                  "la page Kit est demandée");
            check(canvas() != nullptr && !canvas()->departuresShown(), "les départs sont partis");
            check(written() == run->before, "rien n'est écrit");
            // The kit is laid down
            // with the starting drums; --verify-kit lays them.
            check(kitSession_ != nullptr && kitSession_->startsFromKit(),
                  "la page Kit posera le kit avec une batterie de départ");
            if (kitSession_ != nullptr)
            {
                kitSession_->cancel();
                kitSession_->startFromKit(false);
            }
            static_cast<void>(view_.showPage("canvas", true));
            static_cast<void>(view_.showPage("copilot", true));
        },
        [this, canvas, proofPanel]
        {
            return canvas() != nullptr && canvas()->isShowing() && proofPanel() != nullptr &&
                   proofPanel()->isShowing() && kitSession_ != nullptr &&
                   kitSession_->stage() != ui::KitHost::Stage::indexing;
        },
        30000.0);

    // « Ton premier beat »: the shipped sounds
    // a channel each and a pattern with their rows, chosen in PAT, in one entry; the guide starts on the
    // kick's steps, its page brought in front (the Rack under the Toile, the rehearsal's step 4).
    struct FirstBeat
    {
        domain::PlayMode mode{domain::PlayMode::pattern};
        domain::PatternId auditioned;
        std::optional<std::size_t> depth; // none: the departure was not taken, nothing to undo
    };
    auto firstBeat = std::make_shared<FirstBeat>();
    add("« Ton premier beat » : les sons de Proof dans le rack, un pattern choisi en PAT, une entrée ; le "
        "guide part du kick, le Rack devant",
        [this, canvas, offerDepartures, clickButton, firstBeat]
        {
            // The pages where a first launch lays them, the Rack in front (the Rack once hid «
            // Ton premier beat »): each departure whole under the
            // hand, its centre and its four corners.
            static_cast<void>(view_.showPage("canvas", true));
            static_cast<void>(view_.showPage("channel_rack", true));
            offerDepartures();
            const auto whole = [this](juce::Button& button)
            {
                const auto inside = button.getLocalBounds().reduced(tokens_.integer("space.xxs"));
                for (const auto at : {inside.getCentre(),
                                      inside.getTopLeft(),
                                      inside.getTopRight(),
                                      inside.getBottomLeft(),
                                      inside.getBottomRight()})
                    if (auto* hit = underHand(button, at); hit != &button && !button.isParentOf(hit))
                        return false;
                return true;
            };
            if (auto* view = canvas(); view != nullptr)
            {
                for (std::size_t which = 0; which < view->departureCount(); ++which)
                    check(whole(view->departureButton(which)),
                          "le Rack devant, « " + view->departureButton(which).getButtonText().toStdString() +
                              " » entier sous la main");
                // The card says it is a new project, and opens another.
                check(whole(view->openProjectButton()), "« Ouvrir un projet… » entier sous la main");
            }
            // Then the Rack laid over the lower half of the canvas, in front, as a hand may leave it: « Ton
            // premier beat » still under the hand, clicked by it (clickButton).
            auto* canvasPage = view_.pageWindow("canvas");
            auto* rackPage = view_.pageWindow("channel_rack");
            const auto rackWas = rackPage != nullptr ? rackPage->getBounds() : juce::Rectangle<int>{};
            if (canvasPage != nullptr && rackPage != nullptr)
            {
                // Shown first: showPage lays a page at its place again.
                static_cast<void>(view_.showPage("channel_rack", true));
                const auto top = canvasPage->getBounds().getCentreY();
                view_.movePage("channel_rack",
                               rackWas.withTop(top).withBottom(
                                   std::max(rackWas.getBottom(), top + rackWas.getHeight())));
                settle();
                check(rackPage->getBounds().intersects(canvasPage->getBounds()) &&
                          view_.frontPage() == "channel_rack",
                      "le Rack devant, sur la moitié basse de la toile");
                // The picture a change of the departures is judged on, before and after.
                const auto file = folder_.getChildFile("departs-sous-le-rack.png");
                static_cast<void>(file.deleteFile());
                juce::FileOutputStream stream{file};
                if (stream.openedOk() &&
                    juce::PNGImageFormat{}.writeImageToStream(
                        window_.createComponentSnapshot(window_.getLocalBounds(), true, 1.0f), stream))
                    report_.add("- capture : `" + file.getFileName() + "`");
            }
            const auto before = depth();
            const auto tracks = state_.tracks().size();
            const auto mode = state_.transport().mode;
            const auto auditioned = state_.transport().auditionedPattern;
            std::size_t shipped = 0;
            if (const auto folder = samples_.proofSounds(); folder.isDirectory())
                shipped =
                    static_cast<std::size_t>(folder.getNumberOfChildFiles(juce::File::findFiles, "*.wav"));
            if (auto* view = canvas(); view != nullptr)
            {
                check(whole(view->departureButton(3)),
                      "le Rack sur la toile, « Ton premier beat » entier sous la main");
                clickButton(view->departureButton(3), "Ton premier beat");
            }
            if (rackPage != nullptr)
                view_.movePage("channel_rack", rackWas);
            check(depth() == before + 1, "en une entrée : " + std::to_string(depth() - before));
            check(shipped > 0 && state_.tracks().size() == tracks + shipped,
                  "un canal par son livré : " + std::to_string(state_.tracks().size() - tracks) + " pour " +
                      std::to_string(shipped));
            const auto named = [this](const std::string& name)
            {
                return std::any_of(state_.tracks().begin(),
                                   state_.tracks().end(),
                                   [&name](const domain::Track& track) { return track.name == name; });
            };
            check(named("Kick") && named("Caisse claire"), "« Kick » et « Caisse claire » dans le rack");
            const auto* pattern = state_.findPattern(selection_.pattern());
            check(pattern != nullptr && pattern->clips.size() == shipped,
                  "le pattern choisi, une rangée par son");
            check(state_.transport().mode == domain::PlayMode::pattern &&
                      state_.transport().auditionedPattern == selection_.pattern(),
                  "en PAT, sur ce pattern");
            settle();
            check(guide_ != nullptr && guide_->isShowing() &&
                      guide_->stepCount() == ui::guide::route("ton premier beat")->steps.size(),
                  "le guide en " + std::to_string(guide_ != nullptr ? guide_->stepCount() : 0) +
                      " étapes, celles de son parcours");
            check(guide_ != nullptr && guide_->cardTitle().rfind("Le kick", 0) == 0,
                  "« " + (guide_ != nullptr ? guide_->cardTitle() : std::string{}) + " »");
            check(view_.frontPage() == "channel_rack", "le Rack devant : " + view_.frontPage());
            // A small screen (the Sandbox's 1278 × 718): a rack with room for the name and
            // sixteen steps at twice their narrowest, not for the volume, the pan and the output too, shows
            // the kick's sixteen steps, those given way; at its own width they are back.
            auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
            auto* window = view_.pageWindow("channel_rack");
            if (rack != nullptr && window != nullptr)
            {
                const auto& rows = state_.tracks();
                const auto kick = static_cast<int>(std::find_if(rows.begin(),
                                                                rows.end(),
                                                                [](const domain::Track& track)
                                                                { return track.name == "Kick"; }) -
                                                   rows.begin());
                const auto own = window->getBounds();
                const auto room =
                    4 * tokens_.integer("space.sm") + 2 * tokens_.integer("metric.channelRack.chipWidth") +
                    tokens_.integer("space.xs") + tokens_.integer("metric.channelRack.channelWidth") +
                    32 * tokens_.integer("metric.channelRack.stepWidthMin");
                window->setSize(own.getWidth() - rack->getWidth() + room, own.getHeight());
                settle();
                check(!rack->stepBounds(kick, 15).isEmpty() &&
                          rack->partBounds(kick, ui::ChannelRackPanel::Part::volume).isEmpty(),
                      "un Rack de " + std::to_string(rack->getWidth()) +
                          " : les seize pas du kick, le volume parti");
                window->setSize(own.getWidth(), own.getHeight());
                settle();
                check(!rack->partBounds(kick, ui::ChannelRackPanel::Part::volume).isEmpty(),
                      "à sa largeur : le volume revenu");
            }
            firstBeat->mode = mode;
            firstBeat->auditioned = auditioned;
            firstBeat->depth = before;
        });

    // « Ton premier beat » played to its end, the pages brought by
    // the wheel of Tab. The Rack closed and opened by the wheel; during the canvas's step, the
    // Rack brought over the canvas by the wheel; then SONG and Espace, the two
    // last steps.
    const auto tabHeld = std::make_shared<bool>(false);
    const auto wheelTo = [this, tabHeld](std::size_t sector)
    {
        *tabHeld = true;
        view_.setTabDownForTest([tabHeld] { return *tabHeld; });
        static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::tabKey}));
        *tabHeld = false;
        view_.releaseRadial();
        if (auto& radial = view_.radial(); radial.isOpen())
            handClick(view_, radial.sectorCentre(sector));
        settle();
    };
    const auto rowOf = [this](const std::string& name) -> domain::ClipId
    {
        const auto* pattern = state_.findPattern(selection_.pattern());
        for (const auto& track : state_.tracks())
            if (const auto* row = pattern != nullptr ? pattern->findClipForTrack(track.id) : nullptr;
                row != nullptr && track.name == name)
                return row->id;
        return {};
    };
    const auto stepNow = [this](std::size_t index, const std::string& gesture)
    {
        return guide_ != nullptr && guide_->running() && guide_->stepIndex() == index &&
               guide_->cardGesture() == gesture;
    };
    add(
        "le Rack fermé : la carte dit de l'ouvrir et nomme Tab",
        [this] { static_cast<void>(view_.showPage("channel_rack", false)); },
        [this]
        {
            return guide_ != nullptr && guide_->cardTitle().rfind("Ouvre le rack", 0) == 0 &&
                   guide_->cardTitle().find("Tab") != std::string::npos;
        },
        3000.0);
    add(
        "le Rack ouvert par la roue : l'étape du kick revient",
        [wheelTo] { wheelTo(1); },
        [this] { return guide_ != nullptr && guide_->cardTitle().rfind("Le kick", 0) == 0; },
        3000.0);
    add(
        "le kick sur quatre pas, la caisse claire sur deux : les deux étapes vues faites, à l'écoute",
        [this, rowOf]
        {
            const auto write = [this](domain::ClipId row, std::initializer_list<double> beats)
            {
                for (const auto beat : beats)
                {
                    domain::Note note{};
                    note.id = domain::NoteId::generate();
                    note.pitch = 60;
                    note.velocity = 100;
                    note.startBeats = beat;
                    note.lengthBeats = 0.25;
                    check(bus_.execute(std::make_unique<domain::AddNote>(row, note)).ok(), "un pas");
                }
            };
            write(rowOf("Kick"), {0.0, 1.0, 2.0, 3.0});
            write(rowOf("Caisse claire"), {1.0, 3.0});
        },
        [stepNow] { return stepNow(2, "Espace"); },
        6000.0);
    add(
        "Espace : l'étape suivante est sur la toile, devant",
        [this]
        {
            view_.grabKeyboardFocus();
            handKey(juce::KeyPress{juce::KeyPress::spaceKey});
        },
        [stepNow] { return stepNow(3, "crayon : clic sur une ligne"); },
        4000.0);
    auto rackWas = std::make_shared<juce::Rectangle<int>>();
    add(
        "pendant l'étape de la toile, le Rack posé sur elle et mis devant par la roue : la carte le dit",
        [this, wheelTo, rackWas]
        {
            // The pattern still playing, as a person leaves it: the last step is then done
            // by SONG alone.
            check(view_.frontPage() == "canvas", "la toile devant : " + view_.frontPage());
            auto* canvasPage = view_.pageWindow("canvas");
            auto* rackPage = view_.pageWindow("channel_rack");
            if (canvasPage == nullptr || rackPage == nullptr)
                return check(false, "la toile et le rack");
            *rackWas = rackPage->getBounds();
            view_.movePage("channel_rack", canvasPage->getBounds());
            wheelTo(1);
        },
        [this] {
            return guide_ != nullptr &&
                   guide_->cardTitle().find("est sous une autre page") != std::string::npos;
        },
        3000.0);
    add(
        "la toile ramenée par la roue : l'étape de la toile revient",
        [this, wheelTo]
        {
            if (guide_ == nullptr)
                return check(false, "le guide");
            check(view_.frontPage() == "channel_rack", "le Rack devant : " + view_.frontPage());
            check(guide_->getLocalBounds().contains(guide_->cardArea()), "la carte entière dans la fenêtre");
            wheelTo(0);
        },
        [this, stepNow]
        {
            return stepNow(3, "crayon : clic sur une ligne") &&
                   guide_->cardTitle().find("est sous une autre page") == std::string::npos;
        },
        3000.0);
    add(
        "la main clique où l'anneau est : le bloc est posé",
        [this, canvas]
        {
            // The gesture says « crayon »: earlier steps of this pass left the selection tool (E).
            if (auto* view = canvas(); view != nullptr && guide_ != nullptr)
            {
                handClick(*view, view->toolArea(0).getCentre());
                settle();
                check(view->tool() == ui::CanvasPanel::Tool::draw, "un clic sur « Crayon » le prend");
                handClick(*view, view->getLocalPoint(guide_, guide_->ringArea().getCentre()));
            }
        },
        [this, stepNow]
        { return stepNow(4, "crayon : clic sur une ligne") && state_.arrangement().size() == 1; },
        4000.0);
    add(
        "trois blocs de plus, en PAT : la ligne du transport invite à SONG ; l'étape de SONG",
        [this]
        {
            if (state_.arrangement().empty())
                return check(false, "un bloc posé par la main");
            const auto first = state_.arrangement().front();
            for (const auto bar : {1.0, 2.0, 3.0})
                static_cast<void>(
                    bus_.execute(std::make_unique<domain::PlacePattern>(domain::PlacementId::generate(),
                                                                        first.patternId,
                                                                        bar * state_.beatsPerBar(),
                                                                        first.laneId)));
            check(titleBar_.status().contains("SONG pour l'entendre"),
                  "la ligne du transport : « " + titleBar_.status().toStdString() + " »");
        },
        [stepNow] { return stepNow(5, "PAT, SONG"); },
        4000.0);
    add(
        "la main clique SONG, où l'anneau est ; la lecture tourne encore : l'écoute est faite, le guide fini",
        [this]
        {
            auto* transport = panel("transport");
            if (transport != nullptr && guide_ != nullptr)
                handClick(*transport, transport->getLocalPoint(guide_, guide_->ringArea().getCentre()));
        },
        [this] { return guide_ != nullptr && !guide_->running(); },
        8000.0);
    addMelodySteps(); // the chapter after it, undone with it
    add("le premier beat défait : le projet rendu à l'octet",
        [this, run, written, rackWas, firstBeat]
        {
            check(state_.transport().mode == domain::PlayMode::song, "en SONG, par la main");
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            if (!rackWas->isEmpty())
                view_.movePage("channel_rack", *rackWas);
            if (!firstBeat->depth.has_value())
                return check(false, "le premier beat n'a pas commencé");
            while (depth() > *firstBeat->depth && bus_.undo().ok())
            {
            }
            // The mode is of the screen, never in the history: put back as it was.
            static_cast<void>(bus_.execute(
                std::make_unique<domain::TransportSetMode>(firstBeat->mode, firstBeat->auditioned)));
            check(written() == run->before, "le projet rendu à l'octet");
            static_cast<void>(view_.showPage("canvas", true));
            static_cast<void>(view_.showPage("copilot", true));
        });

    // « Fais-moi un beat »: the fifth departure writes a whole
    // song, a group a step, its son phare from the CI's sound model (fake, tuned to the note asked), one card
    // for it all. Without lyrics (no key), the voice is said not done.
    struct BeatRun
    {
        domain::PlayMode mode{domain::PlayMode::pattern};
        domain::PatternId auditioned;
        std::size_t depth{0};
        domain::TrackId mine; // a channel of the person's, added after the beat
    };
    auto beatRun = std::make_shared<BeatRun>();
    const auto saysBeat = [this](const std::string& part)
    { return frontDoor_->said().find(part) != std::string::npos; };
    const auto trackNamed = [this](const std::string& name) -> const domain::Track*
    {
        for (const auto& track : state_.tracks())
            if (track.name == name)
                return &track;
        return nullptr;
    };
    // The mode is of the screen, never in the history: put back as it was, then the project to the byte.
    const auto beatGone = [this, run, beatRun, written](const std::string& what)
    {
        static_cast<void>(
            bus_.execute(std::make_unique<domain::TransportSetMode>(beatRun->mode, beatRun->auditioned)));
        check(written() == run->before, what);
    };
    add(
        "« Fais-moi un beat » : le morceau écrit étape par étape, la carte « Ton beat » dans le panneau "
        "Proof",
        [this, canvas, offerDepartures, clickButton, beatRun]
        {
            static_cast<void>(view_.showPage("canvas", true));
            static_cast<void>(view_.showPage("copilot", true));
            beatRun->mode = state_.transport().mode;
            beatRun->auditioned = state_.transport().auditionedPattern;
            offerDepartures();
            beatRun->depth = depth();
            if (auto* view = canvas(); view != nullptr)
                clickButton(view->departureButton(4), "Fais-moi un beat");
        },
        [this] { return !frontDoor_->soundAsked(); },
        30000.0);

    add("la carte du beat : quatre étapes et le son phare, une entrée chacune ; la voix dite pas faite sans "
        "paroles",
        [this, canvas, proofPanel, beatRun, saysBeat, trackNamed]
        {
            check(frontDoor_->beating() && frontDoor_->stage() == ui::BaseHost::Stage::tried,
                  "le beat est écrit : " + frontDoor_->said());
            check(canvas() != nullptr && !canvas()->departuresShown(), "les départs sont partis");
            check(frontDoor_->beatGroups().size() == 5 && depth() == beatRun->depth + 5,
                  "cinq entrées : " + std::to_string(depth() - beatRun->depth));
            check(saysBeat("Ton beat : trap · 140 BPM · la mineur · 56 mesures"), frontDoor_->said());
            check(saysBeat("Pas fait : la voix. C'est ton IA qui écrit les paroles"),
                  "la voix dite pas faite");
            const auto* bass = trackNamed("808");
            check(bass != nullptr && bass->sample.has_value() && bass->sample->name == "808 générée" &&
                      saysBeat("la 808 générée par Proof"),
                  "le son phare : la 808 générée, à la note du kit");
            check(trackNamed("Accords") != nullptr && trackNamed("Mélodie") != nullptr,
                  "les canaux « Accords » et « Mélodie »");
            check(state_.lanes().size() == 4, "quatre lignes : " + std::to_string(state_.lanes().size()));
            check(state_.transport().mode == domain::PlayMode::song, "en SONG");
            settle();
            auto* shown = proofPanel();
            check(shown != nullptr &&
                      shown->cardTitle() == juce::String::fromUTF8("Ton beat · sur ta machine"),
                  "la carte « Ton beat » : " + (shown != nullptr ? shown->cardTitle().toStdString() : ""));
        });

    add(
        "Ctrl+Z défait une étape, la carte reste ; Ctrl+Y la rend ; « Refaire » écrit une autre graine",
        [this, proofPanel, clickButton, trackNamed]
        {
            static_cast<void>(bus_.undo());
            const auto* bass = trackNamed("808");
            check(bass != nullptr && (!bass->sample || bass->sample->name != "808 générée"),
                  "Ctrl+Z : le son phare retiré");
            check(frontDoor_->stage() == ui::BaseHost::Stage::tried && frontDoor_->beatGroups().size() == 4,
                  "la carte reste, quatre étapes");
            static_cast<void>(bus_.redo());
            check(frontDoor_->beatGroups().size() == 5, "Ctrl+Y : le son phare revenu sur la carte");
            if (auto* shown = proofPanel(); shown != nullptr)
                clickButton(shown->redoButton(), "Refaire");
        },
        [this] { return !frontDoor_->soundAsked(); },
        30000.0);

    add("« Refuser » : le beat défait, étape par étape, le projet à l'octet",
        [this, beatRun, proofPanel, clickButton, beatGone]
        {
            check(frontDoor_->seed() == 1 && frontDoor_->beatGroups().size() == 5,
                  "« Refaire » : la graine 1, cinq étapes");
            if (auto* shown = proofPanel(); shown != nullptr)
                clickButton(shown->refuseButton(), "Refuser");
            check(frontDoor_->stage() == ui::BaseHost::Stage::idle && !frontDoor_->beating(),
                  "la carte est partie");
            check(depth() == beatRun->depth, "l'historique comme avant");
            beatGone("rien n'est resté");
        });

    // A sentence, without a key: typed in the departure's own
    // field, read by Proof's rules; another one, typed in the Proof panel, takes its place until « Garder ».
    // The field hears Enter on its next message: what it does is seen by the step's end, never at once.
    const auto type = [this](juce::TextEditor& field, const char* words)
    {
        auto* hit = underHand(field, field.getLocalBounds().getCentre());
        check(field.isShowing() && (hit == &field || field.isParentOf(hit)), "la main sur la case la touche");
        handClick(field, field.getLocalBounds().getCentre());
        const auto text = juce::String::fromUTF8(words);
        for (auto at = text.getCharPointer(); !at.isEmpty();)
        {
            const auto letter = at.getAndAdvance();
            static_cast<void>(
                field.keyPressed(juce::KeyPress{static_cast<int>(letter), juce::ModifierKeys{}, letter}));
        }
        check(field.getText() == text, "tapé : « " + field.getText().toStdString() + " »");
        static_cast<void>(field.keyPressed(juce::KeyPress{juce::KeyPress::returnKey}));
    };
    // The beat, a channel of the person's, then the son phare, on top of each other.
    const auto whole = [this, beatRun, trackNamed]
    {
        const auto* bass = trackNamed("808");
        return bass != nullptr && bass->sample && bass->sample->name == "808 générée" &&
               state_.findTrack(beatRun->mine) != nullptr && frontDoor_->beatGroups().size() == 5 &&
               depth() == beatRun->depth + 6 && std::abs(state_.tempoAt(0.0) - 142.0) < 1e-9;
    };
    add(
        "« Fais-moi un beat » avec une phrase, sans clé : la main la tape dans la case du départ, Entrée ; "
        "un canal ajouté avant que le son phare arrive",
        [this, canvas, offerDepartures, beatRun, type]
        {
            beatRun->mode = state_.transport().mode;
            beatRun->auditioned = state_.transport().auditionedPattern;
            offerDepartures();
            beatRun->depth = depth();
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile est là");
            check(!view->beatField().hasKeyboardFocus(true), "la case ne prend pas le clavier d'elle-même");
            type(view->beatField(), "drill sombre à 142");
            // After Enter in the queue of messages, so before the son phare, made by another process.
            juce::MessageManager::callAsync(
                [this, beatRun]
                {
                    check(frontDoor_->beating() && frontDoor_->soundAsked(), "le beat part à Entrée");
                    beatRun->mine = domain::TrackId::generate();
                    check(bus_.execute(std::make_unique<domain::AddTrack>(beatRun->mine, "À moi", 0.0)).ok(),
                          "un canal à soi");
                });
        },
        [this] { return frontDoor_->beating() && !frontDoor_->soundAsked(); },
        30000.0);

    add(
        "la carte dit ce que Proof a lu et ce qu'il a choisi ; une autre phrase, demandée : le "
        "beat reste, un changement est venu après lui",
        [this, canvas, saysBeat, whole]
        {
            check(saysBeat("Lu : drill, 142 BPM, sombre. Choisi par Proof : la mineur. Pas fait : la voix. "
                           "C'est ton IA qui écrit les paroles"),
                  "lue : " + frontDoor_->said());
            check(canvas() != nullptr && !canvas()->departuresShown(), "les départs sont partis");
            const auto lines = copilot_.transcript();
            check(lines.size() >= 2 &&
                      lines[lines.size() - 2].text == "Fais-moi un beat : drill sombre à 142",
                  "la phrase est dans la conversation");
            check(whole(), "le beat, le canal, puis le son phare : " + std::to_string(depth()));
            copilot_.ask("fais-moi un beat lofi à 80 en ré mineur");
        },
        [this]
        {
            const auto lines = copilot_.transcript();
            return !lines.empty() && lines.back().text.find("Le beat reste") != std::string::npos;
        },
        4000.0);

    add(
        "le beat est resté entier ; le canal défait, la même phrase en fait un autre",
        [this, beatRun, whole]
        {
            check(whole(), "le beat reste entier, son phare compris : " + std::to_string(depth()));
            while (state_.findTrack(beatRun->mine) != nullptr && bus_.undo().ok())
            {
            }
            copilot_.ask("fais-moi un beat lofi à 80 en ré mineur");
        },
        [this] { return std::abs(state_.tempoAt(0.0) - 80.0) < 1e-9 && !frontDoor_->soundAsked(); },
        30000.0);

    add("le second beat à la place du premier, cinq entrées ; « Refuser » rend le projet à l'octet",
        [this, beatRun, proofPanel, clickButton, saysBeat, beatGone]
        {
            check(saysBeat("Lu : lo-fi, 80 BPM, ré mineur."), "lue : " + frontDoor_->said());
            check(std::abs(state_.tempoAt(0.0) - 80.0) < 1e-9,
                  "le tempo du projet : " + std::to_string(state_.tempoAt(0.0)));
            check(depth() == beatRun->depth + 5,
                  "cinq entrées : " + std::to_string(depth() - beatRun->depth));
            if (auto* shown = proofPanel(); shown != nullptr)
                clickButton(shown->refuseButton(), "Refuser");
            check(depth() == beatRun->depth, "l'historique comme avant");
            beatGone("rien n'est resté");
        });

    // With lyrics (as the model writes them): laid on the melody, a syllable a note; sung with the CI's
    // singer when the run has one (--chant-modele fake), its group on the beat's card, no Chant card; else
    // said.
    add(
        "« Fais-moi un beat » avec des paroles : posées sur la mélodie, la voix sur la même carte",
        [this, beatRun]
        {
            beatRun->mode = state_.transport().mode;
            beatRun->auditioned = state_.transport().auditionedPattern;
            beatRun->depth = depth();
            domain::beat::Plan plan;
            plan.key = {9, domain::generation::Mode::minor};
            plan.lyrics = {"Count-ing pa-pers in the cold", "No-bo-dy calls"};
            plan.sentence = "un beat trap sombre avec un refrain";
            plan.words = {"dark"};
            const auto why = frontDoor_->beat(plan);
            check(why.empty(), "écrit : " + why);
        },
        [this] { return !frontDoor_->soundAsked() && !frontDoor_->voiceAsked(); },
        60000.0);

    add("la voix : chantée au premier refrain et gardée sur la carte du beat, ou dite pas faite ; « Refuser "
        "» "
        "défait tout",
        [this, beatRun, proofPanel, clickButton, saysBeat, beatGone]
        {
            const auto sings = stems_ != nullptr && stems_->fakeSinger();
            const auto* melody = [this]() -> const domain::Clip*
            {
                for (const auto& pattern : state_.patterns())
                    if (pattern.name == "Mélodie" && !pattern.clips.empty())
                        return &pattern.clips.front();
                return nullptr;
            }();
            check(melody != nullptr && !melody->notes.empty() && !melody->notes.front().lyric.empty(),
                  "les paroles sur les notes de la mélodie");
            if (sings)
            {
                check(saysBeat("la voix chante le premier refrain") && state_.audioClips().size() == 1,
                      "la voix posée : " + frontDoor_->said());
                check(frontDoor_->beatGroups().size() == 7 && stems_ != nullptr && !stems_->laidSong(),
                      "son entrée sur la carte du beat, pas de carte Chant : " +
                          std::to_string(frontDoor_->beatGroups().size()));
            }
            else
                check(saysBeat("Pas fait : la voix, le chant n'est pas réglé") &&
                          frontDoor_->beatGroups().size() == 6,
                      "sans chanteur, la voix dite pas faite : " + frontDoor_->said());
            if (auto* shown = proofPanel(); shown != nullptr)
                clickButton(shown->refuseButton(), "Refuser");
            check(depth() == beatRun->depth, "l'historique comme avant");
            beatGone("rien n'est resté, la voix comprise");
        });

    // Under ten seconds, a file
    // dropped while the departures are offered is a sample, laid down as one.
    add("les départs, demandés : un coup de 0,4 s déposé sur la toile est posé comme un sample, les départs "
        "partis",
        [this, run, canvas, offerDepartures, written]
        {
            offerDepartures();
            auto* view = canvas();
            if (view == nullptr || !view->departuresShown())
                return;
            const auto shot = folder_.getChildFile("un-coup.wav");
            writeOneShot(shot);
            const auto before = depth();
            view->filesDropped({shot.getFullPathName()}, view->getWidth() / 2, view->getHeight() / 2);
            settle();
            check(!view->departuresShown(), "les départs sont partis");
            check(frontDoor_->stage() != ui::BaseHost::Stage::reading,
                  "le coup n'est pas lu comme un morceau");
            const auto& clips = state_.audioClips();
            check(clips.size() == 1 && clips.front().sample.name == "un-coup.wav",
                  "un clip audio de « un-coup.wav » dans la toile");
            while (depth() > before && bus_.undo())
            {
            }
            check(written() == run->before, "défait : le projet comme avant, à l'octet");
        });

    add(
        "« Partir d'un morceau que j'aime » : un morceau déposé sur la toile vide est lu, sans rien écrire",
        [this, run, canvas, offerDepartures, written]
        {
            offerDepartures();
            auto* view = canvas();
            if (view == nullptr)
                return check(false, "la toile est là");
            // Without the departures, the drop would lay a real audio clip.
            if (!view->departuresShown())
                return;
            check(view->isInterestedInFileDrag({run->song.getFullPathName()}), "la toile prend le fichier");
            view->filesDropped({run->song.getFullPathName()}, view->getWidth() / 2, view->getHeight() / 2);
            settle();
            check(!view->departuresShown(), "les départs sont partis");
            check(frontDoor_->stage() == ui::BaseHost::Stage::reading, "le morceau est en lecture");
            check(written() == run->before, "rien n'est écrit pendant la lecture");
        },
        [this] { return frontDoor_->stage() != ui::BaseHost::Stage::reading; },
        180000.0);

    add("la carte : le morceau sert de modèle pour le tempo, la tonalité, le son, la structure, tout coché",
        [this, run, proofPanel, written]
        {
            check(frontDoor_->stage() == ui::BaseHost::Stage::card,
                  "la carte est là : « " + frontDoor_->status() + " »");
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            check(shown->cardTitle() == juce::String::fromUTF8("Partir d'un morceau · sur ta machine"),
                  "« " + shown->cardTitle().toStdString() + " »");
            check(shown->cardSentence() == juce::String::fromUTF8("Ce morceau me sert de modèle pour :"),
                  "« " + shown->cardSentence().toStdString() + " »");
            std::string boxes;
            for (std::size_t box = 0; box < 4; ++box)
            {
                auto& toggle = shown->useButton(box);
                const auto text = toggle.getButtonText().toStdString();
                boxes += (boxes.empty() ? "" : " | ") + text;
                check(toggle.isShowing(), "la case « " + text + " » est à l'écran");
                check(cutTexts(toggle).empty(), "« " + text + " » se lit en entier");
                check(toggle.getToggleState(), "« " + text + " » est cochée");
            }
            note("les cases : " + boxes);
            const auto offer = frontDoor_->offer();
            check(offer.tempo == "140 BPM", "le tempo lu dans le fichier : « " + offer.tempo + " »");
            check(offer.key.rfind("la mineur", 0) == 0, "la tonalité lue : « " + offer.key + " »");
            check(offer.structureRead, "la structure lue : « " + offer.structure + " »");
            check(offer.sound.find("les sons de Proof") != std::string::npos,
                  "sans samples mesurés, les sons de Proof, dits : « " + offer.sound + " »");
            check(shown->prepareButton().isShowing() && shown->closeButton().isShowing(),
                  "« Préparer ma base » et « Fermer » sont à l'écran");
            check(!shown->keepButton().isShowing(), "pas de « Garder » avant la base");
            check(written() == run->before, "rien n'est écrit");
        });

    add("décocher la structure : la case se décoche, la base suivra huit mesures",
        [this, proofPanel, clickButton]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            clickButton(shown->useButton(3), "la structure");
            check(!shown->useButton(3).getToggleState(), "la case de la structure est décochée");
            check(!frontDoor_->uses().structure && frontDoor_->uses().tempo && frontDoor_->uses().key &&
                      frontDoor_->uses().sound,
                  "seule la structure est mise de côté");
        });

    add("« Préparer ma base » : un groupe, à 140 BPM en la mineur, sans mélodie, sur huit mesures",
        [this, run, proofPanel, clickButton, written]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            const auto before = depth();
            clickButton(shown->prepareButton(), "Préparer ma base");
            check(frontDoor_->stage() == ui::BaseHost::Stage::tried,
                  "la base est écrite à blanc : « " + frontDoor_->status() + " »");
            check(depth() == before + 1, "une seule entrée d'historique");
            check(frontDoor_->fromProofSounds(), "avec les sons de Proof");
            check(std::abs(state_.tempoAt(0.0) - songBpm) < 1e-9,
                  "le tempo du projet : " + std::to_string(state_.tempoAt(0.0)));
            const auto key = domain::direction::combine(state_.direction()).key;
            check(key.has_value() && key->tonic == 9 && key->mode == domain::generation::Mode::minor,
                  "la tonalité du projet : la mineur");
            std::set<std::string> names;
            for (const auto& track : state_.tracks())
                names.insert(track.name);
            std::string said;
            for (const auto& name : names)
                said += (said.empty() ? "" : ", ") + name;
            const std::set<std::string> allowed{
                "Kick", "Caisse claire", "Clap", "Charley", "Charley ouvert", "Percussion", "808", "Accords"};
            check(std::all_of(names.begin(),
                              names.end(),
                              [&allowed](const auto& name) { return allowed.contains(name); }),
                  "ni mélodie ni voix : " + said);
            check(names.contains("808") && names.contains("Accords") && names.contains("Kick"),
                  "une batterie, une 808, des accords");
            double end = 0.0;
            for (const auto& placement : state_.arrangement())
                end = std::max(end, placement.startBeats + placement.lengthBeats.value_or(16.0));
            check(std::abs(end - 32.0) < 1e-9,
                  "huit mesures sans la structure : " + std::to_string(end / 4.0));
            check(shown->cardTitle() == juce::String::fromUTF8("Ta base · sur ta machine"),
                  "« " + shown->cardTitle().toStdString() + " »");
            note("la carte : « " + shown->cardSentence().toStdString() + " »");
            check(shown->keepButton().isShowing() && shown->refuseButton().isShowing() &&
                      shown->redoButton().isShowing() && shown->listenButton().isShowing(),
                  "« Garder », « Refuser », « Refaire », « Écouter »");
            run->first = written();
            check(run->first != run->before, "la base est dans le projet");
        });

    add("« Refaire » : une autre graine, les mêmes nombres, toujours une seule entrée",
        [this, run, proofPanel, clickButton, written]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            const auto before = depth();
            const auto said = frontDoor_->said();
            clickButton(shown->redoButton(), "Refaire");
            check(frontDoor_->stage() == ui::BaseHost::Stage::tried,
                  "une autre base : « " + frontDoor_->said() + " »");
            check(frontDoor_->seed() == 1, "la graine suivante");
            check(depth() == before, "la première défaite, la seconde écrite : une entrée");
            check(written() != run->first, "une autre base");
            check(std::abs(state_.tempoAt(0.0) - songBpm) < 1e-9, "le même tempo");
            check(numbersOf(said) == numbersOf(frontDoor_->said()),
                  "les mêmes nombres : « " + numbersOf(frontDoor_->said()) + " »");
        });

    add(
        "Ctrl+Z : la base part à l'octet, la carte revient sur ses cases",
        [this] { static_cast<void>(bus_.undo()); },
        [this, run, written]
        { return written() == run->before && frontDoor_->stage() == ui::BaseHost::Stage::card; });

    add("la structure recochée, « Préparer ma base » : les blocs sur les sections du morceau",
        [this, proofPanel, clickButton]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            check(!shown->useButton(3).getToggleState(), "la case est restée décochée");
            clickButton(shown->useButton(3), "la structure");
            check(frontDoor_->uses().structure, "la structure est de nouveau le modèle");
            clickButton(shown->prepareButton(), "Préparer ma base");
            check(frontDoor_->stage() == ui::BaseHost::Stage::tried, "« " + frontDoor_->status() + " »");
            const auto combined = domain::direction::combine(state_.direction());
            const auto grid = domain::direction::onGrid(combined);
            check(grid.size() >= 2, "des sections sur des mesures : " + std::to_string(grid.size()));
            // Every block inside a section, and every section with a block at its start.
            const auto& placed = state_.arrangement();
            const auto inside = [&grid](double start)
            {
                return std::any_of(grid.begin(),
                                   grid.end(),
                                   [start](const auto& section) {
                                       return start > section.fromBeats - 1e-9 &&
                                              start < section.toBeats - 1e-9;
                                   });
            };
            check(!placed.empty() &&
                      std::all_of(placed.begin(),
                                  placed.end(),
                                  [&inside](const auto& placement) { return inside(placement.startBeats); }),
                  "chaque bloc est dans une section");
            std::string bare;
            for (const auto& section : grid)
                if (std::none_of(placed.begin(),
                                 placed.end(),
                                 [&section](const auto& placement)
                                 { return std::abs(placement.startBeats - section.fromBeats) < 1e-9; }))
                    bare += " " + std::string(1, section.label);
            check(bare.empty(), "chaque section commence par un bloc :" + bare);
            note("la carte : « " + shown->cardSentence().toStdString() + " »");
        });

    add("le rendu de la base : le tempo et la tonalité mesurés dans le fichier sont ceux du morceau",
        [this]
        {
            const auto rendered = render("porte-base");
            if (rendered.audio.getNumSamples() == 0)
                return;
            const auto mono = monoOf(rendered.audio);
            const std::array<double, 5> levels{1.0, 0.5, 2.0 / 3.0, 1.5, 2.0};
            const auto tempo = domain::direction::estimateTempo(mono, rendered.sampleRate);
            // The kick of trap and drill (3-3-2) leads the estimator to a
            // neighbouring level of the beat, two thirds or half of it: one of
            // them is taken, said; the kicks heard on the grid of 140 BPM
            // below are what proves the tempo.
            const auto onLevel = std::any_of(
                levels.begin(),
                levels.end(),
                [&tempo](double level) { return std::abs(tempo.bpm - songBpm * level) <= 2.0 * level; });
            check(onLevel,
                  "le tempo mesuré : " + std::to_string(tempo.bpm) + " (140 BPM ou l'un de ses niveaux)");
            const auto peak = rendered.audio.getMagnitude(0, rendered.audio.getNumSamples());
            check(peak > 0.05f && peak < 1.0f,
                  "la base s'entend, sans saturer : " + std::to_string(juce::Decibels::gainToDecibels(peak)) +
                      " dBFS en crête");

            // Every kick written, heard at the sixteenth where it is written
            // at 140 BPM: at another tempo they would drift off the grid. The
            // first of a run only: the next one, a sixteenth later, rises
            // little over the first.
            std::set<int> kicks;
            for (const auto& placement : state_.arrangement())
                if (const auto* pattern = state_.findPattern(placement.patternId); pattern != nullptr)
                    for (const auto& clip : pattern->clips)
                        if (const auto* track = state_.findTrack(clip.trackId);
                            track != nullptr && track->name == "Kick")
                            for (const auto& written : clip.notes)
                            {
                                const auto into = written.startBeats - placement.offsetBeats;
                                if (into < 0.0 ||
                                    into >= placement.lengthBeats.value_or(pattern->lengthBeats))
                                    continue;
                                kicks.insert(
                                    static_cast<int>(std::floor((placement.startBeats + into) * 4.0 + 1e-6)));
                            }
            const auto heard = listen("porte-base-grille", songBpm, 0.1f);
            const std::set<int> onsets(heard.onsets.begin(), heard.onsets.end());
            int checked = 0;
            std::string missed;
            for (const auto step : kicks)
                if (!kicks.contains(step - 1))
                {
                    ++checked;
                    if (!onsets.contains(step))
                        missed += " " + std::to_string(step);
                }
            check(checked >= 32 && missed.empty(),
                  "les kicks sur la grille de 140 BPM : " + std::to_string(checked) +
                      " écoutés, manqués :" + missed);

            // The key from what carries pitches, as the reading takes it
            // (never the drums): the 808 and the chords alone, the drums
            // muted in one entry, undone after.
            std::vector<std::unique_ptr<domain::Command>> mutes;
            for (const auto& track : state_.tracks())
                if (track.name != "808" && track.name != "Accords" && !track.muted)
                    mutes.push_back(std::make_unique<domain::SetTrackMuted>(track.id, true));
            domain::GroupOptions group;
            group.label = "la batterie coupée, pour la tonalité";
            if (!bus_.executeGroup(std::move(mutes), group).ok())
                return check(false, "la batterie se coupe");
            const auto pitched = render("porte-base-tonalite");
            static_cast<void>(bus_.undo());
            const auto key = domain::direction::estimateKey(monoOf(pitched.audio), pitched.sampleRate);
            check(key.key.tonic == 9 && key.key.mode == domain::generation::Mode::minor,
                  "la tonalité mesurée, la 808 et les accords : " + domain::generation::describe(key.key));
        });

    add(
        "« Garder » : la base reste, la carte part ; Ctrl+Z la retire à l'octet",
        [this, proofPanel, clickButton, written, run]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            clickButton(shown->keepButton(), "Garder");
            check(frontDoor_->stage() == ui::BaseHost::Stage::idle, "la carte est partie");
            check(!frontDoor_->pending().has_value(), "rien n'attend");
            check(written() != run->before, "la base reste");
            static_cast<void>(bus_.undo());
        },
        [this, run, written]
        { return written() == run->before && frontDoor_->stage() == ui::BaseHost::Stage::idle; });

    add(
        "la porte « Partir d'un morceau » du panneau : le morceau lu, sa carte ; « Fermer » n'écrit rien",
        [this, proofPanel, clickButton]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            shown->chooseSongForCheck(folder_.getChildFile("morceau-connu.wav"));
            auto* door = shown->actionButton(ui::proof::Action::startFromSong);
            if (door == nullptr)
                return check(false, "la porte « Partir d'un morceau » est là");
            clickButton(*door, "Partir d'un morceau");
            check(frontDoor_->stage() == ui::BaseHost::Stage::reading, "le morceau est en lecture");
        },
        [this] { return frontDoor_->stage() != ui::BaseHost::Stage::reading; },
        180000.0);

    // (G): the key the person knows, from the menu of its button, by the hand. The
    // menu's first level: the keys the reading keeps, or the twenty-four when it keeps none (« une autre… »
    // is a submenu, which the keys of a pass do not open).
    auto keyWanted = std::make_shared<std::string>();
    add(
        "la tonalité : son bouton ouvre le menu des tonalités, par la main",
        [this, proofPanel, keyWanted]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            check(frontDoor_->stage() == ui::BaseHost::Stage::card, "la carte est là");
            auto& other = shown->otherKeyButton();
            check(other.isShowing() && other.getButtonText().isNotEmpty(),
                  "le bouton de la tonalité est à l'écran : « " + other.getButtonText().toStdString() + " »");
            check(!frontDoor_->offer().keyChosen, "rien n'est encore choisi à la main");
            // The box unticked first: the choice is what ticks it, not the reading.
            auto uses = frontDoor_->uses();
            uses.key = false;
            frontDoor_->setUses(uses);
            check(!frontDoor_->uses().key, "la case de la tonalité est décochée d'abord");
            const auto& kept = frontDoor_->offer().keyChoices;
            auto word = domain::generation::describe(
                kept.empty() ? domain::generation::Key{0, domain::generation::Mode::major} : kept.front());
            if (!word.empty() && word.front() >= 'A' && word.front() <= 'Z')
                word.front() = static_cast<char>(word.front() - 'A' + 'a');
            *keyWanted = word;
            parkPointer();
            handClick(other, other.getLocalBounds().getCentre());
        },
        [] { return juce::Component::getCurrentlyModalComponent() != nullptr; });
    // The menu answers once it has closed, a message later: the choice is waited for.
    add(
        "la tonalité gardée par la lecture, choisie au menu",
        [this, keyWanted] { chooseMenuItem(juce::String::fromUTF8(keyWanted->c_str())); },
        [this] { return frontDoor_->offer().keyChosen; },
        3000.0);
    add(
        "la tonalité choisie au menu : celle du morceau, dite « choisie par toi », la case cochée, le "
        "bouton qui offre « une autre… »",
        [this, run, written, keyWanted]
        {
            const auto offer = frontDoor_->offer();
            check(offer.key == *keyWanted + ", choisie par toi", "la carte dit : « " + offer.key + " »");
            check(offer.keyChosen && offer.keyRead && frontDoor_->uses().key,
                  "le choix coche la case de la tonalité");
            check(written() == run->before, "rien n'est écrit par le choix");
        },
        // The card repaints on the session's change message: its button says « une autre… » then.
        [proofPanel]
        {
            auto* shown = proofPanel();
            return shown != nullptr &&
                   shown->otherKeyButton().getButtonText() == juce::String::fromUTF8("une autre…");
        });

    add("« Fermer » : la carte part, rien n'est écrit",
        [this, run, proofPanel, clickButton, written]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            check(frontDoor_->stage() == ui::BaseHost::Stage::card, "la carte est là");
            clickButton(shown->closeButton(), "Fermer");
            check(frontDoor_->stage() == ui::BaseHost::Stage::idle, "la carte est partie");
            check(written() == run->before, "rien n'est écrit");
        });

    add(
        "de nouveau la porte, « Préparer ma base », puis « Refuser » : rien n'est écrit",
        [this, proofPanel, clickButton]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            shown->chooseSongForCheck(folder_.getChildFile("morceau-connu.wav"));
            auto* door = shown->actionButton(ui::proof::Action::startFromSong);
            if (door == nullptr)
                return check(false, "la porte « Partir d'un morceau » est là");
            clickButton(*door, "Partir d'un morceau");
        },
        [this] { return frontDoor_->stage() != ui::BaseHost::Stage::reading; },
        180000.0);

    add("« Refuser » : la base défaite, la carte partie, le projet tel qu'il était",
        [this, run, proofPanel, clickButton, written]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            clickButton(shown->prepareButton(), "Préparer ma base");
            check(frontDoor_->stage() == ui::BaseHost::Stage::tried, "la base est écrite");
            clickButton(shown->refuseButton(), "Refuser");
            check(frontDoor_->stage() == ui::BaseHost::Stage::idle, "la carte est partie");
            check(written() == run->before, "rien n'est resté");
        });

    // The sounds of Proof not beside the program: the card says so, not only the log.
    add(
        "les sons de Proof absents : la porte lit le morceau",
        [this, proofPanel, clickButton]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            frontDoor_->setProofSounds(folder_.getChildFile("sans-sons-de-proof"));
            shown->chooseSongForCheck(folder_.getChildFile("morceau-connu.wav"));
            auto* door = shown->actionButton(ui::proof::Action::startFromSong);
            if (door == nullptr)
                return check(false, "la porte « Partir d'un morceau » est là");
            clickButton(*door, "Partir d'un morceau");
        },
        [this] { return frontDoor_->stage() != ui::BaseHost::Stage::reading; },
        180000.0);

    add("les sons de Proof absents : « Préparer ma base » le dit sur la carte ; « Refuser », rien n'est "
        "resté",
        [this, run, proofPanel, clickButton, written]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof est là");
            clickButton(shown->prepareButton(), "Préparer ma base");
            check(frontDoor_->stage() == ui::BaseHost::Stage::tried, "la base est écrite");
            check(frontDoor_->said().find("manquent") != std::string::npos,
                  "la carte le dit : « " + frontDoor_->said() + " »");
            clickButton(shown->refuseButton(), "Refuser");
            frontDoor_->setProofSounds(juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                                           .getSiblingFile("demo")
                                           .getChildFile("sons")
                                           .getChildFile("batterie"));
            check(written() == run->before, "rien n'est resté");
        });

    // --- every starting drum, heard once --------------------------------------------
    add("les sons de Proof : un par rôle, mesurés et importés",
        [this, run]
        {
            // The library the base takes when the person has none, a sound a
            // role (the first by path), the 808 left out.
            std::map<domain::kit::Role, juce::File> byRole;
            for (const auto& sample : frontDoor_->proofLibrary())
                if (sample.role != domain::kit::Role::bass808 && !byRole.contains(sample.role))
                    byRole[sample.role] = juce::File{juce::String::fromUTF8(sample.path.c_str())};
            for (const auto& [role, file] : byRole)
                if (auto sample = samples_.import(file); sample)
                    run->drums.push_back({role, sample.value(), -1});
            // The shipped kit: a kick, a snare, a clap, two hats, no percussion.
            check(!byRole.empty() && run->drums.size() == byRole.size() &&
                      byRole.contains(domain::kit::Role::kick) && byRole.contains(domain::kit::Role::snare),
                  "un son de Proof par rôle de batterie, le kick et la caisse claire compris : " +
                      std::to_string(run->drums.size()) + " sur " + std::to_string(byRole.size()));
        });

    for (std::size_t index = 0; index < domain::base::startingDrums().size(); ++index)
    {
        const auto& drums = domain::base::startingDrums()[index];
        add("la batterie de départ « " + std::string{drums.name} + " » (" +
                std::string{domain::base::nameOf(drums.family)} + ") : son niveau, sa durée, ses coups",
            [this, run, index, written]
            {
                const auto& pattern = domain::base::startingDrums()[index];
                const auto bpm = std::round((pattern.fromBpm + pattern.toBpm) / 2.0);
                const auto candidates = domain::base::drumsFor(bpm);
                const auto found = std::find(candidates.begin(), candidates.end(), &pattern);
                if (found == candidates.end())
                    return check(false, "elle est proposée à " + std::to_string(bpm) + " BPM");

                domain::base::Request request;
                request.reading.name = "batterie.wav";
                request.reading.digest = std::string(64, '0');
                request.reading.bpm = bpm;
                request.reading.key = domain::generation::Key{9, domain::generation::Mode::minor};
                request.uses.sound = false;
                request.uses.structure = false;
                request.direction = state_.direction();
                request.kit = run->drums;
                request.seed = static_cast<std::uint64_t>(found - candidates.begin());
                auto base =
                    domain::base::prepare(request, {}, "aucun", [] { return domain::Ulid::generate(); });
                check(base.plan.drums == &pattern, "la graine la choisit");
                domain::GroupOptions group;
                group.label = "la batterie de départ";
                if (!bus_.executeGroup(std::move(base.commands), group).ok())
                    return check(false, "elle s'écrit");
                // The drums alone: the 808 plays with every kick, on a synth.
                for (const auto& track : state_.tracks())
                    if (track.name == "808")
                        static_cast<void>(
                            bus_.execute(std::make_unique<domain::SetTrackMuted>(track.id, true)));

                // Heard as the song plays, whatever mode a step before left.
                if (state_.transport().mode != domain::PlayMode::song)
                    static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetMode>(
                        domain::PlayMode::song, domain::PatternId{})));

                const auto name = "porte-batterie-" + std::to_string(index);
                const auto heard = listen(name, bpm, 0.25f);
                const auto expected = 32.0 * 60.0 / bpm;
                check(heard.seconds >= expected - 0.05 && heard.seconds <= expected + 4.0,
                      "huit mesures : " + std::to_string(heard.seconds) + " s pour " +
                          std::to_string(expected));

                // Where the rows strike, in sixteenths, over the two blocks.
                std::set<int> struck;
                std::set<int> kicks;
                for (const auto row :
                     {pattern.kick, pattern.snare, pattern.hat, pattern.openHat, pattern.percussion})
                    for (const auto& hit : domain::base::hitsOf(row, pattern.swing, 4))
                        for (int block = 0; block < 2; ++block)
                        {
                            const auto step =
                                static_cast<int>(std::floor(hit.beat * 4.0 + 1e-6)) + block * 64;
                            struck.insert(step);
                            if (row == pattern.kick)
                                kicks.insert(step);
                        }
                const std::set<int> onsets(heard.onsets.begin(), heard.onsets.end());
                std::string strays;
                for (const auto onset : onsets)
                    if (!struck.contains(onset))
                        strays += " " + std::to_string(onset);
                check(strays.empty(), "aucune attaque où rien n'est écrit :" + strays);
                std::string missed;
                for (const auto kick : kicks)
                    if (!onsets.contains(kick))
                        missed += " " + std::to_string(kick);
                check(missed.empty(), "chaque kick s'entend :" + missed);

                juce::AudioFormatManager formats;
                formats.registerBasicFormats();
                std::unique_ptr<juce::AudioFormatReader> reader{
                    formats.createReaderFor(folder_.getChildFile(name + ".wav"))};
                if (reader != nullptr)
                {
                    juce::AudioBuffer<float> audio{static_cast<int>(reader->numChannels),
                                                   static_cast<int>(reader->lengthInSamples)};
                    reader->read(&audio, 0, audio.getNumSamples(), 0, true, true);
                    const auto peakDb =
                        juce::Decibels::gainToDecibels(audio.getMagnitude(0, audio.getNumSamples()));
                    check(peakDb > -24.0f && peakDb < 0.0f,
                          "le niveau : " + std::to_string(peakDb) + " dBFS en crête");
                }
                static_cast<void>(bus_.undo()); // the 808 muted
                static_cast<void>(bus_.undo()); // the drums
                check(written() == run->before, "retirée à l'octet");
            });
    }

    add("la porte d'entrée laisse le projet comme elle l'a trouvé, son historique vide",
        [this, run, written]
        {
            if (state_.transport().playing)
                static_cast<void>(bus_.execute(std::make_unique<domain::TransportStop>()));
            // A step fallen short leaves neither its card nor its entries to
            // the steps after: they would read a stage this run left.
            if (frontDoor_->stage() == ui::BaseHost::Stage::tried)
                static_cast<void>(frontDoor_->refuse());
            else
                frontDoor_->close();
            while (depth() > run->depth && bus_.undo())
            {
            }
            settle();
            check(written() == run->before, "le projet est celui du début");
            bus_.clearHistory();
            for (const auto& folder : run->folders)
                samples_.addFolder(folder);
        });
}

} // namespace daw::app
