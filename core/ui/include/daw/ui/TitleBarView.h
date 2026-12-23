// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"
#include "daw/ui/DawLookAndFeel.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/model/WorkspaceHost.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <vector>

namespace daw::ui
{

// The window's three buttons, at the right end of the band. A component of their own: the transport
// runs between them and the menus, and neither lies over it.
class WindowButtonsView final : public juce::Component
{
public:
    WindowButtonsView(const Tokens& tokens,
                      DawLookAndFeel& lookAndFeel,
                      std::function<void()> minimise,
                      std::function<void()> toggleMaximise,
                      std::function<void()> close);
    ~WindowButtonsView() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    [[nodiscard]] WindowControlKind findControlAtPoint(juce::Point<float> point) const override;

private:
    const Tokens& tokens_;
    juce::TextButton minimise_;
    juce::TextButton maximise_;
    juce::TextButton close_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(WindowButtonsView)
};

// The left end of the band across the top of the main window, in place of the
// system's title bar: the File menu, the pages, the project's name and the
// workspace switch.
//
// It does not move the window: Windows does. The band tells the system
// which of its parts is a caption and which are the three window buttons, the
// way a native title bar would, and the system drags, snaps to the edges, opens
// the layouts of Windows 11 over the maximise button, and maximises on a
// double-click. The band itself does nothing else. Every button calls one of
// the actions the application hands it, so the band knows neither the project
// on disk nor how a window is minimised.
class TitleBarView final : public juce::Component
{
public:
    struct Actions
    {
        std::function<void()> newProject;
        std::function<void()> openProject;
        std::function<void()> save;
        std::function<void()> saveAs;
        std::function<void()> exportSong;
        // Fichier > Ranger le projet.
        std::function<void()> tidyProject;

        // Fichier > Génération: the generator learning from the person.
        std::function<bool()> learning;
        std::function<void()> toggleLearning;
        std::function<bool()> projectLearning;
        std::function<void()> toggleProjectLearning;
        std::function<void()> forgetLearning;
        // Fichier > Génération > Proof parle le premier: the remark unasked, on by default;
        // its sentences « ne plus me le dire » went with the field of the copilot.
        std::function<bool()> remarks;
        std::function<void(bool on)> setRemarks;
        // Fichier > Génération > Modèles de recherche: HTDemucs (Meta's weights, research only)
        // and ADTOF (non-commercial), a setting of this machine, off until the person says yes in its box.
        std::function<bool()> research;
        std::function<void(bool on)> setResearch;
        // Fichier > Génération > Générer des sons: a setting of this machine, off by
        // default.
        std::function<bool()> soundGeneration;
        std::function<void(bool on)> setSoundGeneration;
        // Fichier > Génération > Chanter les mélodies: a setting of this machine, off
        // by default.
        std::function<bool()> singing;
        std::function<void(bool on)> setSinging;
        // Fichier > Génération > Générer sur un ordinateur loué: what the first-send box
        // answered, a setting of this machine; greyed without a RunPod key and an endpoint.
        std::function<bool()> remoteSoundsOffered;
        std::function<bool()> remoteSounds;
        std::function<void(bool on)> setRemoteSounds;
        // Fichier > Génération > Clé de RunPod…: the line a person received,
        // the singer's endpoint, the sounds' one, the key, pasted once.
        std::function<void()> singerKey;

        // Fichier > Affichage: fluid or light, a setting of this machine and
        // never of the project.
        std::function<bool()> lightDisplay;
        std::function<void(bool light)> setLightDisplay;

        // Fichier > Affichage > Réduire les animations: what moves by itself stays still, a setting
        // of this machine.
        std::function<bool()> reducedMotion;
        std::function<void(bool reduced)> setReducedMotion;

        // Fichier > Affichage > Verre: what floats in glass, or a plain veil of the same shape.
        std::function<bool()> glass;
        std::function<void(bool on)> setGlass;

        // Fichier > Affichage, the theme: clair or sombre, a setting of this
        // machine too, taken at the next launch.
        std::function<bool()> darkTheme;
        std::function<void(bool dark)> setDarkTheme;
        // The language of the screen: at the next launch.
        std::function<void(bool english)> setEnglish;

        // « Fenêtres », next to Fichier: opens the
        // menu of pages under the button it is given.
        std::function<void(juce::Component& target)> showWindows;
        // False on a screen with no pages (the split workspaces): the button
        // is not shown, a menu with nothing in it would be a dead control.
        std::function<bool()> hasWindows;

