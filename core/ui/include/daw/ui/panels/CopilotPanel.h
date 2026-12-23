// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"
#include "daw/ui/FrameTicker.h"
#include "daw/ui/Glass.h"
#include "daw/ui/PanelRegistry.h"
#include "daw/ui/ProgressRing.h"
#include "daw/ui/model/Motion.h"
#include "daw/ui/model/ProofActions.h"
#include "daw/ui/model/SampleTuning.h"
#include "daw/ui/panels/ReplaceView.h"
#include "daw/ui/panels/TerminalPanel.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <memory>
#include <optional>
#include <set>
#include <string>

namespace daw::ui
{

// The Proof panel (its identifier is still
// « copilot »): what is chosen, in words; at most six cards for it, each saying where it runs; the trial of
// one of them, kept or refused; and, under them, the terminal, the one place where the person writes to an
// AI.
//
// No AI here. A rework is tried by the canvas (ProofDesk); the stems, the reference, the arrangement and the
// mix by their hosts, as the canvas and the mixer call them. A card that is a sentence lays it in the field
// of the person's AI, who presses Entrée; so does a phrase said aloud (the right Ctrl, or the microphone at
// the foot). What the AI did through Proof's door comes back as a receipt over the terminal, written by
// Proof: « Garder » signs it, « Refuser » takes its group back.
class CopilotPanel final : public juce::Component,
                           public juce::TooltipClient,
                           private juce::ChangeListener,
                           private juce::Timer
{
public:
    explicit CopilotPanel(const PanelContext& context);
    ~CopilotPanel() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    // A card's sentence taller than its room scrolls under the wheel.
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override;

    // For a check: the button held.
    [[nodiscard]] juce::TextButton& talkButton() noexcept { return talk_; }
    // The voice not installed: the sentence under its button, empty otherwise.
    [[nodiscard]] juce::String voiceOffer() const;

    // For a check: what the panel shows, and where to click.
    [[nodiscard]] proof::Headline headline() const;
    [[nodiscard]] const std::vector<proof::Action>& actionsShown() const noexcept { return shown_; }
    [[nodiscard]] juce::Button* actionButton(proof::Action action);
    // For a check: the cards, a card by its title, the receipt's buttons.
    [[nodiscard]] const std::vector<proof::Prompt>& promptsShown() const noexcept { return prompts_; }
    [[nodiscard]] juce::Button* promptButton(const std::string& title);
    [[nodiscard]] juce::Button& keepAnswerButton() noexcept { return keepAnswer_; }
    [[nodiscard]] juce::Button& refuseAnswerButton() noexcept { return refuseAnswer_; }
    [[nodiscard]] juce::String actionWhere(proof::Action action) const;
    [[nodiscard]] juce::String cardTitle() const;
    [[nodiscard]] juce::String cardSentence() const;
    [[nodiscard]] juce::String said() const { return said_; }
    [[nodiscard]] bool saidShown() const noexcept { return saidShown_; }
    // For a check: the sentence an action that could not run leaves.
    void sayForCheck(const juce::String& sentence)
    {
        said_ = sentence;
        resized();
        repaint();
    }
    [[nodiscard]] juce::Button& keepButton() noexcept { return keep_; }
    // For a check: how many cards came in with their fade, the image of the one that left, and
    // whether it signs its keep.
    [[nodiscard]] int cardsArrived() const noexcept { return cardsArrived_; }
    [[nodiscard]] bool cardLeaving() const noexcept { return leftImage_.isValid(); }
    [[nodiscard]] bool cardSigned() const noexcept { return leftKept_; }
    [[nodiscard]] juce::Button& beforeButton() noexcept { return before_; }
    [[nodiscard]] juce::Button& afterButton() noexcept { return after_; }
    [[nodiscard]] juce::Button& tuneTonicButton() noexcept { return tuneTonic_; }
    [[nodiscard]] juce::Button& refuseButton() noexcept { return refuse_; }
    [[nodiscard]] TerminalPanel& terminal() noexcept { return *terminal_; }
    // What the last request of an AI did, « Fait : … »; the remark Proof made unasked.
    [[nodiscard]] juce::String doneLine() const { return done_; }
    [[nodiscard]] juce::String undoneLine() const; // « Pas fait : … », empty when all was done
    [[nodiscard]] juce::String told() const { return told_.text; }
    juce::String getTooltip() override;
    // The front door: its four boxes (tempo, key, sound, structure), its
    // buttons, and the song a chooser would give.
    [[nodiscard]] juce::Button& useButton(std::size_t box) noexcept { return *uses_[box]; }
    [[nodiscard]] juce::Button& otherTempoButton() noexcept { return otherTempo_; }
    [[nodiscard]] juce::Button& otherKeyButton() noexcept { return otherKey_; }
    [[nodiscard]] juce::Button& prepareButton() noexcept { return prepare_; }
    [[nodiscard]] juce::Button& redoButton() noexcept { return redo_; }
    [[nodiscard]] juce::Button& closeButton() noexcept { return close_; }
    [[nodiscard]] juce::Button& listenButton() noexcept { return listen_; }
    void startFromSong(const juce::File& song);
    // « Remplacer ce son »: its words, its proposals, its field.
    [[nodiscard]] ReplaceView& replaceView() noexcept { return replace_; }
    // For a check: the song the door's chooser gives next, without the chooser.
    void chooseSongForCheck(const juce::File& song) { songForCheck_ = song; }

private:
    // The button that is held: press on the way down, release on the way up. Installed, a round button
    // of the microphone; not, the words of its offer.
    class HoldButton final : public juce::TextButton
    {
    public:
        explicit HoldButton(CopilotPanel& owner);
        std::function<void()> onPress;
        std::function<void()> onRelease;
        std::function<void()> onTap; // when holding means nothing: install

    private:
        void mouseDown(const juce::MouseEvent& event) override;
        void mouseUp(const juce::MouseEvent& event) override;
        void paintButton(juce::Graphics& g, bool highlighted, bool down) override;
        CopilotPanel& owner_;
    };

    // A card: its name, and under it where it runs, or why it cannot; one slot high in a
    // narrow panel.
    class ActionButton final : public juce::Button
    {
    public:
        explicit ActionButton(CopilotPanel& owner);
        proof::Prompt prompt;
        proof::Action action{proof::Action::variation}; // the door's, for a door
        juce::String where;
        bool remote{false};

    private:
        void paintButton(juce::Graphics& g, bool highlighted, bool down) override;
        CopilotPanel& owner_;
    };

    // What moves on a card: its state changes first, this catches up.
    void paintOverChildren(juce::Graphics& g) override;
    void frame();
    void startLeaving(const juce::Image& image, juce::Rectangle<int> area, bool kept);
    [[nodiscard]] juce::Image cardImage();
    void paintKept(juce::Graphics& g, juce::Rectangle<int> where, double traced, float alpha) const;
    void paintWorking(juce::Graphics& g, juce::Rectangle<int> area) const;
    FrameTicker frames_{*this, [this] { frame(); }};
    std::optional<Glide> cardIn_;
    juce::Image leftImage_;
    juce::Rectangle<int> leftArea_;
    juce::Rectangle<int> keptArea_;
    double leftAtMs_{0.0};
    bool leftKept_{false};
    bool hadCard_{false};
    int cardsArrived_{0};
    FrozenGlass cardGlass_;
    juce::Rectangle<int> cardGlassArea_;

    // What waits to be kept or refused, one at a time.
    enum class Card
    {
        none,
        trial,       // a rework or chords, in grey in the canvas
        mix,         // a mix proposal
        stems,       // stems laid by a separation
        reference,   // a reference read
        arrangement, // the patterns laid along the reference
        tuning,      // a sampler channel's sample to C, heard before it is written
        replace,     // another sample for a sampler channel, tried in the project
        song,        // a song read for the front door: its four boxes
        base         // the base written from it
    };

    // A long action running: its line, how far, and how to stop it.
    struct Running
    {
        juce::String text;
        double progress{-1.0};
        std::function<void()> cancel;
    };

    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void timerCallback() override;
    void refresh();
    void readTranscript();

    void act(proof::Action action);
    void act(const proof::Prompt& prompt);
    [[nodiscard]] juce::String whereOf(const proof::Prompt& prompt) const;
    void keepCard();
    void refuseCard();
    [[nodiscard]] Card card() const;
    [[nodiscard]] std::optional<Running> running() const;
    [[nodiscard]] juce::String whyNot(proof::Action action) const;
    [[nodiscard]] juce::String whereOf(proof::Action action) const;
    [[nodiscard]] bool mixRemote() const;
    void readSong();
    [[nodiscard]] juce::File clipFile() const;

    [[nodiscard]] juce::Rectangle<int> headlineArea() const;
    [[nodiscard]] juce::Rectangle<int> middleArea() const;
    [[nodiscard]] juce::Rectangle<int> runningArea() const;
    [[nodiscard]] juce::Rectangle<int> cardArea() const;
    // The foot of the panel: the voice. The body is the rest.
    [[nodiscard]] juce::Rectangle<int> footArea() const;
    [[nodiscard]] juce::Rectangle<int> bodyArea() const;
    // The cards or the card over it, then the terminal, eight lines at least.
    [[nodiscard]] juce::Rectangle<int> terminalArea() const;
    [[nodiscard]] juce::Rectangle<int> receiptArea() const;
    [[nodiscard]] int cardColumns() const;
    [[nodiscard]] int cardRows() const;
    [[nodiscard]] int cardHeight() const;
    [[nodiscard]] juce::String statusText() const;
    [[nodiscard]] bool voiceSpeaks() const;
    void paintCard(juce::Graphics& g) const;
    void paintReceipt(juce::Graphics& g) const;
    // The last answer's group, while « Refuser » can still take it back.
    [[nodiscard]] std::string refusable() const;

    const Tokens& tokens_;
    ProgressRing ring_{*this, tokens_}; // how far a long action is
    // How far a card's sentence is scrolled, in pixels, and the card it was scrolled on.
    int cardScroll_{0};
    int cardScrolled_{-1};
    mutable int cardRest_{0}; // what the last paint left under the room
    DawLookAndFeel& lookAndFeel_;
    const domain::ProjectState& state_;
    Selection& selection_;
    CopilotHost& copilot_;
    VoiceHost& voice_;
    ProofDesk& proof_;
    MixHost& mix_;
    StemHost& stems_;
    DirectionHost& direction_;
    KitHost& kit_;
    SampleHost& samples_;
    BaseHost& base_;
    ProjectObserver& project_; // an undo changes what is chosen, its doors and its card
    domain::CommandBus& bus_;  // « Accorder en do » kept; « ▶ Écouter » on the base

    HoldButton talk_{*this};

    std::array<std::unique_ptr<ActionButton>, proof::promptsAtMost> actions_;
    std::vector<proof::Prompt> prompts_; // the cards
    std::vector<proof::Action> shown_;   // the doors among them
    // On the receipt: « Garder » signs it, « Refuser » takes its group back.
    juce::TextButton keepAnswer_{tr("Garder")};
    juce::TextButton refuseAnswer_{tr("Refuser")};
    std::set<std::string> keptAnswers_;
    std::set<std::string> refusedAnswers_;
    juce::Rectangle<int> signedArea_;
    double signedAtMs_{-1.0};
    juce::TextButton previous_{juce::String::fromUTF8("◀")};
    juce::TextButton next_{juce::String::fromUTF8("▶")};
    juce::TextButton listen_{tr("▶ Écouter")};
    juce::TextButton before_{tr("Avant")};
    juce::TextButton after_{tr("Après")};
    juce::TextButton tuneTonic_; // « en la »: the tonic of the Direction, or back to C
    juce::TextButton inMixer_{tr("Voir dans le Mixer")};
    juce::TextButton keep_{tr("Garder")};
    juce::TextButton refuse_{tr("Refuser")};
    juce::TextButton cancel_{tr("Annuler")};
    // Buttons that stay pressed, not ToggleButtons: those are drawn as a track's chips, their text cut.
    std::array<std::unique_ptr<juce::TextButton>, 4> uses_;
    juce::TextButton otherTempo_; // « ou 93 BPM ? », beside the tempo when the reading hesitates
    // Beside the key: « ou do majeur ? », « la mineur ou do majeur ? », « Tu la connais ? »,
    // « une autre… »: a menu of the keys the reading keeps, then the twenty-four.
    juce::TextButton otherKey_;
    void showKeyMenu();
    juce::TextButton prepare_{tr("Préparer ma base")};
    juce::TextButton redo_{tr("Refaire")};
    juce::TextButton close_{tr("Fermer")};
    std::size_t seenTerminalRequests_{0};
    juce::String done_; // read from the transcript by refresh()
    // Idem: what Proof said last under no request, from the line of the transcript nothing was chosen after.
    struct Told
    {
        enum class Kind : std::uint8_t
        {
            said,
            remark,
            failure
        };
        juce::String text;
        Kind kind{Kind::said};
    };
    Told told_;
    std::size_t toldFrom_{0};
    bool receipt_{false};

    // What the last action said when it could not run, under the buttons.
    juce::String said_;
    // The sentence has room under the doors (resized): a failure always, the
    // last door giving way to it; « nothing to do » only where no door needs it.
    bool saidShown_{false};
    juce::String read_; // said_ when it is « Lire mon morceau », not why something did not run
    [[nodiscard]] int saidHeight() const;
    // « Mixer cette tranche »: the strip kept when the proposal comes.
    std::optional<domain::TrackId> mixOnly_;
    int refusedAtDecision_{-1}; // the decision whose other strips « Mixer cette tranche » refused
    // « Mixer comme ce morceau »: the clip read as the reference first, then
    // the mix; its card keeps or refuses both.
    bool mixAfterReference_{false};
    bool mixLike_{false};
    // « Accorder en do »: the channel and its proposal, made for the sample it has.
    struct Tuned
    {
        domain::TrackId track;
        domain::SampleRef sample;
        SampleTuning tuning;
    };
    std::optional<Tuned> tuned_;
    // Measures the channel's sample and proposes it towards `targetClass` (0 is C).
    void tune(const domain::TrackId& track, int targetClass);
    // « En faire des notes »: a stem's role, else the person picks one in a menu.
    void transcribe(domain::AudioClipId clip);
    [[nodiscard]] std::optional<int> tonic() const;
    // What is chosen, with whether its sample has a clear pitch.
    [[nodiscard]] proof::Focus doorFocus() const;
    [[nodiscard]] const domain::SampleRef* tunedSample() const;
    std::unique_ptr<juce::FileChooser> chooser_;
    juce::File songForCheck_;
    std::size_t seenChoices_{0};

    // True in a page window, whose title bar names the panel already.
    bool titled_{false};

    // Last: it reads the hosts above.
    ReplaceView replace_;
    std::unique_ptr<TerminalPanel> terminal_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CopilotPanel)
};

} // namespace daw::ui
