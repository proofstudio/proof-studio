// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/Numbers.h"
#include "daw/domain/command/CommandRegistry.h"
#include "daw/domain/commands/PluginCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/mix/Decision.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/domain/serialization/Json.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>

#include <doctest/doctest.h>

using namespace daw::domain;
using namespace daw::domain::mix;
using daw::testing::Harness;

namespace
{

// A measure written by hand: a level, a crest, an octave profile, playing the
// whole time. The 10 ms peak follows from the loudness and the crest.
StreamMeasure
measure(double lufs, double crest, std::array<double, bandCount> bands, double correlation = 1.0)
{
    StreamMeasure out;
    out.integratedLufs = lufs;
    out.crestDb = crest;
    out.bandsDb = bands;
    out.correlation = correlation;
    out.activeShare = 1.0;
    out.loudestTenMs = std::pow(10.0, (lufs + crest) / 10.0);
    out.truePeakDb = lufs + crest + 1.0;
    for (int hop = 0; hop < 100; ++hop)
    {
        std::array<float, bandCount> levels{};
        for (std::size_t band = 0; band < bandCount; ++band)
            levels[band] = static_cast<float>(bands[band]);
        out.hopBands.push_back(levels);
        out.hopActive.push_back(true);
    }
    return out;
}

// A small session: a kick and a bass that sit on 63 Hz, hats, chords and a
// voice that meet around 2 kHz, and a track nothing names.
struct Session
{
    Session()
    {
        add(kick, "Kick", -14.0, 16.0, {-30, -12, -20, -30, -40, -45, -50, -55, -60, -70});
        add(bass, "Basse", -12.0, 14.0, {-28, -13, -18, -28, -40, -50, -60, -70, -80, -90});
        add(hats, "Hi-hat", -20.0, 10.0, {-50, -45, -50, -50, -45, -40, -32, -28, -25, -30}, 0.98);
        add(chords, "Accords", -18.0, 8.0, {-60, -55, -30, -28, -26, -25, -22, -30, -40, -50});
        add(voice, "Voix", -17.0, 16.0, {-90, -80, -45, -32, -28, -25, -22, -28, -38, -50});
    }

    void add(TrackId id,
             const std::string& name,
             double lufs,
             double crest,
             std::array<double, bandCount> bands,
             double correlation = 1.0)
    {
        Track track{};
        track.id = id;
        track.name = name;
        REQUIRE(state.addTrack(track).ok());
        measures[id.toString()] = measure(lufs, crest, bands, correlation);
    }

    [[nodiscard]] Brief brief(Axes axes = {}) const
    {
        return briefOf(state,
                       measures,
                       measure(-12.0, 10.0, {-30, -14, -18, -25, -28, -26, -22, -26, -28, -35}),
                       axes,
                       Target{});
    }

    ProjectState state;
    std::map<std::string, StreamMeasure> measures;
    TrackId kick{TrackId::generate()};
    TrackId bass{TrackId::generate()};
    TrackId hats{TrackId::generate()};
    TrackId chords{TrackId::generate()};
    TrackId voice{TrackId::generate()};
};

const Change* find(const Proposal& proposal, TrackId track, Change::Kind kind)
{
    for (const auto& change : proposal.changes)
    {
        if (change.track == track && change.kind == kind)
            return &change;
    }
    return nullptr;
}

std::function<PluginId()> ids()
{
    return [] { return PluginId::generate(); };
}

std::function<TrackId()> inserts()
{
    return [] { return TrackId::generate(); };
}

} // namespace

TEST_CASE("mix roles: what the person chose, then the names, then the sound")
{
    Session session;
    const auto brief = session.brief();
    CHECK(brief.find(session.kick)->role.role == MixRole::kick);
    CHECK(brief.find(session.bass)->role.role == MixRole::bass);
    CHECK(brief.find(session.hats)->role.role == MixRole::hats);
    CHECK(brief.find(session.voice)->role.role == MixRole::vocal);

    // Chosen beats named.
    REQUIRE(session.state.setTrackRole(session.voice, MixRole::melody).ok());
    const auto chosen = session.brief().find(session.voice)->role;
    CHECK(chosen.role == MixRole::melody);
    CHECK(chosen.chosen);

    // A name that says nothing: the sound decides, and says why.
    const auto unnamed = TrackId::generate();
    session.add(unnamed, "Piste 7", -15.0, 15.0, {-25, -12, -25, -40, -50, -60, -70, -80, -90, -100});
    const auto guessed = session.brief().find(unnamed)->role;
    CHECK(guessed.role == MixRole::kick);
    CHECK(guessed.because.find("d'après le son") == 0);
}

TEST_CASE(
    "a kick on a channel named Piste 1 is read from its notes: a kick strip, its margin, no bass on bass")
{
    // The kick of the session, renamed as a person who never names leaves it, its four hits on General
    // MIDI's 36.
    Session session;
    REQUIRE(session.state.setTrackName(session.kick, "Piste 1").ok());
    Pattern beat{};
    beat.id = PatternId::generate();
    beat.lengthBeats = 4.0;
    REQUIRE(session.state.addPattern(beat).ok());
    Clip row{};
    row.id = ClipId::generate();
    row.trackId = session.kick;
    for (const auto start : {0.0, 1.0, 2.0, 3.0})
    {
        Note hit{};
        hit.id = NoteId::generate();
        hit.pitch = 36;
        hit.startBeats = start;
        hit.lengthBeats = 0.25;
        row.notes.push_back(hit);
    }
    REQUIRE(session.state.addClip(beat.id, row).ok());

    const auto brief = session.brief();
    const auto& role = brief.find(session.kick)->role;
    CHECK(role.role == MixRole::kick);
    CHECK(role.known);
    CHECK(role.fromNotes);
    REQUIRE(brief.margins.size() == 1);
    CHECK(brief.strips[brief.margins.front().hit].track == session.kick);
    for (const auto& overlap : brief.overlaps)
        CHECK_FALSE((brief.strips[overlap.first].role.role == MixRole::bass &&
                     brief.strips[overlap.second].role.role == MixRole::bass));
}

