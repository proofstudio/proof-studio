// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "TestSupport.h"
#include "daw/domain/commands/MixCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/serialization/Json.h"

#include <memory>

#include <doctest/doctest.h>

using namespace daw::domain;
using daw::testing::Harness;

TEST_CASE("a track is created by a command, so a journal can bring it back")
{
    Harness harness;
    const auto trackId = TrackId::generate();

    REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(trackId, "Basse", -3.0)).ok());

    const auto* track = harness.state.findTrack(trackId);
    REQUIRE(track != nullptr);
    CHECK(track->name == "Basse");
    CHECK(track->volumeDb == doctest::Approx(-3.0));

    REQUIRE(harness.bus.undo().ok());
    CHECK(harness.state.findTrack(trackId) == nullptr);

    REQUIRE(harness.bus.redo().ok());
    REQUIRE(harness.state.findTrack(trackId) != nullptr);
}

TEST_CASE("the same track identifier cannot be added twice")
{
    Harness harness;
    const auto trackId = TrackId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(trackId, "Basse")).ok());

    auto again = harness.bus.execute(std::make_unique<AddTrack>(trackId, "Basse"));
    REQUIRE(!again.ok());
    CHECK(again.error().code == ErrorCode::conflict);
    CHECK(harness.bus.undoDepth() == 1);
}

TEST_CASE("undoing a removal puts the track back with its content and its place")
{
    Harness harness;
    const auto first = TrackId::generate();
    const auto second = TrackId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(first, "Batterie")).ok());
    REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(second, "Basse")).ok());

    // Content the command itself knows nothing about.
    const auto clipId = ClipId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<CreateMidiClip>(first, clipId, 0.0, 4.0)).ok());
    REQUIRE(harness.bus.execute(Harness::addNote(clipId, NoteId::generate(), 48)).ok());

    const auto before = json::write(harness.state.toValue());

    REQUIRE(harness.bus.execute(std::make_unique<RemoveTrack>(first)).ok());
    CHECK(harness.state.findTrack(first) == nullptr);
    CHECK(harness.state.findClip(clipId) == nullptr);

    REQUIRE(harness.bus.undo().ok());
    CHECK(json::write(harness.state.toValue()) == before);

    auto index = harness.state.trackIndex(first);
    REQUIRE(index.ok());
    CHECK(index.value() == 1); // behind the track the harness starts with
}

TEST_CASE("removing a track that is not there is an error, not a silent no-op")
{
    Harness harness;
    auto removed = harness.bus.execute(std::make_unique<RemoveTrack>(TrackId::generate()));
    REQUIRE(!removed.ok());
    CHECK(removed.error().code == ErrorCode::notFound);
    CHECK(harness.bus.undoDepth() == 0);
}

TEST_CASE("a journal of track commands replays into the same project")
{
    Harness source;
    const auto trackId = TrackId::generate();
    REQUIRE(source.bus.execute(std::make_unique<AddTrack>(trackId, "Voix", -1.5)).ok());
    const auto clipId = ClipId::generate();
    REQUIRE(source.bus.execute(std::make_unique<CreateMidiClip>(trackId, clipId, 0.0, 4.0)).ok());
    REQUIRE(source.bus.execute(Harness::addNote(clipId, NoteId::generate(), 72)).ok());

    ProjectState replayedState;
    const auto registry = CommandRegistry::withBuiltinCommands();
    CommandBus replayed{replayedState, registry};

    // Nothing is seeded by hand: the track exists because a command created it.
    for (const auto& envelope : source.bus.journal())
        REQUIRE(replayed.executeSerialized(envelope).ok());

    REQUIRE(replayedState.findTrack(trackId) != nullptr);
    REQUIRE(replayed.canUndo());
    REQUIRE(replayed.undo().ok());
    CHECK(replayedState.findClip(clipId)->notes.empty());
}

