// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "BusSession.h"
#include "MixSession.h"
#include "NativeWindowFacts.h"
#include "Verification.h"
#include "daw/domain/commands/AutomationCommands.h"
#include "daw/domain/commands/MixCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/flux/Graph.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/domain/serialization/Json.h"
#include "daw/engine/FluxTaps.h"
#include "daw/engine/MeterTap.h"
#include "daw/engine/Rendering.h"
#include "daw/ui/FramedWindow.h"
#include "daw/ui/panels/BusPanel.h"
#include "daw/ui/panels/FluxPanel.h"
#include "daw/ui/panels/InsertSlots.h"
#include "daw/ui/panels/InternalEffectPanel.h"
#include "daw/ui/panels/MixerPanel.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// --verify-flux: the effects from the mixer's strip, then the audio
// flux. The strip: each gesture of its slots makes the command it should,
// and a bypass is proved in the render — an effect bypassed sounds as if it
// were not there, and the same effect playing does not. The flux window: the
// graph of the project, its navigation, the states on the screen armed and
// no other, and the before and the after of an effect, measured live.

namespace daw::app
{
namespace
{

// The width of the bus page read narrow: a Mixer beside the canvas on a
// 1 280 px screen (B.19). A width of the check, not of the
// interface.
constexpr int narrowBusPage = 640;

std::string fixed(double value, int decimals = 2)
{
    return juce::String(value, decimals).toStdString();
}

double rmsDb(const juce::AudioBuffer<float>& buffer)
{
    double sum = 0.0;
    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
    {
        const auto rms = buffer.getRMSLevel(channel, 0, buffer.getNumSamples());
        sum += static_cast<double>(rms) * rms;
    }
    const auto mean = sum / std::max(1, buffer.getNumChannels());
    return mean > 0.0 ? 10.0 * std::log10(mean) : -240.0;
}

// How far apart two renders are, sample by sample, against the second: -240
// for the same samples.
double apartDb(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    const auto samples = std::min(a.getNumSamples(), b.getNumSamples());
    const auto channels = std::min(a.getNumChannels(), b.getNumChannels());
    if (samples <= 0 || channels <= 0)
        return 0.0;
    juce::AudioBuffer<float> difference{channels, samples};
    for (int channel = 0; channel < channels; ++channel)
    {
        difference.copyFrom(channel, 0, a, channel, 0, samples);
        difference.addFrom(channel, 0, b, channel, 0, samples, -1.0f);
    }
    return rmsDb(difference) - rmsDb(b);
}

} // namespace

struct Verification::FluxRun
{
    domain::TrackId synth;
    domain::TrackId synthInsert; // the source's insert, while its strip's slots are tried
    domain::TrackId reverb;
    domain::TrackId echo;      // the second send, to a bus beside the first
    domain::TrackId longChain; // a longer chain that sends to both buses
    std::size_t knobsDepth{0};
    domain::TrackId second;
    domain::PluginId flowEqualiser;
    domain::PluginId flowCompressor;
    float sourceHeardDb{-100.0f};
    std::vector<domain::TrackId> grouped;
    std::string busBefore;
    bool searchedDuringTry{false};
    std::size_t plateDepth{0};
    std::string plateBefore;
    double costSince{0.0};
    double armedShare{0.0};
    float sumHeardDb{-100.0f};
    domain::PluginId equaliser;
    domain::PluginId compressor;
    juce::AudioBuffer<float> playing;
    juce::AudioBuffer<float> bypassed;
    juce::AudioBuffer<float> without;
};

juce::AudioBuffer<float> Verification::renderNamed(const std::string& name)
{
    const auto file = folder_.getChildFile(name + ".wav");
    static_cast<void>(file.deleteFile());
    if (!engine::renderAsPlayed(edit_, file))
    {
        check(false, "le rendu « " + name + " » a abouti");
        return {};
    }
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader{formats.createReaderFor(file)};
    if (reader == nullptr || reader->lengthInSamples <= 0)
    {
        check(false, "le rendu « " + name + " » n'est pas vide");
        return {};
    }
    juce::AudioBuffer<float> buffer{static_cast<int>(reader->numChannels),
                                    static_cast<int>(reader->lengthInSamples)};
    reader->read(&buffer, 0, buffer.getNumSamples(), 0, true, true);
    return buffer;
}

std::string Verification::lastCommandType() const
{
    const auto journal = bus_.journal();
    if (journal.empty())
        return {};
    const auto type = journal.back().stringAt("type");
    return type ? type.value() : std::string{};
}

void Verification::buildFlux()
{
    auto run = std::make_shared<FluxRun>();

    add("une piste qui joue un enregistrement : quatre secondes de bruit, toujours les mêmes",
        [this, run]
        {
            // A recording, not an instrument: 4OSC starts its oscillators
            // at another phase at each render, and two renders of the same
            // chain would differ sample by sample.
            const auto file = folder_.getChildFile("flux-source.wav");
            {
                constexpr double rate = 48000.0;
                juce::AudioBuffer<float> noise{2, static_cast<int>(4.0 * rate)};
                juce::Random random{2024};
                for (int index = 0; index < noise.getNumSamples(); ++index)
                {
                    const auto value = 0.25f * (2.0f * random.nextFloat() - 1.0f);
                    noise.setSample(0, index, value);
                    noise.setSample(1, index, value);
                }
                static_cast<void>(file.deleteFile());
                std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
                juce::WavAudioFormat wav;
                auto writer = wav.createWriterFor(stream,
                                                  juce::AudioFormatWriterOptions{}
                                                      .withSampleRate(rate)
                                                      .withNumChannels(2)
                                                      .withBitsPerSample(24));
                check(writer != nullptr &&
                          writer->writeFromAudioSampleBuffer(noise, 0, noise.getNumSamples()),
                      "la source est écrite");
            }
            const auto sample = samples_.import(file);
            check(sample.ok(), "la source entre dans le projet");
            if (!sample.ok())
                return;
            run->synth = domain::TrackId::generate();
            check(bus_.execute(std::make_unique<domain::AddTrack>(run->synth, "Source")).ok(), "la piste");
            check(bus_.execute(std::make_unique<domain::PlaceAudio>(
                                   domain::AudioClipId::generate(), run->synth, sample.value(), 0.0))
                      .ok(),
                  "posée au début");
            check(bus_.execute(std::make_unique<domain::TransportSetMode>(domain::PlayMode::song,
                                                                          domain::PatternId{}))
                      .ok(),
                  "SONG");
        });

    add(
        "F10 ouvre le mixer, la tranche de Synthé n'a aucun effet",
        [this] { key(juce::KeyPress{juce::KeyPress::F10Key}); },
        [this, run]
        {
            const auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            return mixer != nullptr && mixer->insertsOf(run->synth) != nullptr;
        },
        3000.0);

    // Effects live on an insert: the source gets one for
    // the slots' steps, and gives it back after them.
    const auto slots = [this, run]() -> ui::InsertSlots*
    {
        const auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
        return mixer != nullptr ? mixer->insertsOf(run->synthInsert) : nullptr;
    };

    add(
        "la source sur un insert à elle ; la tranche du canal n'a pas de « ＋ effet »",
        [this, run]
        {
            run->synthInsert = domain::TrackId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddBus>(run->synthInsert, "Source"));
            commands.push_back(std::make_unique<domain::SetTrackOutput>(run->synth, run->synthInsert));
            domain::GroupOptions group{};
            group.label = "nouvel insert";
            check(bus_.executeGroup(std::move(commands), group).ok(), "l'insert, la source dedans");
        },
        [this, run, slots]
        {
            const auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            const auto* channel = mixer != nullptr ? mixer->insertsOf(run->synth) : nullptr;
            return slots() != nullptr && channel != nullptr && channel->addArea().isEmpty();
        },
        3000.0);

    add("« ＋ effet », l'égaliseur de Proof Studio : plugin.insert, en bout de chaîne",
        [this, run, slots]
        {
            auto* inserts = slots();
            if (inserts == nullptr)
                return;
            check(inserts->shown() == std::vector<std::string>{"＋ effet"}, "la tranche est vide");
            inserts->insert(domain::PluginRef{std::string{domain::PluginRef::internalFormat},
                                              std::string{domain::internal::equaliser},
                                              "Égaliseur"});
            check(lastCommandType() == "plugin.insert", "la commande : " + lastCommandType());
            const auto* strip = state_.findStrip(run->synthInsert);
            check(strip != nullptr && strip->plugins.size() == 1, "un effet dans la chaîne");
            if (strip != nullptr && !strip->plugins.empty())
                run->equaliser = strip->plugins.front().id;
        });

    add("puis le compresseur, et la tranche les montre dans l'ordre",
        [this, run, slots]
        {
            auto* inserts = slots();
            if (inserts == nullptr)
                return;
            inserts->insert(domain::PluginRef{std::string{domain::PluginRef::internalFormat},
                                              std::string{domain::internal::compressor},
                                              "Compresseur"});
            check(lastCommandType() == "plugin.insert", "la commande : " + lastCommandType());
            const auto* strip = state_.findStrip(run->synthInsert);
            if (strip != nullptr && strip->plugins.size() == 2)
                run->compressor = strip->plugins.back().id;
            inserts->refresh();
            const auto shown = inserts->shown();
            for (const auto& line : shown)
                note(line);
            check(shown.size() == 3 && shown[0].rfind("● Égaliseur", 0) == 0 &&
                      shown[1].rfind("● Compresseur", 0) == 0,
                  "égaliseur puis compresseur, tous deux allumés");
        });

    add("glisser le compresseur en tête : plugin.move, le même plugin à sa nouvelle place",
        [this, run, slots]
        {
            auto* inserts = slots();
            if (inserts == nullptr)
                return;
            const auto before = state_.findPlugin(run->compressor) != nullptr
                                    ? *state_.findPlugin(run->compressor)
                                    : domain::PluginInstance{};
            inserts->move(1, 0);
            check(lastCommandType() == "plugin.move", "la commande : " + lastCommandType());
            const auto* strip = state_.findStrip(run->synthInsert);
            check(strip != nullptr && strip->plugins.size() == 2 &&
                      strip->plugins.front().id == run->compressor && strip->plugins.front() == before,
                  "le compresseur en tête, le même, réglages compris");
            inserts->refresh();
            check(inserts->shown()[0].rfind("● Compresseur", 0) == 0, "la tranche le montre en tête");
        });

    add("le coupe-bas de l'égaliseur à 1 kHz : la tranche le dit",
        [this, run, slots]
        {
            check(bus_.execute(std::make_unique<domain::SetPluginParameter>(
                                   run->equaliser, std::string{domain::internal::highPassFrequency}, 1000.0))
                      .ok(),
                  "le réglage");
            auto* inserts = slots();
            if (inserts == nullptr)
                return;
            inserts->refresh();
            check(inserts->shown()[1] == "● Égaliseur · coupe-bas 1000 Hz",
                  "« " + inserts->shown()[1] + " »");
        });

    add("le point du compresseur : plugin.set_bypassed, et la tranche le montre éteint",
        [this, slots]
        {
            auto* inserts = slots();
            if (inserts == nullptr)
                return;
            inserts->toggleBypass(0);
            check(lastCommandType() == "plugin.set_bypassed", "la commande : " + lastCommandType());
            inserts->refresh();
            check(inserts->shown()[0].rfind("○ Compresseur", 0) == 0, "« " + inserts->shown()[0] + " »");
        });

    add("rendu, l'égaliseur jouant", [this, run] { run->playing = renderNamed("flux-egaliseur-joue"); });