TEST_CASE("a mix signs by who decided it: the rules as the generator, a model as the copilot")
{
    Session session;
    auto proposal = baseMix(session.brief());
    CHECK(authorOf(proposal) == Actor::generator);
    proposal.decidedBy = "claude-sonnet-5";
    CHECK(authorOf(proposal) == Actor::copilot);
}

TEST_CASE("the base mix makes the bass duck under the kick, with a sentence that cites the kick's margin")
{
    Session session;
    const auto brief = session.brief();
    const auto proposal = baseMix(brief);
    CHECK(proposal.decidedBy == "règles");

    // A sidechain, no dip in the bass: 5 dB of duck bring the margin of 1 dB back to 6;
    // the kick peaks at +2 dBFS through its fader, at 4:1 the threshold is 2 - 5 / 0.75.
    const auto* carve = find(proposal, session.bass, Change::Kind::sidechain);
    REQUIRE(carve != nullptr);
    CHECK(find(proposal, session.bass, Change::Kind::equaliser) == nullptr);
    CHECK(carve->source == session.kick);
    CHECK(carve->parameters.at(std::string{internal::ratio}) == 4.0);
    CHECK(carve->parameters.at(std::string{internal::threshold}) == doctest::Approx(-4.7));
    MESSAGE(carve->sentence);
    CHECK(carve->sentence.find("baisse d'environ 5,0 dB") != std::string::npos);
    CHECK(carve->sentence.find("63 Hz") != std::string::npos);
    // The kick's 63 Hz octave at -12 dB over the bass's at -13: 1 dB on its hits.
    CHECK(carve->sentence.find("Sur ses coups, le kick ne passe la basse que de 1,0 dB") !=
          std::string::npos);
    REQUIRE(carve->evidence.size() == 1);
    CHECK(carve->evidence.front().measure == "margin.1." + session.kick.toString());
    CHECK(carve->evidence.front().value == doctest::Approx(1.0));

    // In French, with the article each role takes: never « une kick ».
    int levels = 0;
    for (const auto& change : proposal.changes)
    {
        if (change.kind != Change::Kind::volume)
            continue;
        ++levels;
        MESSAGE(change.sentence);
        const auto role = brief.find(change.track)->role.role;
        const std::string expected = role == MixRole::kick     ? "pour un kick"
                                     : role == MixRole::bass   ? "pour une basse"
                                     : role == MixRole::hats   ? "pour des charleys"
                                     : role == MixRole::chords ? "pour des accords"
                                     : role == MixRole::vocal  ? "pour une voix"
                                                               : "pour ";
        CHECK(change.sentence.find(expected) != std::string::npos);
    }
    // In this session every role sits within 6 dB of its place in the mix: no fader moves.
    CHECK(levels == 0);
    // Nor in the high-pass and the compressor's sentences: the article the role takes, never « une
    // kick ».
    int said = 0;
    for (const auto& change : proposal.changes)
    {
        const auto* strip = brief.find(change.track);
        REQUIRE(strip != nullptr);
        const auto role = strip->role.role;
        if (change.kind == Change::Kind::volume || role == MixRole::bass || role == MixRole::vocal ||
            role == MixRole::snare || role == MixRole::melody)
            continue;
        MESSAGE(change.sentence);
        CHECK(change.sentence.find("une " + roleLabel(role)) == std::string::npos);
        if (change.sentence.find("compresseur") != std::string::npos ||
            change.sentence.find("coupe-bas") != std::string::npos)
        {
            ++said;
            CHECK(change.sentence.find((role == MixRole::kick ? "le " : "les ") + roleLabel(role)) !=
                  std::string::npos);
        }
    }
    CHECK(said > 0);

    // The chords make room for the voice around 2 kHz.
    const auto* room = find(proposal, session.chords, Change::Kind::equaliser);
    REQUIRE(room != nullptr);
    CHECK(room->parameters.count(std::string{internal::mid2Gain}) == 1);
    MESSAGE(room->sentence);
    CHECK(room->sentence.find("pour que la voix passe devant") != std::string::npos);

    // The voice, far above the crest it wants, is compressed.
    const auto* squeeze = find(proposal, session.voice, Change::Kind::compressor);
    REQUIRE(squeeze != nullptr);
    MESSAGE(squeeze->sentence);

    // And nothing the rules propose is out of bounds or cites a wrong number.
    const auto refused = check(brief, proposal);
    for (const auto& refusal : refused)
        MESSAGE(refusal.why);
    CHECK(refused.empty());
}