TEST_CASE("muting a track is undoable and says nothing about its volume")
{
    Harness harness;
    const auto trackId = TrackId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(trackId, "Nappe", -6.0)).ok());
    REQUIRE(harness.state.findTrack(trackId)->muted == false);

    REQUIRE(harness.bus.execute(std::make_unique<SetTrackMuted>(trackId, true)).ok());
    CHECK(harness.state.findTrack(trackId)->muted);
    CHECK(harness.state.findTrack(trackId)->volumeDb == doctest::Approx(-6.0));

    REQUIRE(harness.bus.undo().ok());
    CHECK(harness.state.findTrack(trackId)->muted == false);
    CHECK(harness.state.findTrack(trackId)->volumeDb == doctest::Approx(-6.0));

    REQUIRE(harness.bus.redo().ok());
    CHECK(harness.state.findTrack(trackId)->muted);
}

TEST_CASE("mute is a switch, so two of them are two history entries")
{
    Harness harness;
    const auto trackId = TrackId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(trackId, "Drums")).ok());

    const auto gesture = harness.bus.beginGesture("mute");
    ExecuteOptions options{};
    options.gesture = gesture;

    REQUIRE(harness.bus.execute(std::make_unique<SetTrackMuted>(trackId, true), options).ok());
    REQUIRE(harness.bus.execute(std::make_unique<SetTrackMuted>(trackId, false), options).ok());
    REQUIRE(harness.bus.endGesture(gesture).ok());

    // One entry for the track, one per switch: a gesture does not merge them.
    CHECK(harness.bus.undoDepth() == 3);
}

TEST_CASE("muting a track that does not exist changes nothing")
{
    Harness harness;
    auto muted = harness.bus.execute(std::make_unique<SetTrackMuted>(TrackId::generate(), true));
    REQUIRE(!muted.ok());
    CHECK(muted.error().code == ErrorCode::notFound);
    CHECK(harness.bus.undoDepth() == 0);
}

TEST_CASE("a project written before mute existed reads as not muted")
{
    // The exact shape of a v1 track: no "muted" key at all.
    const auto text = std::string{R"({"tempo":120.0,"tracks":[{"id":")"} + TrackId::generate().toString() +
                      R"(","name":"Voix","volumeDb":-1.5,"clips":[],"plugins":[]}]})";

    auto parsed = json::read(text);
    REQUIRE(parsed.ok());

    auto state = ProjectState::fromValue(parsed.value());
    REQUIRE(state.ok());
    REQUIRE(state.value().tracks().size() == 1);
    CHECK(state.value().tracks().front().muted == false);
}

TEST_CASE("mute survives a round trip through the journal")
{
    Harness source;
    const auto trackId = TrackId::generate();
    REQUIRE(source.bus.execute(std::make_unique<AddTrack>(trackId, "Lead")).ok());
    REQUIRE(source.bus.execute(std::make_unique<SetTrackMuted>(trackId, true)).ok());

    ProjectState replayedState;
    const auto registry = CommandRegistry::withBuiltinCommands();
    CommandBus replayed{replayedState, registry};
    for (const auto& envelope : source.bus.journal())
        REQUIRE(replayed.executeSerialized(envelope).ok());

    // The harness seeds a track directly into its own state, so the two
    // projects are not equal; the replayed track is what this checks.
    REQUIRE(replayedState.findTrack(trackId) != nullptr);
    CHECK(replayedState.findTrack(trackId)->muted);
    CHECK(*replayedState.findTrack(trackId) == *source.state.findTrack(trackId));
}

TEST_CASE("a pan is a position, and it comes back where it was")
{
    Harness harness;

    REQUIRE(harness.bus.execute(std::make_unique<SetTrackPan>(harness.trackId, -0.5)).ok());
    CHECK(harness.state.trackPan(harness.trackId).value() == doctest::Approx(-0.5));

    REQUIRE(harness.bus.undo().ok());
    CHECK(harness.state.trackPan(harness.trackId).value() == doctest::Approx(0.0));
}

