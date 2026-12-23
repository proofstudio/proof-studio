// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "StemSeparation.h"
#include "daw/domain/command/BusObserver.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/ui/model/DirectionHost.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace daw::app
{

// The application's answer to DirectionHost.
//
// Adding a reference: its bytes digested (its name in the project, never its
// path), separated into stems by the fast model (another process, cached
// under the digest), the stems read by domain::direction::read on a thread of
// its own, and the direction written by one direction.set. The stems of a
// reference serve the reading and never enter the project: only numbers do.
class DirectionSession final : public ui::DirectionHost, private domain::BusObserver
{
public:
    struct Wiring
    {
        domain::CommandBus& bus;
        const domain::ProjectState& state;
        juce::File services;
        juce::File cache;
        std::string fake; // "fake": the band filters, for a verification without a model
        // The channels whose card still waits for « Garder » (a transcription, stems): not arranged.
        std::function<std::vector<domain::TrackId>()> unkept;
    };

    explicit DirectionSession(Wiring wiring);
    ~DirectionSession() override;

    DirectionSession(const DirectionSession&) = delete;
    DirectionSession& operator=(const DirectionSession&) = delete;
    DirectionSession(DirectionSession&&) = delete;
    DirectionSession& operator=(DirectionSession&&) = delete;

    [[nodiscard]] Stage stage() const override;
    [[nodiscard]] double progress() const override;
    [[nodiscard]] std::string status() const override;

    void addReference(const std::string& path, const std::string& name = {}) override;
    // Reads a song without writing it (the front door): its reading, or
    // why there is none, handed to `done` on the message thread; the direction
    // untouched. A cancel tells `done` too.
    using ReadDone = std::function<void(domain::Result<domain::direction::Reading>)>;
    void readOnly(const std::string& path, ReadDone done);
    void cancel() override;
    void removeReference(const std::string& digest) override;
    void setWeight(const std::string& digest, double weight) override;
    void setAmount(double amount) override;
    void correctTempo(std::optional<double> bpm) override;
    void correctKey(std::optional<domain::generation::Key> key) override;
    void clear() override;

    std::string arrange() override;
    // Undone by Ctrl+Z, the arrangement and the reference are no longer
    // there to keep or refuse; a Ctrl+Y brings them back kept.
    [[nodiscard]] bool arrangementPending() const override { return arranged_.has_value(); }
    [[nodiscard]] std::vector<std::string> arrangementSaid() const override { return arrangedSaid_; }
    void keepArrangement() override;
    std::string refuseArrangement() override;
    [[nodiscard]] bool referencePending() const override { return referenceRead_.has_value(); }
    void keepReference() override;
    [[nodiscard]] std::string refuseReference() override;

    // False when the references are separated by the band filters of the CI:
    // what they read of a tempo or a key proves nothing (--verify-demo).
    [[nodiscard]] bool byModel() const { return wiring_.fake != "fake"; }

    // Told after every direction.set this session writes: the mix decides
    // again when a proposal is on screen.
    std::function<void()> onDirectionChanged;

private:
    // The group written, by its identifier; nothing when it was refused.
    std::optional<std::string> write(domain::direction::Direction direction, const std::string& label);
    void separated(const std::string& name,
                   const std::string& digest,
                   domain::Result<StemSeparation::Separated> result);
    void read(domain::Result<domain::direction::Reading> reading);
    void setFailure(std::string message);

    void onUndone(const domain::Receipt& receipt) override;

    Wiring wiring_;
    std::unique_ptr<StemSeparation> separation_;
    Stage stage_{Stage::idle};
    std::string status_;
    std::uint64_t generation_{0};             // cancel() moves it: a late answer is dropped
    std::optional<domain::GroupId> arranged_; // the group of an arrangement not yet kept or refused
    std::vector<std::string> arrangedSaid_;
    std::optional<std::string> referenceRead_; // the group of a reference read, not yet kept or refused
    ReadDone onlyRead_;                        // set: the reading goes there, not into the direction
    domain::ObserverToken token_{};            // the bus tells of an undo
    std::shared_ptr<std::atomic<bool>> alive_;

    struct Poll;
    std::unique_ptr<Poll> poll_;
};

} // namespace daw::app