TEST_CASE(
    "without a reference a fader moves only beyond 6 dB from its role's place in this mix, to that edge")
{
    Session session;
    // The hats 20 dB under where this session has them: 16 dB under their place once the mix is read.
    session.measures[session.hats.toString()] =
        measure(-40.0, 10.0, {-70, -65, -70, -70, -65, -60, -52, -48, -45, -50}, 0.98);
    const auto brief = session.brief();
    const auto proposal = baseMix(brief);

    std::vector<const Change*> faders;
    for (const auto& change : proposal.changes)
        if (change.kind == Change::Kind::volume)
            faders.push_back(&change);
    REQUIRE(faders.size() == 1);
    CHECK(faders.front()->track == session.hats);
    CHECK(faders.front()->value == doctest::Approx(Bounds::volumeUpDb)); // 10 dB asked, the bound holds it
    MESSAGE(faders.front()->sentence);
    CHECK(faders.front()->sentence.find("pour des charleys") != std::string::npos);
    CHECK(check(brief, proposal).empty());

    // The axes still move what the person asks, inside the tolerance too.
    Axes punchy;
    punchy.punch = 1.0;
    const auto pushed = baseMix(session.brief(punchy));
    CHECK(find(pushed, session.kick, Change::Kind::volume) != nullptr);
}

TEST_CASE("a kick and a bass are judged by the kick's margin, through the faders, never by their overlap")
{
    Session session;
    const auto before = session.brief();
    REQUIRE_FALSE(before.overlaps.empty());
    const auto kickWithBass = [&session](const Brief& brief)
    {
        for (const auto& overlap : brief.overlaps)
        {
            const auto first = brief.strips[overlap.first].track;
            const auto second = brief.strips[overlap.second].track;
            if ((first == session.kick && second == session.bass) ||
                (first == session.bass && second == session.kick))
                return true;
        }
        return false;
    };
    CHECK_FALSE(kickWithBass(before));
    REQUIRE(before.margins.size() == 1);
    CHECK(before.margins.front().band == 1);
    CHECK(before.margins.front().marginDb == doctest::Approx(1.0));

    // In what the model reads, and citable: an overlap of the two is not.
    const auto json = json::write(before.toValue());
    CHECK(json.find("\"kickMargins\"") != std::string::npos);
    Change cited{session.bass, Change::Kind::volume, -1.0, {}, {}, {}};
    cited.sentence = "le kick passe la basse de 1 dB ; recouvrement 100 %";
    cited.evidence = {{"margin.1." + session.kick.toString(), 1.0}};
    Proposal fair;
    fair.changes.push_back(cited);
    CHECK(check(before, fair).empty());
    cited.evidence = {{"overlap.1." + session.kick.toString(), 100.0}};
    Proposal stale;
    stale.changes.push_back(cited);
    CHECK(check(before, stale).size() == 1);

    // The bass faded 12 dB down: the kick stands 13 dB over it, no carving.
    REQUIRE(session.state.setTrackVolume(session.bass, -12.0).ok());
    const auto brief = session.brief();
    REQUIRE(brief.margins.size() == 1);
    CHECK(brief.margins.front().marginDb == doctest::Approx(13.0));
    CHECK(find(baseMix(brief), session.bass, Change::Kind::equaliser) == nullptr);
    CHECK(find(baseMix(brief), session.bass, Change::Kind::sidechain) == nullptr);
}

TEST_CASE("the guards refuse what is out of bounds, and a sentence that cites a false number")
{
    Session session;
    const auto brief = session.brief();
    const auto lufs = std::round(brief.find(session.bass)->measure.integratedLufs * 10.0) / 10.0;
    const auto cite = [&](TrackId track, Change change, double value, const std::string& measureName)
    {
        change.track = track;
        change.evidence = {{measureName, value}};
        change.sentence = "mesuré " + std::to_string(static_cast<int>(value));
        return change;
    };

    Proposal proposal;
    proposal.changes.push_back(
        cite(session.bass, Change{{}, Change::Kind::volume, 10.0, {}, {}, {}}, lufs, "lufs"));
    proposal.changes.push_back(
        cite(session.kick, Change{{}, Change::Kind::pan, 0.9, {}, {}, {}}, -14.0, "lufs"));
    proposal.changes.push_back(
        cite(session.bass,
             Change{{}, Change::Kind::equaliser, 0.0, {{std::string{internal::mid1Gain}, -9.0}}, {}, {}},
             -12.0,
             "lufs"));
    proposal.changes.push_back(
        cite(session.voice,
             Change{{},
                    Change::Kind::compressor,
                    0.0,
                    {{std::string{internal::ratio}, 10.0}, {std::string{internal::threshold}, -30.0}},
                    {},
                    {}},
             -17.0,
             "lufs"));
    proposal.changes.push_back(cite(
        session.voice,
        Change{{}, Change::Kind::equaliser, 0.0, {{std::string{internal::highPassFrequency}, 500.0}}, {}, {}},
        -17.0,
        "lufs"));
    proposal.changes.push_back(
        cite(session.hats, Change{{}, Change::Kind::volume, -3.0, {}, {}, {}}, -35.0, "lufs"));

    const auto refused = check(brief, proposal);
    std::set<std::size_t> which;
    for (const auto& refusal : refused)
    {
        MESSAGE(refusal.why);
        which.insert(refusal.change);
    }
    CHECK(which == std::set<std::size_t>{0, 1, 2, 3, 4, 5});

    // Muted by the person: untouched.
    REQUIRE(session.state.setTrackMuted(session.chords, true).ok());
    Proposal muted;
    muted.changes.push_back(
        cite(session.chords, Change{{}, Change::Kind::volume, -2.0, {}, {}, {}}, -18.0, "lufs"));
    CHECK(check(session.brief(), muted).size() == 1);
    CHECK(without(proposal, refused).changes.empty());
}

