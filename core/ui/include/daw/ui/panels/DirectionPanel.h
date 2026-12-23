// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/PanelRegistry.h"
#include "daw/ui/ProgressRing.h"
#include "daw/ui/Skeleton.h"
#include "daw/ui/model/DirectionHost.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace daw::ui
{

// The direction by references: what was understood of the references,
// and every value correctable by hand.
//
// Redone, read top to bottom:
//   a frame to drop a song into (or « Choisir un fichier… »), then its name;
//   « Suivre la référence pour : » and three switches, each with what was
//   read — the tempo, the key (its two candidates when unsure), the sound;
//   « Intensité » in three steps rather than a slider;
//   « Ajouter une référence », and the sentence when references disagree.
// Unchecking the tempo keeps the project's; the key, the project's own (read
// from its notes); the sound, an intensity of zero. The sections and the
// weights stay in the project, read by the copilot, off the screen.
//
// Not a preset: what the panel shows is read from the references, and what
// the person changes is written by direction.set, one Ctrl+Z each.
class DirectionPanel final : public juce::Component,
                             public juce::FileDragAndDropTarget,
                             private juce::ChangeListener
{
public:
    explicit DirectionPanel(const PanelContext& context);
    ~DirectionPanel() override;

    DirectionPanel(const DirectionPanel&) = delete;
    DirectionPanel& operator=(const DirectionPanel&) = delete;
    DirectionPanel(DirectionPanel&&) = delete;
    DirectionPanel& operator=(DirectionPanel&&) = delete;

    void paint(juce::Graphics& g) override;
    void resized() override;

    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void fileDragEnter(const juce::StringArray& files, int x, int y) override;
    void fileDragExit(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

    // What the panel shows, as text, for the verification: the tempo line,
    // the key line, the intensity, the contradictions, the sections' letters,
    // and the sections as they read on the project's grid ("A 1–8, B 9–24"),
    // empty when they were cut without a tempo.
    [[nodiscard]] juce::String tempoLine() const { return tempo_.getText(); }
    [[nodiscard]] juce::String keyLine() const { return key_.getText(); }
    [[nodiscard]] juce::String amountLine() const;
    [[nodiscard]] juce::String contradictionsLine() const { return contradictions_.getText(); }
    [[nodiscard]] std::string sectionLetters() const;
    [[nodiscard]] std::string sectionBars() const;
    [[nodiscard]] int referenceRows() const { return static_cast<int>(rows_.size()); }
    // How many readings its ring was painted for: a reading too short to catch still counts.
    [[nodiscard]] int ringsShown() const noexcept { return ringsShown_; }

    // The switches and the steps, where the verification's hand aims.
    enum class Switch
    {
        tempo,
        key,
        sound
    };
    [[nodiscard]] juce::Button& toggle(Switch which);
    [[nodiscard]] juce::TextButton& level(int step) { return levels_[static_cast<std::size_t>(step)]; }
    [[nodiscard]] juce::Rectangle<int> dropZone() const;

    // Corrects the tempo or the key the way the person does, through the
    // panel's own controls.
    void typeTempo(const juce::String& text);
    void chooseKey(int itemId);

private:
    class Row;

    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void refresh();
    void chooseReference();
    void switched(Switch which);
    [[nodiscard]] std::optional<domain::generation::Key> projectKey() const;

    const Tokens& tokens_;
    Skeleton skeleton_{*this, tokens_}; // what a wait will put here
    DawLookAndFeel& lookAndFeel_;
    const domain::ProjectState& state_;
    ProjectObserver& project_;
    DirectionHost& direction_;
    bool titled_{false};
    bool dragOver_{false};

    juce::TextButton choose_;
    juce::TextButton addAnother_;
    juce::TextButton cancel_;
    juce::TextButton clear_;
    juce::Label status_;
    double progress_{0.0};
    // How far the reading is, beside the status: the ring of every wait, no longer
    // JUCE's bar.
    ProgressRing ring_{*this, tokens_};
    juce::Rectangle<int> ringArea_;
    int ringsShown_{0};

    std::vector<std::unique_ptr<Row>> rows_;

    juce::Label follow_;
    juce::TextButton tempoSwitch_;
    juce::Label tempo_;
    juce::TextButton keySwitch_;
    juce::Label key_;
    juce::ComboBox keyChoice_;
    juce::TextButton soundSwitch_;
    juce::Label sound_;
    juce::Label levelLabel_;
    std::array<juce::TextButton, 3> levels_;
    juce::Label contradictions_;

    std::unique_ptr<juce::FileChooser> chooser_;
};

} // namespace daw::ui