    add("l'égaliseur contourné : rendu",
        [this, run, slots]
        {
            auto* inserts = slots();
            if (inserts == nullptr)
                return;
            inserts->toggleBypass(1);
            check(lastCommandType() == "plugin.set_bypassed", "la commande : " + lastCommandType());
            run->bypassed = renderNamed("flux-egaliseur-contourne");
        });

    add("les deux retirés par le menu de la tranche : plugin.remove, rendu sans effet",
        [this, run, slots]
        {
            auto* inserts = slots();
            if (inserts == nullptr)
                return;
            inserts->remove(0);
            check(lastCommandType() == "plugin.remove", "la commande : " + lastCommandType());
            inserts->refresh();
            inserts->remove(0);
            const auto* strip = state_.findStrip(run->synthInsert);
            check(strip != nullptr && strip->plugins.empty(), "la chaîne est vide");
            run->without = renderNamed("flux-sans-effet");
        });

    add("au rendu : contourné, l'effet ne fait rien ; jouant, il fait",
        [this, run]
        {
            const auto bypassed = apartDb(run->bypassed, run->without);
            const auto playing = apartDb(run->playing, run->without);
            note("contourné contre sans effet : " + fixed(bypassed) +
                 " dB ; jouant contre sans effet : " + fixed(playing) + " dB ; niveaux " +
                 fixed(rmsDb(run->playing)) + " / " + fixed(rmsDb(run->without)) + " dBFS RMS");
            check(rmsDb(run->without) > -40.0, "le rendu sans effet s'entend");
            check(bypassed < -90.0, "contourné, le rendu est celui sans effet, échantillon par échantillon");
            check(playing > -20.0, "jouant, le coupe-bas change le rendu");
        });

    add("l'insert de la source retiré : la source sort de nouveau au Master",
        [this, run]
        {
            check(bus_.execute(std::make_unique<domain::RemoveTrack>(run->synthInsert)).ok(), "retiré");
            const auto* track = state_.findTrack(run->synth);
            check(track != nullptr && track->output.isNil(), "la source au Master");
        });

    addFluxWindow(run);
    addEffectSteps();
}