TEST_CASE("an overlap is cited as the brief gives it, in whole percents, and nothing else passes")
{
    Session session;
    // Silent for two hops of a hundred, then 20 dB under every third hop: there it masks nothing, and over
    // 98 hops played together the shares are not whole percents (65 of 98, 66.33 %).
    auto& voice = session.measures[session.voice.toString()];
    for (std::size_t hop = 0; hop < 2; ++hop)
        voice.hopActive[hop] = false;
    for (std::size_t hop = 2; hop < voice.hopBands.size(); hop += 3)
        for (auto& level : voice.hopBands[hop])
            level -= 20.0F;
    const auto brief = session.brief();
    REQUIRE(!brief.overlaps.empty());
    // An overlap whose share is not whole: the brief rounds it, the measure does not.
    const auto at = std::find_if(brief.overlaps.begin(),
                                 brief.overlaps.end(),
                                 [](const Overlap& candidate)
                                 {
                                     const auto percent = candidate.share * 100.0;
                                     return std::abs(percent - std::round(percent)) > 0.15;
                                 });
    REQUIRE(at != brief.overlaps.end());
    const auto index = static_cast<std::size_t>(at - brief.overlaps.begin());
    REQUIRE(index < 12); // the brief sends the first twelve
    const auto& overlap = *at;
    const auto& self = brief.strips[overlap.first];
    const auto& other = brief.strips[overlap.second];
    const auto value = brief.toValue(); // held: `find` points into it
    const auto* sent = value.find("masking");
    REQUIRE(sent != nullptr);
    const auto given = (*sent->asArray())[index].doubleAt("share").value();

    const auto citing = [&](double value)
    {
        Proposal proposal;
        Change change{self.track, Change::Kind::volume, self.volumeDb - 1.0, {}, {}, {}};
        change.evidence = {{"overlap." + std::to_string(overlap.band) + "." + other.track.toString(), value}};
        change.sentence = "ils se recouvrent " + std::to_string(static_cast<int>(value)) + " % du temps";
        proposal.changes.push_back(std::move(change));
        return check(brief, proposal);
    };
    CHECK(citing(given).empty());
    CHECK(citing(given + 1.0).size() == 1);
}

TEST_CASE("compile: existing verbs, the user's plugins left alone, one equaliser per strip however often")
{
    Harness harness;
    Session session;
    auto& state = harness.state;
    for (const auto& track : session.state.tracks())
        REQUIRE(state.addTrack(track).ok());

    PluginInstance hosted{};
    hosted.id = PluginId::generate();
    hosted.ref = PluginRef{std::string{PluginRef::vst3Format}, "uid", "Saturateur"};
    REQUIRE(harness.bus.execute(std::make_unique<InsertPlugin>(session.bass, hosted, 0)).ok());

    const auto before = json::write(state.toValue());
    const auto proposal =
        baseMix(briefOf(state, session.measures, Session{}.brief().master, Axes{}, Target{}));
    auto commands = compile(state, proposal, ids(), inserts());
    REQUIRE_FALSE(commands.empty());
    for (const auto& command : commands)
    {
        const auto type = std::string{command->type()};
        CHECK((type == "track.set_volume" || type == "track.set_pan" || type == "plugin.insert" ||
               type == "plugin.set_parameter" || type == "bus.add" || type == "track.set_output" ||
               type == "track.set_send"));
    }
    GroupOptions group{};
    group.label = "Mixer";
    REQUIRE(harness.bus.executeGroup(std::move(commands), group).ok());

    // The bass's insert ends on the compressor that listens to the kick, and the brief reads it back.
    {
        const auto* ducked = state.findStrip(state.findTrack(session.bass)->output);
        REQUIRE(ducked != nullptr);
        REQUIRE_FALSE(ducked->plugins.empty());
        CHECK(ducked->plugins.back().ref.identifier == internal::compressor);
        CHECK(ducked->plugins.back().sidechain == std::optional<TrackId>{session.kick});
        const auto after = briefOf(state, session.measures, Session{}.brief().master, Axes{}, Target{});
        CHECK(after.find(session.bass)->sidechain == session.kick);
    }

    // The bass went to the master: its equaliser is on an insert of its own;
    // its own plugin stays where it was, alone.
    const auto* bass = state.findTrack(session.bass);
    REQUIRE(bass->plugins.size() == 1);
    CHECK(bass->plugins.front().id == hosted.id);
    REQUIRE(state.isBus(bass->output));
    const auto* insert = state.findStrip(bass->output);
    REQUIRE_FALSE(insert->plugins.empty());
    CHECK(insert->plugins.back().ref.format == PluginRef::internalFormat);

    // Mixed again on the state it left: nothing is stacked, no insert added.
    const auto mixedAgain = compile(state, proposal, ids(), inserts());
    for (const auto& command : mixedAgain)
    {
        CHECK(std::string{command->type()} != "plugin.insert");
        CHECK(std::string{command->type()} != "bus.add");
    }
    // The bass ducks under the kick: one compressor that listens, never two.
    const auto listening =
        std::count_if(insert->plugins.begin(),
                      insert->plugins.end(),
                      [](const PluginInstance& plugin) { return plugin.sidechain.has_value(); });
    CHECK(listening == 1);

    // One Ctrl+Z: the project before, to the byte.
    REQUIRE(harness.bus.undo().ok());
    CHECK(json::write(state.toValue()) == before);
}

