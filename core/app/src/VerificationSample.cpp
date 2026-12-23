// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "SampleWindow.h"
#include "Verification.h"
#include "daw/domain/commands/DirectionCommands.h"
#include "daw/domain/commands/LaneCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/kit/Choice.h"
#include "daw/domain/kit/Features.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/ChannelRackPanel.h"
#include "daw/ui/panels/CopilotPanel.h"
#include "daw/ui/panels/SamplePanel.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace daw::app
{

namespace
{

using domain::sample::SampleEdit;

// D3 twelve cents sharp: « ré + 12 cents », two semitones and twelve cents above C.
constexpr double sharpD = 146.832 * 1.006956;
constexpr double toneSeconds = 1.5;

struct SampleRun
{
    domain::TrackId track{};
    domain::AudioClipId clip{};
    domain::LaneId lane{};
    std::string before;   // the project before the run, written
    std::size_t depth{0}; // the history before the run
};

// A decaying sine, as an 808 rings: a pitch YIN cannot miss.
void writeTone(const juce::File& file)
{
    constexpr double rate = 48000.0;
    juce::AudioBuffer<float> tone{1, static_cast<int>(toneSeconds * rate)};
    for (int index = 0; index < tone.getNumSamples(); ++index)
    {
        const auto seconds = static_cast<double>(index) / rate;
        tone.setSample(
            0,
            index,
            static_cast<float>(0.5 * std::exp(-seconds / 0.8) *
                               std::sin(2.0 * juce::MathConstants<double>::pi * sharpD * seconds)));
    }
    static_cast<void>(file.deleteFile());
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(
        stream,
        juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(1).withBitsPerSample(24));
    if (writer != nullptr)
        static_cast<void>(writer->writeFromAudioSampleBuffer(tone, 0, tone.getNumSamples()));
}

// What a file heard by the audition is: its pitch, and how long it lasts.
struct Heard
{
    domain::kit::Features features;
    double seconds{0.0};
};

std::optional<Heard> hear(const juce::File& file)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader{formats.createReaderFor(file)};
    if (reader == nullptr || reader->lengthInSamples <= 0)
        return std::nullopt;
    const auto count = static_cast<int>(reader->lengthInSamples);
    juce::AudioBuffer<float> buffer{1, count};
    if (!reader->read(&buffer, 0, count, 0, true, false))
        return std::nullopt;
    return Heard{domain::kit::measure(buffer.getReadPointer(0),
                                      buffer.getReadPointer(0),
                                      static_cast<std::size_t>(count),
                                      reader->sampleRate),
                 static_cast<double>(count) / reader->sampleRate};
}

} // namespace

