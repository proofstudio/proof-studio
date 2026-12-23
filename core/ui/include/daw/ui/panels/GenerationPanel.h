// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/ui/DawLookAndFeel.h"
#include "daw/ui/Tokens.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace daw::ui
{

// The generation window: where a prompt is written, and where what came
// of it is said. A strip docked under the panel that owns it, never over the
// grid: the notes one wants to judge stay in sight.
//
// It holds no proposal and reads no project. The panel owns the proposal,
// and tells this bar what to show; the bar tells the panel what was asked.
//
//   first row    the prompt, then Écouter, Valider and Fermer
//   second row   what is going on, in a musician's words: how to ask before a
//                prompt is written, the short sentence once the grey notes are
//                there. The variants, the "Détails" toggle and « Demander à
//                ton IA » sit at its right.
//   third row    the technical line, only when "Détails" is open
//
// Enter, Tab and Escape typed in the field go to the panel first: Tab would
// otherwise move the focus, and Escape would do nothing at all.
class GenerationPanel final : public juce::Component
{
public:
    GenerationPanel(const Tokens& tokens, DawLookAndFeel& lookAndFeel);
    ~GenerationPanel() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

    // --- what the panel is told
    std::function<bool(const juce::KeyPress&)> onKey;
    std::function<void(int delta)> onVariant;
    std::function<void()> onAccept;
    std::function<void()> onListen; // ▶ Écouter, or ■ Arrêter while listening
    std::function<void()> onClose;
    // « Demander à ton IA »: the words to the AI of the terminal, instead of the rules.
    std::function<void()> onAskAssistant;

    // Called when the bar needs another height: the details opened or closed.
    std::function<void()> onHeightChanged;

    // --- what the panel tells it

    // Opens empty of any proposal, with an example fitting the zone as the
    // field's placeholder. The field keeps what was typed last.
    void open(const juce::String& example);

    struct Shown
    {
        juce::String sentence; // "quatre mesures de mélodie en la mineur"
        juce::String notice;   // the lines left out, empty when nothing to say
        juce::String unused;   // "Je n'ai pas utilisé : …", empty when all was used
        juce::String details;  // the technical line
        int rank{0};
        int drawn{1};
    };
    void showProposal(const Shown& shown);

    // No proposal, and one sentence saying why.
    void showMessage(const juce::String& message);

    [[nodiscard]] juce::TextEditor& field() noexcept { return field_; }
    [[nodiscard]] int preferredHeight() const;

    // --- read by the verification
    [[nodiscard]] const juce::String& sentence() const noexcept { return shown_.sentence; }
    [[nodiscard]] const juce::String& notice() const noexcept { return shown_.notice; }
    [[nodiscard]] const juce::String& message() const noexcept { return message_; }
    [[nodiscard]] bool detailsOpen() const noexcept { return detailsOpen_; }
    void setDetailsOpen(bool open);

    // The listen button says what it will do: listen, or stop.
    void setListening(bool listening);
    [[nodiscard]] bool isListening() const noexcept { return listening_; }
    [[nodiscard]] juce::TextButton& listenButton() noexcept { return listen_; }
    [[nodiscard]] juce::TextButton& assistantButton() noexcept { return assistant_; }

private:
    void refreshButtons();

    class Field final : public juce::TextEditor
    {
    public:
        std::function<bool(const juce::KeyPress&)> onKey;
        bool keyPressed(const juce::KeyPress& key) override
        {
            if (onKey && onKey(key))
                return true;
            return juce::TextEditor::keyPressed(key);
        }
    };

    enum class State
    {
        empty,
        proposed,
        message
    };

    // 0 the field, 1 what is said of the proposal, 2 « Demander à ton IA », 3 the details when open.
    [[nodiscard]] juce::Rectangle<int> row(int index) const;

    const Tokens& tokens_;
    DawLookAndFeel& lookAndFeel_;

    Field field_;
    juce::TextButton previous_;
    juce::TextButton next_;
    juce::TextButton details_;
    juce::TextButton listen_;
    juce::TextButton accept_;
    juce::TextButton close_;
    juce::TextButton assistant_;

    State state_{State::empty};
    Shown shown_;
    juce::String message_;
    bool detailsOpen_{false};
    bool listening_{false};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(GenerationPanel)
};

} // namespace daw::ui