TEST_CASE("the axes move the decision without a new measure")
{
    Session session;
    const auto neutral = baseMix(session.brief());
    const auto front = baseMix(session.brief(Axes{0.0, -1.0, 0.0}));
    const auto back = baseMix(session.brief(Axes{0.0, 1.0, 0.0}));
    const auto voiceLevel = [&session](const Proposal& proposal)
    {
        const auto* change = find(proposal, session.voice, Change::Kind::volume);
        return change != nullptr ? change->value : 0.0;
    };
    CHECK(voiceLevel(front) > voiceLevel(neutral));
    CHECK(voiceLevel(back) < voiceLevel(neutral));

    const auto punchy = baseMix(session.brief(Axes{1.0, 0.0, 0.0}));
    const auto clean = baseMix(session.brief(Axes{-1.0, 0.0, 0.0}));
    const auto* hard = find(punchy, session.voice, Change::Kind::compressor);
    const auto* soft = find(clean, session.voice, Change::Kind::compressor);
    REQUIRE(hard != nullptr);
    if (soft != nullptr)
        CHECK(hard->parameters.at(std::string{internal::ratio}) >
              soft->parameters.at(std::string{internal::ratio}));

    const auto wide = baseMix(session.brief(Axes{0.0, 0.0, 1.0}));
    const auto tight = baseMix(session.brief(Axes{0.0, 0.0, -1.0}));
    CHECK(std::abs(find(wide, session.hats, Change::Kind::pan)->value) >
          std::abs(find(tight, session.hats, Change::Kind::pan)->value));
}

TEST_CASE("a reference becomes a target, and the axes lean towards it")
{
    Session session;
    const auto master = session.brief().master;
    auto reference = master;
    reference.crestDb = master.crestDb - 4.0;     // denser
    reference.sideShare = master.sideShare + 0.1; // wider
    const auto target = targetOf(reference, "reference.wav");
    CHECK(target.source == "reference.wav");
    const auto none = towards(target, master, Axes{}, 0.0);
    CHECK(none.punch == 0.0);
    const auto all = towards(target, master, Axes{}, 1.0);
    CHECK(all.punch > 0.5);
    CHECK(all.width > 0.5);
}

// The rules moved the kick, bass and hats faders
// towards a reference's colour whatever the direction's amount.
TEST_CASE("a reference at amount zero moves nothing in the rules, at one it moves the faders")
{
    Session session;
    const auto master = session.brief().master;
    auto reference = master;
    reference.bandsDb = {-20, -6, -10, -25, -28, -26, -22, -26, -18, -22}; // more low end, more top
    auto target = targetOf(reference, "reference.wav");

    const auto rules = [&](double amount)
    {
        target.amount = amount;
        return baseMix(briefOf(session.state, session.measures, master, Axes{}, target));
    };
    const auto none = baseMix(session.brief());
    const auto zero = rules(0.0);
    const auto all = rules(1.0);

    CHECK(json::write(zero.toValue()) == json::write(none.toValue()));
    const auto fader = [](const Proposal& proposal, TrackId track)
    {
        const auto* change = find(proposal, track, Change::Kind::volume);
        return change != nullptr ? change->value : 0.0;
    };
    CHECK(fader(all, session.kick) > fader(none, session.kick));
    CHECK(fader(all, session.hats) > fader(none, session.hats));
}

TEST_CASE("a reference read in stems moves each stem of the mix towards its balance, cited and checked")
{
    Session session;
    const auto plain = session.brief();
    const auto now = plain.balance();
    REQUIRE(now.count("drums") == 1);
    REQUIRE(now.count("vocals") == 1);

    // The reference has the voice 8 dB further up against the rest than this mix has it. Read over the whole,
    // every stem of the aim moves: the voice up, the drums down, 8 dB apart, the two drums by the same fader.
    Target target;
    target.balanceDb = now;
    target.balanceDb["vocals"] += 8.0;
    target.amount = 1.0;
    const auto brief = briefOf(session.state, session.measures, plain.master, Axes{}, target);
    const auto proposal = baseMix(brief);
    const auto fader = [](const Proposal& made, TrackId track)
    {
        const auto* change = find(made, track, Change::Kind::volume);
        return change != nullptr ? change->value : 0.0;
    };

    const auto* voice = find(proposal, session.voice, Change::Kind::volume);
    REQUIRE(voice != nullptr);
    CHECK(fader(proposal, session.voice) - fader(proposal, session.kick) ==
          doctest::Approx(8.0).epsilon(0.05));
    CHECK(fader(proposal, session.kick) < -1.0);
    CHECK(fader(proposal, session.kick) == doctest::Approx(fader(proposal, session.hats)));
    CHECK(voice->sentence.find("la référence l'a à") != std::string::npos);
    // The axes still move what the person asks, on top of the aim.
    Axes clean;
    clean.punch = -1.0;
    const auto pushed = baseMix(briefOf(session.state, session.measures, plain.master, clean, target));
    CHECK(fader(pushed, session.kick) - fader(proposal, session.kick) == doctest::Approx(-1.5).epsilon(0.05));
    // And the reference's tilt, which its stems do not carry: 2 dB less low end lowers the kick by 2 more
    // (down: up, the kick already lowered would land under the 1 dB where no fader is written).
    auto tilted = target;
    tilted.tilt = tiltOf(plain.master);
    (*tilted.tilt)[1] -= 2.0;
    (*tilted.tilt)[2] -= 2.0;
    const auto lighter = baseMix(briefOf(session.state, session.measures, plain.master, Axes{}, tilted));
    CHECK(fader(lighter, session.kick) - fader(proposal, session.kick) ==
          doctest::Approx(-2.0).epsilon(0.05));
    CHECK(fader(lighter, session.hats) == doctest::Approx(fader(proposal, session.hats)));
    // The sentence says who asks for what the balance does not: the axes, the tilt.
    const auto said = [](const Proposal& made, TrackId track)
    {
        const auto* change = find(made, track, Change::Kind::volume);
        return change != nullptr ? change->sentence : std::string{};
    };
    MESSAGE(said(lighter, session.kick));
    CHECK(said(pushed, session.kick).find(", et tes axes en demandent 1,5 dB de moins :") !=
          std::string::npos);
    CHECK(said(lighter, session.kick).find(", et la pente de la référence en demande 2,0 dB de moins :") !=
          std::string::npos);
    CHECK(said(proposal, session.kick).find(", et ") == std::string::npos);
    // Every sentence cites a measure that exists, with its number.
    CHECK(check(brief, proposal).empty());
    // The model reads both: where the mix stands, where the reference stands, and may cite them.
    const auto read = brief.toValue();
    CHECK(read.find("balance") != nullptr);
    CHECK(read.find("target")->find("balance") != nullptr);
    Proposal cited;
    Change citing{session.voice, Change::Kind::volume, 2.0, {}, {}, {}};
    const auto mine = std::round(brief.balance().at("vocals") * 10.0) / 10.0;
    const auto theirs = std::round(brief.target.balanceDb.at("vocals") * 10.0) / 10.0;
    citing.evidence = {{"balance.vocals", mine}, {"target.balance.vocals", theirs}};
    citing.sentence =
        "la voix est à " + written(mine) + " dB du tout, la référence l'a à " + written(theirs) + " dB";
    cited.changes.push_back(citing);
    CHECK(check(brief, cited).empty());

    // A stem the mix does not play is left out of the aim, the others read over what remains.
    REQUIRE(session.state.setTrackMuted(session.voice, true).ok());
    Target four;
    four.balanceDb = {{"drums", -5.0}, {"bass", -9.0}, {"vocals", -4.0}, {"other", -8.0}};
    const auto without = briefOf(session.state, session.measures, plain.master, Axes{}, four);
    CHECK(without.target.balanceDb.count("vocals") == 0);
    double power = 0.0;
    for (const auto& [stem, level] : without.target.balanceDb)
        power += std::pow(10.0, level / 10.0);
    CHECK(power == doctest::Approx(1.0).epsilon(0.001));
}

