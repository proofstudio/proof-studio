// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "ApiKey.h"
#include "Verification.h"

#include <cstring>
#include <string>
#include <vector>

// --verify-cle: the API key, as a person who has none types one.
//
// The run forgets DAW_IA_ANTHROPIC_API_KEY for its own process, so the
// copilot starts without a key and says so. Then a key made up for the run is
// typed in Fichier > Clé d'API; Windows keeps it in an entry of its own (never
// the person's); the copilot is started again and stops saying it has none.
// Its bytes, in UTF-8 and in UTF-16, are then looked for in every file the
// application writes: its settings and log, its models' folder but the
// weights, the project, the run's folder, and what changed in the temporary
// folder since the run began. Last, the same window removes it.

namespace daw::app
{
namespace
{

constexpr double copilotMs = 90000.0;

// Files skipped by the search: the weights are hundreds of megabytes the
// application never writes a key into, downloaded as they are.
bool skipped(const juce::File& file)
{
    return file.getFullPathName().containsIgnoreCase("DAW IA\\models\\") ||
           file.getFullPathName().containsIgnoreCase("DAW IA/models/");
}

bool contains(const juce::MemoryBlock& haystack, const juce::MemoryBlock& needle)
{
    if (needle.getSize() == 0 || haystack.getSize() < needle.getSize())
        return false;
    const auto* bytes = static_cast<const char*>(haystack.getData());
    const auto* wanted = static_cast<const char*>(needle.getData());
    const auto last = haystack.getSize() - needle.getSize();
    for (std::size_t at = 0; at <= last; ++at)
    {
        if (bytes[at] == wanted[0] && std::memcmp(bytes + at, wanted, needle.getSize()) == 0)
            return true;
    }
    return false;
}

} // namespace

void Verification::buildKey()
{
    if (apiKey_ == nullptr)
    {
        add("la clé est branchée", [this] { check(false, "la clé d'API est donnée à la vérification"); });
        return;
    }
    // The review: without a folder of its own the run would type, read and remove the person's
    // entries in the vault, the API key's and the singer's. It refuses before any step touches them.
    if (apiKey_->persons() || (singerKey_ && singerKey_().persons))
    {
        add("un dossier à elle",
            [this]
            {
                check(false,
                      "--verify-cle refuse sans dossier de réglages à elle (--verify-cle <dossier>) : "
                      "elle toucherait l'entrée du coffre de la personne");
            });
        return;
    }

    auto startedAt = std::make_shared<juce::Time>(juce::Time::getCurrentTime());
    const auto openKeyWindow = [this]
    {
        auto* file = button(titleBar_, "Fichier");
        if (file == nullptr)
        {
            check(false, "le bouton Fichier");
            return;
        }
        click(*file, file->getLocalBounds().getCentre());
        chooseMenuItem(juce::String::fromUTF8("Clé d'API"), true);
    };
    const auto keyWindowOpen = []
    {
        auto* dialog = dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
        return dialog != nullptr && dialog->getTextEditor("cle") != nullptr;
    };
    const auto copilotReady = [this] { return copilot_.status() == ui::CopilotHost::Status::ready; };

    add(
        "sans la variable ni clé rangée : le copilote le dit",
        [this]
        {
            apiKey_->forgetEnvironmentForTest();
            juce::String error;
            check(apiKey_->remove(error), "l'entrée de la vérification est vide : " + error.toStdString());
            check(!apiKey_->present(), "aucune clé");
            copilot_.restart();
        },
        copilotReady,
        copilotMs);
    add("le copilote prêt, sans clé, et le dit",
        [this]
        {
            check(copilot_.statusMessage().find("Sans clé") != std::string::npos,
                  "« " + copilot_.statusMessage() + " »");
            // No process to ask, so the answer is at once, where the key goes.
            const auto lines = copilot_.transcript().size();
            copilot_.ask("Ajoute une piste de basse.");
            const auto transcript = copilot_.transcript();
            check(transcript.size() == lines + 2 &&
                      transcript.back().text.find("Aucune clé d'API") != std::string::npos,
                  "sans clé, aucun copilote lancé : la demande a sa réponse tout de suite, « " +
                      transcript.back().text + " »");
        });

    add("Fichier > Clé d'API...", [openKeyWindow] { openKeyWindow(); }, keyWindowOpen, 3000.0);
    add(
        "une clé tapée, Enregistrer",
        [this]
        {
            juce::Random random;
            fakeKey_ = "sk-ant-verif-";
            for (int index = 0; index < 40; ++index)
                fakeKey_ << juce::String::toHexString(random.nextInt(16));
            answerDialog("cle", fakeKey_);
        },
        [this, copilotReady] { return copilotReady() && copilot_.statusMessage().empty(); },
        copilotMs);
    add("rangée par Windows, et le copilote ne dit plus qu'il n'en a pas",
        [this]
        {
            check(keySaid_ && keySaid_() == juce::String::fromUTF8("Clé rangée."),
                  "« " + (keySaid_ ? keySaid_().toStdString() : std::string{}) + " »");
            check(apiKey_->source() == ApiKey::Source::vault, "la clé vient du coffre de Windows");
            check(apiKey_->readVault() == fakeKey_, "le coffre la rend telle qu'elle a été tapée");
        });

    // The key is held by the DAW and given to the copilot on its
    // socket; a child started as the voice and the stems are (a
    // juce::ChildProcess) inherits an environment without it.
    add("un enfant du DAW, lancé comme la voix et les stems : son environnement est sans la clé",
        [this]
        {
            juce::ChildProcess child;
            if (!child.start("cmd /c set", juce::ChildProcess::wantStdOut))
                return check(false, "cmd lancé");
            const auto environment = child.readAllProcessOutput();
            static_cast<void>(child.waitForProcessToFinish(5000));
            check(environment.containsIgnoreCase("PATH="), "son environnement est lu");
            check(!environment.contains(fakeKey_), "la clé n'y est pas");
            check(!environment.containsIgnoreCase(ApiKey::variable), "la variable n'y est pas");
            check(ApiKey::held() == fakeKey_, "le DAW la tient, pour le copilote seul");
        });

    // `key`, in UTF-8 and in UTF-16, looked for in every file the application writes. The singer's key
    // goes through the same search.
    const auto inNoFile = [this, startedAt](const juce::String& key)
    {
        const juce::MemoryBlock utf8{key.toRawUTF8(), key.getNumBytesAsUTF8()};
        juce::MemoryBlock utf16;
        for (auto character : key)
        {
            const auto unit = static_cast<char16_t>(character);
            utf16.append(&unit, sizeof(unit));
        }

        std::vector<juce::File> files;
        const auto collect = [&files](const juce::File& folder, const juce::Time& since)
        {
            if (!folder.isDirectory())
                return;
            for (const auto& entry : juce::RangedDirectoryIterator{
                     folder, true, "*", juce::File::findFiles, juce::File::FollowSymlinks::no})
            {
                const auto& file = entry.getFile();
                if (skipped(file) || entry.getModificationTime() < since)
                    continue;
                files.push_back(file);
            }
        };
        const juce::Time always{};
        const auto appData =
            juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("DAW IA");
        const auto localAppData =
            juce::File{juce::SystemStats::getEnvironmentVariable("LOCALAPPDATA", {})}.getChildFile("DAW IA");
        collect(appData, always);
        collect(localAppData, always);
        collect(folder_, always);
        collect(projectFolder_, always);
        collect(juce::File::getSpecialLocation(juce::File::tempDirectory), *startedAt);

        int found = 0;
        juce::int64 bytes = 0;
        for (const auto& file : files)
        {
            juce::MemoryBlock content;
            if (!file.loadFileAsData(content))
                continue;
            bytes += static_cast<juce::int64>(content.getSize());
            if (contains(content, utf8) || contains(content, utf16))
            {
                ++found;
                note("trouvée dans " + file.getFullPathName().toStdString());
            }
        }
        note(std::to_string(files.size()) + " fichiers lus, " + std::to_string(bytes / 1024) +
             " Ko : réglages et daw.log, dossier des modèles hors poids, projet, dossier de la "
             "vérification, "
             "fichiers temporaires écrits depuis le début");
        check(found == 0, "la clé n'est en clair dans aucun");
        const auto log = appData.getChildFile("daw.log");
        check(log.existsAsFile() && !log.loadFileAsString().contains(key), "ni dans daw.log");
    };
    add("la clé n'est en clair dans aucun fichier écrit", [this, inNoFile] { inNoFile(fakeKey_); });

    add(
        "Fichier > Clé d'API..., pour la retirer",
        [openKeyWindow] { openKeyWindow(); },
        keyWindowOpen,
        3000.0);
    add(
        "Retirer la clé",
        []
        {
            if (auto* dialog =
                    dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent()))
                dialog->exitModalState(2);
        },
        [this, copilotReady]
        { return copilotReady() && copilot_.statusMessage().find("Sans clé") != std::string::npos; },
        copilotMs);
    add("retirée : le coffre ne l'a plus, et le copilote redit qu'il n'en a pas",
        [this]
        {
            check(keySaid_ && keySaid_() == juce::String::fromUTF8("Clé retirée."),
                  "« " + (keySaid_ ? keySaid_().toStdString() : std::string{}) + " »");
            check(apiKey_->readVault().isEmpty(), "le coffre est vide");
            check(!apiKey_->present(), "aucune clé");
        });

