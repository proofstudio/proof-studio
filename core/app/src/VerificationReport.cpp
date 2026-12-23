// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TesterReport.h"
#include "Verification.h"

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// --verify-rapport: the report, on files made up for the run in its own folder.
//
// What it proves:
//   - a key written in the log, in a crash report, in a minidump (UTF-16) and in a project's file is in
//     no entry of the zip, each entry read back and searched in UTF-8 and in UTF-16;
//   - the texts keep their lines with the key replaced, the minidump that held it stays out and is named;
//   - five crash reports of six, the latest; the project only when asked, under projet/;
//   - what machine.txt names, and what holdsKey finds.
// What it does not prove: the menu's entry and its boxes, which no step opens; the person's desktop,
// log and settings, which the run never reads; a key written in another form than its own characters.

namespace daw::app
{
namespace
{

constexpr const char* madeUpKey = "sk-ant-essai-RAPPORT-0123456789";
constexpr const char* keptDump = "plantage-20261106-120000.dmp";
constexpr const char* heldDump = "plantage-20261105-120000.dmp";

struct ReportRun
{
    report::Inputs inputs;
    juce::File project;
};

// The key as Windows writes a string in a process's memory, after a few bytes that are no text.
juce::MemoryBlock dumpOf(const juce::String& text)
{
    const unsigned char head[] = {'M', 'D', 'M', 'P', 0x93, 0xa7, 0x00, 0x01};
    juce::MemoryBlock dump(head, sizeof(head));
    for (auto character : text)
    {
        const auto unit = static_cast<char16_t>(character);
        dump.append(&unit, sizeof(unit));
    }
    return dump;
}

std::string textOf(const juce::MemoryBlock& block)
{
    return block.isEmpty() ? std::string{}
                           : std::string(static_cast<const char*>(block.getData()), block.getSize());
}

struct Opened
{
    juce::StringArray names;
    std::vector<juce::MemoryBlock> contents;