// The page of a sample, played by the hand through its window: opened
// by a double-click on a sampler channel's name in the rack and on an audio clip in the canvas, one
// window per sample; its four handles, each written when let go; reverse, normalize; the pitch by the
// wheel, Ctrl + wheel and a double-click; the stretch and its mode; the channel's volume and pan;
// « Accorder en do », heard before and after, the file after measured in C, kept or refused; Ctrl+Z
// typed in the page; Escape; a page gone with its sample. The project is given back to the byte.
void Verification::addSampleSteps()
{
    auto run = std::make_shared<SampleRun>();
    const auto written = [this] { return domain::json::write(state_.toValue()); };
    const auto trackPage = [this, run]() -> ui::SamplePanel*
    { return sampleWindows_ != nullptr ? sampleWindows_->panel({run->track, {}}) : nullptr; };
    const auto clipPage = [this, run]() -> ui::SamplePanel*
    { return sampleWindows_ != nullptr ? sampleWindows_->panel({{}, run->clip}) : nullptr; };
    const auto edit = [this, run]() -> std::optional<SampleEdit>
    {
        const auto* track = state_.findTrack(run->track);
        return track != nullptr && track->sample.has_value() ? track->sample->edit : std::nullopt;
    };
    const auto rack = [this]
    {
        view_.showPage("channel_rack", true);
        return dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
    };
    const auto rowOf = [this](domain::TrackId id)
    {
        const auto& tracks = state_.tracks();
        const auto found = std::find_if(
            tracks.begin(), tracks.end(), [id](const domain::Track& track) { return track.id == id; });
        return found == tracks.end() ? -1 : static_cast<int>(found - tracks.begin());
    };
    // A button of the page by its identifier, clicked by the hand.
    const auto press = [this, trackPage](std::string_view id)
    {
        auto* page = trackPage();
        auto* control = page != nullptr ? page->control(id) : nullptr;
        check(control != nullptr && control->isShowing(), "« " + std::string{id} + " » est à l'écran");
        if (control != nullptr)
            handClick(*control, control->getLocalBounds().getCentre());
        settle();
    };
    // A handle of the waveform dragged by a share of its width.
    const auto drag = [this, trackPage](std::string_view which, double share)
    {
        auto* page = trackPage();
        if (page == nullptr)
            return check(false, "la page du sample");
        auto& wave = page->wave();
        const auto from = page->handle(which);
        const auto to = from + juce::Point<int>{static_cast<int>(std::lround(share * wave.getWidth())), 0};
        handDrag(wave, from, to);
        settle();
    };
    const auto undoTo = [this](std::size_t depth)
    {
        while (bus_.undoDepth() > depth && bus_.undo().ok())
        {
        }
        settle();
    };
    const auto ctrlZ = juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0};

    add(
        "Sample : un canal sampler « Verif 808 », un double-clic sur son nom au rack ouvre sa page",
        [this, run, written, rack, rowOf]
        {
            if (sampleWindows_ == nullptr)
                return check(false, "les pages des samples");
            const auto file = folder_.getChildFile("Verif 808.wav");
            writeTone(file);
            const auto sample = samples_.import(file);
            check(sample.ok(), "le sample entre dans le projet");
            if (!sample.ok())
                return;
            run->before = written();
            run->depth = depth();
            run->track = domain::TrackId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddTrack>(
                run->track, "Verif 808", 0.0, domain::TrackId::generate()));
            commands.push_back(std::make_unique<domain::SetTrackSample>(run->track, sample.value()));
            domain::GroupOptions group;
            group.label = "sample : un canal sampler";
            check(bus_.executeGroup(std::move(commands), group).ok(), "un canal sampler");
            settle();
            auto* view = rack();
            if (view == nullptr || !view->frameChannel(run->track))
                return check(false, "le canal est dans le rack");
            settle();
            handDoubleClick(
                *view, view->partBounds(rowOf(run->track), ui::ChannelRackPanel::Part::name).getCentre());
        },
        [trackPage] { return trackPage() != nullptr && trackPage()->isShowing(); });

    add("Sample : sa page dans le cadre de Proof, à son nom, avec le volume et le panoramique du canal",
        [this, run, trackPage]
        {
            // The double-click already said its failure: a rename it opened instead holds every click, it
            // goes; the page opened by the code, for the steps after.
            check(juce::Component::getCurrentlyModalComponent() == nullptr, "le canal n'est pas renommé");
            if (auto* modal = juce::Component::getCurrentlyModalComponent(); modal != nullptr)
            {
                modal->exitModalState(0);
                settle();
            }
            if (trackPage() == nullptr)
            {
                note("la page ouverte par le code, le double-clic ne l'ayant pas fait");
                samples_.openPage({run->track, {}});
                settle();
            }
            auto* window = sampleWindows_->window({run->track, {}});
            check(window != nullptr && window->getName().contains("Verif 808"),
                  "le titre : « " + (window != nullptr ? window->getName().toStdString() : std::string{}) +
                      " »");
            check(state_.findTrack(run->track)->name == "Verif 808", "son nom est le même");
            // The window resized by itself, as by its border, stays where it is; it
            // went back to the centre of the screen at each change.
            if (window != nullptr)
            {
                const auto before = window->getBounds();
                window->setSize(before.getWidth() + 40, before.getHeight() + 30);
                settle();
                check(window->getPosition() == before.getPosition(),
                      "agrandie, la page reste où elle est : (" + std::to_string(window->getX()) + ", " +
                          std::to_string(window->getY()) + ") pour (" + std::to_string(before.getX()) + ", " +
                          std::to_string(before.getY()) + ")");
                window->setSize(before.getWidth(), before.getHeight());
                settle();
            }
            const auto* page = trackPage();
            check(page != nullptr && page->control("volume") != nullptr &&
                      page->control("volume")->isShowing(),
                  "le volume et le panoramique du canal sont sur sa page");
        });

    add("Sample : la poignée du début tirée, écrite au lâcher en une entrée ; Ctrl+Z dans la page",
        [this, run, drag, edit, trackPage, ctrlZ]
        {
            drag("start", 0.2);
            const auto now = edit();
            check(now.has_value() && std::abs(now->startSeconds - 0.2 * toneSeconds) < 0.02,
                  "le début à " + std::to_string(now.has_value() ? now->startSeconds : -1.0) + " s");
            check(depth() == run->depth + 2, "une entrée");
            if (auto* page = trackPage(); page != nullptr)
                page->grabKeyboardFocus();
            static_cast<void>(handKey(ctrlZ));
            settle();
            check(!edit().has_value() && depth() == run->depth + 1,
                  "Ctrl+Z tapé dans la page rend le sample sans retouche");
        });

    add("Sample : la fin tirée à gauche ; tirée jusqu'au bout du fichier, plus de retouche",
        [this, run, drag, edit, undoTo]
        {
            drag("end", -0.3);
            auto now = edit();
            check(now.has_value() && std::abs(now->endSeconds - 0.7 * toneSeconds) < 0.02,
                  "la fin à " + std::to_string(now.has_value() ? now->endSeconds : -1.0) + " s");
            drag("end", 0.5);
            now = edit();
            check(!now.has_value(), "au bout du fichier, le sample redevient sans retouche");
            check(depth() == run->depth + 3, "une entrée par geste");
            undoTo(run->depth + 1);
        });

    add("Sample : les fondus, par les poignées du haut ; « Inverser » met le fondu d'entrée à droite ; "
        "« Normaliser »",
        [this, run, drag, edit, press, trackPage, undoTo]
        {
            drag("fadeIn", 0.1);
            drag("fadeOut", -0.1);
            auto now = edit();
            check(now.has_value() && std::abs(now->fadeInSeconds - 0.1 * toneSeconds) < 0.02 &&
                      std::abs(now->fadeOutSeconds - 0.1 * toneSeconds) < 0.02,
                  "deux fondus de " + std::to_string(now.has_value() ? now->fadeInSeconds : -1.0) + " et " +
                      std::to_string(now.has_value() ? now->fadeOutSeconds : -1.0) + " s");
            press("reverse");
            now = edit();
            const auto* page = trackPage();
            check(now.has_value() && now->reverse, "inversé");
            check(page != nullptr && page->handle("fadeIn").x > page->wave().getWidth() / 2,
                  "le fondu d'entrée est à droite, où le fichier finit");
            press("normalize");
            now = edit();
            check(now.has_value() && now->normalize, "normalisé");
            check(depth() == run->depth + 5, "une entrée par geste");
            undoTo(run->depth + 1);
            check(!edit().has_value(), "Ctrl+Z, quatre fois : sans retouche");
        });

    add("Sample : la hauteur, la molette sur les demi-tons, Ctrl + molette d'une octave, un double-clic à 0 "
        "; "
        "les cents",
        [this, run, edit, trackPage, undoTo]
        {
            auto* page = trackPage();
            auto* semitones = page != nullptr ? page->control("semitones") : nullptr;
            auto* cents = page != nullptr ? page->control("cents") : nullptr;
            if (semitones == nullptr || cents == nullptr)
                return check(false, "les demi-tons et les cents");
            const auto pitch = [edit] { return edit().has_value() ? edit()->pitchCents : 0.0; };
            wheel(*semitones, semitones->getLocalBounds().getCentre(), 0.25f);
            settle();
            check(pitch() == 100.0, "un cran : +1 demi-ton (" + std::to_string(pitch()) + ")");
            wheel(*semitones, semitones->getLocalBounds().getCentre(), 0.25f, false, true);
            settle();
            check(pitch() == 1300.0, "Ctrl + un cran : une octave de plus (" + std::to_string(pitch()) + ")");
            wheel(*cents, cents->getLocalBounds().getCentre(), -0.25f);
            settle();
            check(pitch() == 1299.0, "un cran sur les cents : −1 (" + std::to_string(pitch()) + ")");
            handDoubleClick(*semitones, semitones->getLocalBounds().getCentre());
            settle();
            check(pitch() == -1.0,
                  "un double-clic remet les demi-tons à 0 (" + std::to_string(pitch()) + ")");
            handDoubleClick(*cents, cents->getLocalBounds().getCentre());
            settle();
            check(!edit().has_value(), "et les cents : sans retouche");
            undoTo(run->depth + 1);
        });

    add("Sample : l'étirement « Au tempo », « Rapport » et la molette sur sa valeur, « Aucun » ; le mode",
        [this, run, edit, press, trackPage, undoTo]
        {
            press("stretch.tempo");
            auto now = edit();
            check(now.has_value() && now->stretch == SampleEdit::Stretch::tempo,
                  "au tempo, de " + std::to_string(now.has_value() ? now->sampleBpm : 0.0) + " BPM");
            auto* page = trackPage();
            auto* value = page != nullptr ? page->control("stretch.value") : nullptr;
            check(value != nullptr && value->isShowing(), "sa valeur est à l'écran");
            press("stretch.ratio");
            if (value != nullptr)
                wheel(*value, value->getLocalBounds().getCentre(), 0.25f);
            settle();
            now = edit();
            check(now.has_value() && now->stretch == SampleEdit::Stretch::ratio && now->ratio > 1.0,
                  "un rapport de " + std::to_string(now.has_value() ? now->ratio : 0.0));
            press("mode.stretch");
            now = edit();
            check(now.has_value() && !now->resample, "« Étirer » garde la hauteur");
            press("mode.resample");
            check(edit().has_value() && edit()->resample, "« Rééchantillonner »");
            press("stretch.none");
            check(!edit().has_value(), "« Aucun » : sans retouche, le rapport oublié");
            check(value != nullptr && !value->isVisible(), "sa valeur est partie");
            undoTo(run->depth + 1);
        });

    add("Sample : le volume du canal tiré, une entrée ; un double-clic le remet à 0 dB ; le panoramique",
        [this, run, trackPage, undoTo]
        {
            auto* page = trackPage();
            auto* volume = page != nullptr ? page->control("volume") : nullptr;
            auto* pan = page != nullptr ? page->control("pan") : nullptr;
            if (volume == nullptr || pan == nullptr)
                return check(false, "le volume et le panoramique");
            const auto track = [this, run] { return state_.findTrack(run->track); };
            const auto centre = volume->getLocalBounds().getCentre();
            handDrag(*volume, centre, centre - juce::Point<int>{volume->getWidth() / 4, 0});
            settle();
            check(track()->volumeDb < 0.0, "plus bas : " + std::to_string(track()->volumeDb) + " dB");
            check(depth() == run->depth + 2, "une entrée pour le geste");
            handDoubleClick(*volume, centre);
            settle();
            check(track()->volumeDb == 0.0, "un double-clic : 0 dB");
            const auto middle = pan->getLocalBounds().getCentre();
            handDrag(*pan, middle, middle + juce::Point<int>{pan->getWidth() / 4, 0});
            settle();
            check(track()->pan > 0.0, "à droite : " + std::to_string(track()->pan));
            undoTo(run->depth + 1);
            check(track()->volumeDb == 0.0 && track()->pan == 0.0, "Ctrl+Z rend le canal");
        });

    add("Sample : « Accorder en do » mesure « ré + 12 cents » et propose « −2 demi-tons −12 cents pour do » "
        "; "
        "rien n'est écrit",
        [this, run, press, trackPage, written]
        {
            const auto before = written();
            press("tune");
            const auto* page = trackPage();
            const auto& tuning = page != nullptr ? page->tuning() : std::optional<ui::SampleTuning>{};
            check(tuning.has_value() && tuning->measured == "r\xC3\xA9 + 12 cents",
                  "mesuré : « " + (tuning.has_value() ? tuning->measured : std::string{}) + " »");
            check(tuning.has_value() && tuning->said == "\xE2\x88\x92"
                                                        "2 demi-tons \xE2\x88\x92"
                                                        "12 cents pour do",
                  "proposé : « " + (tuning.has_value() ? tuning->said : std::string{}) + " »");
            check(page != nullptr && page->control("keep")->isShowing() &&
                      page->control("after")->isShowing(),
                  "« Avant », « Après », « Garder », « Refuser » à l'écran");
            check(written() == before && depth() == run->depth + 1, "rien n'est écrit");
        });

    add("Sample : « ▶ Avant » fait entendre le sample, « ▶ Après » la proposition, entendue en do",
        [this, press]
        {
            press("before");
            const auto first = samples_.auditioned();
            check(first.existsAsFile() && first.getFileName().contains("-") == false,
                  "avant : le fichier même, « " + first.getFileName().toStdString() + " »");
            press("after");
            const auto second = samples_.auditioned();
            check(second.existsAsFile() && second != first,
                  "après : un son rendu, « " + second.getFileName().toStdString() + " »");
            const auto heard = hear(second);
            check(heard.has_value() && heard->features.pitched && heard->features.pitchClass == 0 &&
                      std::abs(heard->features.cents) < 3.0,
                  "le fichier d'après est en " +
                      (heard.has_value() ? domain::kit::noteName(heard->features.pitchClass) + " " +
                                               std::to_string(heard->features.cents) + " cents"
                                         : std::string{"?"}));
            check(heard.has_value() &&
                      std::abs(heard->seconds - toneSeconds * std::pow(2.0, 212.0 / 1200.0)) < 0.01,
                  "rééchantillonné, il dure " + std::to_string(heard.has_value() ? heard->seconds : 0.0) +
                      " s");
            samples_.stopAudition();
        });

    add("Sample : « Refuser » n'écrit rien ; accordé de nouveau, « Garder » : une entrée, −212 cents ; "
        "Ctrl+Z",
        [this, run, press, edit, trackPage, written, undoTo]
        {
            const auto before = written();
            press("refuse");
            const auto* page = trackPage();
            check(page != nullptr && !page->tuning().has_value() && !page->control("keep")->isVisible(),
                  "la proposition est partie");
            check(written() == before && depth() == run->depth + 1, "rien n'est écrit");
            press("tune");
            press("keep");
            const auto now = edit();
            check(now.has_value() && std::abs(now->pitchCents + 212.0) < 0.5,
                  "gardé : " + std::to_string(now.has_value() ? now->pitchCents : 0.0) + " cents");
            check(depth() == run->depth + 2, "une entrée");
            check(page != nullptr && page->said().startsWith(juce::String::fromUTF8("Gardé")),
                  "la page dit « " + (page != nullptr ? page->said().toStdString() : std::string{}) + " »");
            undoTo(run->depth + 1);
            check(written() == before, "Ctrl+Z : le projet à l'octet");
        });

    // Reversed: the engine renders it for the channel, off the message thread, and the page
    // hears that render once it is written.
    add(
        "Sample : inversé, le moteur le rend à côté",
        [this, run]
        {
            domain::sample::SampleEdit reversed;
            reversed.reverse = true;
            check(bus_.execute(std::make_unique<domain::EditSample>(run->track, reversed)).ok(), "inversé");
            settle();
        },
        [this, trackPage]
        {
            const auto* page = trackPage();
            const auto* sample = page != nullptr ? page->sample() : nullptr;
            return sample != nullptr && samples_.engineRenderOf(*sample, state_.tempoAt(0.0)) != juce::File{};
        },
        15000.0);

    add("Sample : « ▶ Écouter » fait entendre ce que la page joue, le rendu du moteur, pas un second",
        [this, press, trackPage]
        {
            press("listen");
            const auto* page = trackPage();
            const auto* sample = page != nullptr ? page->sample() : nullptr;
            check(sample != nullptr &&
                      samples_.auditioned() == samples_.playedFileOf(*sample, state_.tempoAt(0.0)),
                  "« " + samples_.auditioned().getFileName().toStdString() + " »");
            check(samples_.auditioned().getParentDirectory().getFileName() == "samples",
                  "rendu par le moteur, dans « " +
                      samples_.auditioned().getParentDirectory().getFileName().toStdString() + " »");
            samples_.stopAudition();
            static_cast<void>(bus_.undo());
            settle();
        });

    // Last of the channel's page: a second double-click brings it back rather than closing it or
    // opening another.
    add("Sample : un second double-clic sur le nom au rack la ramène, sans une autre",
        [this, run, rack, rowOf, trackPage]
        {
            auto* view = rack();
            if (view == nullptr)
                return check(false, "le rack");
            const auto spot =
                view->partBounds(rowOf(run->track), ui::ChannelRackPanel::Part::name).getCentre();
            sampleWindows_->stepAside(view->localPointToGlobal(spot));
            settle();
            handDoubleClick(*view, spot);
            settle();
            check(sampleWindows_->count() == 1 && trackPage() != nullptr && trackPage()->isShowing(),
                  "une seule page pour ce sample, à l'écran");
        });

    // F1 in the page: its own gestures, never played in earlier versions.
    add("Sample : F1 dans sa page montre ses gestes ; F1 de nouveau les referme",
        [this, run, trackPage]
        {
            auto* window = sampleWindows_->window({run->track, {}});
            if (window == nullptr || trackPage() == nullptr)
                return check(false, "la page du sample");
            window->toFront(true);
            trackPage()->grabKeyboardFocus();
            check(!showsSheet(*window), "aucune feuille avant F1");
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::F1Key}));
            settle();
            check(showsSheet(*window), "F1 : la feuille de la page du sample");
            check(!view_.showsGestures(view_.frontPage()), "pas une feuille de la fenêtre de Proof");
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::F1Key}));
            settle();
            check(!showsSheet(*window), "F1 de nouveau : plus de feuille");
        });

    add(
        "Sample : un clip audio du même sample ; un double-clic sur sa forme dans la toile ouvre sa page",
        [this, run, written, trackPage]
        {
            // A page closes later than the step that closes it: the second double-click is judged here.
            check(trackPage() != nullptr && sampleWindows_->count() == 1,
                  "la page du canal est restée après le second double-clic");
            const auto* track = state_.findTrack(run->track);
            if (track == nullptr || !track->sample.has_value())
                return check(false, "le canal sampler");
            run->lane = domain::LaneId::generate();
            run->clip = domain::AudioClipId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(
                std::make_unique<domain::CreateLane>(run->lane, "Verif clip", state_.lanes().size()));
            commands.push_back(
                std::make_unique<domain::PlaceAudio>(run->clip, run->track, *track->sample, 64.0, run->lane));
            domain::GroupOptions group;
            group.label = "sample : un clip";
            check(bus_.executeGroup(std::move(commands), group).ok(), "un clip au temps 64");
            view_.showPage("canvas", true);
            settle();
            auto* view = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            const auto index = state_.laneIndex(run->lane);
            if (view == nullptr || !index)
                return check(false, "la toile et la ligne du clip");
            const auto line = static_cast<int>(index.value());
            static_cast<void>(playlistBeat(line, 65.0));
            const auto spot = playlistBeat(line, 64.5);
            sampleWindows_->stepAside(view->localPointToGlobal(spot));
            settle();
            handDoubleClick(*view, spot);
        },
        [clipPage] { return clipPage() != nullptr && clipPage()->isShowing(); });

    add("Sample : la page du clip, sans canal ; « Inverser » ne touche que le clip",
        [this, run, clipPage, edit, undoTo]
        {
            if (clipPage() == nullptr)
            {
                note("la page du clip ouverte par le code, le double-clic ne l'ayant pas fait");
                samples_.openPage({{}, run->clip});
                settle();
            }
            auto* page = clipPage();
            if (page == nullptr)
                return check(false, "la page du clip");
            check(sampleWindows_->count() == 2, "deux pages, une par sample");
            check(page->control("volume") != nullptr && !page->control("volume")->isVisible(),
                  "un clip n'a pas de volume de canal sur sa page");
            const auto at = depth();
            auto* reverse = page->control("reverse");
            handClick(*reverse, reverse->getLocalBounds().getCentre());
            settle();
            const auto* clip = state_.findAudioClip(run->clip);
            check(clip != nullptr && clip->sample.edit.has_value() && clip->sample.edit->reverse,
                  "le clip est inversé");
            check(!edit().has_value(), "le sample du canal n'a pas bougé");
            check(depth() == at + 1, "une entrée");
            undoTo(at);
        });

    add(
        "Sample : Échap ferme la page du clip",
        [this, clipPage]
        {
            if (auto* page = clipPage(); page != nullptr)
            {
                page->grabKeyboardFocus();
                static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
            }
        },
        [this, clipPage] { return clipPage() == nullptr && sampleWindows_->count() == 1; });

    add(
        "Sample : un Ctrl+Z qui retire le canal ferme sa page ; le projet à l'octet",
        [this, run, undoTo]
        {
            static_cast<void>(bus_.undo()); // the clip and its line
            undoTo(run->depth);
        },
        [this, trackPage] { return trackPage() == nullptr && sampleWindows_->count() == 0; });

    add("Sample : rien ne reste",
        [this, run, written]
        {
            check(written() == run->before && depth() == run->depth, "le projet et l'historique d'avant");
            view_.showPage("canvas", true);
            settle();
        });
}

