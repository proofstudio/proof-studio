// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/kit/Generate.h"
#include "daw/domain/kit/Replace.h"
#include "daw/ui/PanelRegistry.h"
#include "daw/ui/ProgressRing.h"
#include "daw/ui/Skeleton.h"
#include "daw/ui/model/ProofActions.h"
#include "daw/ui/model/SoundHost.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace daw::ui
{

// « Remplacer ce son »,
// on the Proof panel's card: a sampler channel's sound measured as it plays,
// the nine words the measures can say, and at most five samples of the same
// role from the person's measured library (or Proof's own sounds, when asked).
// No model chooses: the rules of domain::kit; the model, with the key, only
// turns a phrase into those words.
//
// A proposal clicked is heard alone, then the channel's pattern plays it in a
// loop. It is written at once, in one group the card knows by its id (as the
// trial of « Humaniser »): « Avant » / « Après » undo and redo it, another
// proposal takes it back first, « Remplacer » keeps the one entry, « Refuser »
// undoes it. An old sound tuned to a note gives the new one the same note, by
// its own measured pitch, in the same group (the third way).
//
// « Générer », a row under the
// proposals when the machine setting is on: four sounds made by the model, asked
// one at a time up to eight seeds, each kept only when kit::generated::judged
// keeps it (its role, an 808's note, every word followed), said with the measure
// that justifies it; « Encore » asks four more. Tried, kept and refused as a
// proposal is; the group says it comes from the generator, its provenance by
// digest. The model loads while the card is open; Échap stops the sound in
// flight, closing the card ends the model.
class ReplaceView final : public juce::Component, private juce::ChangeListener, private juce::Timer
{
public:
    explicit ReplaceView(const PanelServices& services);
    ~ReplaceView() override;

    // Opens on the chosen sampler channel: its sound measured, nothing tried.
    // Why it cannot, in French; empty when it opened.
    [[nodiscard]] std::string open(const proof::Focus& focus);
    [[nodiscard]] bool isOpen() const noexcept { return opened_.has_value(); }
    // The project moved: a trial undone or redone by hand is followed; the
    // channel gone, or its sample changed by anything but the trial, closes
    // the card, nothing written.
    void follow();

    [[nodiscard]] juce::String title() const;    // « Remplacer « Clap » »
    [[nodiscard]] juce::String sentence() const; // the sound as it plays, in words
    [[nodiscard]] bool tried() const noexcept { return trial_.has_value(); }
    [[nodiscard]] bool after() const noexcept { return trial_.has_value() && trial_->after; }
    void showAfter(bool after);
    void keep();
    void refuse();

    // For a check.
    [[nodiscard]] juce::Button& wordButton(domain::kit::Word word);
    [[nodiscard]] juce::Button* proposalButton(std::size_t index);
    [[nodiscard]] const domain::kit::Replacement& found() const noexcept { return found_; }
    [[nodiscard]] std::optional<std::size_t> triedIndex() const;
    [[nodiscard]] juce::String said() const { return said_; }
    [[nodiscard]] juce::TextEditor& phraseField() noexcept { return phrase_; }
    [[nodiscard]] juce::Button& askButton() noexcept { return ask_; }
    [[nodiscard]] juce::Button& kitPageButton() noexcept { return kitPage_; }
    [[nodiscard]] juce::Button& proofSoundsButton() noexcept { return proofSounds_; }
    [[nodiscard]] bool fromProofSounds() const noexcept
    {
        return opened_.has_value() && opened_->proofSounds;
    }
    // Scrolls the card until one of its controls is in view, as the wheel would.
    void reveal(const juce::Component& child);

    // The row « Générer », for a check.
    [[nodiscard]] bool hasGenerateRow() const;
    [[nodiscard]] juce::Button& generateButton() noexcept { return generate_; }
    [[nodiscard]] juce::Button& againButton() noexcept { return again_; }
    [[nodiscard]] bool generating() const noexcept { return batch_.has_value() && batch_->asked.has_value(); }
    [[nodiscard]] std::size_t generatedCount() const noexcept { return generated_.size(); }
    [[nodiscard]] juce::Button* generatedButton(std::size_t index);
    [[nodiscard]] juce::String generationLine() const; // what the row says it does, or did
    [[nodiscard]] const juce::String& remoteBoxSaid() const { return remoteBoxSaid_; } // the last box's text
    [[nodiscard]] juce::String generationRefused() const; // the words it leaves out, and why
    [[nodiscard]] std::optional<std::size_t> triedGenerated() const;
    [[nodiscard]] std::string generatedSaid(std::size_t index) const;
    [[nodiscard]] const SoundHost::Sound* generatedSound(std::size_t index) const;
    // Échap: the sound in flight stops, the card stays.
    bool keyPressed(const juce::KeyPress& key) override;

    // The panel lays out and repaints what changed.
    std::function<void()> onChange;

    void resized() override;

private:
    // What scrolls in a short panel: the words, the field, what is said (painted), the proposals.
    class Content final : public juce::Component
    {
    public:
        explicit Content(ReplaceView& owner);

    private:
        void paint(juce::Graphics& g) override;
        ReplaceView& owner_;
    };

    // A proposal: the file's name, and under it the measure that justifies it.
    class ProposalButton final : public juce::Button
    {
    public:
        explicit ProposalButton(ReplaceView& owner);
        juce::String name;
        juce::String why;

    private:
        void paintButton(juce::Graphics& g, bool highlighted, bool down) override;
        ReplaceView& owner_;
    };

    struct Opened
    {
        domain::TrackId track;
        domain::PatternId pattern; // what plays the trial in a loop; nil: heard alone
        domain::SampleRef sample;  // as it was when the card opened
        domain::kit::Features features;
        domain::kit::Role role;
        std::optional<int> tunedClass; // the old sound tuned to that note
        bool proofSounds{false};
    };

    struct Trial
    {
        std::size_t index{0};
        bool generated{false}; // index is in generated_, not in found_
        std::string path;
        domain::SampleRef sample; // as the trial wrote it
        std::optional<domain::GroupId> group;
        bool after{true};
        std::string tuned; // « accordé en do : +2 demi-tons pour do »
    };

    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void timerCallback() override;

    [[nodiscard]] const std::vector<domain::kit::Sample>& library() const;
    [[nodiscard]] bool libraryHasRole() const;
    void search();
    void toggleWord(domain::kit::Word word);
    void readPhrase();
    void askProof();
    void tryProposal(std::size_t index);
    void tryGenerated(std::size_t index);
    // A trial written: the sample on the channel, in one group, heard alone then with the pattern.
    void writeTrial(Trial trial, const domain::GroupOptions& group, double seconds);

    // One sound kept by the rules, and why.
    struct Generated
    {
        SoundHost::Sound sound;
        std::string said;
    };
    // The batch asked by « Générer » or « Encore »: its phrase, the seeds tried, what was kept or refused.
    struct Batch
    {
        std::string phrase;
        std::vector<domain::kit::Word> words; // as asked; the rules judge those the model follows
        int note{0};
        int nextSeed{1};
        std::size_t tried{0};
        std::size_t found{0};
        std::size_t notRole{0};
        std::size_t offNote{0};
        std::size_t offWords{0};
        std::size_t alike{0}; // heard as a sound already shown
        std::optional<std::uint64_t> asked;
        std::string failure;
    };
    void generate(bool again);
    // The first-send box: the rented GPU asked once, what leaves said; « Générer » goes on after.
    void askRemote(bool again);
    void askNext();
    // `asked` is the request it answers: one stopped by Échap or « Encore » is not the batch's any more.
    void arrived(std::uint64_t asked, domain::Result<SoundHost::Sound> result);
    void stopGenerating();
    void dropGenerated();
    [[nodiscard]] int noteOfCurrent() const;
    void takeBack();
    void listen(const std::string& path, double seconds);
    void stopListening();
    void close();
    void changed();
    void reveal(juce::Rectangle<int> area);

    const Tokens& tokens_;
    DawLookAndFeel& lookAndFeel_;
    const domain::ProjectState& state_;
    domain::CommandBus& bus_;
    Selection& selection_;
    SampleHost& samples_;
    KitHost& kit_;
    BaseHost& base_;
    CopilotHost& copilot_;
    ProofDesk& proof_;
    SoundHost& sounds_;

    Content content_{*this};
    juce::Viewport viewport_;
    std::array<std::unique_ptr<juce::TextButton>, 9> words_;
    std::array<std::unique_ptr<ProposalButton>, domain::kit::mostProposals> proposals_;
    juce::TextEditor phrase_;
    juce::TextButton ask_{tr("Demander à Proof")};
    juce::TextButton kitPage_{tr("Ouvrir la page Kit")};
    juce::TextButton proofSounds_{tr("Chercher dans les sons de Proof")};
    juce::TextButton generate_{tr("Générer")};
    juce::TextButton again_{tr("Encore")};
    std::vector<std::unique_ptr<ProposalButton>> generatedButtons_;
    Skeleton skeleton_;
    // Before the line under « Générer » while a batch is made: an eighth for each step of
    // the sound in progress; it turns while the model loads.
    ProgressRing ring_;
    std::vector<Generated> generated_;
    std::optional<Batch> batch_;
    // « Encore » varies the phrase: the draws since « Générer », and where each phrase's seeds
    // stopped, so that a phrase drawn again goes on instead of giving its sounds back.
    std::size_t draw_{0};
    juce::String remoteBoxSaid_;
    std::map<std::string, int> nextSeeds_;

    std::optional<Opened> opened_;
    std::vector<domain::kit::Word> asked_;
    domain::kit::Replacement found_;
    juce::String said_;
    std::optional<Trial> trial_;
    // The transport as the card found it, put back when it closes; whether it started the loop.
    std::optional<domain::TransportState> transportBefore_;
    bool looping_{false};
    domain::PatternId shownBefore_; // the pattern on screen before the loop showed the channel's
    std::size_t librarySeen_{0};
    bool revealAnswer_{false}; // a new search: what it says and its first proposal are scrolled into view

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ReplaceView)
};

} // namespace daw::ui