TEST_CASE("a pan sweep is one history entry, and volume is not dragged with it")
{
    Harness harness;
    REQUIRE(harness.bus.execute(harness.setVolume(-6.0)).ok());

    const auto before = harness.bus.undoDepth();

    const auto gesture = harness.bus.beginGesture("panoramique");
    for (int frame = 1; frame <= 20; ++frame)
        REQUIRE(
            harness.bus
                .execute(std::make_unique<SetTrackPan>(harness.trackId, static_cast<double>(frame) / 20.0),
                         ExecuteOptions{gesture})
                .ok());
    REQUIRE(harness.bus.endGesture(gesture).ok());

    CHECK(harness.bus.undoDepth() == before + 1);
    CHECK(harness.state.trackPan(harness.trackId).value() == doctest::Approx(1.0));

    // Pan and volume are two commands: undoing the sweep leaves the fader where
    // it was, which is the whole reason they are not one command with two
    // fields.
    REQUIRE(harness.bus.undo().ok());
    CHECK(harness.state.trackPan(harness.trackId).value() == doctest::Approx(0.0));
    CHECK(harness.state.trackVolume(harness.trackId).value() == doctest::Approx(-6.0));

    // And a volume change does not absorb a pan change, nor the other way round.
    const auto mixed = harness.bus.beginGesture("melange");
    REQUIRE(harness.bus.execute(harness.setVolume(-3.0), ExecuteOptions{mixed}).ok());
    REQUIRE(harness.bus.execute(std::make_unique<SetTrackPan>(harness.trackId, 0.25), ExecuteOptions{mixed})
                .ok());
    REQUIRE(harness.bus.endGesture(mixed).ok());
    CHECK(harness.bus.undoDepth() == before + 2);
}

TEST_CASE("a pan outside the field is refused, and leaves no history")
{
    Harness harness;

    CHECK(harness.bus.execute(std::make_unique<SetTrackPan>(harness.trackId, 1.01)).error().code ==
          ErrorCode::invalidArgument);
    CHECK(harness.bus.execute(std::make_unique<SetTrackPan>(harness.trackId, -1.01)).error().code ==
          ErrorCode::invalidArgument);
    CHECK(harness.bus.execute(std::make_unique<SetTrackPan>(TrackId::generate(), 0.5)).error().code ==
          ErrorCode::notFound);

    CHECK(harness.bus.undoDepth() == 0);
    CHECK(harness.state.trackPan(harness.trackId).value() == doctest::Approx(0.0));
}

TEST_CASE("a track written before pan existed reads as centred")
{
    // Exactly what the first versions wrote on disk: no pan key at all.
    const auto legacy = Value::object({{"id", Value{TrackId::generate().toString()}},
                                       {"name", Value{std::string{"Basse"}}},
                                       {"volumeDb", Value{-3.0}}});

    const auto track = Track::fromValue(legacy);
    REQUIRE(track.ok());
    CHECK(track.value().pan == doctest::Approx(0.0));
}

TEST_CASE("a track is renamed, and the old name comes back")
{
    Harness harness;

    REQUIRE(harness.bus.execute(std::make_unique<RenameTrack>(harness.trackId, "Basse")).ok());
    CHECK(harness.state.findTrack(harness.trackId)->name == "Basse");

    REQUIRE(harness.bus.undo().ok());
    CHECK(harness.state.findTrack(harness.trackId)->name == "Piste 1");

    CHECK(harness.bus.execute(std::make_unique<RenameTrack>(TrackId::generate(), "Basse")).error().code ==
          ErrorCode::notFound);
}

TEST_CASE("a track changes place, and undo puts it back at its own index")
{
    Harness harness;
    const auto second = TrackId::generate();
    const auto third = TrackId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(second, "Deux")).ok());
    REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(third, "Trois")).ok());

    REQUIRE(harness.bus.execute(std::make_unique<ReorderTrack>(third, 0)).ok());
    CHECK(harness.state.trackIndex(third).value() == 0);
    CHECK(harness.state.trackIndex(harness.trackId).value() == 1);
    CHECK(harness.state.trackIndex(second).value() == 2);

    REQUIRE(harness.bus.undo().ok());
    CHECK(harness.state.trackIndex(third).value() == 2);
    CHECK(harness.state.trackIndex(harness.trackId).value() == 0);
}