TEST_CASE("the master is trimmed under -1 dBTP, and only when it is over")
{
    ProjectState state;
    CHECK_FALSE(masterTrim(state, -1.5).has_value());
    const auto trim = masterTrim(state, 0.4);
    REQUIRE(trim.has_value());
    CHECK(*trim == doctest::Approx(-1.6));
}

TEST_CASE("a proposal survives its text, the way a model would send it")
{
    Session session;
    const auto proposal = baseMix(session.brief());
    const auto text = json::write(proposal.toValue());
    auto read = Proposal::fromValue(json::read(text).value());
    REQUIRE(read.ok());
    CHECK(json::write(read.value().toValue()) == text);
    CHECK(check(session.brief(), read.value()).empty());
}

TEST_CASE("a high-pass takes a useless low end only: never a part of the sound, nor what weighs nothing")
{
    Session session;
    // Chords whose 63 Hz is heard, 13 dB under their loudest octave, and as loud as the master there.
    const auto heavy = TrackId::generate();
    session.add(heavy, "Accords forts", -10.0, 8.0, {-50, -25, -20, -15, -12, -13, -14, -20, -30, -40});
    // The same shape 14 dB lower: its 63 Hz is 25 dB under the master's, it weighs nothing.
    const auto light = TrackId::generate();
    session.add(light, "Accords doux", -24.0, 8.0, {-64, -39, -34, -29, -26, -27, -28, -34, -44, -54});
    // Chords that live in their low end: 63 Hz is their sound.
    const auto low = TrackId::generate();
    session.add(low, "Accords graves", -10.0, 8.0, {-50, -14, -12, -15, -18, -20, -24, -30, -40, -50});

    const auto brief = session.brief();
    for (const auto id : {heavy, light, low})
        REQUIRE(brief.find(id)->role.role == MixRole::chords);
    const auto proposal = baseMix(brief);
    const auto cut = [&proposal](TrackId track)
    {
        const auto* change = find(proposal, track, Change::Kind::equaliser);
        return change != nullptr && change->parameters.contains(std::string{internal::highPassFrequency});
    };
    CHECK(cut(heavy));
    CHECK_FALSE(cut(light));
    CHECK_FALSE(cut(low));
    CHECK(check(brief, proposal).empty());

    // The guards hold a model to the same: its high-pass on the low chords is refused.
    Proposal asked;
    Change change{
        low, Change::Kind::equaliser, 0.0, {{std::string{internal::highPassFrequency}, 150.0}}, {}, {}};
    change.evidence = {{"bands.1", -14.0}};
    change.sentence = "mesuré -14";
    asked.changes.push_back(change);
    CHECK(check(brief, asked).size() == 1);
    asked.changes.front().track = heavy;
    asked.changes.front().evidence = {{"bands.1", -25.0}};
    asked.changes.front().sentence = "mesuré -25";
    CHECK(check(brief, asked).empty());
}

TEST_CASE("the colour of a strip moves on a measured masking only: a band without one is refused")
{
    Session session;
    const auto brief = session.brief();
    const auto proposal = baseMix(brief);
    const auto* carved = find(proposal, session.chords, Change::Kind::equaliser);
    REQUIRE(carved != nullptr);
    CHECK(check(brief, proposal).empty());

    // The same band, justified by the strip's level alone: a shape with no target.
    Proposal asked;
    asked.changes.push_back(*carved);
    asked.changes.front().evidence = {{"lufs", -18.0}};
    asked.changes.front().sentence = "mesuré -18";
    const auto refused = check(brief, asked);
    REQUIRE(refused.size() == 1);
    CHECK(refused.front().why.find("couleur") != std::string::npos);
}

