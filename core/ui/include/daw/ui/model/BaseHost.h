// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"
#include "daw/domain/base/Base.h"
#include "daw/domain/base/Beat.h"
#include "daw/domain/kit/Choice.h"

#include <juce_events/juce_events.h>

#include <string>
#include <vector>

namespace daw::ui
{

// The front door, as the Proof
// panel and the canvas may ask it: a song the person loves read into
// numbers, the card that says what of it serves as the model, the base
// prepared from it and written at once, kept, made again or refused.
//
// Reading a song separates it and measures it in another process, for twenty
// seconds to a minute: the application's job. Nothing is written while it
// reads; the base is one group, from domain::base::prepare.
class BaseHost : public juce::ChangeBroadcaster
{
public:
    enum class Stage
    {
        idle,
        reading, // the song separated and measured
        card,    // read: the four boxes, « Préparer ma base »
        tried,   // the base written, to keep, make again or refuse
        failed   // why in status()
    };

    // What the card says of each box, after « le tempo », « la tonalité »,
    // « le son », « la structure »: the value read, or why there is none.
    struct Offer
    {
        std::string tempo;      // « 140 BPM », « non lu »
        std::string tempoOther; // « 93 BPM » when the reading hesitates, empty otherwise
        std::string key;        // « la mineur, accordé +12 cents »
        std::string sound;      // « un kit pris dans tes samples »
        std::string structure;  // « intro, couplet, refrain »
        // The keys the reading keeps beside the one it says: its two candidates when it
        // hesitates, the two nearest when none fits. The card lists them before the twenty-four.
        std::vector<domain::generation::Key> keyChoices;
        bool keyChosen{false}; // the person chose the key: it is said so
        bool tempoRead{false};
        bool keyRead{false};
        bool structureRead{false};
    };

    BaseHost() = default;
    ~BaseHost() override = default;
    BaseHost(const BaseHost&) = delete;
    BaseHost& operator=(const BaseHost&) = delete;
    BaseHost(BaseHost&&) = delete;
    BaseHost& operator=(BaseHost&&) = delete;

    [[nodiscard]] virtual Stage stage() const = 0;
    // Proof's own sounds with their roles, measured once a session: where the
    // base's kit, and « Remplacer ce son », look when the person has
    // no sample measured.
    [[nodiscard]] virtual const std::vector<domain::kit::Sample>& proofLibrary() = 0;
    [[nodiscard]] virtual double progress() const = 0;    // 0..1 while reading, below 0 before it counts
    [[nodiscard]] virtual std::string status() const = 0; // French, one line
    [[nodiscard]] virtual Offer offer() const = 0;        // in card and tried
    [[nodiscard]] virtual domain::base::Uses uses() const = 0;
    virtual void setUses(const domain::base::Uses& uses) = 0;
    // The other tempo read takes the place of the first (« 140 ou 93 ? »),
    // which becomes the other: a second click goes back.
    virtual void swapTempo() = 0;
    // The key the person knows, or picks among those the reading offers: the song's key from then
    // on, its box ticked. It stays in the reading of the session, like the tempo swapped.
    virtual void chooseKey(domain::generation::Key key) = 0;

    // Reads the song at `path`; returns at once. Nothing is written.
    virtual void read(const std::string& path) = 0;
    virtual void cancel() = 0;

    // The base written, to try: returns why it was not; empty when it was.
    virtual std::string prepare() = 0;
    // What the base is: « 140 BPM · la mineur · trap 1 · 5 canaux · 28 mesures ».
    [[nodiscard]] virtual std::string said() const = 0;
    virtual void keep() = 0;
    // The base undone, then the same reading and boxes with the next seed.
    virtual std::string redo() = 0;
    // The base undone; the card goes. Undone only while it is the last thing
    // done; else it stays, and the sentence says why.
    virtual std::string refuse() = 0;
    // The card goes, the base not prepared.
    virtual void close() = 0;

    // « Fais-moi un beat »: the song of `plan` written on an
    // empty project, a group a step, then the chorus's voice and one generated sound, both turned on by
    // the door; one card for it all (tried: keep, make again with the next seed, refuse). Returns why it
    // was not written; empty when it was. keep(), redo() and refuse() answer for it as for a base.
    virtual std::string beat(const domain::beat::Plan& /*plan*/)
    {
        return tr("Fais-moi un beat n'est pas là.");
    }
    // The card on screen is a beat's, not a base's.
    [[nodiscard]] virtual bool beating() const { return false; }

    // The three departures of an empty project in the canvas: offered
    // once a launch, on a project opened empty, never in a verification that
    // does not ask for them; the first gesture in the canvas ends them.
    [[nodiscard]] virtual bool departures() const = 0;
    virtual void offerDepartures(bool offered) = 0;
};

} // namespace daw::ui
