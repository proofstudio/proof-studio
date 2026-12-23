// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "About.h"

#include "BuildInfo.h"
#include "daw/domain/Tr.h"

namespace daw::app
{

std::string About::name() const
{
    return tr("Proof Studio Bêta 1");
}

std::string About::version() const
{
    return DAW_VERSION_LABEL;
}

std::string About::commit() const
{
    return std::string{DAW_BUILD_COMMIT} + (DAW_BUILD_MODIFIED != 0 ? " + modifications" : "");
}

std::string About::mentions() const
{
    // What the licences ask to be said where the person sees it
    // (docs/third-party-licenses.md): Tracktion's
    // branding, NVIDIA's attribution for Parakeet under CC-BY-4.0, and Meta's
    // notice for the HTDemucs network, rewritten from their MIT code; Spotify's
    // Apache-2.0 for Basic Pitch.
    return tr("Powered by Tracktion Engine.\n"
              "Construit avec JUCE.\n"
              "Reconnaissance vocale : Parakeet TDT 0.6B v3, de NVIDIA, sous licence CC-BY-4.0 "
              "(https://creativecommons.org/licenses/by/4.0/), quantifié en int8 par sherpa-onnx ; "
              "téléchargé à la première utilisation de la voix.\n"
              "Séparation en stems : HTDemucs de Meta (réseau sous licence MIT, Copyright (c) Meta "
              "Platforms, "
              "Inc. and affiliates ; poids réservés à la recherche) et Spleeter de Deezer (MIT, code et "
              "poids), "
              "téléchargés à la première séparation.\n") +
#if DAW_DRUM_NOTES
           tr("En faire des notes : Basic Pitch de Spotify (licence Apache-2.0) pour la "
              "mélodie et la basse, ADTOF pour la batterie, téléchargés au premier usage.\n") +
#else
           tr("En faire des notes : Basic Pitch de Spotify (licence Apache-2.0), téléchargé au premier "
              "usage.\n") +
#endif
           tr("Piano : le Steinway B de la Versilian Community Sample Library (Versilian Studios, CC0), "
              "réduit "
              "par Proof.\n"
              "Les licences de chaque composant tiers sont ci-dessous.");
}

namespace
{

// The licences are written in Markdown for the repository; on the screen
// they read as text: headings without their #, a table's
// row as its cells, a paragraph as one line the page wraps, no ** nor `.
juce::String readable(const juce::String& markdown)
{
    juce::StringArray out;
    auto paragraph = false;
    for (auto line : juce::StringArray::fromLines(markdown))
    {
        line = line.trimEnd().replace("**", "").replace("`", "");
        // A link reads as its text, then where it goes.
        for (auto open = line.indexOf("]("); open > 0; open = line.indexOf("]("))
        {
            const auto start = line.substring(0, open).lastIndexOf("[");
            const auto close = line.indexOf(open, ")");
            if (start < 0 || close < 0)
                break;
            line = line.substring(0, start) + line.substring(start + 1, open) + " (" +
                   line.substring(open + 2, close) + ")" + line.substring(close + 1);
        }
        const auto trimmed = line.trimStart();
        if (trimmed.isEmpty())
        {
            out.add({});
            paragraph = false;
        }
        else if (trimmed.startsWith("|"))
        {
            if (trimmed.containsOnly("|-: "))
                continue;
            juce::StringArray cells;
            cells.addTokens(
                trimmed.substring(1, trimmed.endsWith("|") ? trimmed.length() - 1 : trimmed.length()),
                "|",
                "");
            cells.trim();
            cells.removeEmptyStrings();
            out.add(cells.joinIntoString(juce::String::fromUTF8(" — ")));
            paragraph = false;
        }
        else if (trimmed.startsWith("#"))
        {
            out.add(trimmed.trimCharactersAtStart("# "));
            paragraph = false;
        }
        else if (paragraph && !trimmed.startsWith("- ") &&
                 !(trimmed.initialSectionContainingOnly("0123456789").isNotEmpty() &&
                   trimmed.substring(trimmed.initialSectionContainingOnly("0123456789").length())
                       .startsWith(". ")))
        {
            out.set(out.size() - 1, out[out.size() - 1] + " " + trimmed);
        }
        else
        {
            out.add(line);
            paragraph = true;
        }
    }
    return out.joinIntoString("\n");
}

} // namespace

std::string About::licences() const
{
    const auto file = licencesFile();
    if (file == juce::File{})
        return tr("Le fichier des licences (licences.txt) manque à côté du programme.");
    return readable(file.loadFileAsString()).toStdString();
}

juce::String About::banner()
{
    return juce::String{"Proof Studio "} + DAW_VERSION_LABEL + " (" + DAW_BUILD_COMMIT +
           (DAW_BUILD_MODIFIED != 0 ? " + modifications" : "") + ")";
}

juce::File About::licencesFile()
{
    const auto executable = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    // On an English screen, the English page of them; everywhere, where the French one is not.
    for (const auto english : {language() == Language::english, true})
    {
        const auto installed = executable.getSiblingFile(english ? "licenses.txt" : "licences.txt");
        if (installed.existsAsFile())
            return installed;

        // Run from the build tree: the repository's document, found by walking up.
        for (auto folder = executable.getParentDirectory(); folder.getParentDirectory() != folder;
             folder = folder.getParentDirectory())
        {
            const auto document = folder.getChildFile("docs").getChildFile(english ? "third-party-licenses.md"
                                                                                   : "licences-tierces.md");
            if (document.existsAsFile())
                return document;
        }
    }
    return {};
}

} // namespace daw::app
