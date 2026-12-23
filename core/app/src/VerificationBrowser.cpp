// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "KitSession.h"
#include "SampleLibrary.h"
#include "Verification.h"
#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/TempoCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/EffectPickerView.h"
#include "daw/ui/panels/BrowserPanel.h"
#include "daw/ui/panels/ChannelRackPanel.h"
#include "daw/ui/panels/MixerPanel.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <vector>

// --verify-navigateur: the browser's table played by the hand, on a
// library built here and measured behind the work, never the person's. What the
// speed of ten thousand sounds costs is in --verify-kit.

namespace daw::app
{
namespace
{

constexpr double rate = 48000.0;

void writeWav(const juce::File& file, const std::vector<float>& samples)
{
    static_cast<void>(file.getParentDirectory().createDirectory());
    static_cast<void>(file.deleteFile());
    juce::AudioBuffer<float> buffer{1, static_cast<int>(samples.size())};
    buffer.copyFrom(0, 0, samples.data(), static_cast<int>(samples.size()));
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(
        stream,
        juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(1).withBitsPerSample(24));
    if (writer != nullptr)
        static_cast<void>(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
}

// A tone that fades, the higher the brighter.
std::vector<float> tone(double hz, double seconds, double decayDbPerSecond)
{
    std::vector<float> samples(static_cast<std::size_t>(seconds * rate));
    for (std::size_t at = 0; at < samples.size(); ++at)
    {
        const auto time = static_cast<double>(at) / rate;
        samples[at] = static_cast<float>(0.7 * std::pow(10.0, -decayDbPerSecond * time / 20.0) *
                                         std::sin(2.0 * std::numbers::pi * hz * time));
    }
    return samples;
}

// A click every beat, a loop whose tempo is the answer.
std::vector<float> clicks(double bpm, double seconds)
{
    std::vector<float> samples(static_cast<std::size_t>(seconds * rate));
    const auto every = static_cast<std::size_t>(60.0 / bpm * rate);
    for (std::size_t at = 0; at < samples.size(); ++at)
    {
        const auto since = static_cast<double>(at % every) / rate;
        samples[at] =
            static_cast<float>(0.7 * std::exp(-since * 40.0) *
                               std::sin(2.0 * std::numbers::pi * 300.0 * static_cast<double>(at) / rate));
    }
    return samples;
}

} // namespace

void Verification::buildBrowser()
{
    struct Run
    {
        juce::File library;
        juce::File kicks;
        juce::File firstKick;
        juce::File secondKick;
        juce::File noRole;
        juce::File otherLoop;
        juce::File loop;
        juce::File bass;
        juce::File projects;
        juce::File opened;
        std::size_t sounds{0};
        std::string state;
        std::size_t depth{0};
        domain::TrackId channel;
        domain::TrackId other;
        std::string walked;
        double expectedMs{0.0};
        std::string channelSample;
        double from{0.0};
        double startedMs{0.0};
    };
    auto run = std::make_shared<Run>();

    const auto browser = [this] { return dynamic_cast<ui::BrowserPanel*>(panel("browser")); };
    const auto factsOf = [this](const juce::File& file) -> const ui::SoundFacts*
    {
        const auto entries = samples_.searchIndex();
        if (entries == nullptr)
            return nullptr;
        for (const auto& entry : *entries)
            if (entry.path == file.getFullPathName().toStdString())
                return entry.facts.has_value() ? &*entry.facts : nullptr;
        return nullptr;
    };
    const auto rowCentre = [browser](int row)
    {
        auto& table = browser()->table();
        return table.getRowPosition(row, true).getCentre();
    };
    const auto soundOn = [this](domain::TrackId channel) -> std::string
    {
        const auto* track = state_.findTrack(channel);
        return track != nullptr && track->sample.has_value() ? track->sample->name : std::string{};
    };
    // The edit of the last channel; nothing without a sample, whatever went wrong.
    const auto lastEdit = [this]() -> std::optional<domain::sample::SampleEdit>
    {
        if (state_.tracks().empty() || !state_.tracks().back().sample.has_value())
            return std::nullopt;
        return state_.tracks().back().sample->edit;
    };
    const auto firstOf = [browser]
    {
        const auto found = browser()->results();
        return found.empty() ? juce::File{} : found.front();
    };
    // By the hand, on the card: a button that the sound chosen has greyed takes nothing.
    const auto clickButton = [this, browser](const juce::String& text)
    {
        auto* found = button(*browser(), text);
        if (found == nullptr || !found->isEnabled())
            return check(false, "le bouton « " + text.toStdString() + " » répond");
        handClick(*found, found->getLocalBounds().getCentre());
    };
    const auto stopped = [this] { return samples_.auditionFraction() < 0.0; };
    const auto sounding = [this] { return samples_.auditionPeakDb() > -60.0f; };

    add(
        "Navigateur : une bibliothèque construite, mesurée derrière le travail",
        [this, run, browser]
        {
            // « Les sons de Proof », a place while there is no folder of one's own.
            if (samples_.proofSounds().isDirectory() && browser() != nullptr)
                check(!samples_.folders().empty() ||
                          browser()->railHas(juce::String::fromUTF8(u8"Les sons de Proof")),
                      "sans dossier à soi : « Les sons de Proof » dans la colonne");
            else
                note("pas de sons de Proof à côté de l'exécutable : leur place n'est pas regardée");
            run->library = folder_.getChildFile("Club Pack");
            static_cast<void>(run->library.deleteRecursively());
            run->kicks = run->library.getChildFile("Kicks");
            for (int index = 0; index < 9; ++index)
            {
                const auto file = run->kicks.getChildFile("Kick Club 0" + juce::String(index + 1) + ".wav");
                writeWav(file, tone(50.0 + index * 40.0, 0.15 + index * 0.05, 120.0));
                ++run->sounds;
                if (index == 0)
                    run->firstKick = file;
                if (index == 1)
                    run->secondKick = file;
            }
            run->loop = run->library.getChildFile("Loops/Keys Night 120 Am.wav");
            writeWav(run->loop, clicks(120.0, 8.0));
            ++run->sounds;
            run->bass = run->library.getChildFile("808/808 Round.wav");
            writeWav(run->bass, tone(55.0, 4.0, 6.0));
            ++run->sounds;
            run->noRole = run->library.getChildFile("Textures/Verre.wav");
            writeWav(run->noRole, tone(700.0, 0.3, 120.0));
            ++run->sounds;
            run->otherLoop = run->library.getChildFile("Loops/Pluck Dusk 100 Dm.wav");
            writeWav(run->otherLoop, clicks(100.0, 8.0));
            ++run->sounds;

            samples_.addFolder(run->library);
            kitSession_->indexInBackground();
            run->state = domain::json::write(state_.toValue());
            run->depth = depth();
        },
        [this, run, factsOf]
        {
            return kitSession_->stage() == ui::KitHost::Stage::ready && factsOf(run->bass) != nullptr &&
                   factsOf(run->firstKick) != nullptr;
        },
        180000.0);

    add(
        "Navigateur : la table montre tous les sons ; la ligne les compte",
        [this, browser]
        {
            check(!browser()->railHas(juce::String::fromUTF8(u8"Les sons de Proof")),
                  "un dossier à soi : « Les sons de Proof » n'est plus dans la colonne");
            browser()->showPlace(1);
        },
        [browser, run] { return browser()->results().size() == run->sounds; },
        5000.0);

    add("Navigateur : les mesures sont lues, ou rien n'est dit",
        [this, browser, run, factsOf]
        {
            check(browser()->statusText().startsWith(juce::String(run->sounds) + " sons"),
                  "la ligne dit : " + browser()->statusText().toStdString());
            const auto* loop = factsOf(run->loop);
            check(loop != nullptr && loop->loop.loop, "la boucle est lue comme une boucle");
            check(loop != nullptr && loop->loop.bpm == 120.0, "son tempo, par son nom");
            check(loop != nullptr && loop->loop.key.has_value() && loop->loop.key->tonic == 9,
                  "sa tonalité, par son nom : la mineur");
            const auto* kick = factsOf(run->firstKick);
            check(kick != nullptr && kick->role == domain::kit::Role::kick, "un kick est un kick");
            check(kick != nullptr && kick->bright == -1, "le plus grave des kicks est dit sombre");
            check(kick != nullptr && *std::max_element(kick->shape.begin(), kick->shape.end()) > 100,
                  "sa petite onde est gardée");
            check(depth() == run->depth, "mesurer n'écrit rien dans le projet");
            snapshot("navigateur-tout");
        });

    add("Navigateur : le dossier ouvert montre ses sous-dossiers",
        [this, run]
        {
            auto* parent = browserItem(run->library);
            if (parent == nullptr)
                return check(false, "le dossier est dans les places");
            parent->setOpen(true);
            check(browserItem(run->kicks) != nullptr, "« Kicks » est dedans");
        });

    add(
        "Navigateur : un clic sur le dossier « Kicks » : la table ne montre que lui",
        [this, run]
        {
            auto* item = browserItem(run->kicks);
            if (item == nullptr)
                return check(false, "« Kicks » est dans le dossier");
            auto* rail = item->getOwnerView();
            handClick(*rail, item->getItemPosition(true).getCentre());
        },
        [browser] { return browser()->results().size() == 9; },
        3000.0);

    add(
        "Navigateur : un clic sur une rangée : le son est choisi, joué, sans rien écrire",
        [this, browser, rowCentre]
        {
            const auto found = browser()->results();
            if (found.size() < 3)
                return check(false, "des sons dans la table");
            handClick(browser()->table(), rowCentre(1));
            check(browser()->chosen() == found[1], "le son de la rangée est sur la fiche");
            check(samples_.auditioned() == found[1], "et il est en écoute");
        },
        sounding,
        3000.0);

    add(
        "Navigateur : flèche basse : le son suivant, joué",
        [this, browser, run]
        {
            check(depth() == run->depth && domain::json::write(state_.toValue()) == run->state,
                  "le projet n'a pas bougé");
            const auto found = browser()->results();
            if (found.size() < 3)
                return check(false, "des sons dans la table");
            check(handKey(juce::KeyPress{juce::KeyPress::downKey}), "la table a le clavier");
            check(browser()->chosen() == found[2], "la rangée d'après est choisie");
            check(samples_.auditioned() == found[2], "et elle est en écoute");
        },
        sounding,
        3000.0);

    add(
        "Navigateur : une boucle de huit secondes, en écoute",
        [browser, run] { static_cast<void>(browser()->selectSound(run->loop)); },
        sounding,
        3000.0);

    add(
        "Navigateur : Échap l'arrête, bien avant sa fin",
        [this, browser]
        {
            browser()->table().grabKeyboardFocus();
            check(handKey(juce::KeyPress{juce::KeyPress::escapeKey}), "Échap est pris");
        },
        stopped,
        1000.0);

    add(
        "Navigateur : retour au dossier « Kicks »",
        [browser, run] { static_cast<void>(browser()->showFolder(run->kicks)); },
        [browser] { return browser()->results().size() == 9; },
        3000.0);

    add(
        "Navigateur : « kick sombre » : les kicks sombres, leurs menus allumés",
        [this] { browserSearch()->setText("kick sombre", true); },
        [browser] { return browser()->chipLit(0) && !browser()->results().empty(); },
        3000.0);

    add("Navigateur : ce qui a répondu est un kick sombre, chaque fois",
        [this, browser, factsOf]
        {
            const auto found = browser()->results();
            check(found.size() == 3, "le tiers le plus sombre de neuf : " + std::to_string(found.size()));
            for (const auto& file : found)
            {
                const auto* facts = factsOf(file);
                check(facts != nullptr && facts->role == domain::kit::Role::kick && facts->bright == -1,
                      file.getFileName().toStdString() + " est un kick sombre");
            }
            check(browser()->chipLit(3), "« Brillance » est allumé");
            check(!browser()->chipLit(2), "« Durée » ne l'est pas");
            snapshot("navigateur-kick-sombre");
        });

    // The menus by the hand: the button clicked, the item reached by the keyboard.
    const auto menuOpen = [] { return juce::Component::getCurrentlyModalComponent() != nullptr; };
    add(
        "Navigateur : « Durée » ouvre son menu",
        [this, clickButton]
        {
            parkPointer();
            clickButton(juce::String::fromUTF8(u8"Durée"));
        },
        menuOpen,
        3000.0);
    add(
        "Navigateur : « Court » écrit son mot dans le champ",
        [this] { chooseMenuItem("Court"); },
        [this] { return browserSearch()->getText() == "kick sombre court"; },
        3000.0);
    add(
        "Navigateur : « Brillance », allumé, ouvre son menu",
        [this, clickButton]
        {
            parkPointer();
            clickButton("Brillance");
        },
        menuOpen,
        3000.0);
    add(
        "Navigateur : « Retirer ce filtre » retire son mot",
        [this] { chooseMenuItem("Retirer ce filtre"); },
        [this] { return browserSearch()->getText() == "kick court"; },
        3000.0);

    add(
        "Navigateur : « boucle 120 » : la boucle seule",
        [this] { browserSearch()->setText("boucle 120", true); },
        [browser, run]
        { return browser()->results().size() == 1 && browser()->results().front() == run->loop; },
        3000.0);

    add(
        "Navigateur : « en la » : la 808",
        [this] { browserSearch()->setText("en la", true); },
        [browser, run]
        {
            const auto found = browser()->results();
            return std::find(found.begin(), found.end(), run->bass) != found.end();
        },
        3000.0);

    add(
        "Navigateur : Échap vide la recherche",
        [this] { static_cast<void>(browserSearch()->keyPressed(juce::KeyPress{juce::KeyPress::escapeKey})); },
        [this] { return browserSearch()->isEmpty(); },
        3000.0);

    add(
        "Navigateur : deux clics sur « Durée » : le plus long d'abord",
        [this, browser]
        {
            auto& header = browser()->table().getHeader();
            auto left = 0;
            for (int at = 0; at < header.getNumColumns(true); ++at)
            {
                if (header.getColumnIdOfIndex(at, true) == 6)
                    break;
                left += header.getColumnWidth(header.getColumnIdOfIndex(at, true));
            }
            const juce::Point<int> title{left + header.getColumnWidth(6) / 2, header.getHeight() / 2};
            handClick(header, title);
            settle();
            handClick(header, title);
        },
        [browser, factsOf]
        {
            const auto found = browser()->results();
            if (found.size() < 2)
                return false;
            const auto* first = factsOf(found.front());
            const auto* last = factsOf(found.back());
            return first != nullptr && last != nullptr && first->seconds > last->seconds;
        },
        3000.0);

    add(
        "Navigateur : un clic sur « Nom » : le tri rendu aux noms",
        [browser] { browser()->table().getHeader().setSortColumnId(3, true); },
        [browser, run]
        {
            const auto found = browser()->results();
            return !found.empty() && found.front() == run->firstKick;
        },
        3000.0);

    add(
        "Navigateur : ★ sur une rangée : un favori, sur la machine",
        [this, browser, rowCentre, run, firstOf]
        {
            run->firstKick = firstOf();
            handClick(browser()->table(),
                      {browser()->table().getHeader().getColumnWidth(1) / 2, rowCentre(0).y});
            check(samples_.favourites().count(run->firstKick.getFullPathName().toStdString()) == 1,
                  "le son est dans les favoris");
            check(domain::json::write(state_.toValue()) == run->state, "le projet n'a pas bougé");
            browser()->showPlace(0);
        },
        [browser] { return browser()->results().size() == 1; },
        3000.0);

    add("Navigateur : les Favoris ne montrent que lui ; ★ l'en retire",
        [this, browser, rowCentre, run, firstOf]
        {
            check(firstOf() == run->firstKick, "le favori est là");
            handClick(browser()->table(),
                      {browser()->table().getHeader().getColumnWidth(1) / 2, rowCentre(0).y});
            check(samples_.favourites().empty(), "plus aucun favori");
        });

    add(
        "Navigateur : un canal sampler choisi ; Entrée y met le son",
        [this, browser, run, soundOn]
        {
            run->channel = domain::TrackId::generate();
            auto sample = samples_.import(run->secondKick);
            if (!sample)
                return check(false, "le kick entre dans le projet");
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(
                std::make_unique<domain::AddTrack>(run->channel, "Kick", 0.0, domain::TrackId::generate()));
            commands.push_back(std::make_unique<domain::SetTrackSample>(run->channel, sample.value()));
            domain::GroupOptions group{};
            group.label = "canal sampler : le kick du navigateur";
            const auto laid = bus_.executeGroup(std::move(commands), group);
            if (!laid.ok())
                return check(false, "le canal est posé : " + laid.error().message);
            selection_.selectTrack(run->channel);
            settle();
            run->depth = depth();
            run->channelSample = soundOn(run->channel);
            check(!run->channelSample.empty(), "le canal joue son kick");

            check(browser()->selectSound(run->firstKick), "le son est choisi");
            browser()->table().grabKeyboardFocus();
            check(handKey(juce::KeyPress{juce::KeyPress::returnKey}), "la table prend Entrée");
        },
        [run, soundOn] { return soundOn(run->channel) != run->channelSample; },
        3000.0);

    add(
        "Navigateur : une entrée d'historique, défaite par Ctrl+Z ; Maj + ↓ deux fois sur le canal",
        [this, browser, run, soundOn]
        {
            check(depth() == run->depth + 1, "une entrée de plus");
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(soundOn(run->channel) == run->channelSample, "le son d'avant est revenu");
            check(depth() == run->depth, "l'entrée est défaite");

            check(browser()->selectSound(run->firstKick), "le son est choisi");
            browser()->table().grabKeyboardFocus();
            const juce::KeyPress walk{juce::KeyPress::downKey, juce::ModifierKeys::shiftModifier, 0};
            check(handKey(walk), "la table prend Maj + ↓");
            settle();
            check(handKey(walk), "et encore");
            settle();
        },
        [this, run] { return depth() == run->depth + 1; },
        3000.0);

    add("Navigateur : deux pas, une entrée ; Ctrl+Z rend le son du départ",
        [this, browser, run, soundOn]
        {
            check(depth() == run->depth + 1, "toute la suite fait une entrée d'historique");
            const auto playing = juce::String{soundOn(run->channel)};
            check(playing.startsWith(browser()->chosen().getFileNameWithoutExtension()),
                  "le canal joue le son choisi : " + playing.toStdString());
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(soundOn(run->channel) == run->channelSample, "le son du départ est revenu");
        });

    add(
        "Navigateur : « Remplacer », par la main : le son sur le canal",
        [browser, run, clickButton]
        {
            static_cast<void>(browser()->selectSound(run->firstKick));
            clickButton("Remplacer");
        },
        [run, soundOn] { return soundOn(run->channel) != run->channelSample; },
        3000.0);

    add("Navigateur : Ctrl+Z ; Maj + ↓ sur ce canal, puis sur un autre : le premier garde sa suite",
        [this, browser, run, soundOn]
        {
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(soundOn(run->channel) == run->channelSample, "le son d'avant est revenu");

            run->other = domain::TrackId::generate();
            auto sample = samples_.import(run->bass);
            if (!sample)
                return check(false, "la 808 entre dans le projet");
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(
                std::make_unique<domain::AddTrack>(run->other, "Autre", 0.0, domain::TrackId::generate()));
            commands.push_back(std::make_unique<domain::SetTrackSample>(run->other, sample.value()));
            domain::GroupOptions group{};
            group.label = "canal sampler : un autre";
            static_cast<void>(bus_.executeGroup(std::move(commands), group));
            selection_.selectTrack(run->channel);
            settle();

            check(browser()->selectSound(run->firstKick), "le son est choisi");
            browser()->table().grabKeyboardFocus();
            const juce::KeyPress walk{juce::KeyPress::downKey, juce::ModifierKeys::shiftModifier, 0};
            check(handKey(walk), "Maj + ↓ sur le premier canal");
            settle();
            check(handKey(walk), "et encore, pour qu'il change de son");
            settle();
            run->walked = soundOn(run->channel);
            check(run->walked != run->channelSample, "le canal a changé de son");

            selection_.selectTrack(run->other);
            settle();
            check(handKey(walk), "Maj + ↓ sur l'autre");
            settle();
            check(soundOn(run->channel) == run->walked, "le premier canal garde le son de sa suite");
            check(soundOn(run->other) != std::string{}, "l'autre joue le sien");

            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            selection_.selectTrack(run->channel);
            settle();
        });

    // A proof by what it does: a loop at 150 in a file of 120 is read 1,25 times
    // as fast. Set apart from the state that asks for it.
    add(
        "Navigateur : « Au tempo » : la boucle se lit au tempo du projet",
        [this, browser, run]
        {
            static_cast<void>(bus_.execute(std::make_unique<domain::SetTempoPointBpm>(
                domain::ProjectState::originTempoPointId(), 150.0)));
            settle();
            check(browser()->selectSound(run->loop), "la boucle est choisie");
        },
        [this, run]
        {
            if (samples_.auditionFraction() <= 0.0)
                return false;
            run->from = samples_.auditionFraction();
            run->startedMs = juce::Time::getMillisecondCounterHiRes();
            return true;
        },
        3000.0);

    add(
        "Navigateur : en une seconde, plus d'un huitième de la boucle est passé",
        [] {},
        [run] { return juce::Time::getMillisecondCounterHiRes() - run->startedMs >= 1000.0; },
        3000.0);

    add(
        "Navigateur : au tempo, 1,25 fois plus vite ; sans, à sa vitesse",
        [this, browser, run, lastEdit, clickButton]
        {
            const auto seconds = (juce::Time::getMillisecondCounterHiRes() - run->startedMs) / 1000.0;
            const auto speed = (samples_.auditionFraction() - run->from) * 8.0 / seconds;
            note("lu à " + juce::String(speed, 3).toStdString() + " fois sa vitesse");
            check(speed > 1.1 && speed < 1.4, "au tempo du projet : 1,25 fois");

            // What is heard is what lands.
            auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
            const auto count = state_.tracks().size();
            if (auto* target = dynamic_cast<juce::DragAndDropTarget*>(rack); target != nullptr)
                target->itemDropped(
                    {"sample:" + run->loop.getFullPathName(), panel("browser"), {4, rack->getHeight() - 4}});
            settle();
            check(state_.tracks().size() == count + 1, "la boucle posée est un canal");
            const auto edit = lastEdit();
            check(edit.has_value() && edit->stretch == domain::sample::SampleEdit::Stretch::tempo &&
                      edit->sampleBpm == 120.0,
                  "posée, elle reste au tempo");
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});

            clickButton("Au tempo");
            samples_.stopAudition();
            check(browser()->selectSound(run->loop), "la boucle est de nouveau choisie");
            // ▶ is an icon: as wide as high, not as « Écouter », its bubble
            if (auto* play = button(*browser(), juce::String::fromUTF8(u8"Écouter")); play != nullptr)
                check(play->getWidth() == play->getHeight(),
                      "▶ carré sur la fiche : " + std::to_string(play->getWidth()) + " × " +
                          std::to_string(play->getHeight()));
            else
                check(false, "▶ sur la fiche");
        },
        [this, run]
        {
            if (samples_.auditionFraction() <= 0.0)
                return false;
            run->from = samples_.auditionFraction();
            run->startedMs = juce::Time::getMillisecondCounterHiRes();
            return true;
        },
        3000.0);

