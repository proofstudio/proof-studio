// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "DirectionSession.h"
#include "KitSession.h"
#include "daw/domain/command/BusObserver.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/engine/ContentStore.h"
#include "daw/ui/model/BaseHost.h"
#include "daw/ui/model/SampleHost.h"
#include "daw/ui/model/SoundHost.h"
#include "daw/ui/model/StemHost.h"
#include "daw/ui/model/SuiteHost.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace daw::app
{

// The application's answer to BaseHost: the song read by the
// direction's separation and measure without being written; the kit chosen
// by the rules from the person's samples, or from Proof's sounds
// (the demonstration's one-shots beside the executable) when none is
// measured; the chords asked of the suite's source of notes; the base written
// by domain::base::prepare in one group, its provenance by digest.
class BaseSession final : public ui::BaseHost, private domain::BusObserver, private juce::ChangeListener
{
public:
    struct Wiring
    {
        domain::CommandBus& bus;
        const domain::ProjectState& state;
        DirectionSession& direction;
        KitSession& kit;
        ui::SampleHost& samples;
        const ui::SuiteHost& suite;
        std::function<engine::ContentStore*()> store;
        juce::File proofSounds; // <exe>/demo/sons/batterie
        // « Fais-moi un beat »: the voice sung on its chorus, its son phare generated (built after this).
        ui::StemHost& stems;
        std::function<ui::SoundHost*()> sounds;
        // Turns the singing on when this machine can sing (a folder or a key with its endpoint), never
        // opening a box; says whether it sings.
        std::function<bool()> singOn;
    };

    explicit BaseSession(Wiring wiring);
    ~BaseSession() override;

    BaseSession(const BaseSession&) = delete;
    BaseSession& operator=(const BaseSession&) = delete;
    BaseSession(BaseSession&&) = delete;
    BaseSession& operator=(BaseSession&&) = delete;

    [[nodiscard]] Stage stage() const override { return stage_; }
    [[nodiscard]] double progress() const override;
    [[nodiscard]] std::string status() const override;
    [[nodiscard]] Offer offer() const override;
    [[nodiscard]] domain::base::Uses uses() const override { return uses_; }
    void setUses(const domain::base::Uses& uses) override;
    void swapTempo() override;
    void chooseKey(domain::generation::Key key) override;

    void read(const std::string& path) override;
    void cancel() override;

    std::string prepare() override;
    [[nodiscard]] std::string said() const override { return said_; }
    void keep() override;
    std::string redo() override;
    std::string refuse() override;
    void close() override;

    std::string beat(const domain::beat::Plan& plan) override;
    [[nodiscard]] bool beating() const override { return beat_.has_value(); }
    // For a check: the beat's groups on the card, in their order.
    [[nodiscard]] const std::vector<domain::GroupId>& beatGroups() const noexcept { return beatGroups_; }
    [[nodiscard]] bool soundAsked() const noexcept { return soundAsked_.has_value(); }
    [[nodiscard]] bool voiceAsked() const noexcept { return voice_ == Voice::adopt; }

    [[nodiscard]] bool departures() const override { return departures_; }
    void offerDepartures(bool offered) override;

    // For a check: the seed of the base on the card, and its group.
    [[nodiscard]] std::uint64_t seed() const noexcept { return seed_; }
    [[nodiscard]] std::optional<domain::GroupId> pending() const noexcept { return pending_; }
    [[nodiscard]] bool fromProofSounds() const noexcept { return proofSoundsUsed_; }
    // For a check: Proof's sounds looked for elsewhere.
    void setProofSounds(juce::File folder)
    {
        wiring_.proofSounds = std::move(folder);
        proofLibrary_.reset();
    }
    [[nodiscard]] const std::vector<domain::kit::Sample>& proofLibrary() override;

    // « Fais-moi une batterie »: kick, snare and hat, each on a sound of the person's library
    // (Proof's own sounds without one), written by the generator, in one group at the generator's name.
    // {made, said}. On the message thread.
    [[nodiscard]] domain::Value drums(std::uint64_t seed);

private:
    void setStage(Stage stage, std::string status);
    void write(domain::base::Request request,
               std::vector<domain::generation::GhostNote> chords,
               const std::string& source);
    // Undone when the base is still the last thing done; else why not.
    [[nodiscard]] std::string undoBase();
    // The kit chosen by the rules on `library`, imported: the sounds a base or a beat plays.
    [[nodiscard]] std::vector<domain::base::Sound> importKit(const domain::kit::Kit& kit,
                                                             const std::vector<domain::kit::Sample>& library);

    // « Fais-moi un beat »
    [[nodiscard]] std::string writeBeat();
    void askSound(domain::TrackId track, int note, int tries = 0);
    void soundArrived(domain::TrackId track, int note, int tries, domain::Result<ui::SoundHost::Sound> made);
    void stopSound();
    [[nodiscard]] std::string undoBeat();
    void endBeat();
    [[nodiscard]] std::string beatLine() const;
    void sayBeat();
    void changeListenerCallback(juce::ChangeBroadcaster* source) override;

    void onUndone(const domain::Receipt& receipt) override;
    void onRedone(const domain::Receipt& receipt) override;

    Wiring wiring_;
    domain::ObserverToken token_{};
    Stage stage_{Stage::idle};
    std::string status_;
    std::optional<domain::direction::Reading> reading_;
    bool keyChosen_{false}; // by the person, on the card
    domain::base::Uses uses_;
    std::uint64_t seed_{0};
    std::string said_;
    std::optional<domain::GroupId> pending_; // the base written, not yet kept or refused
    std::optional<domain::GroupId> undone_;  // undone by Ctrl+Z: a Ctrl+Y keeps it
    bool undoing_{false};                    // refuse() or redo() undoes: the card is theirs
    bool proofSoundsUsed_{false};
    bool departures_{false};
    std::optional<std::vector<domain::kit::Sample>> proofLibrary_;

    // « Fais-moi un beat »: the plan on the card, its groups not yet kept or refused, what was said.
    enum class Voice
    {
        none,
        adopt, // asked for the beat on the card: its group joins the card's, no Chant card
        drop   // asked for a beat refused or made again: refused when it lands
    };
    std::optional<domain::beat::Plan> beat_;
    std::vector<domain::GroupId> beatGroups_;
    std::vector<domain::GroupId> beatUndone_; // by Ctrl+Z: a Ctrl+Y gives them back
    std::string beatSaid_;
    std::vector<std::string> beatParts_; // « la voix au premier refrain », « Pas fait : … »
    Voice voice_{Voice::none};
    std::optional<std::uint64_t> soundAsked_;
    bool soundOpened_{false}; // the model loaded for the beat: closed when its sound came
    std::unique_ptr<domain::generation::NoteSource> source_;
    std::uint64_t generation_{0};
    std::shared_ptr<std::atomic<bool>> alive_;
};

} // namespace daw::app