// « Accorder en do » in the Proof panel: the first door on a
// sampler channel whose sample has a clear pitch; its card says what was measured and proposed, heard
// before and after; « Refuser » writes nothing, « Garder » one entry.
void Verification::addSampleProofSteps()
{
    auto run = std::make_shared<SampleRun>();
    const auto proofPanel = [this] { return dynamic_cast<ui::CopilotPanel*>(panel("copilot")); };
    const auto written = [this] { return domain::json::write(state_.toValue()); };
    const auto pitch = [this, run]
    {
        const auto* track = state_.findTrack(run->track);
        return track != nullptr && track->sample.has_value() && track->sample->edit.has_value()
                   ? track->sample->edit->pitchCents
                   : 0.0;
    };
    const auto chooseChannel = [this, run]
    {
        static_cast<void>(view_.showPage("channel_rack", true));
        auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
        const auto& tracks = state_.tracks();
        const auto found = std::find_if(tracks.begin(),
                                        tracks.end(),
                                        [run](const domain::Track& track) { return track.id == run->track; });
        if (rack == nullptr || found == tracks.end() || !rack->frameChannel(run->track))
            return check(false, "le rack et le canal");
        settle();
        // On its M: a click on the row that writes, taken back after.
        const auto before = depth();
        handClick(*rack,
                  rack->partBounds(static_cast<int>(found - tracks.begin()), ui::ChannelRackPanel::Part::mute)
                      .getCentre());
        settle();
        while (depth() > before && bus_.undo().ok())
        {
        }
        static_cast<void>(view_.showPage("copilot", true));
        settle();
    };
    const auto pressTune = [this, proofPanel]
    {
        auto* shown = proofPanel();
        auto* door = shown != nullptr ? shown->actionButton(ui::proof::Action::tune) : nullptr;
        check(door != nullptr && door->isShowing(), "« Accorder en do » est à l'écran");
        if (door != nullptr)
            handClick(*door, door->getLocalBounds().getCentre());
        settle();
    };
    const auto pressButton = [this](juce::Button& button, const std::string& what)
    {
        check(button.isShowing(), "« " + what + " » est à l'écran");
        handClick(button, button.getLocalBounds().getCentre());
        settle();
    };

    add("un canal sampler accordé en ré, choisi au rack : « Accorder en do » est la première porte",
        [this, run, written, proofPanel, chooseChannel]
        {
            const auto file = folder_.getChildFile("Proof 808.wav");
            writeTone(file);
            const auto sample = samples_.import(file);
            check(sample.ok(), "le sample entre dans le projet");
            if (!sample.ok())
                return;
            run->before = written();
            run->depth = depth();
            run->track = domain::TrackId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddTrack>(
                run->track, "Proof 808", 0.0, domain::TrackId::generate()));
            commands.push_back(std::make_unique<domain::SetTrackSample>(run->track, sample.value()));
            domain::GroupOptions group;
            group.label = "un canal sampler";
            check(bus_.executeGroup(std::move(commands), group).ok(), "un canal sampler");
            settle();
            chooseChannel();
            auto* shown = proofPanel();
            check(shown != nullptr && shown->headline().title == "Canal « Proof 808 »",
                  "« " + (shown != nullptr ? shown->headline().title : std::string{}) + " »");
            check(shown != nullptr && !shown->actionsShown().empty() &&
                      shown->actionsShown().front() == ui::proof::Action::tune,
                  "« Accorder en do » en tête");
        });

    add("sa carte : « ré + 12 cents : −2 demi-tons −12 cents pour do. » ; « Avant », « Après » ; rien n'est "
        "écrit",
        [this, run, proofPanel, pressTune, pressButton]
        {
            pressTune();
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof");
            const auto sentence = shown->cardSentence().toStdString();
            check(sentence == "r\xC3\xA9 + 12 cents : \xE2\x88\x92"
                              "2 demi-tons \xE2\x88\x92"
                              "12 cents pour do.",
                  "« " + sentence + " »");
            pressButton(shown->beforeButton(), "Avant");
            const auto first = samples_.auditioned();
            pressButton(shown->afterButton(), "Après");
            const auto second = samples_.auditioned();
            const auto heard = hear(second);
            check(first.existsAsFile() && second.existsAsFile() && first != second, "l'un, puis l'autre");
            check(heard.has_value() && heard->features.pitchClass == 0 &&
                      std::abs(heard->features.cents) < 3.0,
                  "« Après » est entendu en do");
            samples_.stopAudition();
            check(depth() == run->depth + 1, "rien n'est écrit");
        });

    add("« Refuser » : la carte part, rien n'est écrit ; « Accorder en do », « Garder » : une entrée ; "
        "Ctrl+Z",
        [this, run, proofPanel, pressTune, pressButton, pitch, written]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof");
            const auto before = written();
            pressButton(shown->refuseButton(), "Refuser");
            check(!shown->keepButton().isShowing() && written() == before, "rien n'est écrit");
            pressTune();
            pressButton(shown->keepButton(), "Garder");
            check(std::abs(pitch() + 212.0) < 0.5, "gardé : " + std::to_string(pitch()) + " cents");
            check(depth() == run->depth + 2, "une entrée");
            static_cast<void>(bus_.undo());
            settle();
            check(written() == before, "Ctrl+Z : le projet à l'octet");
        });

    add("la Direction en la : « en la » sur la carte, entendu en la, « Garder » : une entrée ; « en do » "
        "revient ; Ctrl+Z",
        [this, run, proofPanel, pressTune, pressButton, pitch, written]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof");
            const auto before = written();
            const auto depthBefore = depth();
            domain::direction::Direction direction = state_.direction();
            direction.corrections.key = domain::generation::Key{9, domain::generation::Mode::minor};
            check(bus_.execute(std::make_unique<domain::SetDirection>(direction)).ok(),
                  "la tonalité est posée");
            settle();
            pressTune();
            pressButton(shown->tuneTonicButton(), "en la");
            check(shown->cardTitle().startsWith(juce::String::fromUTF8("Accorder en la")),
                  "« " + shown->cardTitle().toStdString() + " »");
            check(shown->tuneTonicButton().getButtonText() == "en do", "« en do » pour revenir");
            pressButton(shown->afterButton(), "Après");
            const auto heard = hear(samples_.auditioned());
            samples_.stopAudition();
            check(heard.has_value() && heard->features.pitchClass == 9 &&
                      std::abs(heard->features.cents) < 3.0,
                  "« Après » est entendu en la");
            pressButton(shown->tuneTonicButton(), "en do");
            check(shown->cardTitle().startsWith(juce::String::fromUTF8("Accorder en do")),
                  "de nouveau en do");
            pressButton(shown->tuneTonicButton(), "en la");
            pressButton(shown->keepButton(), "Garder");
            // D + 12 cents to the nearest A, a fourth below: 5 semitones down, 12 cents less.
            check(std::abs(pitch() + 512.0) < 0.5, "gardé : " + std::to_string(pitch()) + " cents");
            check(depth() == depthBefore + 2, "une entrée");
            while (depth() > depthBefore && bus_.undo().ok())
            {
            }
            settle();
            check(written() == before, "Ctrl+Z : le projet à l'octet");
        });

    add("une carte faite pour un autre réglage part : le sample coupé sur sa page, « Garder » n'écrit plus "
        "l'ancien",
        [this, run, proofPanel, pressTune, pitch]
        {
            auto* shown = proofPanel();
            if (shown == nullptr)
                return check(false, "le panneau Proof");
            pressTune();
            check(shown->keepButton().isShowing(), "la carte est là");
            domain::sample::SampleEdit trimmed;
            trimmed.endSeconds = 0.5;
            check(bus_.execute(std::make_unique<domain::EditSample>(run->track, trimmed)).ok(),
                  "le sample coupé");
            settle();
            check(!shown->keepButton().isShowing(), "la carte est partie");
            const auto* track = state_.findTrack(run->track);
            check(track != nullptr && track->sample.has_value() && track->sample->edit.has_value() &&
                      track->sample->edit->endSeconds == 0.5 && pitch() == 0.0,
                  "la coupe reste, sans accord");
            static_cast<void>(bus_.undo());
            settle();
        });

    add("le canal retiré : rien ne reste",
        [this, run, written]
        {
            while (depth() > run->depth && bus_.undo().ok())
            {
            }
            settle();
            check(written() == run->before, "le projet d'avant");
        });
}

} // namespace daw::app
