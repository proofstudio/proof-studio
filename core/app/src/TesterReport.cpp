// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TesterReport.h"

#include "About.h"
#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <memory>
#include <string>
#include <string_view>

// See TesterReport.h. Everything that enters the zip goes through add() or addProject(), which search it
// for the key first: there is no other door.

namespace daw::app::report
{
namespace
{

constexpr int keptOfEach = 5;
constexpr int smallest = 9; // zlib's levels: the texts
constexpr int fastest = 1;  // a project's audio barely shrinks
constexpr const char* removedWord = trKey("[clé retirée]");
constexpr const char* heldKey = trKey("contient une clé (d'API ou de RunPod)");
constexpr const char* unread = trKey("n'a pas pu être lu");

struct Zip
{
    juce::ZipFile::Builder builder;
    Written written;
    juce::StringArray keys; // the API key and RunPod's: each looked for, the same way
    std::string held;       // retenus.txt: a line per file left out
};

[[nodiscard]] bool holdsAny(const void* data, std::size_t size, const juce::StringArray& keys)
{
    return std::any_of(keys.begin(),
                       keys.end(),
                       [data, size](const juce::String& key) { return holdsKey(data, size, key); });
}

void withhold(Zip& zip, const juce::String& name, const char* why)
{
    zip.written.withheld.add(name);
    zip.held += "- " + name.toStdString() + domain::colon() + std::string{tr(why)} + "\n";
}

void add(Zip& zip, const juce::String& name, std::string bytes, bool text, juce::Time when)
{
    const std::string_view removed = tr(removedWord);
    if (holdsAny(bytes.data(), bytes.size(), zip.keys))
    {
        if (text)
            for (const auto& key : zip.keys)
            {
                const auto needle = key.toStdString();
                for (auto at = bytes.find(needle); at != std::string::npos;
                     at = bytes.find(needle, at + removed.size()))
                    bytes.replace(at, needle.size(), removed);
            }
        // A binary file, or a text that still holds one in UTF-16.
        if (holdsAny(bytes.data(), bytes.size(), zip.keys))
            return withhold(zip, name, heldKey);
    }
    zip.builder.addEntry(
        std::make_unique<juce::MemoryInputStream>(bytes.data(), bytes.size(), true), smallest, name, when);
    zip.written.entries.add(name);
}

void addFile(Zip& zip, const juce::File& file, const juce::String& name, bool text)
{
    if (!file.existsAsFile())
        return;
    juce::MemoryBlock block;
    if (!file.loadFileAsData(block))
        return withhold(zip, name, unread);
    add(zip,
        name,
        block.isEmpty() ? std::string{}
                        : std::string(static_cast<const char*>(block.getData()), block.getSize()),
        text,
        file.getLastModificationTime());
}

// shortcut: two names that differ only by non-ASCII characters become one entry name, and unzip to one
// file; number them if a project ever loses a file that way.
juce::String ascii(const juce::String& name)
{
    std::string plain;
    for (auto character : name)
    {
        const auto code = static_cast<std::uint32_t>(character);
        plain.push_back(code >= 32u && code < 127u ? static_cast<char>(code) : '_');
    }
    return juce::String{plain};
}

juce::Array<juce::File> recent(const juce::File& folder, const juce::String& pattern)
{
    auto files = folder.findChildFiles(juce::File::findFiles, false, pattern);
    std::sort(files.begin(),
              files.end(),
              [](const juce::File& left, const juce::File& right)
              { return left.getLastModificationTime() > right.getLastModificationTime(); });
    files.removeRange(keptOfEach, files.size());
    return files;
}

// A project's file goes in from the bytes that were searched: zipped from the disk
// afterwards, a file of an open project could have changed or gone (SQLite's -journal), and the whole
// report failed. shortcut: each file is held in memory once; a project of several GB wants a copy made
// by the store first.
void addProject(Zip& zip, const juce::File& project)
{
    for (const auto& entry : juce::RangedDirectoryIterator{
             project, true, "*", juce::File::findFiles, juce::File::FollowSymlinks::no})
    {
        const auto file = entry.getFile();
        if (file == zip.written.zip)
            continue;
        const auto name =
            tr("projet/") + ascii(file.getRelativePathFrom(project).replaceCharacter('\\', '/'));
        juce::MemoryBlock block;
        if (!file.loadFileAsData(block))
            withhold(zip, name, unread);
        else if (holdsAny(block.getData(), block.getSize(), zip.keys))
            withhold(zip, name, heldKey);
        else
        {
            zip.builder.addEntry(std::make_unique<juce::MemoryInputStream>(block, true),
                                 fastest,
                                 name,
                                 file.getLastModificationTime());
            zip.written.entries.add(name);
        }
    }
}

std::string readMe(bool withProject, bool withSentence, bool withCapture)
{
    return std::string{tr("Rapport de Proof Studio\n"
                          "\n"
                          "Rien n'est parti de ta machine : envoie ce fichier toi-même.\n"
                          "\n"
                          "Ce qu'il contient :\n")} +
           (withSentence ? tr("- ta-phrase.txt : ce que tu as écrit ;\n") : "") +
           (withCapture
                ? tr("- capture.png : la fenêtre de Proof juste avant « Signaler », parce que tu l'as "
                     "choisie ;\n")
                : tr("- aucune capture de l'écran : tu ne l'as pas choisie ;\n")) +
           std::string{
               tr("- machine.txt : ton Windows, ton processeur, ta mémoire, tes écrans, ta carte son, "
                  "la version de Proof ;\n"
                  "- fil-des-messages.txt : les moments où Proof s'est figé, et où ;\n"
                  "- journal/daw.log : le journal de Proof, en entier ;\n"
                  "- plantages/ : les cinq derniers rapports de plantage et les cinq derniers "
                  "minidumps, au plus ;\n"
                  "- reglages/ : les réglages de Proof sur cette machine (la carte son, la liste de "
                  "tes plugins, la place des fenêtres) ;\n")} +
           (withProject ? tr("- projet/ : tout le dossier de ton projet, parce que tu l'as choisi.\n")
                        : tr("- ton projet n'y est pas : tu ne l'as pas choisi.\n")) +
           std::string{tr(
               "\n"
               "Ce qu'il laisse lire de ta machine :\n"
               "- des chemins de dossiers (ton nom de session Windows, tes dossiers de sons et de projets) "
               "et des noms de fichiers, dans le journal et les réglages ;\n"
               "- le nom et l'emplacement de chacun de tes plugins.\n"
               "Ouvre le zip et retire ce que tu ne veux pas envoyer.\n"
               "\n"
               "Ce qu'il ne contient pas :\n"
               "- ta clé d'API, ni ta clé de RunPod si tu en as une : là où elles étaient écrites, elles "
               "sont remplacées par « [clé retirée] » ; un fichier qui en contient une et ne peut pas être "
               "nettoyé reste dehors, et retenus.txt dit lequel ;\n"
               "- ta musique, tes sons et tes autres projets ;\n"
               "- aucun autre fichier de ta machine.\n")};
}

void fail(Written& written, const juce::String& why)
{
    static_cast<void>(written.zip.deleteFile());
    written.zip = juce::File{};
    written.failure = why;
}

} // namespace

Written write(const Inputs& inputs)
{
    Zip zip;
    for (const auto& key : {inputs.key, inputs.runPodKey})
        if (key.isNotEmpty())
            zip.keys.add(key);
    try
    {
        const auto now = juce::Time::getCurrentTime();
        const auto withProject = inputs.project.isDirectory();
        zip.written.zip =
            inputs.target.getChildFile(tr("Proof-rapport-") + now.formatted("%Y%m%d-%H%M%S") + ".zip");

        const auto withSentence = inputs.sentence.trim().isNotEmpty();
        const auto withCapture = !inputs.capture.isEmpty();
        add(zip, tr("lisez-moi.txt"), readMe(withProject, withSentence, withCapture), true, now);
        // The sentence is searched for the key as every text is: a key pasted in it leaves as « [clé retirée]
        // ».
        if (withSentence)
            add(zip, tr("ta-phrase.txt"), inputs.sentence.trim().toStdString() + "\n", true, now);
        if (withCapture)
            add(zip,
                "capture.png",
                std::string(static_cast<const char*>(inputs.capture.getData()), inputs.capture.getSize()),
                false,
                now);
        add(zip, "machine.txt", inputs.machine.toStdString(), true, now);
        add(zip, tr("fil-des-messages.txt"), inputs.stalls.toStdString(), true, now);
        addFile(zip, inputs.log, tr("journal/daw.log"), true);
        for (const auto& file : recent(inputs.crashFolder, "plantage-*.txt"))
            addFile(zip, file, tr("plantages/") + ascii(file.getFileName()), true);
        for (const auto& file : recent(inputs.crashFolder, "*.dmp"))
            addFile(zip, file, tr("plantages/") + ascii(file.getFileName()), false);
        for (const auto& file : inputs.settings)
            addFile(zip, file, tr("reglages/") + ascii(file.getFileName()), true);
        if (withProject)
            addProject(zip, inputs.project);
        if (!zip.held.empty())
            add(zip,
                tr("retenus.txt"),
                tr("Ces fichiers ne sont pas dans le rapport :\n{1}", zip.held),
                true,
                now);

        static_cast<void>(inputs.target.createDirectory());
        // A FileOutputStream appends: a report of the same second would be written after the old one.
        static_cast<void>(zip.written.zip.deleteFile());
        auto done = false;
        {
            juce::FileOutputStream out{zip.written.zip};
            done = out.openedOk() && zip.builder.writeToStream(out, nullptr);
            if (done)
            {
                out.flush();
                done = out.getStatus().wasOk();
            }
        }
        if (!done)
            fail(zip.written,
                 tr("Le rapport n'a pas pu être écrit dans {1} : vérifie qu'il y reste de la place et que tu "
                    "as le droit d'y écrire.",
                    inputs.target.getFullPathName()));
    }
    catch (const std::exception&)
    {
        // In practice std::bad_alloc: a file larger than the memory left.
        fail(zip.written,
             tr("Le rapport n'a pas pu être préparé : il demande plus de mémoire que "
                "cette machine n'en a de libre."));
    }
    return zip.written;
}

bool holdsKey(const void* data, std::size_t size, const juce::String& key)
{
    if (data == nullptr || key.isEmpty())
        return false;
    const std::string_view bytes{static_cast<const char*>(data), size};

    std::string wide;
    const auto unit = [&wide](std::uint32_t value)
    {
        wide.push_back(static_cast<char>(value & 0xffu));
        wide.push_back(static_cast<char>((value >> 8) & 0xffu));
    };
    for (auto character : key)
    {
        const auto code = static_cast<std::uint32_t>(character);
        if (code < 0x10000u)
        {
            unit(code);
            continue;
        }
        unit(0xd800u + ((code - 0x10000u) >> 10));
        unit(0xdc00u + ((code - 0x10000u) & 0x3ffu));
    }
    return bytes.find(key.toStdString()) != std::string_view::npos ||
           bytes.find(wide) != std::string_view::npos;
}

juce::String machineText(const engine::AudioSettings* audio)
{
    juce::String text;
    text << About::banner() << "\n";
    text << "Windows : " << juce::SystemStats::getOperatingSystemName()
         << juce::String{juce::SystemStats::isOperatingSystem64Bit() ? tr(", 64 bits") : tr(", 32 bits")}
         << "\n";
    text << tr("Processeur : {1}, {2} cœurs, {3} fils\n",
               juce::SystemStats::getCpuModel(),
               juce::SystemStats::getNumPhysicalCpus(),
               juce::SystemStats::getNumCpus());
    text << tr("Mémoire : {1} Go\n", juce::String(juce::SystemStats::getMemorySizeInMegabytes() / 1024.0, 1));

    const auto& screens = juce::Desktop::getInstance().getDisplays().displays;
    if (screens.isEmpty())
        text << juce::String{tr("Écran : aucun\n")};
    for (const auto& screen : screens)
        text << tr(screen.isMain ? "Écran : {1} x {2} pixels, échelle {3} %, principal\n"
                                 : "Écran : {1} x {2} pixels, échelle {3} %\n",
                   juce::roundToInt(screen.logicalBounds.getWidth() * screen.scale),
                   juce::roundToInt(screen.logicalBounds.getHeight() * screen.scale),
                   juce::roundToInt(screen.scale * 100.0));

    if (audio == nullptr)
        return text << juce::String{tr("Carte son : inconnue\n")};
    const auto card = audio->current();
    text << tr(card.followWindows
                   ? "Carte son : {1}, sortie {2} (celle de Windows), {3} Hz, tampon de {4} échantillons\n"
                   : "Carte son : {1}, sortie {2}, {3} Hz, tampon de {4} échantillons\n",
               card.type,
               card.output,
               juce::roundToInt(audio->sampleRate()),
               card.buffer);
    return text;
}

} // namespace daw::app::report