    // The singer's key: one line pasted, « identifier:key ».
    // A key and an identifier made up for the run; no step writes lyrics, so nothing is asked of RunPod.
    if (!singerKey_)
        return;
    auto pasted = std::make_shared<juce::String>("rpa_VERIF");
    {
        juce::Random random;
        for (int index = 0; index < 40; ++index)
            *pasted << juce::String::toHexString(random.nextInt(16));
    }
    const auto singerWindowOpen = []
    {
        auto* dialog = dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent());
        return dialog != nullptr && dialog->getTextEditor("ligne") != nullptr;
    };
    const auto refusal = juce::String::fromUTF8("Il manque l'identifiant ou la clé : colle la ligne entière "
                                                "reçue.");

    add(
        "« Chanter les mélodies » coché sans clé ni dossier : la boîte de la clé de RunPod",
        [this]
        {
            if (forgetSingerKey_)
                forgetSingerKey_(); // a run killed before its last step left its entry
            const auto facts = singerKey_();
            check(!facts.on && !facts.folder && facts.held.isEmpty() && facts.vault.isEmpty(),
                  "le chant éteint, ni dossier ni clé");
            titleBar_.runMenuItem(ui::TitleBarView::singingItem);
        },
        singerWindowOpen,
        3000.0);
    add(
        "une ligne sans identifiant : refusée, rien de rangé, rien de redit",
        [this, pasted] { answerDialog("ligne", *pasted); },
        [this] { return singerKey_().said.isNotEmpty(); },
        3000.0);
    add("la phrase du refus, le chant toujours éteint",
        [this, pasted, refusal]
        {
            const auto facts = singerKey_();
            check(facts.said == refusal && !facts.said.contains(*pasted),
                  "« " + facts.said.toStdString() + " »");
            check(facts.vault.isEmpty() && facts.held.isEmpty() && facts.point.isEmpty() && !facts.on,
                  "ni clé, ni identifiant, ni chant allumé");
        });
    add(
        "Fichier > Génération > Clé de RunPod…",
        [this] { titleBar_.runMenuItem(ui::TitleBarView::singerKeyItem); },
        singerWindowOpen,
        3000.0);
    add(
        "la ligne entière collée, avec ses blancs et sa fin de ligne, Enregistrer",
        [this, pasted] { answerDialog("ligne", "  verif0s11 : " + *pasted + " \r\n"); },
        [this] { return singerKey_().said.startsWith(juce::String::fromUTF8("Clé rangée")); },
        3000.0);
    add("rangée par Windows, l'identifiant dans les réglages, le chant allumé, sans relance",
        [this, pasted]
        {
            const auto facts = singerKey_();
            check(facts.said == juce::String::fromUTF8("Clé rangée. Le chant est allumé."),
                  "« " + facts.said.toStdString() + " »");
            check(facts.vault == *pasted, "le coffre rend la clé, sans ses blancs");
            check(facts.held == *pasted, "Proof la tient, pour le chanteur distant seul");
            check(ApiKey::held() != *pasted, "le copilote ne la reçoit pas");
            check(facts.point == "verif0s11", "chant.point : « " + facts.point.toStdString() + " »");
            check(facts.on, "chant.on");
            const auto written = facts.settings.loadFileAsString();
            check(written.contains("verif0s11") && !written.contains(*pasted),
                  "le fichier des réglages a l'identifiant, pas la clé");
        });
    add("relue comme au lancement : un Proof démarré maintenant tient la clé du coffre",
        [this, pasted]
        { check(singerKey_().atStart == *pasted, "la lecture du lancement rend la clé collée"); });
    add("la clé de RunPod n'est en clair dans aucun fichier écrit",
        [pasted, inNoFile] { inNoFile(*pasted); });
    // The line of the sounds: « chant:sons:clé »; the line above still reads.
    add(
        "Fichier > Génération > Clé de RunPod…, la ligne du chant et des sons",
        [this] { titleBar_.runMenuItem(ui::TitleBarView::singerKeyItem); },
        singerWindowOpen,
        3000.0);
    add(
        "…le chant, les sons, la clé, Enregistrer",
        [this, pasted] { answerDialog("ligne", "verif0s11:verif0s37:" + *pasted); },
        [this] { return singerKey_().said.contains(juce::String::fromUTF8("les sons")); },
        3000.0);
    add("…sons.point et sons.on dans les réglages, la clé au coffre seul",
        [this, pasted]
        {
            const auto facts = singerKey_();
            check(facts.said == juce::String::fromUTF8("Clé rangée. Le chant et les sons sont allumés."),
                  "« " + facts.said.toStdString() + " »");
            check(facts.vault == *pasted && facts.point == "verif0s11", "la clé et le point du chant");
            const auto written = facts.settings.loadFileAsString();
            check(written.contains("name=\"sons.point\" val=\"verif0s37\"") &&
                      written.contains("name=\"sons.on\" val=\"1\"") && !written.contains(*pasted),
                  "sons.point, sons.on ; pas la clé");
        });
    add(
        "Fichier > Génération > Clé de RunPod…, pour la retirer",
        [this] { titleBar_.runMenuItem(ui::TitleBarView::singerKeyItem); },
        singerWindowOpen,
        3000.0);
    add(
        "Retirer la clé",
        []
        {
            if (auto* dialog =
                    dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent()))
                dialog->exitModalState(2);
        },
        [this] { return singerKey_().said == juce::String::fromUTF8("Clé retirée."); },
        3000.0);
    add("retirée : ni coffre, ni clé tenue, ni identifiant ; le chant éteint de nouveau",
        [this]
        {
            const auto facts = singerKey_();
            check(facts.vault.isEmpty() && facts.held.isEmpty() && facts.point.isEmpty(),
                  "le coffre vide, aucune clé tenue, chant.point retiré");
            check(!facts.settings.loadFileAsString().contains("verif0s37"), "sons.point retiré");
            check(!facts.on, "« Chanter les mélodies » décoché avec la clé");
            check(facts.atStart.isEmpty(), "un Proof démarré maintenant n'en tient aucune");
        });
}

} // namespace daw::app