TEST_CASE("the guards hold a sidechain to a bass under a measured kick, on its margin, 6 dB at most")
{
    Session session;
    const auto brief = session.brief();
    const auto proposal = baseMix(brief);
    const auto* duck = find(proposal, session.bass, Change::Kind::sidechain);
    REQUIRE(duck != nullptr);
    const auto refusals = [&brief](Change change)
    {
        Proposal asked;
        asked.changes.push_back(std::move(change));
        return check(brief, asked).size();
    };
    CHECK(refusals(*duck) == 0);

    auto onHats = *duck;
    onHats.track = session.hats;
    CHECK(refusals(onHats) >= 1);

    auto toChords = *duck;
    toChords.source = session.chords;
    CHECK(refusals(toChords) >= 1);

    auto deep = *duck;
    deep.parameters[std::string{internal::threshold}] = -30.0; // (2 + 30) x 0.75: 24 dB at every hit
    CHECK(refusals(deep) == 1);

    auto slow = *duck;
    slow.parameters[std::string{internal::release}] = 300.0;
    CHECK(refusals(slow) == 1);

    // The compressor hears the kick through the fader the same proposal gives it: 5 dB more of kick
    // are 3.75 dB more of duck, 8.75 in all.
    Change louder{session.kick, Change::Kind::volume, 5.0, {}, {}, {}};
    louder.sentence = "Kick joue à -14,0 LUFS : fader monté de 5,0 dB.";
    louder.evidence = {{"lufs", -14.0}};
    Proposal alone;
    alone.changes.push_back(louder);
    auto both = alone;
    both.changes.push_back(*duck);
    CHECK(check(brief, both).size() == check(brief, alone).size() + 1);

    // The rules set the threshold on the fader they give the kick: the same duck, the guards agree.
    Axes punchy;
    punchy.punch = 1.0;
    const auto pushedBrief = session.brief(punchy);
    const auto pushed = baseMix(pushedBrief);
    const auto* raised = find(pushed, session.kick, Change::Kind::volume);
    const auto* followed = find(pushed, session.bass, Change::Kind::sidechain);
    REQUIRE(raised != nullptr);
    REQUIRE(followed != nullptr);
    CHECK(raised->value != doctest::Approx(0.0));
    CHECK(followed->parameters.at(std::string{internal::threshold}) ==
          doctest::Approx(duck->parameters.at(std::string{internal::threshold}) + raised->value));
    CHECK(check(pushedBrief, pushed).empty());

    // A kick out of reach (30 dB under the bass on its hits): neither a duck nor a dip, the bass is left.
    Session buried;
    buried.measures[buried.kick.toString()] =
        measure(-45.0, 16.0, {-61, -43, -51, -61, -71, -76, -81, -86, -91, -101});
    const auto buriedBrief = buried.brief();
    REQUIRE(buriedBrief.margins.size() == 1);
    CHECK(buriedBrief.margins.front().marginDb == doctest::Approx(-30.0));
    const auto left = baseMix(buriedBrief);
    CHECK(find(left, buried.bass, Change::Kind::sidechain) == nullptr);
    CHECK(find(left, buried.bass, Change::Kind::equaliser) == nullptr);

    auto unfounded = *duck;
    unfounded.evidence = {{"lufs", -12.0}};
    unfounded.sentence = "mesuré -12";
    CHECK(refusals(unfounded) == 1);

    // Its text, the way a model sends it, names the kick.
    const auto text = json::write(duck->toValue());
    CHECK(text.find("\"sourceId\":\"" + session.kick.toString() + "\"") != std::string::npos);
    auto read = Change::fromValue(json::read(text).value());
    REQUIRE(read.ok());
    CHECK(read.value().source == session.kick);
}

TEST_CASE("the master is pushed to a released track's loudness, as far as its peaks allow and no further")
{
    ProjectState state;
    const auto master = [](double lufs, double truePeak)
    {
        auto out = measure(lufs, 10.0, {-30, -14, -18, -25, -28, -26, -22, -26, -28, -35});
        out.truePeakDb = truePeak;
        return out;
    };

    // -14 LUFS, peaks at -3 dBTP: 3 dB reach -11 and cost the peaks 1 dB.
    const auto reached = masteringOf(state, master(-14.0, -3.0), std::nullopt);
    REQUIRE(reached.has_value());
    CHECK(reached->targetLufs == genreLoudnessLufs);
    CHECK(reached->gainDb == doctest::Approx(3.0));
    CHECK_FALSE(reached->held);

    // -17 LUFS, peaks at -1 dBTP: 6 dB are wanted, 4 are all the peaks may lose. Stopped there, and said.
    const auto held = masteringOf(state, master(-17.0, -1.0), std::nullopt);
    REQUIRE(held.has_value());
    CHECK(held->gainDb == doctest::Approx(Bounds::masterMaxReductionDb));
    CHECK(held->held);
    const auto sentence = masteringSentence(*held, -17.0, -13.4, false);
    MESSAGE(sentence);
    CHECK(sentence.find("-17,0 LUFS") != std::string::npos);
    CHECK(sentence.find("-13,4 LUFS") != std::string::npos);
    CHECK(sentence.find("je m'arrête là") != std::string::npos);

    // A reference decides the loudness, inside what a released track is.
    CHECK(masteringOf(state, master(-14.0, -6.0), -9.0)->targetLufs == -9.0);
    CHECK(masteringOf(state, master(-14.0, -6.0), -3.0)->targetLufs == -8.0);
    CHECK(masteringSentence(*reached, -14.0, -11.2, true).find("ta référence") != std::string::npos);

    // Loud enough already, or within half a dB: nothing, and never a turn down.
    CHECK_FALSE(masteringOf(state, master(-10.0, -1.0), std::nullopt).has_value());
    CHECK_FALSE(masteringOf(state, master(-11.3, -6.0), std::nullopt).has_value());

    // The master's fader off 0 dB: the limiter, before it, would not get what the rendered file has.
    REQUIRE(state.setTrackVolume(ProjectState::masterTrackId(), -3.0).ok());
    CHECK_FALSE(masteringOf(state, master(-17.0, -6.0), std::nullopt).has_value());
    REQUIRE(state.setTrackVolume(ProjectState::masterTrackId(), 0.0).ok());
    CHECK(masteringOf(state, master(-17.0, -6.0), std::nullopt).has_value());

    // A plugin on the master, the person's or a limiter of ours already there: left alone.
    PluginInstance own{};
    own.id = PluginId::generate();
    own.ref = PluginRef{std::string{PluginRef::vst3Format}, "uid", "Limiteur à moi"};
    REQUIRE(state.insertPlugin(ProjectState::masterTrackId(), own, 0).ok());
    CHECK_FALSE(masteringOf(state, master(-17.0, -6.0), std::nullopt).has_value());
}

