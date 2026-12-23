// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "BaseSession.h"
#include "Verification.h"
#include "VoiceInput.h"
#include "daw/domain/Tr.h"
#include "daw/ui/GestureSheetView.h"
#include "daw/ui/PageWindow.h"
#include "daw/ui/WorkspaceView.h"
#include "daw/ui/model/Gestures.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/MixerPanel.h"

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <vector>

namespace daw::app
{
namespace
{

// A text of the screen that French wrote: an accent or a quote English has not, the space French puts before
// a colon, or one of its small words. The names of the project are the person's: not read here.
bool looksFrench(const juce::String& text)
{
    if (text.containsAnyOf(juce::String::fromUTF8("àâçèéêîôùûœÀÇÈÉÊ«»")) || text.contains(" : ") ||
        text.contains(" ; "))
        return true;
    const auto words = juce::StringArray::fromTokens(text.toLowerCase(), " .,:;!?()'\n", "");
    for (const auto* word :
         {"le",  "la", "les", "une", "des",  "du",    "dans",   "sur",    "avec",   "pour",   "pas",
          "ton", "ta", "tes", "est", "sont", "aucun", "aucune", "ouvrir", "fermer", "annuler"})
        if (words.contains(word))
            return true;
    return false;
}

// Every text a component holds rather than paints: its word, its bubble, what an empty field says.
void collectFrench(juce::Component& component, std::vector<std::string>& found)
{
    if (!component.isShowing())
        return;
    const auto read = [&found](const juce::String& text)
    {
        if (looksFrench(text))
            found.push_back(text.toStdString());
    };
    if (const auto* button = dynamic_cast<juce::Button*>(&component); button != nullptr)
        read(button->getButtonText());
    if (const auto* label = dynamic_cast<juce::Label*>(&component); label != nullptr)
        read(label->getText());
    if (const auto* box = dynamic_cast<juce::ComboBox*>(&component); box != nullptr)
        for (auto item = 0; item < box->getNumItems(); ++item)
            read(box->getItemText(item));
    if (const auto* field = dynamic_cast<juce::TextEditor*>(&component); field != nullptr)
        read(field->getTextToShowWhenEmpty());
    if (auto* told = dynamic_cast<juce::TooltipClient*>(&component); told != nullptr)
        read(told->getTooltip());
    if (const auto* sheet = dynamic_cast<ui::GestureSheet*>(&component); sheet != nullptr)
        for (const auto& line : sheet->said())
            read(line);
    for (auto* child : component.getChildren())
        collectFrench(*child, found);
}

} // namespace

// --verify-anglais, with --langue en: Proof in English. The audit's tour first (every page at
// two sizes, the menus, the dialogs, the windows: pictures for who looks for a French word), then what a
// machine reads: no text of the screen without its English, none that French wrote, none its font cuts.
void Verification::buildEnglish()
{
    add("Anglais : Proof parle anglais",
        [this]
        {
            check(language() == Language::english, "la langue de l'écran est l'anglais (--langue en)");
            check(std::string{tr("Fichier")} == "File", "la table répond");
        });

    addAuditSteps();

    static const std::array<const char*, 13> pages{"canvas",
                                                   "channel_rack",
                                                   "mixer",
                                                   "copilot",
                                                   "direction",
                                                   "audio",
                                                   "kit",
                                                   "history",
                                                   "about",
                                                   "browser",
                                                   "plugin_chain",
                                                   "tracks",
                                                   "transport"};
    const auto judge = [this](const std::string& where)
    {
        std::vector<std::string> french;
        collectFrench(view_, french);
        collectFrench(titleBar_, french);
        // A microphone carries the name Windows gives it, in the language of Windows.
        if (voice_ != nullptr)
            for (const auto& given : voice_->microphones())
                std::erase_if(french,
                              [&given](const std::string& text)
                              { return text.find(given.name) != std::string::npos; });
        for (const auto& text : french)
            note("en français : " + text);
        check(french.empty(), where + " : aucun texte en français (" + std::to_string(french.size()) + ")");
        const auto cuts = cutTexts(view_);
        for (const auto& cut : cuts)
            note("texte coupé : " + cut);
        check(cuts.empty(), where + " : aucun texte coupé (" + std::to_string(cuts.size()) + ")");
    };

    // 1280 x 720, the reference laptop, and a large one.
    const auto before = std::make_shared<juce::Rectangle<int>>();
    for (const auto& [width, height] : {std::pair{1280, 720}, std::pair{1920, 1040}})
    {
        const auto size = std::to_string(width);
        add("Anglais : la fenêtre à " + size,
            [this, before, width = width, height = height]
            {
                if (before->isEmpty())
                    *before = window_.getBounds();
                window_.setSize(width, height);
                settle();
            });
        for (const auto* page : pages)
            add(std::string{"Anglais : la page "} + page + " à " + size,
                [this, page, size, judge]
                {
                    const auto* open = view_.pageWindow(page);
                    const auto wasOpen = open != nullptr && open->isVisible();
                    if (!view_.showPage(page, true) && panel(page) == nullptr)
                        return note(std::string{"la page "} + page + " ne s'ouvre pas");
                    settle();
                    if (auto* mixer = dynamic_cast<ui::MixerPanel*>(panel(page)); mixer != nullptr)
                    {
                        mixer->showView(ui::MixerPanel::View::strips);
                        settle();
                        judge("les Tranches");
                        snapshot("anglais-" + size + "-tranches");
                        mixer->showView(ui::MixerPanel::View::flux);
                        settle();
                    }
                    judge(page);
                    snapshot("anglais-" + size + "-" + page);
                    // F1 on it: every gesture of the page, in English.
                    if (auto* window = view_.pageWindow(page); window != nullptr)
                        if (const auto lines = ui::gestures::of(page); !lines.empty())
                        {
                            static_cast<void>(window->toggleGestures(lines));
                            settle();
                            judge(std::string{"F1 de "} + page);
                            snapshot("anglais-" + size + "-f1-" + page);
                            if (view_.showsGestures(page))
                                static_cast<void>(window->toggleGestures(lines));
                        }
                    if (!wasOpen)
                        static_cast<void>(view_.showPage(page, false));
                    settle();
                });
    }
    add("Anglais : la fenêtre rendue à sa taille",
        [this, before]
        {
            window_.setSize(before->getWidth(), before->getHeight());
            settle();
        });

    // An empty project: « Your first beat » names its channels in English, as the guide asks for them.
    add("Anglais : « Your first beat » pose ses canaux aux noms anglais, puis Ctrl+Z",
        [this]
        {
            auto* canvas = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (canvas == nullptr || frontDoor_ == nullptr || !state_.arrangement().empty())
                return note("le projet n'est pas vide : pas de départ à essayer");
            static_cast<void>(view_.showPage("canvas", true));
            frontDoor_->offerDepartures(true);
            settle();
            juce::Button* first = nullptr;
            for (std::size_t which = 0; which < canvas->departureCount(); ++which)
                if (canvas->departureButton(which).getButtonText().contains(
                        juce::String{tr("Ton premier beat")}))
                    first = &canvas->departureButton(which);
            check(first != nullptr, "la carte propose « Your first beat »");
            if (first == nullptr)
                return;
            const auto depth = bus_.undoDepth();
            handClick(*canvas, canvas->getLocalPoint(first, first->getLocalBounds().getCentre()));
            settle();
            std::string names;
            for (const auto& track : state_.tracks())
                names += (names.empty() ? "" : ", ") + track.name;
            note("canaux : " + names);
            check(!looksFrench(names), "aucun canal n'a un nom français");
            snapshot("anglais-premier-beat");
            while (bus_.undoDepth() > depth && bus_.undo().ok())
                settle();
        });

    // The sheets of the windows this pass does not open too: the sample's, the big roll's, the Flux's.
    add("Anglais : F1, chaque ligne de chaque page",
        [this]
        {
            for (const auto& page : ui::gestures::pages())
            {
                std::vector<std::string> french;
                for (const auto& line : ui::gestures::of(page))
                    for (const auto& text : {line.gesture, line.effect})
                        if (const std::string said{tr(text)}; looksFrench(juce::String{said}))
                            french.push_back(said);
                for (const auto& text : french)
                    note("en français : " + text);
                check(french.empty(), "F1 de " + page + ", toutes ses lignes en anglais");
            }
        });

    add("Anglais : aucun texte montré sans son anglais",
        [this]
        {
            auto missing = missingWords();
            // A key's name (« F4 », « Ctrl+Z, Ctrl+Y ») is the same in both languages.
            std::erase_if(missing,
                          [](const std::string& text)
                          {
                              const auto said = juce::String::fromUTF8(text.c_str()).replace("Ctrl", "");
                              return said == said.toUpperCase();
                          });
            for (const auto& text : missing)
                note("sans anglais : " + text);
            check(missing.empty(),
                  "chaque texte dit est dans la table (" + std::to_string(missing.size()) + ")");
        });
}

} // namespace daw::app