void Verification::addFluxWindow(const std::shared_ptr<FluxRun>& run)
{
    const auto flux = [this]() -> ui::FluxPanel* { return fluxPanel(); };
    // Only the DAW's own effects here: no plugin is an instrument.
    const auto isInstrument = [](const domain::PluginRef&) { return false; };

    add("un bus « Réverb », un envoi de la source à -12 dB, l'égaliseur remis, coupe-bas à 1 kHz",
        [this, run]
        {
            run->reverb = domain::TrackId::generate();
            check(bus_.execute(std::make_unique<domain::AddBus>(run->reverb, "Réverb")).ok(), "le bus");
            check(bus_.execute(std::make_unique<domain::SetTrackSend>(run->synth, run->reverb, -12.0)).ok(),
                  "l'envoi");
            domain::PluginInstance equaliser{};
            equaliser.id = domain::PluginId::generate();
            equaliser.ref = domain::PluginRef{std::string{domain::PluginRef::internalFormat},
                                              std::string{domain::internal::equaliser},
                                              "Égaliseur"};
            run->flowEqualiser = equaliser.id;
            check(bus_.execute(std::make_unique<domain::InsertPlugin>(run->synth, equaliser, 0)).ok(),
                  "l'égaliseur");
            check(bus_.execute(std::make_unique<domain::SetPluginParameter>(
                                   equaliser.id, std::string{domain::internal::highPassFrequency}, 1000.0))
                      .ok(),
                  "le coupe-bas");
        });

    add(
        "F3 ouvre le flux audio",
        [this]
        {
            // The flux is the Mixer's first view: from a
            // closed Mixer, F3 opens it there.
            static_cast<void>(view_.showPage("mixer", false));
            key(juce::KeyPress{juce::KeyPress::F3Key});
        },
        [flux] { return flux() != nullptr && flux()->isShowing(); },
        3000.0);

    add("le graphe est celui du projet : la source, l'égaliseur, le fader, l'envoi, le bus, le master",
        [this, run, flux, isInstrument]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            const auto expected = domain::flux::graphOf(state_, isInstrument);
            const auto& graph = window->graph();
            note(std::to_string(graph.nodes.size()) + " nœuds, " + std::to_string(graph.links.size()) +
                 " liens");
            check(graph.nodes.size() == expected.nodes.size() && graph.links.size() == expected.links.size(),
                  "autant de nœuds et de liens que le graphe du projet");
            const auto afterEq = domain::flux::afterEffect(run->synth, run->flowEqualiser);
            check(graph.link(domain::flux::sourceOf(run->synth),
                             domain::flux::effectNode(run->flowEqualiser)) != nullptr,
                  "la source entre dans l'égaliseur");
            check(graph.link(afterEq, domain::flux::faderNode(run->synth)) != nullptr,
                  "l'égaliseur va au fader");
            const auto* send =
                graph.link(domain::flux::afterFader(run->synth), "s:" + run->reverb.toString() + ":sum");
            check(send != nullptr && send->kind == domain::flux::LinkKind::send && send->levelDb == -12.0,
                  "l'envoi à -12 dB vers « Réverb »");
        });

    add("F cadre tout le graphe dans la fenêtre",
        [this, flux]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            check(window->keyPressed(juce::KeyPress{'f'}), "F est pris par la fenêtre");
            const auto inside = window->getLocalBounds().toFloat();
            bool all = true;
            for (const auto& node : window->graph().nodes)
                all = all && inside.contains(window->boundsOf(node.id));
            note("zoom " + std::to_string(std::lround(window->zoom() * 100.0)) + " %");
            check(all, "chaque nœud est dans la fenêtre");
        });

    // The chains folded or not, the person's choice.
    const auto fold = [this](const char* text)
    {
        auto* mixer = panel("mixer");
        auto* shown = mixer != nullptr ? button(*mixer, juce::String::fromUTF8(text)) : nullptr;
        check(shown != nullptr && shown->isShowing(),
              std::string{"« "} + text + " » est dans l'en-tête du Mixer");
        // An icon, what it does in its tooltip.
        check(dynamic_cast<ui::IconButton*>(shown) != nullptr &&
                  shown->getTooltip().startsWith(juce::String::fromUTF8(text) + " : "),
              "une icône, son infobulle : « " + (shown != nullptr ? shown->getTooltip().toStdString() : "") +
                  " »");
        if (shown != nullptr)
            handClick(*shown, shown->getLocalBounds().getCentre());
    };
    // The wires: a send hovered shows its « ✕ »,
    // a click on it takes the send away; a wire clicked is chosen, Delete
    // takes it; the fader shows the point a send is pulled from.
    const auto sendOf = [this, run, flux]() -> const domain::flux::Link*
    {
        auto* window = flux();
        if (window == nullptr)
            return nullptr;
        for (const auto& link : window->graph().links)
            if (link.kind == domain::flux::LinkKind::send &&
                link.from == domain::flux::afterFader(run->synth))
                return &link;
        return nullptr;
    };
    add("un envoi survolé montre son ✕ ; un clic le retire ; Ctrl+Z le remet",
        [this, run, flux, sendOf]
        {
            auto* window = flux();
            const auto* send = sendOf();
            check(send != nullptr, "l'envoi vers « Réverb » est dans le graphe");
            if (window == nullptr || send == nullptr)
                return;
            handMove(*window, window->middleOf(*send));
            settle();
            send = sendOf();
            const auto cross = send != nullptr ? window->crossOf(*send) : juce::Rectangle<float>{};
            check(!cross.isEmpty(), "le ✕ près de son arrivée");
            if (cross.isEmpty())
                return;
            handClick(*window, cross.getCentre().toInt());
            settle();
            const auto* synth = state_.findTrack(run->synth);
            check(synth != nullptr && synth->sends.empty() && lastCommandType() == "track.remove_send",
                  "l'envoi retiré : " + lastCommandType());
            if (synth == nullptr || !synth->sends.empty())
                return; // nothing to undo: a Ctrl+Z would take something else
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            settle();
            synth = state_.findTrack(run->synth);
            check(synth != nullptr && synth->sends.size() == 1, "Ctrl+Z : l'envoi revient");
        });

    add("un envoi cliqué se choisit ; Suppr le retire ; Ctrl+Z le remet",
        [this, run, flux, sendOf]
        {
            auto* window = flux();
            const auto* send = sendOf();
            if (window == nullptr || send == nullptr)
                return;
            const auto ends = std::make_pair(send->from, send->to);
            handClick(*window, window->middleOf(*send));
            settle();
            check(window->chosenWire() == ends, "l'envoi est choisi");
            check(handKey(juce::KeyPress{juce::KeyPress::deleteKey}), "Suppr est pris");
            settle();
            const auto* synth = state_.findTrack(run->synth);
            check(synth != nullptr && synth->sends.empty(), "l'envoi retiré");
            if (synth == nullptr || !synth->sends.empty())
                return; // nothing to undo: a Ctrl+Z would take something else
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            settle();
            synth = state_.findTrack(run->synth);
            check(synth != nullptr && synth->sends.size() == 1, "Ctrl+Z : l'envoi revient");
        });

    add("le pointeur sur le fader : le point d'où tirer un envoi",
        [this, run, flux]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            handMove(*window, window->boundsOf(domain::flux::faderNode(run->synth)).getCentre().toInt());
            settle();
            check(!window->exitOf(domain::flux::afterFader(run->synth)).isEmpty(),
                  "le point de sortie est montré");
            handMove(*window, window->getLocalBounds().getTopLeft() + juce::Point<int>{4, 4});
            settle();
        });

    add(
        "« Replier » : la chaîne sans les états entre deux effets, l'égaliseur et l'envoi gardés",
        [fold] { fold("Replier"); },
        [flux] { return flux() != nullptr && flux()->compact(); },
        3000.0);

    add(
        "replié : ce qu'on écoute de l'égaliseur, avant et après, reste armé",
        [this, run, flux]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            const auto& graph = window->graph();
            const auto& synth = run->synth;
            check(graph.find(domain::flux::afterEffect(synth, run->flowEqualiser)) == nullptr,
                  "l'état après l'égaliseur caché");
            check(graph.link(domain::flux::effectNode(run->flowEqualiser), domain::flux::faderNode(synth)) !=
                      nullptr,
                  "l'égaliseur mène au fader");
            check(graph.link(domain::flux::afterFader(synth), "s:" + run->reverb.toString() + ":sum") !=
                      nullptr,
                  "l'envoi vers « Réverb » est là");
            window->select(domain::flux::effectNode(run->flowEqualiser));
        },
        [this, run, flux]
        {
            if (flux() == nullptr)
                return false;
            const ui::FluxHost::Place after{
                run->synth.toString(), run->flowEqualiser.toString(), ui::FluxHost::Way::both};
            const auto& armed = flux()->armed();
            return std::find(armed.begin(), armed.end(), after) != armed.end();
        },
        3000.0);

    add(
        "« Déplier » : le graphe de nouveau celui du projet",
        [this, flux, fold]
        {
            if (auto* window = flux(); window != nullptr)
                window->select({});
            fold("Déplier");
        },
        [this, flux, isInstrument]
        {
            return flux() != nullptr && !flux()->compact() &&
                   flux()->graph().nodes.size() == domain::flux::graphOf(state_, isInstrument).nodes.size();
        },
        3000.0);

    add("Ctrl+molette zoome autour de la souris : le nœud sous elle ne bouge pas",
        [this, run, flux]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            const auto node = domain::flux::effectNode(run->flowEqualiser);
            const auto before = window->boundsOf(node);
            const auto zoom = window->zoom();
            wheel(*window, before.getCentre().toInt(), 0.5f, false, true);
            const auto after = window->boundsOf(node);
            note("zoom " + std::to_string(std::lround(zoom * 100.0)) + " % puis " +
                 std::to_string(std::lround(window->zoom() * 100.0)) + " %");
            check(window->zoom() > zoom, "le zoom grandit");
            check(after.getCentre().getDistanceFrom(before.getCentre()) < 2.0f,
                  "l'égaliseur reste sous la souris");
            check(window->keyPressed(juce::KeyPress{'f'}), "F recadre");
        });

    add(
        "la lecture en boucle : la source se voit et s'entend dans le flux",
        [this]
        {
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetLoop>(true, 0.0, 8.0)));
            static_cast<void>(bus_.execute(std::make_unique<domain::TransportSetPosition>(0.0)));
            key(juce::KeyPress{juce::KeyPress::spaceKey});
        },
        [this, run, flux]
        {
            auto* window = flux();
            return clock_.isPlaying() && window != nullptr &&
                   window->levelAt(domain::flux::sourceOf(run->synth)) > -30.0;
        },
        5000.0);

    add("ce qui est armé : les états de la fenêtre, et eux seuls",
        [this, run, flux]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            std::size_t states = 0;
            for (const auto& node : window->graph().nodes)
                states += window->placeOf(node).has_value() ? 1 : 0;
            note(std::to_string(window->armed().size()) + " places armées sur " + std::to_string(states) +
                 " états");
            check(window->armed().size() == states, "tout le graphe est à l'écran, chaque état est armé");
            const auto level = window->levelAt(domain::flux::sourceOf(run->synth));
            check(level > -30.0, "la source : " + fixed(level, 1) + " dBFS");
            check(!window->shownAt(domain::flux::sourceOf(run->synth)).empty(), "sa forme d'onde est lue");
        });

    // --- what the taps cost, measured where it is paid: 30 s every state
    // armed, 30 s none, the audio thread's own time in each tap

    const auto startCost = [this, run]
    {
        for (auto* tap : engine::FluxTaps{edit_}.all())
            tap->resetCost();
        run->costSince = juce::Time::getMillisecondCounterHiRes();
    };
    const auto costAfter = [this, run](const std::string& what) -> double
    {
        const auto wall = (juce::Time::getMillisecondCounterHiRes() - run->costSince) / 1000.0;
        double busy = 0.0;
        std::int64_t blocks = 0;
        int armed = 0;
        const auto taps = engine::FluxTaps{edit_}.all();
        for (const auto* tap : taps)
        {
            busy += tap->busySeconds();
            blocks += tap->blocks();
            armed += tap->armed() ? 1 : 0;
        }
        const auto share = 100.0 * busy / std::max(wall, 1e-9);
        note(what + " : " + std::to_string(taps.size()) + " prises dont " + std::to_string(armed) +
             " armées, " + fixed(wall, 1) + " s ; " + fixed(busy * 1000.0, 2) + " ms sur le fil audio, " +
             fixed(share, 3) + " % d'un cœur ; " +
             fixed(blocks > 0 ? busy * 1e6 / static_cast<double>(blocks) : 0.0, 2) +
             " µs par bloc et par prise ; charge Tracktion " +
             fixed(edit_.engine.getDeviceManager().getCpuUsage(), 3));
        return share;
    };

    add(
        "30 s de lecture, chaque état armé : le coût des prises",
        startCost,
        [run] { return juce::Time::getMillisecondCounterHiRes() - run->costSince >= 30000.0; },
        40000.0);

    add(
        "relevé, puis F3 ferme la fenêtre : 30 s, aucune prise armée",
        [this, run, costAfter, startCost]
        {
            run->armedShare = costAfter("armées");
            check(run->armedShare < 1.0, "moins d'un pour cent d'un cœur");
            key(juce::KeyPress{juce::KeyPress::F3Key});
            startCost();
        },
        [run] { return juce::Time::getMillisecondCounterHiRes() - run->costSince >= 30000.0; },
        40000.0);

    add(
        "relevé, puis F3 rouvre la fenêtre",
        [this, run, costAfter]
        {
            const auto idle = costAfter("aucune armée");
            check(idle < run->armedShare, "désarmées, elles coûtent moins");
            key(juce::KeyPress{juce::KeyPress::F3Key});
        },
        [flux] { return flux() != nullptr && flux()->isShowing(); },
        3000.0);

    const auto bandAt = [](double hz)
    {
        const auto bands = static_cast<double>(ui::Tokens::builtIn().integer("metric.flux.spectrumBands"));
        return static_cast<std::size_t>(std::log(hz / 30.0) / std::log(16000.0 / 30.0) * bands);
    };

    add(
        "un clic sur l'égaliseur : son avant et son après",
        [this, run, flux]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            click(*window,
                  window->boundsOf(domain::flux::effectNode(run->flowEqualiser)).getCentre().toInt());
            check(window->selected() == domain::flux::effectNode(run->flowEqualiser),
                  "l'égaliseur est choisi");
        },
        [flux, bandAt]
        {
            auto* window = flux();
            return window != nullptr && !window->spectrumBefore().empty() &&
                   window->spectrumBefore()[bandAt(100.0)] > -80.0;
        },
        3000.0);

    add("au spectre : 100 Hz coupés de plus de 20 dB, 5 kHz pareils à 3 dB près",
        [this, flux, bandAt]
        {
            auto* window = flux();
            if (window == nullptr || window->spectrumBefore().empty() || window->spectrumAfter().empty())
            {
                check(false, "les deux spectres sont là");
                return;
            }
            const auto low = bandAt(100.0);
            const auto high = bandAt(5000.0);
            const auto& before = window->spectrumBefore();
            const auto& after = window->spectrumAfter();
            note("100 Hz : " + fixed(before[low], 1) + " puis " + fixed(after[low], 1) +
                 " dB ; 5 kHz : " + fixed(before[high], 1) + " puis " + fixed(after[high], 1) + " dB");
            check(before[low] - after[low] > 20.0, "le grave est coupé");
            check(std::abs(before[high] - after[high]) < 3.0, "l'aigu passe");
        });

    // A double-click on one of the DAW's effects opens its panel:
    // Tracktion's equaliser has no editor, and nothing opened.
    const auto effectPanel = []() -> ui::InternalEffectPanel*
    {
        auto& desktop = juce::Desktop::getInstance();
        for (int index = 0; index < desktop.getNumComponents(); ++index)
            if (auto* window = dynamic_cast<ui::FramedWindow*>(desktop.getComponent(index));
                window != nullptr)
                if (auto* panel = dynamic_cast<ui::InternalEffectPanel*>(window->held()); panel != nullptr)
                    return panel;
        return nullptr;
    };
    add(
        "un double-clic sur l'égaliseur : son panneau s'ouvre, ses réglages en hertz et en décibels",
        [this, run, flux]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            doubleClick(*window,
                        window->boundsOf(domain::flux::effectNode(run->flowEqualiser)).getCentre().toInt());
        },
        [effectPanel] { return effectPanel() != nullptr; },
        3000.0);

    // The panel's window in Proof's frame, read
    // from Windows.
    add("la fenêtre du panneau dans le cadre de Proof : sans cadre de Windows, hors de la barre des tâches, "
        "possédée par la fenêtre de Proof",
        [this, effectPanel]
        {
            auto* panel = effectPanel();
            auto* window = panel != nullptr ? panel->findParentComponentOfClass<ui::FramedWindow>() : nullptr;
            auto* peer = window != nullptr ? window->getPeer() : nullptr;
            auto* main = window_.getPeer();
            if (peer == nullptr || main == nullptr)
                return check(false, "la fenêtre du panneau et celle de Proof");
            const auto facts = windows::nativeFacts(peer->getNativeHandle(), main->getNativeHandle());
            check(facts.visible, "la fenêtre est à l'écran");
            check(!facts.systemFrame,
                  "Windows ne dessine rien autour : sa zone cliente est toute la fenêtre");
            check(!facts.inTaskbar, "absente de la barre des tâches");
            check(facts.ownedByMain, "possédée par la fenêtre de Proof");
            check(window->getName() == juce::String::fromUTF8("Égaliseur"), "sa barre dit « Égaliseur »");
        });

    // The frame of a plugin, never played in earlier versions: the trait of its strip's colour,
    // where it lives, its switch. A VST's frame is drawn the same way in its host's process, with the same
    // look sent over (PluginRack::openEditor); the effect's is drawn here, where the pass can read it.
    add("le cadre du panneau : le trait de la couleur de sa tranche, où il vit, son interrupteur ; la case "
        "et "
        "l'interrupteur se suivent",
        [this, run, effectPanel]
        {
            auto* panel = effectPanel();
            auto* window = panel != nullptr ? panel->findParentComponentOfClass<ui::FramedWindow>() : nullptr;
            if (window == nullptr)
                return check(false, "la fenêtre du panneau");
            const auto& look = window->look();
            check(!look.mark.isTransparent() && look.markHeight > 0, "un trait de couleur le long du haut");
            check(look.where.isNotEmpty(), "où il vit, après son nom : « " + look.where.toStdString() + " »");
            auto* dot = button(*window, "Contourner");
            check(look.bypassable && dot != nullptr && dot->isShowing(), "l'interrupteur dans sa barre");
            if (dot == nullptr)
                return;
            const auto bypassed = [this, run]
            {
                const auto* instance = state_.findPlugin(run->flowEqualiser);
                return instance != nullptr && instance->bypassed;
            };
            check(!bypassed() && !window->look().bypassed, "il joue, l'interrupteur allumé");
            handClick(*dot, dot->getLocalBounds().getCentre());
            settle();
            check(bypassed() && lastCommandType() == "plugin.set_bypassed",
                  "un clic : contourné, par le bus");
            check(window->look().bypassed, "l'interrupteur le dit");
            // From its case (the dot in the Mixer, the Flux, the rack): the same command, the window follows.
            check(bus_.execute(std::make_unique<domain::SetPluginBypassed>(run->flowEqualiser, false)).ok(),
                  "rallumé depuis sa case");
            settle();
            check(!bypassed() && !window->look().bypassed, "l'interrupteur de la fenêtre suit la case");
        });

    add("le panneau de l'égaliseur : un réglage est un plugin.set_parameter, un Ctrl+Z le défait",
        [this, run, effectPanel]
        {
            auto* panel = effectPanel();
            if (panel == nullptr)
                return;
            check(panel->title() == "Égaliseur", "« " + panel->title() + " »");
            auto* gain = panel->slider(domain::internal::lowGain);
            check(gain != nullptr && gain->getTextValueSuffix().contains("dB"), "le gain du grave, en dB");
            const auto* instance = state_.findPlugin(run->flowEqualiser);
            if (gain == nullptr || instance == nullptr)
                return;
            const auto before = domain::internalValue(*instance, domain::internal::lowGain);
            const auto depthBefore = depth();
            gain->setValue(before + 3.0, juce::sendNotificationSync);
            settle();
            instance = state_.findPlugin(run->flowEqualiser);
            check(instance != nullptr &&
                      std::abs(domain::internalValue(*instance, domain::internal::lowGain) - (before + 3.0)) <
                          0.01,
                  "le grave monté de 3 dB dans le projet");
            check(lastCommandType() == "plugin.set_parameter" && depth() == depthBefore + 1,
                  "un plugin.set_parameter, une entrée");
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            settle();
            instance = state_.findPlugin(run->flowEqualiser);
            check(instance != nullptr &&
                      std::abs(domain::internalValue(*instance, domain::internal::lowGain) - before) < 0.01 &&
                      std::abs(gain->getValue() - before) < 0.01,
                  "Ctrl+Z : le réglage d'avant, au projet et au panneau");

            // Dragged by the hand, in many steps: one gesture, one entry, one Ctrl+Z.
            const auto from = juce::Point<int>{static_cast<int>(gain->getPositionOfValue(before)),
                                               gain->getLocalBounds().getCentreY()};
            handDrag(*gain, from, from + juce::Point<int>{60, 0});
            settle();
            instance = state_.findPlugin(run->flowEqualiser);
            const auto dragged =
                instance != nullptr ? domain::internalValue(*instance, domain::internal::lowGain) : before;
            check(dragged > before + 0.5 && depth() == depthBefore + 1,
                  "un glisser de la main : le grave à " + std::to_string(dragged) + " dB, " +
                      std::to_string(depth() - depthBefore) + " entrée(s)");
            if (dragged > before + 0.5)
            {
                key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
                settle();
                instance = state_.findPlugin(run->flowEqualiser);
                check(instance != nullptr &&
                          std::abs(domain::internalValue(*instance, domain::internal::lowGain) - before) <
                              0.01,
                      "un Ctrl+Z défait tout le glisser");
            }
            if (auto* window = panel->findParentComponentOfClass<juce::DocumentWindow>(); window != nullptr)
                window->closeButtonPressed();
            settle();
        });

    add(
        "l'égaliseur contourné : l'avant et l'après se rejoignent",
        [this, run]
        {
            check(bus_.execute(std::make_unique<domain::SetPluginBypassed>(run->flowEqualiser, true)).ok(),
                  "contourné");
            stepStartedMs_ = juce::Time::getMillisecondCounterHiRes();
        },
        [this] { return juce::Time::getMillisecondCounterHiRes() - stepStartedMs_ > 1500.0; },
        3000.0);

    add("au spectre, contourné : chaque bande audible à 1 dB près",
        [this, flux]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            const auto& before = window->spectrumBefore();
            const auto& after = window->spectrumAfter();
            double widest = 0.0;
            for (std::size_t band = 0; band < before.size() && band < after.size(); ++band)
                if (before[band] > -70.0)
                    widest = std::max(widest, std::abs(before[band] - after[band]));
            note("le plus grand écart : " + fixed(widest, 2) + " dB");
            check(!before.empty() && widest < 1.0, "l'après est l'avant");
        });

    add("la vue déplacée loin du graphe : rien d'armé que l'avant et l'après de l'égaliseur",
        [this, flux]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            for (int notch = 0; notch < 40; ++notch)
                wheel(*window, window->getLocalBounds().getCentre(), -1.0f);
            window->frame();
            note(std::to_string(window->armed().size()) + " places armées");
            check(window->armed().size() == 2, "deux : l'avant et l'après de l'effet regardé");
            static_cast<void>(window->keyPressed(juce::KeyPress{juce::KeyPress::escapeKey}));
            window->frame();
            check(window->armed().empty(), "Échap : aucune");
            check(window->keyPressed(juce::KeyPress{'f'}), "F ramène le graphe");
        });

    // --- the gestures of the graph, through the commands that exist

    const auto pluginsOf = [this](domain::TrackId strip)
    {
        std::vector<domain::PluginId> ids;
        if (const auto* track = state_.findStrip(strip); track != nullptr)
            for (const auto& plugin : track->plugins)
                ids.push_back(plugin.id);
        return ids;
    };
    // The window hears of a change on the next message: a gesture waits for
    // its graph to have it.
    const auto shows = [flux](const std::string& node)
    { return flux() != nullptr && flux()->graph().find(node) != nullptr; };
    // A point on a link, halfway between the two nodes it joins, on the row
    // it leaves from.
    const auto onLink = [flux](const std::string& from, const std::string& to)
    {
        auto* window = flux();
        const auto a = window->boundsOf(from);
        const auto b = window->boundsOf(to);
        return juce::Point<float>{(a.getRight() + b.getX()) / 2.0f, a.getCentreY()}.toInt();
    };

    // A channel has no effects of its own: the flux
    // refuses to put one in its chain. The source's equaliser was put there
    // by a command, as a project from before the inserts holds them.
    add(
        "un clic droit sur le lien de la source à l'égaliseur : refusé, un canal n'a pas d'effets à lui ; "
        "le compresseur posé par commande, en tête",
        [this, run, flux, pluginsOf]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            const domain::PluginRef compressor{std::string{domain::PluginRef::internalFormat},
                                               std::string{domain::internal::compressor},
                                               "Compresseur"};
            const auto depthBefore = depth();
            check(!window->insertOn(domain::flux::sourceOf(run->synth),
                                    domain::flux::effectNode(run->flowEqualiser),
                                    compressor),
                  "le flux refuse un effet dans la chaîne d'un canal");
            check(depth() == depthBefore, "rien n'est écrit");
            domain::PluginInstance instance{};
            instance.id = domain::PluginId::generate();
            instance.ref = compressor;
            check(bus_.execute(std::make_unique<domain::InsertPlugin>(run->synth, instance, 0)).ok(),
                  "posé par commande");
            const auto ids = pluginsOf(run->synth);
            check(ids.size() == 2 && ids.back() == run->flowEqualiser,
                  "le compresseur en tête, l'égaliseur après");
            if (!ids.empty())
                run->flowCompressor = ids.front();
        },
        [run, shows] { return shows(domain::flux::effectNode(run->flowCompressor)); },
        3000.0);

    add(
        "l'égaliseur glissé sur le lien de la source au compresseur : refusé ; remis en tête par commande",
        [this, run, flux, onLink, pluginsOf]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            const auto from =
                window->boundsOf(domain::flux::effectNode(run->flowEqualiser)).getCentre().toInt();
            const auto to =
                onLink(domain::flux::sourceOf(run->synth), domain::flux::effectNode(run->flowCompressor));
            const auto depthBefore = depth();
            drag(*window, from, to);
            check(depth() == depthBefore, "le flux ne déplace pas un effet dans la chaîne d'un canal");
            check(bus_.execute(std::make_unique<domain::MovePlugin>(run->flowEqualiser, 0)).ok(),
                  "remis en tête par commande");
            const auto ids = pluginsOf(run->synth);
            check(ids.size() == 2 && ids.front() == run->flowEqualiser, "l'égaliseur en tête");
        },
        [run, flux]
        {
            return flux() != nullptr &&
                   flux()->graph().link(domain::flux::sourceOf(run->synth),
                                        domain::flux::effectNode(run->flowEqualiser)) != nullptr;
        },
        3000.0);

    add(
        "l'égaliseur glissé dans la chaîne de « Réverb » : déplacé, son automation avec lui, un seul Ctrl+Z",
        [this, run, flux, onLink, pluginsOf]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            check(bus_.execute(std::make_unique<domain::CreateAutomationLine>(
                                   domain::AutomationLineId::generate(),
                                   domain::AutomationTarget::parameterOf(
                                       run->flowEqualiser, std::string{domain::internal::highPassFrequency})))
                      .ok(),
                  "une ligne d'automation sur l'égaliseur");
            const auto depthBefore = depth();
            const auto settings = state_.findPlugin(run->flowEqualiser) != nullptr
                                      ? *state_.findPlugin(run->flowEqualiser)
                                      : domain::PluginInstance{};
            const auto from =
                window->boundsOf(domain::flux::effectNode(run->flowEqualiser)).getCentre().toInt();
            const auto sum = "s:" + run->reverb.toString() + ":sum";
            drag(*window, from, onLink(sum, domain::flux::faderNode(run->reverb)));
            const auto onBus = pluginsOf(run->reverb);
            check(onBus.size() == 1 && onBus.front() == run->flowEqualiser, "l'égaliseur est sur « Réverb »");
            check(pluginsOf(run->synth).size() == 1, "la source n'a plus que le compresseur");
            check(state_.findPlugin(run->flowEqualiser) != nullptr &&
                      *state_.findPlugin(run->flowEqualiser) == settings,
                  "le même effet, réglages compris");
            check(depth() == depthBefore + 1, "un seul pas d'historique");
            check(state_.automationOfPlugin(run->flowEqualiser).size() == 1, "sa ligne d'automation le suit");
        },
        [run, flux]
        {
            return flux() != nullptr &&
                   flux()->graph().link("s:" + run->reverb.toString() + ":sum",
                                        domain::flux::effectNode(run->flowEqualiser)) != nullptr;
        },
        3000.0);

    add(
        "un clic droit dans le vide : « Nouvel insert » (bus.add)",
        [this, flux]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            const auto buses = state_.buses().size();
            check(window->addBus(), "le geste aboutit");
            check(lastCommandType() == "bus.add", "la commande : " + lastCommandType());
            check(state_.buses().size() == buses + 1, "un bus de plus");
        },
        [this, flux]
        {
            return flux() != nullptr && !state_.buses().empty() &&
                   flux()->graph().find("s:" + state_.buses().back().id.toString() + ":sum") != nullptr;
        },
        3000.0);

    add(
        "un trait tiré de la sortie de la source au nouveau bus : track.set_send, -12 dB",
        [this, run, flux]
        {
            auto* window = flux();
            if (window == nullptr || state_.buses().empty())
                return;
            run->second = state_.buses().back().id;
            window->frameAll();
            const auto from = window->boundsOf(domain::flux::afterFader(run->synth)).getCentre().toInt();
            const auto to = window->boundsOf("s:" + run->second.toString() + ":sum").getCentre().toInt();
            drag(*window, from, to);
            check(lastCommandType() == "track.set_send", "la commande : " + lastCommandType());
            const auto* track = state_.findTrack(run->synth);
            const auto* send = track != nullptr ? track->findSend(run->second) : nullptr;
            check(send != nullptr && send->levelDb == -12.0, "l'envoi à -12 dB");
            check(track != nullptr && track->sends.size() == 2, "l'envoi vers « Réverb » reste");
        },
        [run, flux]
        {
            return flux() != nullptr &&
                   flux()->graph().link(domain::flux::afterFader(run->synth),
                                        "s:" + run->second.toString() + ":sum") != nullptr;
        },
        3000.0);

    add(
        "le bout de la sortie de la source glissé sur « Réverb » : track.set_output",
        [this, run, flux]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            // On the source's own row, just before its output bends into the
            // master: the end of that output and of no other.
            const auto master = "s:" + domain::ProjectState::masterTrackId().toString() + ":sum";
            const auto& tokens = ui::Tokens::builtIn();
            const auto gap = static_cast<float>(tokens.integer("metric.flux.columnWidth") -
                                                tokens.integer("metric.flux.stateWidth")) *
                             window->zoom();
            const auto row = window->boundsOf(domain::flux::afterFader(run->synth)).getCentreY();
            const auto from = juce::Point<float>{window->boundsOf(master).getX() - gap - 6.0f, row}.toInt();
            const auto to = window->boundsOf("s:" + run->reverb.toString() + ":sum").getCentre().toInt();
            drag(*window, from, to);
            check(lastCommandType() == "track.set_output", "la commande : " + lastCommandType());
            const auto* track = state_.findTrack(run->synth);
            check(track != nullptr && track->output == run->reverb, "la source sort dans « Réverb »");
        },
        [run, flux]
        {
            return flux() != nullptr &&
                   flux()->graph().link(domain::flux::afterFader(run->synth),
                                        "s:" + run->reverb.toString() + ":sum") != nullptr &&
                   flux()->graph()
                           .link(domain::flux::afterFader(run->synth), "s:" + run->reverb.toString() + ":sum")
                           ->kind == domain::flux::LinkKind::output;
        },
        3000.0);

    add("Ctrl+Z : la source sort de nouveau au master",
        [this, run]
        {
            check(bus_.undo().ok(), "défait");
            const auto* track = state_.findTrack(run->synth);
            check(track != nullptr && track->output == domain::TrackId{}, "au master");
        });

    // A strip turned where it is in the flux:
    // its fader node holds the volume and the pan, each send's cable a knob.
    const auto turned = [this, run, flux](const std::string& what)
    {
        auto* window = flux();
        if (window == nullptr)
            return;
        window->frameAll();
        juce::Rectangle<float> area;
        if (what == "envoi")
        {
            if (const auto* link = window->graph().link(domain::flux::afterFader(run->synth),
                                                        "s:" + run->reverb.toString() + ":sum");
                link != nullptr)
                area = window->knobOf(*link);
        }
        else
        {
            const auto fader = domain::flux::faderNode(run->synth);
            area = what == "pan" ? window->panOf(fader) : window->volumeOf(fader);
        }
        check(!area.isEmpty(), "à l'écran : " + what);
        if (area.isEmpty())
            return;
        const auto* before = state_.findTrack(run->synth);
        const auto* send = before != nullptr ? before->findSend(run->reverb) : nullptr;
        const auto volume = before != nullptr ? before->volumeDb : 0.0;
        const auto pan = before != nullptr ? before->pan : 0.0;
        const auto level = send != nullptr ? send->levelDb : 0.0;
        const auto depth = bus_.undoDepth();
        const auto from = area.getCentre().toInt();
        // Up, a third of the travel, as a hand does: several steps of drag.
        drag(*window, from, from.translated(0, -ui::Tokens::builtIn().integer("metric.flux.rowHeight")));
        const auto* after = state_.findTrack(run->synth);
        if (after == nullptr)
            return;
        if (what == "volume")
            check(after->volumeDb > volume, "le volume monte : " + std::to_string(after->volumeDb) + " dB");
        else if (what == "pan")
            check(after->pan > pan, "le pan va à droite : " + std::to_string(after->pan));
        else
        {
            const auto* now = after->findSend(run->reverb);
            check(now != nullptr && now->levelDb > level,
                  "l'envoi monte : " + std::to_string(now != nullptr ? now->levelDb : 0.0) + " dB");
        }
        check(bus_.undoDepth() == depth + 1, "un seul pas d'historique");
        check(bus_.undo().ok(), "un Ctrl+Z le remet");
        const auto* back = state_.findTrack(run->synth);
        const auto* backSend = back != nullptr ? back->findSend(run->reverb) : nullptr;
        check(back != nullptr && back->volumeDb == volume && back->pan == pan && backSend != nullptr &&
                  backSend->levelDb == level,
              "comme avant");
    };
    add("le fader de la source glissé vers le haut dans le flux : track.set_volume",
        [turned] { turned("volume"); });
    add("son pan glissé vers le haut : à droite", [turned] { turned("pan"); });
    add("le potard de l'envoi vers « Réverb », sur son câble, tourné vers le haut",
        [turned] { turned("envoi"); });

    // Two sends to buses side by side: framed whole, their
    // knobs, and the dB under each, cover nothing of each other. The buses
    // wait for every state that reaches them (flux::graphOf), so a longer
    // chain that also feeds them sets them far to the right of the source:
    // its two cables then run together along a straight part, and two knobs
    // half way along them fall on the same place.
    add(
        "un second envoi, vers un bus voisin « Écho » ; une piste « Longue », trois effets, envoie aux deux",
        [this, run]
        {
            run->knobsDepth = bus_.undoDepth();
            run->echo = domain::TrackId::generate();
            check(bus_.execute(std::make_unique<domain::AddBus>(run->echo, "Écho")).ok(), "le bus « Écho »");
            check(bus_.execute(std::make_unique<domain::SetTrackSend>(run->synth, run->echo, -6.0)).ok(),
                  "l'envoi vers « Écho »");
            run->longChain = domain::TrackId::generate();
            check(bus_.execute(std::make_unique<domain::AddTrack>(run->longChain, "Longue")).ok(),
                  "la piste");
            for (int effect = 0; effect < 3; ++effect)
            {
                domain::PluginInstance equaliser{};
                equaliser.id = domain::PluginId::generate();
                equaliser.ref = domain::PluginRef{std::string{domain::PluginRef::internalFormat},
                                                  std::string{domain::internal::equaliser},
                                                  "Égaliseur"};
                check(bus_.execute(std::make_unique<domain::InsertPlugin>(run->longChain, equaliser, 0)).ok(),
                      "un égaliseur sur « Longue »");
            }
            for (const auto& to : {run->reverb, run->echo})
                check(bus_.execute(std::make_unique<domain::SetTrackSend>(run->longChain, to, -12.0)).ok(),
                      "un envoi de « Longue »");
        },
        // The flux reads the project on a change message.
        [this, run, flux]
        {
            auto* window = flux();
            return window != nullptr && window->graph().link(domain::flux::afterFader(run->longChain),
                                                             "s:" + run->echo.toString() + ":sum") != nullptr;
        },
        3000.0);
    add("au cadrage de tout le graphe, les potards et leurs dB se lisent",
        [this, run, flux]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            window->frameAll();
            const auto& tokens = ui::Tokens::builtIn();
            const auto width = static_cast<float>(tokens.integer("metric.flux.faderWidth")) * window->zoom();
            // The knob and the dB written under it, a knob's height below,
            // as FluxPanel paints them.
            const auto footprint = [width](juce::Rectangle<float> knob)
            {
                return knob.getUnion(juce::Rectangle<float>{width, knob.getHeight()}
                                         .withCentre(knob.getCentre())
                                         .translated(0.0f, knob.getHeight()));
            };
            std::vector<juce::Rectangle<float>> knobs;
            for (const auto& link : window->graph().links)
                if (link.kind == domain::flux::LinkKind::send)
                    knobs.push_back(window->knobOf(link));
            std::string where;
            for (const auto& knob : knobs)
                where += " " + knob.getCentre().toString().toStdString();
            note("potards (centres) :" + where);
            check(knobs.size() >= 4, "quatre envois au moins : " + std::to_string(knobs.size()));
            check(std::none_of(knobs.begin(), knobs.end(), [](const auto& knob) { return knob.isEmpty(); }),
                  "tous à l'écran");
            bool covered = false;
            for (std::size_t a = 0; a < knobs.size(); ++a)
                for (std::size_t b = a + 1; b < knobs.size(); ++b)
                    covered = covered || footprint(knobs[a]).intersects(footprint(knobs[b]));
            check(!covered, "ni les potards ni leurs dB ne se recouvrent");
            bool undone = true;
            while (undone && bus_.undoDepth() > run->knobsDepth)
                undone = bus_.undo().ok();
            check(undone && bus_.undoDepth() == run->knobsDepth, "tout retiré");
        });

    add(
        "la pastille du compresseur : plugin.set_bypassed",
        [this, run, flux]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            click(*window, window->dotOf(domain::flux::effectNode(run->flowCompressor)).getCentre().toInt());
            check(lastCommandType() == "plugin.set_bypassed", "la commande : " + lastCommandType());
            const auto* plugin = state_.findPlugin(run->flowCompressor);
            check(plugin != nullptr && plugin->bypassed, "contourné");
        },
        [run, flux]
        {
            const auto* node = flux() != nullptr
                                   ? flux()->graph().find(domain::flux::effectNode(run->flowCompressor))
                                   : nullptr;
            return node != nullptr && node->bypassed;
        },
        3000.0);

    add(
        "le compresseur choisi, Suppr : plugin.remove",
        [this, run, flux, pluginsOf]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            click(*window,
                  window->boundsOf(domain::flux::effectNode(run->flowCompressor)).getCentre().toInt());
            check(window->keyPressed(juce::KeyPress{juce::KeyPress::deleteKey}), "Suppr est pris");
            check(lastCommandType() == "plugin.remove", "la commande : " + lastCommandType());
            check(pluginsOf(run->synth).empty(), "la source n'a plus d'effet");
        },
        [run, flux]
        {
            return flux() != nullptr &&
                   flux()->graph().find(domain::flux::effectNode(run->flowCompressor)) == nullptr;
        },
        3000.0);

    // --- listening alone at one place: the master's meter hears it

    const auto master = engine::MeterTapPlugin::masterStrip.toStdString();
    const auto settle = [this] { return juce::Time::getMillisecondCounterHiRes() - stepStartedMs_ > 800.0; };

    // After the source's fader, where its sends leave: the fader, centred,
    // takes 3 dB (the pan law), the send 12 more.
    add(
        "un clic sur la sortie de la source, après son fader : elle s'écoute seule",
        [this, run, flux]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            click(*window, window->boundsOf(domain::flux::afterFader(run->synth)).getCentre().toInt());
            check(window->listened() == domain::flux::afterFader(run->synth), "la sortie est écoutée");
            stepStartedMs_ = juce::Time::getMillisecondCounterHiRes();
        },
        settle,
        3000.0);

    add(
        "un clic sur la somme de « Réverb », qui reçoit la source à -12 dB",
        [this, run, flux, master]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            run->sourceHeardDb = levelOf(master).peakDb;
            click(*window, window->boundsOf("s:" + run->reverb.toString() + ":sum").getCentre().toInt());
            check(window->listened() == "s:" + run->reverb.toString() + ":sum", "la somme est écoutée");
            stepStartedMs_ = juce::Time::getMillisecondCounterHiRes();
        },
        settle,
        3000.0);

    add(
        "au master : la somme 12 dB sous la sortie de la source ; Échap rend le morceau",
        [this, run, flux, master]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            run->sumHeardDb = levelOf(master).peakDb;
            note("master : la sortie de la source seule " + fixed(run->sourceHeardDb, 1) +
                 " dBFS, la somme seule " + fixed(run->sumHeardDb, 1) + " dBFS");
            const auto drop = run->sourceHeardDb - run->sumHeardDb;
            check(drop > 9.0 && drop < 15.0, "12 dB plus bas, à 3 dB près : " + fixed(drop, 1) + " dB");
            check(window->keyPressed(juce::KeyPress{juce::KeyPress::escapeKey}), "Échap est pris");
            check(window->listened().empty(), "plus rien n'est écouté seul");
            stepStartedMs_ = juce::Time::getMillisecondCounterHiRes();
        },
        settle,
        3000.0);

    add("le morceau : au moins la sortie de la source, plus ses envois",
        [this, run, master]
        {
            const auto song = levelOf(master).peakDb;
            note("master : le morceau " + fixed(song, 1) + " dBFS");
            check(song > run->sourceHeardDb - 1.0,
                  "le morceau n'est pas plus bas que la sortie de la source seule");
        });

    // --- the mix by the AI, its proposal seen in the flux before it is kept

    add(
        "« Mixer », par les règles : la proposition se voit dans le flux",
        [this] { mix_->start(); },
        [this]
        {
            const auto stage = mix_->stage();
            return stage == ui::MixHost::Stage::ready || stage == ui::MixHost::Stage::failed;
        },
        180000.0);

    add("le graphe proposé, ce qu'il change marqué de sa phrase, le son de l'essai à blanc",
        [this, run, flux]
        {
            auto* window = flux();
            note("état : " + mix_->status());
            const auto* proposed = mix_->proposedState();
            const auto* proposal = mix_->proposal();
            if (window == nullptr || proposed == nullptr || proposal == nullptr)
            {
                check(false, "une proposition est prête");
                return;
            }
            window->frame();
            check(window->showingProposal(), "la fenêtre montre la proposition");
            const auto expected =
                domain::flux::graphOf(*proposed, [](const domain::PluginRef&) { return false; });
            check(window->graph().nodes.size() == expected.nodes.size() &&
                      window->graph().links.size() == expected.links.size(),
                  "le graphe est celui de l'état proposé");
            note(std::to_string(proposal->changes.size()) + " réglages ; " +
                 std::to_string(window->added().size()) + " nœuds ajoutés, " +
                 std::to_string(window->changed().size()) + " changés");
            check(!proposal->changes.empty(), "la proposition change quelque chose");

            // Every change of the proposal on a node marked, with its sentence.
            std::size_t placed = 0;
            for (const auto& node : window->graph().nodes)
            {
                const auto said = window->sentencesAt(node.id);
                if (said.empty())
                    continue;
                placed += said.size();
                const bool marked = std::find(window->added().begin(), window->added().end(), node.id) !=
                                        window->added().end() ||
                                    std::find(window->changed().begin(), window->changed().end(), node.id) !=
                                        window->changed().end();
                for (const auto& sentence : said)
                    note(node.label + " : « " + sentence + " »");
                check(marked, "« " + node.label + " » est marqué");
            }
            check(placed == proposal->changes.size(), "chaque réglage sur son nœud");
            // An equaliser or a compressor said on its effect, wherever the mix
            // put it (on the insert), never on a fader.
            std::size_t effectChanges = 0;
            for (const auto& change : proposal->changes)
                if (change.kind == domain::mix::Change::Kind::equaliser ||
                    change.kind == domain::mix::Change::Kind::compressor)
                    ++effectChanges;
            std::size_t onEffects = 0;
            for (const auto& node : window->graph().nodes)
                if (node.kind == domain::flux::NodeKind::effect)
                    onEffects += window->sentencesAt(node.id).size();
            check(onEffects == effectChanges,
                  "chaque égaliseur ou compresseur dit sur son effet : " + std::to_string(onEffects) +
                      " sur " + std::to_string(effectChanges));

            const auto heard = window->levelAt(domain::flux::afterFader(run->synth));
            check(heard > -60.0, "la sortie de la source, dans l'essai : " + fixed(heard, 1) + " dBFS");
            check(window->armed().empty(), "rien n'est armé : le son est celui de la copie");
        });

    // While the proposal is drawn, its wires and effects are not the
    // project's (review of h). The Mixer shows the proposal
    // over the graph, out of the hand's reach: the panel's own removals are
    // asked, the ones Delete, the « ✕ » and the menus call.
    add("pendant la proposition, ni un envoi ni un effet ne se retirent du projet",
        [this, run, flux]
        {
            auto* window = flux();
            check(window != nullptr && window->showingProposal(), "la proposition est dans le flux");
            if (window == nullptr || !window->showingProposal())
                return;
            const domain::flux::Link* send = nullptr;
            for (const auto& link : window->graph().links)
                if (link.kind == domain::flux::LinkKind::send &&
                    link.from == domain::flux::afterFader(run->synth))
                    send = &link;
            const domain::flux::Node* effect = nullptr;
            for (const auto& node : window->graph().nodes)
                if (node.kind == domain::flux::NodeKind::effect && state_.findPlugin(node.plugin) != nullptr)
                    effect = &node;
            check(send != nullptr && effect != nullptr,
                  "un envoi et un effet du projet dans le graphe proposé");
            if (send == nullptr || effect == nullptr)
                return;
            const auto before = domain::json::write(state_.toValue());
            const auto depthBefore = depth();
            check(window->crossOf(*send).isEmpty(), "aucun ✕ sur un fil proposé");
            check(!window->removeWire(*send), "retirer l'envoi est refusé");
            window->select(effect->id);
            check(!window->removeSelected(), "retirer l'effet « " + effect->label + " » est refusé");
            Verification::settle(); // the member: a local settle shadows it here
            check(domain::json::write(state_.toValue()) == before && depth() == depthBefore,
                  "le projet est inchangé");
            window->select({});
        });

    add(
        "refusée : le flux revient au projet",
        [this] { mix_->reject(); },
        [flux] { return flux() != nullptr && !flux()->showingProposal(); },
        3000.0);

    add("le graphe est de nouveau celui du projet",
        [this, flux]
        {
            auto* window = flux();
            if (window == nullptr)
                return;
            const auto expected =
                domain::flux::graphOf(state_, [](const domain::PluginRef&) { return false; });
            check(window->graph().nodes.size() == expected.nodes.size(), "les nœuds du projet");
            check(window->added().empty() && window->changed().empty(), "plus rien de marqué");
        });

    // --- the smart buses: the same effect on several tracks, shared

    const auto busesReady = [this]
    { return busSession_ != nullptr && busSession_->stage() != ui::BusHost::Stage::trying; };

    add("six pistes du même bruit sous le même égaliseur, deux sous le même compresseur",
        [this, run]
        {
            const auto sample = samples_.import(folder_.getChildFile("flux-source.wav"));
            check(sample.ok(), "la source");
            if (!sample.ok())
                return;
            const auto add = [&](const std::string& name, const domain::PluginInstance& effect)
            {
                const auto id = domain::TrackId::generate();
                check(bus_.execute(std::make_unique<domain::AddTrack>(id, name)).ok(), name);
                check(bus_.execute(std::make_unique<domain::PlaceAudio>(
                                       domain::AudioClipId::generate(), id, sample.value(), 0.0))
                          .ok(),
                      name + " joue");
                auto instance = effect;
                instance.id = domain::PluginId::generate();
                check(bus_.execute(std::make_unique<domain::InsertPlugin>(id, instance, 0)).ok(),
                      name + " porte l'effet");
                return id;
            };
            domain::PluginInstance equaliser{};
            equaliser.ref = domain::PluginRef{std::string{domain::PluginRef::internalFormat},
                                              std::string{domain::internal::equaliser},
                                              "Égaliseur"};
            equaliser.params = {{std::string{domain::internal::highPassFrequency}, 300.0}};
            domain::PluginInstance compressor{};
            compressor.ref = domain::PluginRef{std::string{domain::PluginRef::internalFormat},
                                               std::string{domain::internal::compressor},
                                               "Compresseur"};
            compressor.params = {{std::string{domain::internal::ratio}, 4.0},
                                 {std::string{domain::internal::threshold}, -30.0}};
            run->grouped.clear();
            for (int index = 0; index < 6; ++index)
                run->grouped.push_back(add("Voix " + std::to_string(index + 1), equaliser));
            add("Perc 1", compressor);
            add("Perc 2", compressor);
        });

    add(
        "le Mixer : « Proposer des inserts » cherche aussitôt",
        [this]
        {
            view_.showPage("mixer", true);
            press(juce::String::fromUTF8("Proposer des inserts"));
        },
        [this] { return busSession_ != nullptr && !busSession_->proposals().empty(); },
        3000.0);

    add("deux propositions : l'égaliseur sur six pistes, le compresseur sur deux",
        [this]
        {
            if (busSession_ == nullptr)
                return;
            for (const auto& proposal : busSession_->proposals())
                note(proposal.sentence);
            check(busSession_->proposals().size() == 2, "deux propositions");
            if (busSession_->proposals().empty())
                return;
            check(busSession_->proposals().front().tracks.size() == 6, "six pistes sous l'égaliseur");
        });

    add(
        "l'égaliseur essayé à blanc",
        [this] { press(juce::String::fromUTF8("Essayer à blanc")); },
        busesReady,
        300000.0);

    add("au rendu : le même son ; dans le flux : le bus proposé",
        [this, flux]
        {
            const auto* result = busSession_ != nullptr ? busSession_->result() : nullptr;
            if (result == nullptr)
            {
                check(false,
                      "un essai : " + (busSession_ != nullptr ? busSession_->status() : std::string{}));
                return;
            }
            for (const auto& said : result->said)
                note(said);
            check(result->differenceDb < -90.0,
                  "l'après s'écarte de l'avant de " + fixed(result->differenceDb) + " dB, sous -90");
            if (auto* window = flux(); window != nullptr)
            {
                window->frame();
                check(window->showingProposal(), "le flux montre le bus proposé");
                note(std::to_string(window->added().size()) + " nœuds ajoutés");
                check(!window->added().empty(), "le bus y est, en pointillé");
            }
        });

    add("gardé : un seul pas d'historique, les six pistes sortent dans le bus, qui porte l'égaliseur",
        [this, run]
        {
            if (busSession_ == nullptr)
                return;
            run->busBefore = domain::json::write(state_.toValue());
            const auto depthBefore = depth();
            check(busSession_->keep(), "gardé");
            check(depth() == depthBefore + 1, "un seul pas");
            const auto* first = state_.findTrack(run->grouped.front());
            const auto busId = first != nullptr ? first->output : domain::TrackId{};
            const auto* bus = state_.findStrip(busId);
            check(bus != nullptr && bus->plugins.size() == 1 &&
                      bus->plugins.front().ref.identifier == domain::internal::equaliser,
                  "le bus porte l'égaliseur");
            bool all = true;
            for (const auto id : run->grouped)
                if (const auto* track = state_.findTrack(id);
                    track == nullptr || track->output != busId || !track->plugins.empty())
                    all = false;
            check(all, "chaque voix sort dans le bus, sans son égaliseur");
        });

    add("un Ctrl+Z : comme avant, à l'octet",
        [this, run]
        {
            check(bus_.undo().ok(), "défait");
            check(domain::json::write(state_.toValue()) == run->busBefore, "le même projet");
        });

    add(
        "le compresseur essayé à blanc",
        [this]
        {
            if (busSession_ == nullptr)
                return;
            busSession_->propose();
            const auto& proposals = busSession_->proposals();
            for (std::size_t index = 0; index < proposals.size(); ++index)
                if (proposals[index].tracks.size() == 2)
                    busSession_->tryOut(index);
        },
        busesReady,
        300000.0);

    add("au rendu : le son change, de combien, dit ; refusé, rien n'est écrit",
        [this]
        {
            const auto* result = busSession_ != nullptr ? busSession_->result() : nullptr;
            if (result == nullptr)
            {
                check(false,
                      "un essai : " + (busSession_ != nullptr ? busSession_->status() : std::string{}));
                return;
            }
            for (const auto& said : result->said)
                note(said);
            check(result->said.front().find("compression de groupe, le son change") != std::string::npos,
                  "la phrase le dit");
            check(result->differenceDb > -60.0,
                  "l'écart est mesuré : " + fixed(result->differenceDb) + " dB");
            const auto before = domain::json::write(state_.toValue());
            busSession_->refuse();
            check(domain::json::write(state_.toValue()) == before, "rien n'est écrit");
        });

    // --- a plugin hard to tell: asked, answered, corrected

    const auto plateIndex = [this]() -> std::optional<std::size_t>
    {
        if (busSession_ == nullptr)
            return std::nullopt;
        const auto& proposals = busSession_->proposals();
        for (std::size_t index = 0; index < proposals.size(); ++index)
            if (proposals[index].plugin.ref.name == "VerifPlate")
                return index;
        return std::nullopt;
    };
    // The « Bus » page itself: another page has a « Chercher » and an
    // « Essayer à blanc » too.
    const auto busPanel = [this]() -> juce::Component*
    {
        std::function<juce::Component*(juce::Component&)> find =
            [&find](juce::Component& root) -> juce::Component*
        {
            if (dynamic_cast<ui::BusPanel*>(&root) != nullptr)
                return &root;
            for (auto* child : root.getChildren())
                if (auto* found = find(*child); found != nullptr)
                    return found;
            return nullptr;
        };
        return find(view_);
    };
    const auto choose = [busPanel](std::size_t index)
    {
        auto* panel = busPanel();
        if (panel == nullptr)
            return false;
        for (auto* child : panel->getChildren())
            if (auto* combo = dynamic_cast<juce::ComboBox*>(child); combo != nullptr)
            {
                combo->setSelectedItemIndex(static_cast<int>(index), juce::sendNotificationSync);
                return true;
            }
        return false;
    };
    const auto enabled = [this, busPanel](const char* label)
    {
        auto* panel = busPanel();
        const auto* found = panel != nullptr ? button(*panel, juce::String::fromUTF8(label)) : nullptr;
        return found != nullptr && found->isEnabled();
    };
    const auto pressOnBus = [this, busPanel](const char* label)
    {
        auto* panel = busPanel();
        auto* found = panel != nullptr ? button(*panel, juce::String::fromUTF8(label)) : nullptr;
        check(found != nullptr, std::string{"« "} + label + " » sur la page « Bus »");
        if (found != nullptr && found->onClick)
            found->onClick();
    };
    // The page reads the proposals on a change message: it shows them a
    // moment after the session has them.
    const auto panelShows = [this, busPanel]
    {
        auto* panel = busPanel();
        if (panel == nullptr || busSession_ == nullptr)
            return false;
        for (auto* child : panel->getChildren())
            if (const auto* combo = dynamic_cast<juce::ComboBox*>(child); combo != nullptr)
                return static_cast<std::size_t>(combo->getNumItems()) == busSession_->proposals().size();
        return false;
    };
    const auto answers = [this] { return settings_.getChildFile("types-plugins.json"); };

    // The renders of a trial are read by its thread: a search took them away under it.
    add(
        "« Chercher » pendant qu'un essai rend ses copies",
        [this, run]
        {
            run->searchedDuringTry = false;
            if (busSession_ == nullptr)
                return;
            busSession_->propose();
            const auto& proposals = busSession_->proposals();
            for (std::size_t index = 0; index < proposals.size(); ++index)
                if (proposals[index].tracks.size() == 2)
                    busSession_->tryOut(index);
        },
        [this, run, pressOnBus]
        {
            if (busSession_ == nullptr || busSession_->stage() != ui::BusHost::Stage::trying)
                return true;
            if (!busSession_->tried().has_value())
                return false; // the hosts of the copies still start
            run->searchedDuringTry = true;
            pressOnBus("Chercher");
            return true;
        },
        60000.0);
    add(
        "rien n'a bougé : l'essai continue, « Chercher » éteint",
        [this, run, enabled]
        {
            check(run->searchedDuringTry, "« Chercher » pressé pendant l'essai");
            if (busSession_ == nullptr)
                return;
            check(busSession_->tried().has_value(), "l'essai n'est pas effacé");
            check(busSession_->stage() != ui::BusHost::Stage::trying || !enabled("Chercher"),
                  "« Chercher » éteint");
        },
        busesReady,
        300000.0);
    add("l'essai va au bout, puis se refuse",
        [this]
        {
            check(busSession_ != nullptr && busSession_->result() != nullptr, "un résultat");
            if (busSession_ != nullptr)
                busSession_->refuse();
        });

    add(
        "deux pistes sous VerifPlate, un plugin qu'aucune machine n'a",
        [this, run, answers, pressOnBus]
        {
            static_cast<void>(answers().deleteFile());
            run->plateDepth = depth();
            for (const auto* name : {"Plate 1", "Plate 2"})
            {
                const auto id = domain::TrackId::generate();
                check(bus_.execute(std::make_unique<domain::AddTrack>(id, name)).ok(), name);
                domain::PluginInstance plate{};
                plate.id = domain::PluginId::generate();
                // A name no plugin carries: a real one
                // may be installed on the machine, and the catalogue,
                // which finds a plugin by its name when its identifier
                // changed, loaded the real one into the check.
                plate.ref = domain::PluginRef{
                    std::string{domain::PluginRef::vst3Format}, "verif-plate", "VerifPlate"};
                check(bus_.execute(std::make_unique<domain::InsertPlugin>(id, plate, 0)).ok(),
                      std::string{name} + " porte VerifPlate");
            }
            pressOnBus("Chercher");
        },
        [plateIndex, panelShows] { return plateIndex().has_value() && panelShows(); },
        10000.0);

    add("une question, la réverbération suggérée par le nom ; rien ne s'essaie avant la réponse",
        [this, plateIndex, choose, enabled, busPanel]
        {
            const auto index = plateIndex();
            if (!index || busSession_ == nullptr)
                return;
            const auto& asked = busSession_->proposals()[*index];
            note(asked.sentence);
            check(asked.toAsk(), "une question");
            check(asked.suggested == domain::buses::Kind::reverb, "la réverbération suggérée");
            check(asked.sentence.find("une réverbération, d'après son nom ?") != std::string::npos,
                  "la phrase le demande");
            check(choose(*index), "la question choisie dans la liste");
            // A sentence cut in its list (« …plus c… »), on
            // a page narrower than the verification's (952 px for the list,
            // sentences of 731 to 889 px fitted): read at the width of a
            // Mixer beside the canvas, then given back its place.
            if (auto* panel = busPanel(); panel != nullptr)
            {
                const auto place = panel->getBounds();
                panel->setSize(narrowBusPage, panel->getHeight());
                const auto cuts = cutTexts(*panel);
                for (const auto& cut : cuts)
                    note("texte coupé : " + cut);
                check(cuts.empty(), "la page « Bus » ne coupe aucun texte");
                // The list's own items, as its menu shows them: each within
                // the width of the box (its menu is no wider).
                for (auto* child : panel->getChildren())
                    if (auto* box = dynamic_cast<juce::ComboBox*>(child); box != nullptr)
                    {
                        const auto font = box->getLookAndFeel().getComboBoxFont(*box);
                        for (int item = 0; item < box->getNumItems(); ++item)
                        {
                            const auto text = box->getItemText(item);
                            const auto needs = juce::GlyphArrangement::getStringWidthInt(font, text);
                            check(needs <= box->getWidth() - box->getHeight(),
                                  "l'entrée « " + text.toStdString() + " » tient : " + std::to_string(needs) +
                                      " px pour " + std::to_string(box->getWidth() - box->getHeight()));
                        }
                    }
                bool whole = false;
                for (auto* child : panel->getChildren())
                    if (const auto* label = dynamic_cast<juce::Label*>(child);
                        label != nullptr && label->getText().toStdString() == asked.sentence)
                        whole = label->isShowing();
                check(whole, "la phrase entière sous la liste");
                panel->setSize(place.getWidth(), place.getHeight());
            }
            check(!enabled("Essayer à blanc"), "« Essayer à blanc » éteint");
            check(enabled("Réverbération") && enabled("Écho") && enabled("Ni l'un ni l'autre"),
                  "les trois réponses allumées");
            const auto tried = busSession_->tried();
            busSession_->tryOut(*index);
            check(busSession_->tried() == tried && busSession_->stage() != ui::BusHost::Stage::trying,
                  "essayer une question ne fait rien");
        });

    add(
        "« Réverbération »",
        [this, run, pressOnBus]
        {
            run->plateBefore = domain::json::write(state_.toValue());
            pressOnBus("Réverbération");
        },
        [this, plateIndex, panelShows]
        {
            const auto index = plateIndex();
            return index && !busSession_->proposals()[*index].toAsk() && panelShows();
        },
        3000.0);

    add("gardée sur la machine, la proposition revient, le projet inchangé",
        [this, run, plateIndex, answers]
        {
            const auto index = plateIndex();
            check(index.has_value(), "la proposition est toujours là");
            if (!index || busSession_ == nullptr)
                return;
            const auto& said = busSession_->proposals()[*index];
            note(said.sentence);
            check(!said.toAsk() && said.by == domain::buses::KnownBy::answer, "dite par la réponse");
            check(said.sentence.rfind("La même réverbération (VerifPlate)", 0) == 0, "une réverbération");
            check(juce::JSON::parse(answers()).getProperty("VST3:verif-plate", {}).toString() == "reverb",
                  "la réponse dans les réglages de la machine");
            check(domain::json::write(state_.toValue()) == run->plateBefore,
                  "rien n'est écrit dans le projet");
        });

    add(
        "corrigée : « Ni l'un ni l'autre »",
        [this, plateIndex, choose, enabled, pressOnBus]
        {
            const auto index = plateIndex();
            if (!index)
                return;
            check(choose(*index), "la proposition choisie");
            check(enabled("Essayer à blanc") && enabled("Ni l'un ni l'autre") && !enabled("Écho"),
                  "s'essaie, se corrige, ne se demande plus");
            pressOnBus("Ni l'un ni l'autre");
        },
        [plateIndex, panelShows] { return !plateIndex().has_value() && panelShows(); },
        3000.0);

    add("la proposition s'en va, la correction gardée",
        [plateIndex, answers, this]
        {
            check(!plateIndex().has_value(), "plus de proposition pour VerifPlate");
            check(juce::JSON::parse(answers()).getProperty("VST3:verif-plate", {}).toString() == "other",
                  "la correction gardée");
        });

    add("les deux pistes retirées",
        [this, run]
        {
            while (depth() > run->plateDepth)
                if (!bus_.undo().ok())
                    break;
            check(depth() == run->plateDepth, "défaites");
        });

    add("la source écoutée seule de nouveau, avant de fermer la fenêtre",
        [this, run, flux]
        {
            if (auto* window = flux(); window != nullptr)
            {
                click(*window, window->boundsOf(domain::flux::sourceOf(run->synth)).getCentre().toInt());
                check(window->listened() == domain::flux::sourceOf(run->synth), "la source est écoutée");
            }
        });

    add(
        "F3 remet le flux devant, depuis la vue des bus du Mixer",
        // Behind another page or another view — the buses' —, F3 brings it to
        // the front first, as F5 to F7 do in FL; the request is answered on
        // the message loop.
        [this] { key(juce::KeyPress{juce::KeyPress::F3Key}); },
        [flux] { return flux() != nullptr && flux()->isShowing(); },
        3000.0);

    add(
        "F3 referme le flux",
        [this] { key(juce::KeyPress{juce::KeyPress::F3Key}); },
        [flux] { return flux() == nullptr || !flux()->isShowing(); },
        3000.0);

    add("fermé, il n'arme rien ; la lecture arrêtée",
        [this, flux]
        {
            if (auto* window = flux(); window != nullptr)
            {
                check(window->armed().empty(), "la fenêtre cachée n'arme rien");
                check(window->listened().empty(), "ni n'écoute rien seul : le morceau revient");
            }
            if (clock_.isPlaying())
                key(juce::KeyPress{juce::KeyPress::spaceKey});
        });

    buildMixerStrips();
}

