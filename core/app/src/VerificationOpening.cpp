// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "OpeningWindow.h"
#include "Verification.h"

#include <memory>
#include <string>

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

// --verify-ouverture: the opening window.
//
// What it proves, from what the window recorded while it was there:
//   - it was on the screen before the card began to open;
//   - it said each step in words, and the time gone by from 2 s only;
//   - it went once the working window was there, painted, above it, and
//     no window of it is left;
// and, with --service-audio-muet <s> (Windows' audio service silent for s
// seconds from the start, simulated):
//   - it said that the service does not answer, and waited;
//   - « Ouvrir sans le son » came at 10 s;
//   - without a click, the card opened once the service answered;
//   - with --cliquer-sans-le-son (the click sent to the window's own
//     procedure, as a mouse would send it: a simulation, said), the engine
// started without a card, as, and the card opened once the
//     service answered.
// What it does not prove: a person's hand on the button, nor a real service
// gone silent, nor a machine under the load of a build.

namespace daw::app
{
namespace
{

std::string fixed(double value)
{
    return juce::String(value, 0).toStdString();
}

// The windows of the opening still on the screen, in this process.
int openingWindowsLeft()
{
#if JUCE_WINDOWS
    int left = 0;
    for (auto* window = FindWindowExW(nullptr, nullptr, L"ProofOpeningWindow", nullptr); window != nullptr;
         window = FindWindowExW(nullptr, window, L"ProofOpeningWindow", nullptr))
    {
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        if (process == GetCurrentProcessId())
            ++left;
    }
    return left;
#else
    return 0;
#endif
}

juce::String logText()
{
    if (auto* file = dynamic_cast<juce::FileLogger*>(juce::Logger::getCurrentLogger()); file != nullptr)
        return file->getLogFile().loadFileAsString();
    return {};
}

} // namespace

void Verification::buildOpening()
{
    const auto tokens =
        juce::StringArray::fromTokens(juce::JUCEApplication::getCommandLineParameters(), true);
    const auto silentAt = tokens.indexOf("--service-audio-muet");
    const auto silent =
        silentAt >= 0 && silentAt + 1 < tokens.size() ? tokens[silentAt + 1].getIntValue() : 0;
    const auto clicked = tokens.contains("--cliquer-sans-le-son");
    const auto seen = std::make_shared<OpeningWindow::Record>(OpeningWindow::record());

    add("la fenêtre d'ouverture, montrée avant la carte",
        [this, seen]
        {
            check(seen->shownMs >= 0.0, "montrée à " + fixed(seen->shownMs) + " ms depuis le début");
            check(seen->shownMs <= seen->cardBeginMs,
                  "la carte commencée à " + fixed(seen->cardBeginMs) + " ms, ouverte à " +
                      fixed(seen->cardEndMs) + " ms");
        });

    add("ses étapes, en mots ; le temps à partir de 2 s seulement",
        [this, seen]
        {
            const auto& said = seen->said;
            note("dit : « " + said.joinIntoString(juce::String::fromUTF8(" », « ")).toStdString() + " »");
            check(!said.isEmpty() && said[0].startsWith(juce::String::fromUTF8("La carte son")),
                  "d'abord la carte son");
            for (const auto* step : {"Le projet", "La lecture", "La fenêtre"})
                check(said.contains(juce::String::fromUTF8(step)), std::string{"puis « "} + step + " »");
            const auto lasted = seen->closedMs;
            if (lasted < 2000.0)
                check(seen->elapsedFirstMs < 0.0,
                      "ouverte en " + fixed(lasted) + " ms : le temps n'a pas été montré");
            else
                check(seen->elapsedFirstMs >= 2000.0,
                      "ouverte en " + fixed(lasted) + " ms : le temps montré à partir de " +
                          fixed(seen->elapsedFirstMs) + " ms");
        });

    add("partie quand la fenêtre de travail est là, derrière elle",
        [this, seen]
        {
            check(seen->workShownMs >= 0.0 && seen->closedMs >= seen->workShownMs,
                  "la fenêtre de travail peinte à " + fixed(seen->workShownMs) +
                      " ms, celle d'ouverture partie à " + fixed(seen->closedMs) + " ms");
            check(seen->workAbove, "la fenêtre de travail au-dessus d'elle quand elle part");
            note(seen->workInFront ? "la fenêtre de travail au premier plan"
                                   : "la fenêtre de travail pas au premier plan (un intrus peut le prendre)");
            check(openingWindowsLeft() == 0, "aucune fenêtre d'ouverture restée à l'écran");
            check(window_.isShowing(), "la fenêtre de travail à l'écran");
        });

    if (silent <= 0)
        return;

    const auto waitWord = juce::String::fromUTF8("Le service audio de Windows ne répond pas, j'attends…");
    add("le service audio se tait (simulé, " + std::to_string(silent) + " s) : on attend en le disant",
        [this, seen, waitWord]
        { check(seen->said.contains(waitWord), "« " + waitWord.toStdString() + " »"); });

    add("« Ouvrir sans le son » proposé à 10 s",
        [this, seen]
        {
            const auto after = seen->buttonMs - seen->cardBeginMs;
            check(seen->buttonMs >= 0.0 && after >= 10000.0 && after < 11000.0,
                  "proposé " + fixed(after) + " ms après le début de la carte");
        });

    if (!clicked)
    {
        add("sans clic, on attend : la carte ouverte quand le service répond",
            [this, seen, silent, waitWord]
            {
                check(!seen->clicked, "le bouton n'a pas été cliqué");
                const auto waitAt = seen->said.indexOf(waitWord);
                check(waitAt >= 0 && waitAt + 1 < seen->said.size() &&
                          seen->said[waitAt + 1].startsWith(juce::String::fromUTF8("La carte son")),
                      "la carte son redite quand le service répond");
                const auto waited = seen->cardEndMs - seen->cardBeginMs;
                check(waited >= silent * 1000.0 - 500.0,
                      "la carte attendue " + fixed(waited) + " ms, le service muet " +
                          std::to_string(silent) + " s");
                check(!logText().contains("le moteur part sans carte"),
                      "le moteur n'est pas parti sans carte");
                check(edit_.engine.getDeviceManager().deviceManager.getCurrentAudioDevice() != nullptr,
                      "la carte est ouverte");
            });
        return;
    }

    add("« Ouvrir sans le son » cliqué (simulé) : ouvert sans le son",
        [this, seen]
        {
            check(seen->clicked, "le bouton cliqué");
            check(seen->cardEndMs - seen->cardBeginMs < 12000.0,
                  "le moteur parti " + fixed(seen->cardEndMs - seen->cardBeginMs) +
                      " ms après le début de la carte");
            check(logText().contains("le moteur part sans carte"),
                  "« le moteur part sans carte », écrit au journal");
            check(logText().contains("audio: carte : aucune"), "ouvert sans carte");
        });

    // A step checks as it begins, then waits: the wait is a step of its own.
    const auto cardOpen = [this]
    { return edit_.engine.getDeviceManager().deviceManager.getCurrentAudioDevice() != nullptr; };
    add("le service répond : on attend la carte", {}, cardOpen, (silent + 10) * 1000.0);
    add("la carte ouverte quand le service répond",
        [this, cardOpen] { check(cardOpen(), "la carte est ouverte"); });
}

} // namespace daw::app