TEST_CASE("an index past the end puts the track last, it does not fail")
{
    Harness harness;
    const auto second = TrackId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(second, "Deux")).ok());

    // A replayed payload must not fail on a project that grew differently,
    // which is the same rule insertPlugin and insertTrack already follow.
    REQUIRE(harness.bus.execute(std::make_unique<ReorderTrack>(harness.trackId, 99)).ok());
    CHECK(harness.state.trackIndex(harness.trackId).value() == 1);

    CHECK(harness.bus.execute(std::make_unique<ReorderTrack>(TrackId::generate(), 0)).error().code ==
          ErrorCode::notFound);
}

TEST_CASE("a row dragged across the list is one history entry")
{
    Harness harness;
    const auto second = TrackId::generate();
    const auto third = TrackId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(second, "Deux")).ok());
    REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(third, "Trois")).ok());

    const auto before = harness.bus.undoDepth();

    // A drag crosses every place on its way, exactly as the mouse does.
    const auto gesture = harness.bus.beginGesture("ordre des pistes");
    for (std::size_t index = 1; index <= 2; ++index)
        REQUIRE(harness.bus
                    .execute(std::make_unique<ReorderTrack>(harness.trackId, index), ExecuteOptions{gesture})
                    .ok());
    REQUIRE(harness.bus.endGesture(gesture).ok());

    CHECK(harness.bus.undoDepth() == before + 1);
    CHECK(harness.state.trackIndex(harness.trackId).value() == 2);

    // And the undo goes back to where the row started, not one place up.
    REQUIRE(harness.bus.undo().ok());
    CHECK(harness.state.trackIndex(harness.trackId).value() == 0);
}

TEST_CASE("a new channel comes with its own insert, named after it, and one undo takes both away")
{
    Harness source;
    const auto trackId = TrackId::generate();
    const auto insertId = TrackId::generate();
    REQUIRE(source.bus.execute(std::make_unique<AddTrack>(trackId, "Basse", 0.0, insertId)).ok());

    const auto check = [&](const ProjectState& state)
    {
        REQUIRE(state.findTrack(trackId) != nullptr);
        CHECK(state.findTrack(trackId)->output == insertId);
        REQUIRE(state.buses().size() == 1);
        CHECK(state.buses().front().id == insertId);
        CHECK(state.buses().front().name == "Basse");
    };
    check(source.state);

    // The journal carries the insert: a replay rebuilds the same one.
    ProjectState replayedState;
    const auto registry = CommandRegistry::withBuiltinCommands();
    CommandBus replayed{replayedState, registry};
    for (const auto& envelope : source.bus.journal())
        REQUIRE(replayed.executeSerialized(envelope).ok());
    check(replayedState);

    REQUIRE(source.bus.undo().ok());
    CHECK(source.state.findTrack(trackId) == nullptr);
    CHECK(source.state.buses().empty());
    REQUIRE(source.bus.redo().ok());
    check(source.state);
}

TEST_CASE("a track.add without an insert writes and replays as before schema 11")
{
    auto command = std::make_unique<AddTrack>(TrackId::generate(), "Voix", -1.5);
    CHECK(command->payload().find("insertId") == nullptr);

    Harness harness;
    REQUIRE(harness.bus.execute(std::move(command)).ok());
    CHECK(harness.state.buses().empty());
    CHECK(harness.state.tracks().front().output.isNil());
}

TEST_CASE("with every insert taken, a new channel goes to the master")
{
    Harness harness;
    for (std::size_t index = 0; index < 125; ++index)
        REQUIRE(harness.bus.execute(std::make_unique<AddBus>(TrackId::generate(), "Insert")).ok());

    const auto trackId = TrackId::generate();
    REQUIRE(harness.bus.execute(std::make_unique<AddTrack>(trackId, "Kick", 0.0, TrackId::generate())).ok());
    CHECK(harness.state.findTrack(trackId)->output.isNil());
    CHECK(harness.state.buses().size() == 125);

    REQUIRE(harness.bus.undo().ok());
    CHECK(harness.state.findTrack(trackId) == nullptr);
    CHECK(harness.state.buses().size() == 125);
}