    add(
        "Navigateur : une seconde encore, sans le tempo",
        [] {},
        [run] { return juce::Time::getMillisecondCounterHiRes() - run->startedMs >= 1000.0; },
        3000.0);

    add("Navigateur : sans le tempo, à sa vitesse ; « En do » : le son posé accordé",
        [this, browser, run, lastEdit, clickButton]
        {
            const auto seconds = (juce::Time::getMillisecondCounterHiRes() - run->startedMs) / 1000.0;
            const auto speed = (samples_.auditionFraction() - run->from) * 8.0 / seconds;
            note("lu à " + juce::String(speed, 3).toStdString() + " fois sa vitesse");
            check(speed > 0.9 && speed < 1.1, "à sa vitesse");

            auto* rack = dynamic_cast<ui::ChannelRackPanel*>(panel("channel_rack"));
            const auto count = state_.tracks().size();
            if (auto* target = dynamic_cast<juce::DragAndDropTarget*>(rack); target != nullptr)
                target->itemDropped(
                    {"sample:" + run->loop.getFullPathName(), panel("browser"), {4, rack->getHeight() - 4}});
            settle();
            check(state_.tracks().size() == count + 1 && !lastEdit().has_value(),
                  "posée sans le tempo, elle n'a aucun réglage");
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});

