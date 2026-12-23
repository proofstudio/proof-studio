// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "Verification.h"
#include "daw/domain/commands/MixCommands.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/flux/Graph.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/ui/EffectPickerView.h"
#include "daw/ui/panels/FluxPanel.h"
#include "daw/ui/panels/InsertSlots.h"
#include "daw/ui/panels/MixerPanel.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

// --verify-flux, the ways to put an effect,
// each played by the hand through the window: the « ＋ effet » of a
// strip and the picker typed in, « Voir dans le flux », the « ＋ » at the end
// of a chain and on a link under the pointer, « ＋ Nouvel insert », a plugin
// dragged onto a strip and onto a link. Each makes the command it should;
// the effects put this way are heard at the render.

namespace daw::app
{
namespace
{

double levelDb(const juce::AudioBuffer<float>& buffer)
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

// How far apart two renders are, sample by sample, against the second.
double apart(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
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
    return levelDb(difference) - levelDb(b);
}

std::string number(double value)
{
    return juce::String(value, 1).toStdString();
}

domain::PluginRef internal(std::string_view identifier, const char* name)
{
    return domain::PluginRef{std::string{domain::PluginRef::internalFormat}, std::string{identifier}, name};
}

} // namespace

void Verification::addEffectSteps()
{
    struct Effects
    {
        domain::TrackId track{};
        domain::TrackId insert{}; // the track's: its effects go there
        std::size_t depth{0};
        juce::AudioBuffer<float> plain;
        juce::AudioBuffer<float> last;
        std::size_t buses{0};
        std::vector<std::string> before;
    };
    auto run = std::make_shared<Effects>();

    const auto mixer = [this] { return dynamic_cast<ui::MixerPanel*>(panel("mixer")); };
    const auto flux = [this] { return fluxPanel(); };
    const auto chain = [this, run]
    {
        std::vector<std::string> names;
        if (const auto* strip = state_.findStrip(run->insert); strip != nullptr)
            for (const auto& plugin : strip->plugins)
                names.push_back(plugin.ref.identifier);
        return names;
    };
    // Typed in the picker, letter by letter, then Enter: as a person does.
    const auto pick = [this](const juce::String& typed)
    {
        auto* picker = ui::EffectPickerView::current();
        check(picker != nullptr, "le sélecteur d'effets est ouvert");
        if (picker == nullptr)
            return;
        check(juce::Component::getCurrentlyFocusedComponent() == &picker->field(),
              "son champ a le clavier : on tape tout de suite");
        for (auto character : typed)
            static_cast<void>(handKey(juce::KeyPress{static_cast<int>(character), {}, character}));
        static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::returnKey}));
        settle();
    };
    // The last insert's effect heard: a setting that cannot go unnoticed,
    // then a render against the one before.
    const auto heard = [this, run](const std::string& name, const std::string& parameter, double value)
    {
        const auto* strip = state_.findStrip(run->insert);
        if (strip == nullptr || strip->plugins.empty())
            return;
        check(bus_.execute(std::make_unique<domain::SetPluginParameter>(
                               strip->plugins.back().id, parameter, value))
                  .ok(),
              "réglé pour s'entendre : " + parameter);
        auto rendered = renderNamed(name);
        const auto changed = apart(rendered, run->last);
        note("contre le rendu d'avant : " + number(changed) + " dB ; niveau " + number(levelDb(rendered)) +
             " dBFS");
        check(changed > -30.0, "le son change au rendu");
        run->last = std::move(rendered);
    };

    add("Effets : une piste « Effets » qui joue le bruit, seule, la tranche vide ; le mixer ouvert",
        [this, run]
        {
            run->depth = depth();
            const auto sample = samples_.import(folder_.getChildFile("flux-source.wav"));
            check(sample.ok(), "la source entre dans le projet");
            if (!sample.ok())
                return;
            run->track = domain::TrackId::generate();
            run->insert = domain::TrackId::generate();
            check(
                bus_.execute(std::make_unique<domain::AddTrack>(run->track, "Effets", 0.0, run->insert)).ok(),
                "la piste, sur son insert");
            check(bus_.execute(std::make_unique<domain::PlaceAudio>(
                                   domain::AudioClipId::generate(), run->track, sample.value(), 0.0))
                      .ok(),
                  "posée au début");
            check(bus_.execute(std::make_unique<domain::SetTrackSolo>(run->track, true)).ok(), "seule");
            static_cast<void>(view_.showPage("mixer", true));
            if (auto* shown = dynamic_cast<ui::MixerPanel*>(panel("mixer")); shown != nullptr)
                shown->showView(ui::MixerPanel::View::strips);
            settle();
            run->plain = renderNamed("effets-sans");
            run->last = run->plain;
            check(levelDb(run->plain) > -40.0, "la piste s'entend");
        });

    add(
        "Effets : « ＋ effet » de la tranche, par la main ; taper « égal », Entrée : l'égaliseur au bout de "
        "la chaîne",
        [this, run, mixer, pick]
        {
            auto* shown = mixer();
            // The insert comes after the buses of the steps before: brought into view.
            if (shown != nullptr)
                shown->showStrip(run->insert);
            settle();
            auto* inserts = shown != nullptr ? shown->insertsOf(run->insert) : nullptr;
            check(inserts != nullptr, "l'insert de la piste Effets est à l'écran");
            auto* channel = shown != nullptr ? shown->insertsOf(run->track) : nullptr;
            check(channel != nullptr && channel->addArea().isEmpty(),
                  "la tranche du canal n'a pas de « ＋ effet » : ses effets vont sur son insert");
            if (inserts == nullptr)
                return;
            const auto at = inserts->addArea().getCentre();
            check(underHand(*inserts, at) == inserts,
                  "la case « ＋ effet » est sous la main, rien ne la couvre");
            handClick(*inserts, at);
            settle();
            pick(juce::String::fromUTF8("égal"));
        },
        // Enter reaches the field's owner through the message queue.
        [chain] { return !chain().empty(); });

    add("Effets : l'égaliseur au bout de la chaîne, le sélecteur fermé",
        [this, chain]
        {
            check(lastCommandType() == "plugin.insert", "la commande : " + lastCommandType());
            check(chain() == std::vector<std::string>{std::string{domain::internal::equaliser}},
                  "l'égaliseur, seul dans la chaîne");
            check(ui::EffectPickerView::current() == nullptr, "le sélecteur s'est fermé");
        });

    add("Effets : l'égaliseur posé s'entend (coupe-bas à 1 kHz)",
        [heard] { heard("effets-egaliseur", std::string{domain::internal::highPassFrequency}, 1000.0); });

    add(
        "Effets : clic droit sur le nom de la tranche, « Voir dans le flux » : F3 s'ouvre sur sa chaîne",
        [this, run, mixer]
        {
            auto* shown = mixer();
            auto* inserts = shown != nullptr ? shown->insertsOf(run->track) : nullptr;
            auto* strip = shown != nullptr ? shown->stripOf(run->track) : nullptr;
            if (strip == nullptr || inserts == nullptr)
                return;
            // The name sits above the slots.
            const auto name = juce::Point<int>{strip->getWidth() / 2, inserts->getY() / 2};
            handClick(*strip, name, juce::ModifierKeys{juce::ModifierKeys::rightButtonModifier});
            chooseMenuItem("Voir dans le flux");
        },
        [this, run, flux]
        {
            settle();
            auto* graph = flux();
            const auto* selected = graph != nullptr ? graph->graph().find(graph->selected()) : nullptr;
            return graph != nullptr && graph->isShowing() && selected != nullptr &&
                   selected->strip == run->track;
        });

    add("Effets : le flux ouvert sur la chaîne de la piste Effets",
        [this, run, flux]
        {
            auto* graph = flux();
            check(graph != nullptr && graph->isShowing(), "le flux est ouvert");
            if (graph == nullptr)
                return;
            const auto* selected = graph->graph().find(graph->selected());
            check(selected != nullptr && selected->strip == run->track,
                  "le flux montre la chaîne de la piste Effets");
        });

    add(
        "Effets : le « ＋ » au bout de la chaîne, dans le flux ; « compr », Entrée : le compresseur après "
        "l'égaliseur",
        [this, run, flux, pick]
        {
            auto* graph = flux();
            if (graph == nullptr)
                return;
            graph->focusStrip(run->insert);
            settle();
            const domain::flux::Link* end = nullptr;
            for (const auto* link : graph->chainEnds())
            {
                check(link->strip != run->track, "aucun « ＋ » au bout de la chaîne d'un canal");
                if (link->strip == run->insert)
                    end = link;
            }
            const auto plus = end != nullptr ? graph->plusOf(*end) : juce::Rectangle<float>{};
            check(!plus.isEmpty(), "un « ＋ » est dessiné au bout de la chaîne, sans survol");
            if (plus.isEmpty())
                return;
            handClick(*graph, plus.getCentre().roundToInt());
            settle();
            pick("compr");
        },
        [chain] { return chain().size() == 2; });

    add("Effets : le compresseur après l'égaliseur",
        [this, chain]
        {
            check(lastCommandType() == "plugin.insert", "la commande : " + lastCommandType());
            check(chain() == std::vector<std::string>{std::string{domain::internal::equaliser},
                                                      std::string{domain::internal::compressor}},
                  "égaliseur puis compresseur");
        });

    add("Effets : le compresseur posé depuis le flux s'entend (seuil à -40 dB)",
        [heard] { heard("effets-compresseur", std::string{domain::internal::threshold}, -40.0); });

    add(
        "Effets : au survol du premier lien, un « ＋ » ; Échap ferme le sélecteur sans rien poser",
        [this, run, flux, chain]
        {
            auto* graph = flux();
            if (graph == nullptr)
                return;
            graph->focusStrip(run->insert);
            settle();
            const domain::flux::Link* first = nullptr;
            for (const auto& link : graph->graph().links)
                if (link.strip == run->insert && link.beforeFader && link.insertIndex == 0 &&
                    link.kind == domain::flux::LinkKind::chain)
                    first = &link;
            if (first == nullptr)
            {
                check(false, "le premier lien de la chaîne");
                return;
            }
            check(graph->plusOf(*first).isEmpty(), "sans survol, pas de « ＋ » sur ce lien");
            // The middle of the link, where the pointer rests on it.
            const auto ends =
                graph->boundsOf(first->from).getCentre() + graph->boundsOf(first->to).getCentre();
            handMove(*graph, (ends / 2.0f).roundToInt());
            const auto plus = graph->plusOf(*first);
            check(!plus.isEmpty(), "au survol, un « ＋ » sur le lien");
            if (plus.isEmpty())
                return;
            run->before = chain();
            handClick(*graph, plus.getCentre().roundToInt());
            check(ui::EffectPickerView::current() != nullptr, "le sélecteur s'ouvre");
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
        },
        [] { return ui::EffectPickerView::current() == nullptr; });

    add("Effets : Échap a fermé le sélecteur, rien n'est posé",
        [this, run, chain] { check(chain() == run->before, "la chaîne n'a pas changé"); });

    add("Effets : « ＋ Nouvel insert » dans le flux et dans le mixer : bus.add",
        [this, run, flux, mixer]
        {
            run->buses = state_.buses().size();
            // The flux and the strips are two views of the Mixer.
            selection_.showInFlux({});
            settle();
            auto* graph = flux();
            auto* header =
                mixer() != nullptr ? button(*mixer(), juce::String::fromUTF8("＋ Nouvel insert")) : nullptr;
            check(graph != nullptr && graph->isShowing() && !graph->newBusButton().isVisible(),
                  "dans le flux du Mixer, un seul « ＋ Nouvel insert » : celui de l'en-tête");
            if (header == nullptr)
                return;
            check(header->isShowing() && underHand(*header, header->getLocalBounds().getCentre()) == header,
                  "le bouton est à l'écran, sous la main");
            handClick(*header, header->getLocalBounds().getCentre());
            settle();
            check(lastCommandType() == "bus.add" && state_.buses().size() == run->buses + 1 &&
                      graph->graph().find("s:" + state_.buses().back().id.toString() + ":sum") != nullptr,
                  "un bus de plus, dans le flux");
            if (auto* shown = dynamic_cast<ui::MixerPanel*>(panel("mixer")); shown != nullptr)
                shown->showView(ui::MixerPanel::View::strips);
            settle();
            auto* shown = mixer();
            auto* again =
                shown != nullptr ? button(*shown, juce::String::fromUTF8("＋ Nouvel insert")) : nullptr;
            check(again != nullptr && again->isShowing(), "« ＋ Nouvel insert » est dans l'en-tête du mixer");
            if (again != nullptr)
                handClick(*again, again->getLocalBounds().getCentre());
            check(state_.buses().size() == run->buses + 2, "un bus de plus par le mixer");
            static_cast<void>(bus_.undo());
            static_cast<void>(bus_.undo());
            settle();
        });

    // A drag from the browser: the press on the browser, the drag started as
    // its tree starts it, the pointer carried over the target and let go.
    const auto dragOnto = [this](juce::Component& target, juce::Point<int> at, const domain::PluginRef& ref)
    {
        auto* browser = panel("browser");
        auto* container =
            browser != nullptr ? juce::DragAndDropContainer::findParentDragContainerFor(browser) : nullptr;
        check(container != nullptr, "le navigateur est dans un conteneur de glisser");
        if (browser == nullptr || container == nullptr)
            return;
        const auto from = browser->getLocalBounds().getCentre();
        const auto pressed = juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier};
        handMove(*browser, from, {});
        handMove(*browser, from, pressed);
        container->startDragging(ui::EffectPickerView::dragDescription(ref), browser);
        const auto toInBrowser = browser->getLocalPoint(&target, at);
        for (int step = 1; step <= 10; ++step)
            handMove(*browser, from + (toInBrowser - from) * step / 10, pressed);
        handMove(*browser, toInBrowser, {});
        settle();
    };

    add(
        "Effets : un égaliseur glissé du navigateur sur la tranche : au bout de la chaîne",
        [this, run, mixer, dragOnto]
        {
            if (auto* shown = dynamic_cast<ui::MixerPanel*>(panel("mixer")); shown != nullptr)
                shown->showView(ui::MixerPanel::View::strips);
            settle();
            auto* shown = mixer();
            if (shown != nullptr)
                shown->showStrip(run->insert);
            settle();
            auto* strip = shown != nullptr ? shown->stripOf(run->insert) : nullptr;
            if (strip == nullptr)
                return;
            dragOnto(*strip,
                     strip->getLocalBounds().getCentre(),
                     internal(domain::internal::equaliser, "Égaliseur"));
        },
        [chain] { return chain().size() == 3; });

    add("Effets : trois effets, l'égaliseur glissé au bout",
        [this, chain]
        {
            check(lastCommandType() == "plugin.insert", "la commande : " + lastCommandType());
            check(chain().size() == 3 && chain().back() == domain::internal::equaliser,
                  "trois effets, l'égaliseur au bout");
        });

    add("Effets : l'égaliseur glissé s'entend (un second coupe-bas à 1 kHz)",
        [heard]
        { heard("effets-glisse-tranche", std::string{domain::internal::highPassFrequency}, 1000.0); });

    add(
        "Effets : un compresseur glissé sur le premier lien du flux : en tête de chaîne",
        [this, run, flux, dragOnto]
        {
            selection_.showInFlux({});
            settle();
            auto* graph = flux();
            if (graph == nullptr)
                return;
            graph->focusStrip(run->insert);
            settle();
            const domain::flux::Link* first = nullptr;
            for (const auto& link : graph->graph().links)
                if (link.strip == run->insert && link.beforeFader && link.insertIndex == 0 &&
                    link.kind == domain::flux::LinkKind::chain)
                    first = &link;
            if (first == nullptr)
                return;
            const auto ends =
                graph->boundsOf(first->from).getCentre() + graph->boundsOf(first->to).getCentre();
            dragOnto(
                *graph, (ends / 2.0f).roundToInt(), internal(domain::internal::compressor, "Compresseur"));
        },
        [chain] { return chain().size() == 4; });

    add("Effets : quatre effets, le compresseur glissé en tête",
        [this, chain]
        {
            check(lastCommandType() == "plugin.insert", "la commande : " + lastCommandType());
            check(chain().size() == 4 && chain().front() == domain::internal::compressor,
                  "quatre effets, le compresseur en tête");
        });

    add("Effets : les gestes défaits un à un, le projet rendu",
        [this, run]
        {
            while (depth() > run->depth && bus_.undo().ok())
                settle();
            check(state_.findTrack(run->track) == nullptr, "la piste Effets est partie avec ses effets");
        });
}

} // namespace daw::app
