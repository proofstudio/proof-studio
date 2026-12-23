// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "Verification.h"
#include "daw/domain/command/CommandRegistry.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/persistence/ProjectStore.h"

#include <memory>
#include <string>

// --verify-refus: a project that does not open.
//
// Run on a project that opens, it writes three tracks and ends:
// scripts/verify-refus.ps1 then damages a copy of it two ways (a schema newer
// than this build, a journal row that no longer reads). Run on each of those,
// the process that cannot open it hands over to one on a new project
// (--projet-refuse); that one says why, and for the damaged journal makes a
// copy kept up to the last readable action, the original left as it was.

namespace daw::app
{
namespace
{

constexpr auto refusalTitle = "Le projet ne s'ouvre pas";

juce::StringArray buttonsOf(const juce::AlertWindow& alert)
{
    juce::StringArray names;
    for (auto* child : alert.getChildren())
        if (auto* button = dynamic_cast<juce::TextButton*>(child))
            names.add(button->getButtonText());
    return names;
}

// The rows a copy replays, on a bus of its own; -1 when it does not.
int replayedCommands(const juce::File& folder)
{
    auto store = persistence::ProjectStore::open(
        persistence::ProjectFolder{std::filesystem::path{folder.getFullPathName().toWideCharPointer()}});
    if (!store)
        return -1;
    domain::ProjectState state;
    domain::CommandRegistry registry{domain::CommandRegistry::withBuiltinCommands()};
    domain::CommandBus bus{state, registry};
    const auto report = store.value()->replayInto(bus);
    static_cast<void>(store.value()->close());
    return report ? static_cast<int>(report.value().commands) : -1;
}

} // namespace

void Verification::buildRefusal()
{
    if (refusedProject_ == juce::File{})
    {
        add("trois pistes écrites, le projet que le script abîmera",
            [this]
            {
                for (const auto* name : {"Une", "Deux", "Trois"})
                    check(bus_.execute(
                                  std::make_unique<domain::AddTrack>(domain::TrackId::generate(), name, 0.0))
                              .ok(),
                          std::string{"la piste « "} + name + " »");
            });
        return;
    }

    auto original = std::make_shared<juce::MemoryBlock>();
    auto copyOffered = std::make_shared<bool>(false);

    add(
        "le processus qui n'a pas pu l'ouvrir a passé la main : une fenêtre dit pourquoi",
        [] {},
        [] { return alertSaying(juce::String::fromUTF8(refusalTitle)) != nullptr; },
        15000.0);

    add("la raison en une phrase, sur un projet neuf",
        [this, original, copyOffered]
        {
            auto* alert = alertSaying(juce::String::fromUTF8(refusalTitle));
            if (alert == nullptr)
                return check(false, "la fenêtre est là");

            const auto said = lastRefusal_ ? lastRefusal_() : juce::String{};
            note("dit : " + said.toStdString());
            check(said.contains(refusedProject_.getFileNameWithoutExtension()), "elle nomme le projet");
            check(said.contains(juce::String::fromUTF8("Un projet neuf est ouvert à sa place")),
                  "elle dit qu'un projet neuf est ouvert");
            check(state_.tracks().empty() && projectFolder_ != refusedProject_,
                  "le projet ouvert est neuf, pas celui refusé");

            const auto buttons = buttonsOf(*alert);
            *copyOffered = buttons.size() == 2;
            static_cast<void>(refusedProject_.getChildFile("project.db").loadFileAsData(*original));
            if (said.contains(juce::String::fromUTF8("version plus récente")))
            {
                note("cas : schéma");
                // One past this build's, as scripts/verify-refus.ps1 writes it (a hard-coded 10
                // had aged).
                const auto newer = static_cast<int>(persistence::ProjectStore::schemaVersion) + 1;
                check(said.contains(juce::String::fromUTF8("schéma ") + juce::String(newer)),
                      "elle dit le schéma du projet");
                check(!*copyOffered, "aucune copie proposée : elle ne s'ouvrirait pas mieux");
            }
            else
            {
                note("cas : journal");
                check(said.contains(juce::String::fromUTF8("ne se relit plus à partir de l'action")),
                      "elle dit l'action où l'historique s'arrête");
                check(*copyOffered && buttons[0].startsWith(juce::String::fromUTF8("Ouvrir une copie")),
                      "« Ouvrir une copie jusqu'à la dernière action lisible » est proposé");
            }
            alert->exitModalState(1);
        });

    add(
        "la copie : jusqu'à la dernière action lisible, l'original tel quel",
        [this, original, copyOffered]
        {
            juce::MemoryBlock after;
            static_cast<void>(refusedProject_.getChildFile("project.db").loadFileAsData(after));
            check(after == *original && !original->isEmpty(), "l'original n'a pas changé d'un octet");
            if (!*copyOffered)
                return check(!readableCopy_ || readableCopy_() == juce::File{}, "aucune copie faite");

            const auto copy = readableCopy_ ? readableCopy_() : juce::File{};
            check(copy.isDirectory() && copy != refusedProject_,
                  "la copie : " + copy.getFullPathName().toStdString());
            const auto commands = replayedCommands(copy);
            check(commands == 2,
                  "elle se rejoue : " + std::to_string(commands) + " actions sur 3, la dernière abîmée");
        },
        [this, copyOffered] { return !*copyOffered || (readableCopy_ && readableCopy_() != juce::File{}); },
        10000.0);
}

} // namespace daw::app