TEST_CASE("a dry voice in the middle is sent to the reverb and the echo of the DAW, a wide one is left alone")
{
    Session session;
    Harness harness;
    auto& state = harness.state;
    for (const auto& track : session.state.tracks())
        REQUIRE(state.addTrack(track).ok());
    // The voice of the session is mono: nothing in its side. A second one carries its own space.
    const auto wide = TrackId::generate();
    session.add(wide, "Voix large", -17.0, 12.0, {-90, -80, -45, -32, -28, -25, -22, -28, -38, -50});
    session.measures[wide.toString()].sideShare = 0.3;
    Track wideTrack{};
    wideTrack.id = wide;
    wideTrack.name = "Voix large";
    REQUIRE(state.addTrack(wideTrack).ok());

    const auto master = Session{}.brief().master;
    const auto brief = briefOf(state, session.measures, master, Axes{}, Target{});
    const auto proposal = baseMix(brief);
    const auto* sent = find(proposal, session.voice, Change::Kind::send);
    REQUIRE(sent != nullptr);
    MESSAGE(sent->sentence);
    CHECK(sent->parameters.at("reverb") == -18.0);
    CHECK(sent->parameters.at("echo") == -22.0);
    CHECK(find(proposal, wide, Change::Kind::send) == nullptr);
    CHECK(find(proposal, session.kick, Change::Kind::send) == nullptr);
    CHECK(check(brief, proposal).empty());

    // The guards: never the low end, never louder than -10 dB, never elsewhere.
    const auto refusals = [&brief](Change change)
    {
        Proposal asked;
        asked.changes.push_back(std::move(change));
        return check(brief, asked).size();
    };
    auto onBass = *sent;
    onBass.track = session.bass;
    onBass.evidence = {{"side", 0.0}};
    onBass.sentence = "mesuré 0";
    CHECK(refusals(onBass) >= 1);
    auto loud = *sent;
    loud.parameters["reverb"] = -6.0;
    CHECK(refusals(loud) == 1);
    auto elsewhere = *sent;
    elsewhere.parameters = {{"chorus", -18.0}};
    CHECK(refusals(elsewhere) == 1);

    // Kept: one bus for the reverb, one for the echo at three quarters of a beat (120 BPM: 375 ms),
    // the voice sent to both; again on what it left, nothing more; one Ctrl+Z, the project before.
    const auto before = json::write(state.toValue());
    Proposal only;
    only.changes.push_back(*sent);
    auto commands = compile(state, only, ids(), inserts());
    REQUIRE(commands.size() == 6);
    GroupOptions group{};
    group.label = "Mixer";
    REQUIRE(harness.bus.executeGroup(std::move(commands), group).ok());
    const auto* voice = state.findTrack(session.voice);
    REQUIRE(voice->sends.size() == 2);
    int reverbs = 0;
    int echoes = 0;
    for (const auto& send : voice->sends)
    {
        const auto* bus = state.findStrip(send.bus);
        REQUIRE(bus != nullptr);
        REQUIRE(bus->plugins.size() == 1);
        if (bus->plugins.front().ref.identifier == internal::reverb)
        {
            ++reverbs;
            CHECK(send.levelDb == -18.0);
        }
        if (bus->plugins.front().ref.identifier == internal::delay)
        {
            ++echoes;
            CHECK(send.levelDb == -22.0);
            CHECK(internalValue(bus->plugins.front(), internal::delayTime) == 375.0);
        }
    }
    CHECK(reverbs == 1);
    CHECK(echoes == 1);
    const auto after = briefOf(state, session.measures, master, Axes{}, Target{});
    CHECK(after.find(session.voice)->toReverb);
    CHECK(after.find(session.voice)->toEcho);
    CHECK(find(baseMix(after), session.voice, Change::Kind::send) == nullptr);
    for (const auto& command : compile(state, only, ids(), inserts()))
        CHECK(std::string{command->type()} != "bus.add");
    REQUIRE(harness.bus.undo().ok());
    CHECK(json::write(state.toValue()) == before);
}