// The Mixer keeps its strips by their identity: a strip is made
// only for a channel or an insert that comes, the others stay the same
// objects, in the project's order. Each strip is held by a pointer that knows
// when its object is gone: one remade at the same address would fool a plain
// pointer.
void Verification::buildMixerStrips()
{
    struct Kept
    {
        std::vector<std::pair<domain::TrackId, juce::Component::SafePointer<juce::Component>>> strips;
        domain::TrackId a, b, c;
        domain::TrackId insertA, insertB, insertC;
        std::vector<domain::TrackId> buses; // the inserts added for the sends that do not fit
    };
    auto kept = std::make_shared<Kept>();
    const auto mixer = [this] { return dynamic_cast<ui::MixerPanel*>(panel("mixer")); };

    // Every strip on screen, held; its id read from the mixer's own map.
    const auto hold = [this, kept, mixer]
    {
        kept->strips.clear();
        auto* shown = mixer();
        if (shown == nullptr)
            return;
        std::vector<domain::TrackId> ids;
        for (const auto& track : state_.tracks())
            ids.push_back(track.id);
        for (const auto& bus : state_.buses())
            ids.push_back(bus.id);
        for (const auto id : ids)
            kept->strips.emplace_back(id, juce::Component::SafePointer<juce::Component>{shown->stripOf(id)});
    };
    // The held strips still there, the same objects, but those of `gone`.
    const auto stillKept = [this, kept, mixer](domain::TrackId gone)
    {
        auto* shown = mixer();
        check(shown != nullptr && !kept->strips.empty(), "le Mixer, et des tranches tenues avant le geste");
        if (shown == nullptr)
            return false;
        auto all = true;
        for (const auto& [id, strip] : kept->strips)
        {
            if (id == gone)
            {
                check(strip == nullptr, "la tranche retirée est partie");
                continue;
            }
            if (strip == nullptr || shown->stripOf(id) != strip.getComponent())
                all = false;
        }
        check(all, "chaque autre tranche est le même objet qu'avant, pas une refaite");
        return all;
    };
    // The strips in the project's order: channels, then inserts, the master last.
    const auto inOrder = [this, mixer]
    {
        auto* shown = mixer();
        check(shown != nullptr, "le Mixer est là");
        if (shown == nullptr)
            return false;
        std::vector<juce::Component*> wanted;
        for (const auto& track : state_.tracks())
            wanted.push_back(shown->stripOf(track.id));
        for (const auto& bus : state_.buses())
            wanted.push_back(shown->stripOf(bus.id));
        wanted.push_back(shown->stripOf(domain::ProjectState::masterTrackId()));
        const auto strips = shown->strips();
        auto ordered = strips == wanted;
        for (std::size_t index = 1; ordered && index + 1 < strips.size(); ++index)
            ordered = strips[index - 1]->getX() < strips[index]->getX();
        check(ordered, "les tranches dans l'ordre du projet, de gauche à droite");
        return ordered;
    };

    add(
        "les tranches : F10 ouvre le Mixer, sa vue Tranches devant",
        [this, mixer]
        {
            if (mixer() == nullptr || !mixer()->isShowing())
                key(juce::KeyPress{juce::KeyPress::F10Key});
            if (auto* shown = mixer(); shown != nullptr)
                shown->showView(ui::MixerPanel::View::strips);
        },
        [this, mixer]
        {
            const auto* shown = mixer();
            return shown != nullptr && shown->isShowing() && shown->view() == ui::MixerPanel::View::strips &&
                   shown->stripOf(state_.master().id) != nullptr &&
                   shown->stripOf(state_.master().id)->isShowing();
        },
        3000.0);

    add(
        "trois canaux ajoutés, chacun sur son insert : les autres tranches gardées",
        [this, kept, hold]
        {
            hold();
            kept->a = domain::TrackId::generate();
            kept->b = domain::TrackId::generate();
            kept->c = domain::TrackId::generate();
            kept->insertA = domain::TrackId::generate();
            kept->insertB = domain::TrackId::generate();
            kept->insertC = domain::TrackId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddTrack>(kept->a, "Gardée A", 0.0, kept->insertA));
            commands.push_back(std::make_unique<domain::AddTrack>(kept->b, "Gardée B", 0.0, kept->insertB));
            commands.push_back(std::make_unique<domain::AddTrack>(kept->c, "Gardée C", 0.0, kept->insertC));
            domain::GroupOptions group{};
            group.label = "trois canaux";
            check(bus_.executeGroup(std::move(commands), group).ok(), "les trois canaux");
        },
        [kept, mixer]
        {
            const auto* shown = mixer();
            return shown != nullptr && shown->stripOf(kept->c) != nullptr &&
                   shown->stripOf(kept->insertC) != nullptr;
        },
        3000.0);

    add("les tranches d'avant sont les mêmes objets, les neuves à leur place",
        [kept, stillKept, inOrder]
        {
            static_cast<void>(stillKept(kept->a)); // a was not held: nothing is gone
            static_cast<void>(inOrder());
        });

    add(
        "une tranche retirée au milieu : la sienne part, les autres restent",
        [this, kept, hold]
        {
            hold();
            check(bus_.execute(std::make_unique<domain::RemoveTrack>(kept->b)).ok(), "Gardée B retirée");
        },
        [kept, mixer]
        {
            const auto* shown = mixer();
            return shown != nullptr && shown->stripOf(kept->b) == nullptr;
        },
        3000.0);

    add("après le retrait, les autres sont les mêmes objets, dans l'ordre",
        [kept, stillKept, inOrder]
        {
            static_cast<void>(stillKept(kept->b));
            static_cast<void>(inOrder());
        });

    add(
        "deux canaux sur le même insert : C sort dans l'insert de A",
        [this, kept, hold]
        {
            hold();
            check(bus_.execute(std::make_unique<domain::SetTrackOutput>(kept->c, kept->insertA)).ok(),
                  "Gardée C vers l'insert de A");
        },
        [this, kept]
        {
            const auto* found = state_.findTrack(kept->c);
            return found != nullptr && found->output == kept->insertA;
        },
        3000.0);

    add("les deux canaux et l'insert partagé gardent leurs tranches",
        [kept, stillKept, inOrder]
        {
            static_cast<void>(stillKept(domain::TrackId{}));
            static_cast<void>(inOrder());
        });

    add(
        "une piste renommée : sa tranche dit le nom neuf, la même tranche",
        [this, kept, hold]
        {
            hold();
            check(bus_.execute(std::make_unique<domain::RenameTrack>(kept->a, "Renommée A")).ok(),
                  "renommée");
        },
        [kept, mixer]
        {
            const auto* shown = mixer();
            const auto facts = shown != nullptr ? shown->factsOf(kept->a) : std::nullopt;
            return facts.has_value() && facts->label == "Renommée A";
        },
        3000.0);

    add("renommée : toutes les tranches sont les mêmes objets",
        [stillKept] { static_cast<void>(stillKept(domain::TrackId{})); });

    add(
        "un canal déplacé en tête : l'ordre suit le projet, les tranches restent",
        [this, kept, hold]
        {
            hold();
            check(bus_.execute(std::make_unique<domain::ReorderTrack>(kept->c, 0)).ok(), "Gardée C en tête");
        },
        [this, kept] { return !state_.tracks().empty() && state_.tracks().front().id == kept->c; },
        3000.0);

    add("déplacé : les mêmes objets, dans l'ordre neuf",
        [stillKept, inOrder]
        {
            static_cast<void>(stillKept(domain::TrackId{}));
            static_cast<void>(inOrder());
        });

    add(
        "douze inserts de plus : les envois qui ne tiennent pas ne prennent pas le fader",
        [this, kept]
        {
            std::vector<std::unique_ptr<domain::Command>> commands;
            for (int index = 0; index < 12; ++index)
            {
                kept->buses.push_back(domain::TrackId::generate());
                commands.push_back(std::make_unique<domain::AddBus>(kept->buses.back(),
                                                                    "Envoi " + std::to_string(index + 1)));
            }
            domain::GroupOptions group{};
            group.label = "douze inserts";
            check(bus_.executeGroup(std::move(commands), group).ok(), "douze inserts");
        },
        [kept, mixer]
        {
            const auto* shown = mixer();
            return shown != nullptr && !kept->buses.empty() && shown->stripOf(kept->buses.back()) != nullptr;
        },
        3000.0);

    add("chaque tranche garde un fader ; les envois qui manquent sont dits",
        [this, kept, mixer]
        {
            const auto* shown = mixer();
            if (shown == nullptr)
                return;
            const auto least = tokens_.integer("metric.mixer.faderMinHeight");
            const auto buses = static_cast<int>(state_.buses().size());
            auto faders = true;
            auto counted = true;
            auto said = false;
            for (const auto& track : state_.tracks())
            {
                const auto facts = shown->factsOf(track.id);
                if (!facts.has_value())
                    continue;
                faders = faders && facts->faderHeight >= least;
                counted = counted && facts->sendRows + facts->moreSends == buses;
                said = said || facts->moreSends > 0;
            }
            check(faders, "chaque canal a un fader d'au moins " + std::to_string(least) + " px");
            check(counted, "chaque envoi est une rangée ou compté dans « + N envois »");
            check(said, std::to_string(buses) + " inserts ne tiennent pas : « + N envois » le dit");
            check(bus_.undo().ok(), "Ctrl+Z retire les douze inserts");
        });

    // The big project's size (scripts/plugin_project.py --canaux 64): a strip far from the view
    // makes no rows of sends; brought into view, it makes those that fit.
    add(
        "soixante-quatre canaux, chacun sur son insert : 129 tranches et plus",
        [this, kept]
        {
            kept->buses.clear();
            std::vector<std::unique_ptr<domain::Command>> commands;
            for (int index = 0; index < 64; ++index)
            {
                kept->buses.push_back(domain::TrackId::generate());
                commands.push_back(std::make_unique<domain::AddTrack>(domain::TrackId::generate(),
                                                                      "Canal " + std::to_string(index + 1),
                                                                      0.0,
                                                                      kept->buses.back()));
            }
            domain::GroupOptions group{};
            group.label = "soixante-quatre canaux";
            check(bus_.executeGroup(std::move(commands), group).ok(), "soixante-quatre canaux");
        },
        [kept, mixer]
        {
            const auto* shown = mixer();
            return shown != nullptr && !kept->buses.empty() && shown->stripOf(kept->buses.back()) != nullptr;
        },
        10000.0);

    add("loin de la vue, une tranche n'a aucune rangée d'envoi ; à l'écran, elle a les siennes",
        [this, kept, mixer]
        {
            auto* shown = mixer();
            if (shown == nullptr || kept->buses.empty())
                return;
            const auto first = shown->factsOf(state_.tracks().front().id);
            const auto last = shown->factsOf(kept->buses.back());
            check(first.has_value() && first->sendRows > 0,
                  "la première tranche, à l'écran : " + std::to_string(first ? first->sendRows : 0) +
                      " rangées");
            check(last.has_value() && last->sendRows == 0, "la dernière, loin de la vue : aucune rangée");
            shown->showStrip(kept->buses.back());
            const auto brought = shown->factsOf(kept->buses.back());
            check(brought.has_value() && brought->sendRows > 0,
                  "ramenée dans la vue, elle fait les siennes : " +
                      std::to_string(brought ? brought->sendRows : 0));
            shown->showStrip(state_.tracks().front().id);
            check(bus_.undo().ok(), "Ctrl+Z retire les soixante-quatre canaux");
            // The view the flux steps after these are written for.
            shown->showView(ui::MixerPanel::View::flux);
        });
}

} // namespace daw::app