            check(browser()->selectSound(run->bass), "la 808 est choisie");
            clickButton("En do");
            if (auto* target = dynamic_cast<juce::DragAndDropTarget*>(rack); target != nullptr)
                target->itemDropped(
                    {"sample:" + run->bass.getFullPathName(), panel("browser"), {4, rack->getHeight() - 4}});
            settle();
            const auto edit = lastEdit();
            check(edit.has_value() && std::abs(edit->pitchCents - 300.0) < 20.0,
                  "de la à do : 300 cents, écrits sur le son : " +
                      (edit.has_value() ? juce::String(edit->pitchCents, 1).toStdString()
                                        : std::string{"rien"}));
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            clickButton("En do");
            samples_.stopAudition();
        });

    add(
        "Navigateur : le morceau joue : la boucle part à son prochain temps",
        [this, browser, run, clickButton]
        {
            check(browser()->selectSound(run->loop), "la boucle est choisie");
            samples_.stopAudition();
            clickButton("Au tempo"); // rendu à la boucle, éteint plus haut
            samples_.stopAudition();
            key(juce::KeyPress{juce::KeyPress::spaceKey});
            settle();
        },
        [this]
        { return clock_.isPlaying() && clock_.positionBeats() - std::floor(clock_.positionBeats()) < 0.3; },
        5000.0);

    add(
        "Navigateur : la boucle attend le temps",
        [this, browser, run]
        {
            const auto beats = clock_.positionBeats();
            run->expectedMs = (std::ceil(beats) - beats) * 60.0 / state_.tempoAt(beats) * 1000.0;
            check(browser()->selectSound(run->loop), "la boucle est choisie");
        },
        [this] { return samples_.auditionStartMilliseconds() >= 0.0; },
        3000.0);

    add("Navigateur : son premier son tombe sur le temps ; le morceau arrêté",
        [this, run]
        {
            const auto heard = samples_.auditionStartMilliseconds();
            note("attendu " + juce::String(run->expectedMs, 0).toStdString() + " ms, entendu " +
                 juce::String(heard, 0).toStdString() + " ms ; niveau " +
                 juce::String(samples_.auditionPeakDb(), 1).toStdString() + " dBFS, avancée " +
                 juce::String(samples_.auditionFraction(), 3).toStdString());
            check(run->expectedMs > 100.0, "assez loin du temps pour que l'attente se voie");
            check(std::abs(heard - run->expectedMs) <= 40.0, "sur le temps, à 40 ms près");
            samples_.stopAudition();
            key(juce::KeyPress{juce::KeyPress::spaceKey});
            settle();
        });

    add(
        "Navigateur : un fichier copié dans le dossier : la recherche suivante le trouve",
        [this, run]
        {
            writeWav(run->kicks.getChildFile("Kick Copie.wav"), tone(90.0, 0.2, 120.0));
            browserSearch()->setText("copie", true);
        },
        [browser]
        {
            const auto found = browser()->results();
            return found.size() == 1 && found.front().getFileName() == "Kick Copie.wav";
        },
        5000.0);

    add(
        "Navigateur : la recherche vidée",
        [this, browser]
        {
            juce::StringArray names;
            for (const auto& file : browser()->results())
                names.add(file.getFileName());
            note("« copie » a répondu : " + names.joinIntoString(", ").toStdString());
            browserSearch()->setText({}, true);
        },
        [this] { return browserSearch()->isEmpty(); },
        3000.0);

    add(
        "Navigateur : sur la toile : la boucle posée reste au tempo",
        [this, browser, run]
        {
            check(browser()->selectSound(run->loop), "la boucle est choisie");
            samples_.stopAudition();
            auto* canvas = dynamic_cast<juce::DragAndDropTarget*>(panel("canvas"));
            run->depth = depth();
            if (canvas != nullptr)
                canvas->itemDropped({"sample:" + run->loop.getFullPathName(), panel("browser"), {200, 100}});
            settle();
        },
        [this, run] { return depth() == run->depth + 1; },
        3000.0);

    add("Navigateur : le bloc audio garde le réglage ; Ctrl+Z le retire",
        [this]
        {
            const auto& clips = state_.audioClips();
            check(!clips.empty() && clips.back().sample.edit.has_value() &&
                      clips.back().sample.edit->stretch == domain::sample::SampleEdit::Stretch::tempo,
                  "le bloc joue la boucle au tempo");
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
        });

    add(
        "Navigateur : un kick choisi, « Proches » ouvre son menu",
        [this, browser, run, clickButton]
        {
            check(browser()->selectSound(run->secondKick), "le kick est choisi");
            samples_.stopAudition();
            parkPointer();
            clickButton("Proches");
        },
        menuOpen,
        3000.0);
    add(
        "Navigateur : « Proches » : son premier mot répond",
        [this] { chooseMenuItem("comme celui-ci"); },
        [browser] { return browser()->statusText().contains(juce::String::fromUTF8(u8"Échap")); },
        3000.0);
    add("Navigateur : « Proches » : d'autres kicks, jamais le même ; Échap revient",
        [this, browser, run]
        {
            const auto found = browser()->results();
            check(!found.empty() && found.size() <= domain::kit::mostProposals, "des voisins");
            check(std::find(found.begin(), found.end(), run->secondKick) == found.end(), "pas lui-même");
            snapshot("navigateur-proches");
            check(browser()->statusText().contains(juce::String::fromUTF8(u8"Échap")),
                  "la ligne dit comment revenir");
        });

    // A sound no word names: its neighbours by the measures alone.
    const auto nearOfNoRole =
        [this, clickButton, browser, menuOpen, run](const juce::String& name, juce::File Run::*sound)
    {
        add(
            "Navigateur : " + name.toStdString() + " sans rôle, « Proches » ouvre son menu",
            [this, clickButton, browser, run, sound]
            {
                check(browser()->selectSound(run.get()->*sound), "le son est choisi");
                samples_.stopAudition();
                parkPointer();
                clickButton("Proches");
            },
            menuOpen,
            3000.0);
        add(
            "Navigateur : " + name.toStdString() + " sans rôle, « Proches » répond",
            [this] { chooseMenuItem("comme celui-ci"); },
            [browser] { return browser()->statusText().contains(juce::String::fromUTF8(u8"Échap")); },
            3000.0);
    };
    nearOfNoRole(juce::String::fromUTF8(u8"un son court"), &Run::noRole);
    add("Navigateur : « Proches », un son court sans rôle : des sons d'autres rôles, jamais une boucle",
        [this, browser, run]
        {
            const auto found = browser()->results();
            check(!found.empty() && found.size() <= domain::kit::mostProposals, "des voisins");
            check(std::find(found.begin(), found.end(), run->noRole) == found.end(), "pas lui-même");
            check(std::find(found.begin(), found.end(), run->loop) == found.end() &&
                      std::find(found.begin(), found.end(), run->otherLoop) == found.end(),
                  "pas de boucle");
            check(std::any_of(found.begin(),
                              found.end(),
                              [run](const juce::File& file) { return file.isAChildOf(run->kicks); }),
                  "des kicks, par leurs mesures");
            check(browser()->statusText().contains(juce::String::fromUTF8(u8"tous rôles")),
                  "la ligne dit que les rôles sont mêlés");
        });
    nearOfNoRole(juce::String::fromUTF8(u8"une boucle"), &Run::loop);
    add("Navigateur : « Proches », une boucle sans rôle : la seule autre boucle",
        [this, browser, run]
        {
            const auto found = browser()->results();
            check(found.size() == 1 && found.front() == run->otherLoop, "l'autre boucle, seule");
        });

    add(
        "Navigateur : sur une tranche du Mixer : un canal sur cet insert",
        [this, run, stopped]
        {
            juce::ignoreUnused(stopped);
            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            const auto* channel = state_.findTrack(run->channel);
            if (channel == nullptr)
                return check(false, "le canal de l'essai est encore là");
            const auto insert = channel->output;
            static_cast<void>(view_.showPage("mixer", true));
            if (mixer == nullptr)
                return check(false, "la page Mixer");
            mixer->showView(ui::MixerPanel::View::strips);
            settle();
            mixer->showStrip(insert);
            settle();
            auto* strip = dynamic_cast<juce::DragAndDropTarget*>(mixer->stripOf(insert));
            if (strip == nullptr)
                return check(false, "la tranche de l'insert");
            check(strip->isInterestedInDragSource(
                      {"sample:" + run->bass.getFullPathName(), panel("browser"), {1, 1}}),
                  "la tranche prend un son");
            run->depth = depth();
            strip->itemDropped({"sample:" + run->bass.getFullPathName(), panel("browser"), {1, 1}});
            settle();
        },
        [this, run] { return depth() == run->depth + 1; },
        3000.0);

    add("Navigateur : le canal neuf va sur l'insert ; une entrée d'historique, Ctrl+Z la retire",
        [this, run]
        {
            const auto& fresh = state_.tracks().back();
            check(fresh.sample.has_value(), "un canal sampler");
            const auto* channel = state_.findTrack(run->channel);
            check(channel != nullptr && fresh.output == channel->output, "sur l'insert de la tranche");
            const auto count = state_.tracks().size();
            key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            check(state_.tracks().size() == count - 1, "Ctrl+Z le retire");
            static_cast<void>(view_.showPage("mixer", false));
        });

    add(
        "Navigateur : les effets et les instruments sont des places",
        [this, browser]
        {
            // Listed by the host, shown at once.
            browser()->showPlace(2);
            if (browser()->table().getNumRows() == 0)
                note("aucun instrument installé sur cette machine : rien à glisser");
            else
            {
                const auto drag = browser()->dragOf(0);
                auto* target = dynamic_cast<juce::DragAndDropTarget*>(panel("channel_rack"));
                check(target != nullptr && target->isInterestedInDragSource({drag, panel("browser"), {1, 1}}),
                      "le rack prend un instrument");
                const auto count = state_.tracks().size();
                if (target != nullptr)
                    target->itemDropped({drag, panel("browser"), {1, 1}});
                settle();
                check(state_.tracks().size() == count + 1 && state_.tracks().back().plugins.size() == 1,
                      "un canal, son instrument dessus");
                key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0});
            }
            browser()->showPlace(3);
        },
        [] { return true; });

    add("Navigateur : un effet se glisse",
        [this, browser]
        {
            if (browser()->table().getNumRows() == 0)
                return note("aucun effet installé sur cette machine : rien à glisser");
            check(ui::EffectPickerView::fromDrag(browser()->dragOf(0)).has_value(),
                  "une rangée se glisse en plugin");
        });

    add(
        "Navigateur : un double-clic sur un projet l'ouvre",
        [this, browser, run, rowCentre]
        {
            auto* library = dynamic_cast<SampleLibrary*>(&samples_);
            if (library == nullptr)
                return check(false, "la bibliothèque de l'application");
            run->projects = folder_.getChildFile("projets");
            static_cast<void>(run->projects.getChildFile("Morceau A.dawproj").createDirectory());
            library->projectsFolder = run->projects;
            library->onOpenProject = [run](const juce::File& project) { run->opened = project; };
            browser()->showPlace(4);
            check(browser()->rowNamed("Morceau A") == 0, "le projet est dans la table");
            handDoubleClick(browser()->table(), rowCentre(0));
        },
        [run] { return run->opened.getFileNameWithoutExtension() == "Morceau A"; },
        3000.0);

    add("Navigateur : la bibliothèque retirée",
        [this, browser, run]
        {
            samples_.removeFolder(run->library);
            static_cast<void>(run->library.deleteRecursively());
            browser()->showPlace(1);
            check(domain::json::write(state_.toValue()) != std::string{}, "le projet se lit encore");
        });
}

} // namespace daw::app