    [[nodiscard]] std::string text(const juce::String& name) const
    {
        const auto at = names.indexOf(name);
        return at < 0 ? std::string{} : textOf(contents[static_cast<std::size_t>(at)]);
    }
};

// Every entry of the zip, decompressed in memory.
Opened unzipped(const juce::File& file)
{
    Opened opened;
    juce::ZipFile zip{file};
    for (int index = 0; index < zip.getNumEntries(); ++index)
    {
        juce::MemoryBlock content;
        if (const std::unique_ptr<juce::InputStream> stream{zip.createStreamForEntry(index)};
            stream != nullptr)
            static_cast<void>(stream->readIntoMemoryBlock(content));
        opened.names.add(zip.getEntry(index)->filename);
        opened.contents.push_back(std::move(content));
    }
    return opened;
}

int holding(const Opened& opened, const juce::String& key)
{
    int found = 0;
    for (const auto& content : opened.contents)
        found += report::holdsKey(content.getData(), content.getSize(), key) ? 1 : 0;
    return found;
}

int startingWith(const juce::StringArray& names, const juce::String& head)
{
    int count = 0;
    for (const auto& name : names)
        count += name.startsWith(head) ? 1 : 0;
    return count;
}

} // namespace

void Verification::buildReport()
{
    auto run = std::make_shared<ReportRun>();
    const juce::String key{madeUpKey};

    add("le faux matériel, dans le dossier de la passe",
        [this, run, key]
        {
            const auto root = folder_.getChildFile("rapport");
            static_cast<void>(root.deleteRecursively());
            const auto crashes = root.getChildFile("plantages");
            check(crashes.createDirectory().wasOk(), "le dossier de la passe accepte l'écriture");

            auto& inputs = run->inputs;
            inputs.log = root.getChildFile("daw.log");
            check(inputs.log.replaceWithText("Proof Studio essai\nvoix : en-tete x-api-key: " + key +
                                             " envoye\nfin du journal\n"),
                  "un journal, la clé au milieu d'une ligne");

            // Six reports, a day apart: the first is the one too old to enter. The latest holds the key.
            auto dated = true;
            for (int day = 1; day <= 6; ++day)
            {
                const auto file =
                    crashes.getChildFile("plantage-2026110" + juce::String{day} + "-120000.txt");
                dated = file.replaceWithText("exception 0xC0000005\n" +
                                             (day == 6 ? "ligne de commande : " + key + "\n"
                                                       : juce::String{"pile : daw_app.exe+0x1234\n"})) &&
                        file.setLastModificationTime(juce::Time{2026, 10, day, 12, 0}) && dated;
            }
            check(dated, "six rapports de plantage, du 1er au 6 novembre");

            const auto held = dumpOf("environnement " + key + " fin");
            const auto kept = dumpOf("environnement sans rien fin");
            check(crashes.getChildFile(heldDump).replaceWithData(held.getData(), held.getSize()) &&
                      crashes.getChildFile(keptDump).replaceWithData(kept.getData(), kept.getSize()),
                  "deux minidumps, la clé en UTF-16 dans l'un");

            const auto settings = root.getChildFile("Settings.xml");
            check(settings.replaceWithText("<SETTINGS><VALUE name=\"essai\" val=\"1\"/></SETTINGS>\n"),
                  "un Settings.xml");

            run->project = root.getChildFile("Essai.dawproj");
            check(run->project.getChildFile("sons").createDirectory().wasOk() &&
                      run->project.getChildFile("journal.db").replaceWithText("un faux journal") &&
                      run->project.getChildFile("sons").getChildFile("kick.wav").replaceWithText("RIFF") &&
                      run->project.getChildFile("notes.txt").replaceWithText("ma cle : " + key),
                  "un petit projet, dont un fichier contient la clé");

            inputs.crashFolder = crashes;
            inputs.settings.add(settings);
            inputs.machine = "machine d'essai\n";
            inputs.stalls = juce::String::fromUTF8("aucun arrêt\n");
            inputs.key = key;
            inputs.target = root.getChildFile("bureau");
        });

    add("le rapport, sans le projet : la clé n'est dans aucune entrée",
        [this, run, key]
        {
            const auto written = report::write(run->inputs);
            check(written.failure.isEmpty(), "écrit : " + written.failure.toStdString());
            check(written.zip.existsAsFile() && written.zip.getParentDirectory() == run->inputs.target &&
                      written.zip.getFileName().startsWith("Proof-rapport-") &&
                      written.zip.hasFileExtension("zip"),
                  "le zip est dans le dossier demandé : " + written.zip.getFileName().toStdString());

            const auto opened = unzipped(written.zip);
            note(std::to_string(opened.names.size()) +
                 " entrées : " + opened.names.joinIntoString(", ").toStdString());
            check(opened.names.size() == written.entries.size() && opened.names.size() > 0,
                  "le zip a les entrées que write annonce");
            check(holding(opened, key) == 0, "aucune entrée ne contient la clé, ni en UTF-8 ni en UTF-16");

            check(opened.names[0] == "lisez-moi.txt", "lisez-moi.txt en tête");
            check(opened.text("lisez-moi.txt").find("envoie ce fichier toi-même") != std::string::npos,
                  "lisez-moi.txt dit que rien n'est parti");
            check(opened.text("machine.txt") == "machine d'essai\n", "machine.txt, tel que donné");
            check(opened.names.contains("fil-des-messages.txt"), "fil-des-messages.txt");
            check(opened.text("reglages/Settings.xml").find("<SETTINGS>") != std::string::npos,
                  "Settings.xml, tel quel");

            const auto log = opened.text("journal/daw.log");
            check(log.find("x-api-key: [clé retirée] envoye") != std::string::npos &&
                      log.find("fin du journal") != std::string::npos,
                  "le journal y est, la clé remplacée par « [clé retirée] », ses lignes gardées");

            check(startingWith(opened.names, "plantages/plantage-") == 6 &&
                      !opened.names.contains("plantages/plantage-20261101-120000.txt"),
                  "cinq rapports de plantage et un minidump, pas le rapport le plus ancien");
            check(opened.text("plantages/plantage-20261106-120000.txt").find("[clé retirée]") !=
                      std::string::npos,
                  "le rapport qui contenait la clé y est, nettoyé");
            const auto held = juce::String{"plantages/"} + heldDump;
            check(written.withheld.contains(held) && !opened.names.contains(held),
                  "le minidump qui contient la clé est retenu, et absent du zip");
            check(opened.names.contains(juce::String{"plantages/"} + keptDump), "l'autre minidump y est");
            check(opened.text("retenus.txt").find(heldDump) != std::string::npos,
                  "retenus.txt nomme le minidump retenu");
            check(startingWith(opened.names, "projet/") == 0, "aucun fichier du projet");
        });

    add("le rapport, avec le projet : ses fichiers sous projet/",
        [this, run, key]
        {
            auto inputs = run->inputs;
            inputs.project = run->project;
            const auto written = report::write(inputs);
            check(written.failure.isEmpty(), "écrit : " + written.failure.toStdString());
            const auto opened = unzipped(written.zip);
            check(holding(opened, key) == 0, "aucune entrée ne contient la clé");
            check(opened.text("projet/journal.db") == "un faux journal" &&
                      opened.text("projet/sons/kick.wav") == "RIFF",
                  "le journal du projet et son son y sont, tels quels");
            check(written.withheld.contains("projet/notes.txt") && !opened.names.contains("projet/notes.txt"),
                  "le fichier du projet qui contient la clé est retenu");
            check(startingWith(opened.names, "projet/") == 2, "rien d'autre sous projet/");
            check(opened.text("lisez-moi.txt").find("tout le dossier de ton projet") != std::string::npos,
                  "lisez-moi.txt dit que le projet y est");
        });

    // « Signaler »: the person's sentence and, when asked, the window.
    add("Signaler : la phrase et la capture jointes, la clé collée dans la phrase retirée",
        [this, run, key]
        {
            auto inputs = run->inputs;
            inputs.sentence = "  la lecture coupe quand j'ajoute un clap, ma cle " + key + "  ";
            juce::Image window{juce::Image::RGB, 8, 4, true};
            juce::MemoryOutputStream png{inputs.capture, false};
            check(juce::PNGImageFormat{}.writeImageToStream(window, png), "une capture d'essai, en PNG");
            const auto written = report::write(inputs);
            check(written.failure.isEmpty(), "écrit : " + written.failure.toStdString());
            const auto opened = unzipped(written.zip);
            check(holding(opened, key) == 0, "aucune entrée ne contient la clé, la phrase comprise");
            check(opened.text("ta-phrase.txt") ==
                      "la lecture coupe quand j'ajoute un clap, ma cle [clé retirée]\n",
                  "ta-phrase.txt : la phrase, sans ses blancs, la clé retirée");
            check(opened.names.contains("capture.png") &&
                      juce::ImageFileFormat::loadFrom(opened.text("capture.png").data(),
                                                      opened.text("capture.png").size())
                              .getWidth() == 8,
                  "capture.png, une image qui se relit");
            const auto readMe = opened.text("lisez-moi.txt");
            check(readMe.find("ta-phrase.txt") != std::string::npos &&
                      readMe.find("capture.png : la fenêtre de Proof") != std::string::npos,
                  "lisez-moi.txt dit la phrase et la capture");
        });

    // A person may hold a RunPod key too (the remote singer): looked for the same way.
    add("la clé de RunPod, cherchée comme celle d'API : retirée d'un texte, un binaire qui la contient "
        "retenu",
        [this, run, key]
        {
            const juce::String runPod{"rpa_FAUSSECLEDERUNPODPOURLAPASSE0123456789"};
            auto inputs = run->inputs;
            inputs.runPodKey = runPod;
            inputs.sentence = "le chanteur ne repond pas, cle " + runPod;
            juce::MemoryOutputStream dump{inputs.capture, false};
            dump.writeString(runPod); // a binary that holds it: the capture, which is never cleaned
            const auto written = report::write(inputs);
            check(written.failure.isEmpty(), "écrit : " + written.failure.toStdString());
            const auto opened = unzipped(written.zip);
            check(holding(opened, runPod) == 0 && holding(opened, key) == 0,
                  "aucune entrée ne contient ni la clé de RunPod ni celle d'API");
            check(opened.text("ta-phrase.txt").find("[clé retirée]") != std::string::npos,
                  "la phrase garde ses mots, la clé de RunPod retirée");
            check(written.withheld.contains("capture.png") && !opened.names.contains("capture.png"),
                  "le binaire qui contient la clé de RunPod est retenu");
        });

    add("sans phrase ni capture : le lisez-moi dit qu'aucune capture n'est jointe",
        [this, run]
        {
            const auto opened = unzipped(report::write(run->inputs).zip);
            check(!opened.names.contains("ta-phrase.txt") && !opened.names.contains("capture.png"),
                  "ni ta-phrase.txt ni capture.png");
            check(opened.text("lisez-moi.txt").find("aucune capture de l'écran") != std::string::npos,
                  "le lisez-moi le dit");
        });

    add("un dossier où rien ne s'écrit : une phrase, pas de zip",
        [this, run]
        {
            auto inputs = run->inputs;
            // A file where the folder should be: nothing can be created under it.
            inputs.target = run->inputs.log.getChildFile("bureau");
            const auto written = report::write(inputs);
            check(written.failure.isNotEmpty() && written.zip == juce::File{},
                  "« " + written.failure.toStdString() + " »");
        });

    add("machine.txt nomme Windows, la mémoire, la carte et l'échelle de l'écran",
        [this]
        {
            const auto text = report::machineText(audio_);
            note(text.replace("\n", " | ").toStdString());
            check(text.contains("Windows : "), "Windows");
            check(text.contains(juce::String::fromUTF8("Mémoire : ")), "la mémoire");
            check(audio_ != nullptr && text.contains("Carte son : ") && text.contains(" Hz, tampon de "),
                  "la carte, sa fréquence et son tampon");
            check(text.contains(juce::String::fromUTF8("échelle ")), "une échelle d'affichage");
        });

    add("holdsKey : UTF-8, UTF-16, jamais une clé vide",
        [this, key]
        {
            const auto utf8 = "avant " + key.toStdString() + " fin";
            const auto wide = dumpOf("avant " + key + " fin");
            const std::string without = "un journal sans rien, sk-ant-essai-RAPPORT-012345678";
            check(report::holdsKey(utf8.data(), utf8.size(), key), "trouvée en UTF-8");
            check(report::holdsKey(wide.getData(), wide.getSize(), key), "trouvée en UTF-16");
            check(!report::holdsKey(utf8.data(), utf8.size(), juce::String{}),
                  "une clé vide n'est pas trouvée");
            check(!report::holdsKey(without.data(), without.size(), key),
                  "un texte sans la clé entière ne la contient pas");
        });
}

} // namespace daw::app