        // Fichier > Affichage > Rangée des pages: the tab row, hidden by default.
        std::function<bool()> tabRow;
        std::function<void(bool shown)> setTabRow;
        // Fichier > Affichage > Vue Tranches du Mixer: off by default.
        std::function<bool()> mixerStrips;
        std::function<void(bool offered)> setMixerStrips;

        // Fichier > Clé d'API, and À propos de DAW IA.
        std::function<void()> apiKey;
        // Fichier > Brancher une IA: the lines that connect Claude, Codex or any MCP client
        // to Proof's MCP door.
        std::function<void()> connectClaude;
        std::function<void()> about;
        // Fichier > Signaler: the zip of a report, which the person sends
        // themselves.
        std::function<void()> report;
        // Fichier > Les gestes: what F1 does, on the page in front.
        std::function<void()> gestures;

        std::function<void()> minimise;
        std::function<void()> toggleMaximise;
        std::function<void()> close;
    };

    TitleBarView(const Tokens& tokens,
                 DawLookAndFeel& lookAndFeel,
                 WorkspaceHost& workspaces,
                 Actions actions);
    ~TitleBarView() override;

    void setProjectName(const juce::String& name);
    // What the keys play, said in the name's place while it is not empty.
    void setLiveLine(const juce::String& line);
    [[nodiscard]] const juce::String& liveLine() const noexcept { return liveLine_; }

    // A short word after the name — "enregistré", or why it was not — that
    // fades back to nothing after a few seconds when it is good news.
    // What the word offers to do about itself: « Relancer » beside « thème sombre au
    // prochain lancement ». It leaves with the word.
    struct StatusAction
    {
        juce::String label;
        std::function<void()> run;
    };
    void setStatus(const juce::String& status, bool lasting, StatusAction action = {});

    [[nodiscard]] const juce::String& status() const noexcept { return status_; }
    [[nodiscard]] const StatusAction& statusAction() const noexcept { return statusAction_; }
    // The word said in passing has no room on the band: the shell says it under it, whole.
    std::function<void()> onStatusChanged;
    [[nodiscard]] juce::Font statusFont() const;
    [[nodiscard]] const juce::String& projectName() const noexcept { return projectName_; }
    // The window's buttons: this view owns them, the shell lays them at the band's other end.
    [[nodiscard]] WindowButtonsView& windowButtons() noexcept { return *windowButtons_; }
    // How many workspaces the switch offers (one and no switch, but for a workshop launch).
    [[nodiscard]] int workspacesOffered() const noexcept { return workspacesOffered_; }

    // Re-reads which workspace is shown.
    void refresh();

    // The button of the pages menu, for the checks.
    [[nodiscard]] juce::TextButton& windowsButton() noexcept { return windows_; }

    // The menu as the verification opens it: the same items, without a popup.
    void runMenuItem(int item);

    enum MenuItem
    {
        newItem = 1,
        openItem,
        saveItem,
        saveAsItem,
        exportItem,
        tidyItem,
        learnItem,
        projectLearnItem,
        forgetItem,
        fluidDisplayItem,
        lightDisplayItem,
        aboutItem,
        apiKeyItem,
        lightThemeItem,
        darkThemeItem,
        frenchItem,
        englishItem,
        tabRowItem,
        mixerStripsItem,
        reduceMotionItem,
        glassItem,
        soundsItem,
        singingItem,
        reportItem,
        gesturesItem,
        singerKeyItem,
        remoteSoundsItem,
        remarksItem,
        connectClaudeItem,
        researchItem,
    };

    void paint(juce::Graphics& g) override;
    void resized() override;

    // What is under a point of the band, for the system: a window button, a
    // control of the band (the File menu, the workspace switch), or the
    // caption, which is everything else. Asked by the main window, which is
    // the component the system asks.
    [[nodiscard]] WindowControlKind findControlAtPoint(juce::Point<float> point) const override;

private:
    void showFileMenu();

    const Tokens& tokens_;
    DawLookAndFeel& lookAndFeel_;
    WorkspaceHost& workspaces_;
    Actions actions_;

    juce::TextButton file_{tr("Fichier")};
    juce::TextButton windows_{tr("Fenêtres")};
    std::vector<std::unique_ptr<juce::TextButton>> workspaceButtons_;
    int workspacesOffered_{1};
    std::unique_ptr<WindowButtonsView> windowButtons_;

    juce::String projectName_;
    juce::String liveLine_;
    juce::String status_;
    StatusAction statusAction_;
    juce::Rectangle<int> textArea_;

    class StatusFade;
    std::unique_ptr<StatusFade> fade_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TitleBarView)
};

} // namespace daw::ui
