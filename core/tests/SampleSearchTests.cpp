// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/domain/Tr.h"
#include "daw/ui/model/SampleSearch.h"

#include <algorithm>
#include <string>
#include <vector>

#include <doctest/doctest.h>

using namespace daw::ui;

namespace
{

SearchEntry entry(const std::string& folders, const std::string& name)
{
    return {folders + "/" + name + ".wav", searchWords(name), searchWords(folders)};
}

std::vector<std::string> found(const std::vector<SearchEntry>& entries, const std::string& query)
{
    std::vector<std::string> names;
    for (const auto& hit : searchSamples(entries, query, 50))
        names.push_back(entries[hit.entry].path);
    return names;
}

} // namespace

TEST_CASE("a name is cut into lowercase words, letters apart from digits")
{
    CHECK(searchWords("Kick_House-01") == std::vector<std::string>{"kick", "house", "01"});
    CHECK(searchWords("Kick808 Hard") == std::vector<std::string>{"kick", "808", "hard"});
    CHECK(searchWords("  ") == std::vector<std::string>{});
    CHECK(searchWords("Café Snare") == std::vector<std::string>{"caf\xc3\xa9", "snare"});
}

TEST_CASE("a query word meets a name word: same, prefix, typo, family, nothing")
{
    CHECK(wordMatch("kick", "kick") == 1.0);
    CHECK(wordMatch("kick", "kicks") > wordMatch("kcik", "kick"));
    CHECK(wordMatch("hous", "house") > 0.8);
    CHECK(wordMatch("kcik", "kick") > wordMatch("house", "club"));
    CHECK(wordMatch("house", "club") > 0.0);
    CHECK(wordMatch("house", "techno") > 0.0);
    CHECK(wordMatch("kick", "bd") > 0.0);
    CHECK(wordMatch("kick", "snare") == 0.0);

    // Too short to guess from: "h" starts "hat" and "house" alike.
    CHECK(wordMatch("h", "house") == 0.0);
    CHECK(wordMatch("hat", "hit") == 0.0);
}

TEST_CASE("kick house: the house kicks first, then the club and techno ones, then half matches")
{
    const std::vector<SearchEntry> entries{
        entry("Pack", "Snare House"),
        entry("Pack", "Kick Club 01"),
        entry("Pack", "Kick House"),
        entry("Pack", "Hat Trap"),
        entry("Pack", "Kick Techno"),
        entry("Pack", "Kick 808"),
    };

    const auto names = found(entries, "kick house");
    REQUIRE(names.size() == 5);
    CHECK(names[0] == "Pack/Kick House.wav");
    // Same score for both styles next to house: the shorter name first.
    CHECK(names[1] == "Pack/Kick Techno.wav");
    CHECK(names[2] == "Pack/Kick Club 01.wav");
    // Half the query each: the shorter name first, then by path.
    CHECK(names[3] == "Pack/Kick 808.wav");
    CHECK(names[4] == "Pack/Snare House.wav");
}

TEST_CASE("the folders speak for the files in them")
{
    const std::vector<SearchEntry> entries{
        entry("Club Pack/Kicks", "01"),
        entry("Club Pack/Snares", "01"),
        entry("Trap Pack/Kicks", "01"),
    };

    const auto names = found(entries, "kick house");
    REQUIRE(names.size() == 3);
    CHECK(names[0] == "Club Pack/Kicks/01.wav");
}

TEST_CASE("typos and a missing letter still find the sample")
{
    const std::vector<SearchEntry> entries{entry("Pack", "Clap Tight"), entry("Pack", "Snare Tight")};

    CHECK(found(entries, "calp").front() == "Pack/Clap Tight.wav");
    CHECK(found(entries, "snre").front() == "Pack/Snare Tight.wav");
    CHECK(found(entries, "").empty());
    CHECK(found(entries, "violon").empty());
}

namespace
{

using daw::domain::kit::Role;

SearchEntry measured(const std::string& name, Role role, int bright, int length, double seconds = 0.2)
{
    auto sound = entry("Pack", name);
    SoundFacts facts;
    facts.role = role;
    facts.bright = bright;
    facts.length = length;
    facts.seconds = seconds;
    sound.facts = facts;
    return sound;
}

std::vector<std::string> sounds(const std::vector<SearchEntry>& entries, const std::string& query)
{
    std::vector<std::string> names;
    for (const auto index : searchSounds(entries, readQuery(query), {}))
        names.push_back(entries[index].path);
    return names;
}

} // namespace

TEST_CASE("the words the index can answer are read apart from the names")
{
    const auto query = readQuery("Kick sombre court club");
    REQUIRE(query.roles == std::vector<Role>{Role::kick});
    CHECK(query.bright == -1);
    CHECK(query.length == -1);
    CHECK(query.names == std::vector<std::string>{"club"});
    CHECK(query.readings == std::vector<std::string>{"kick", "sombre", "court"});

    CHECK(readQuery("charley").roles == std::vector<Role>{Role::closedHat, Role::openHat});
    CHECK(readQuery("charley ouvert").roles == std::vector<Role>{Role::openHat});
    CHECK(readQuery("808 en la").pitchClass == 9);
    CHECK(readQuery("808 la#").pitchClass == 10);
    CHECK(readQuery("boucle 140").loop);
    CHECK(readQuery("boucle 140").bpm == 140.0);

    // « la », alone, is a word; « 01 » and « 500 » are no tempo.
    CHECK_FALSE(readQuery("la nuit").pitchClass.has_value());
    CHECK(readQuery("la nuit").names == std::vector<std::string>{"la", "nuit"});
    CHECK_FALSE(readQuery("kick 01").bpm.has_value());
    CHECK_FALSE(readQuery("kick 500").bpm.has_value());
    CHECK(readQuery("  ").empty());
}

TEST_CASE("a measured sound answers by what it measures, an unmeasured one by its name")
{
    const std::vector<SearchEntry> entries{
        measured("Dark One", Role::kick, -1, 0),
        measured("Bright One", Role::kick, 1, 0),
        measured("Dark Snare", Role::snare, -1, 0),
        entry("Pack", "Kick Not Yet"),
        entry("Pack", "Clap Not Yet"),
    };

    CHECK(sounds(entries, "kick sombre") == std::vector<std::string>{"Pack/Dark One.wav"});
    CHECK(sounds(entries, "snare") == std::vector<std::string>{"Pack/Dark Snare.wav"});

    // A word the name cannot say leaves out what is not measured.
    CHECK(sounds(entries, "sombre") == std::vector<std::string>{"Pack/Dark One.wav", "Pack/Dark Snare.wav"});

    // Measured kicks by their role, the one not measured by its name.
    const auto kicks = sounds(entries, "kick");
    CHECK(kicks.size() == 3);
    CHECK(std::find(kicks.begin(), kicks.end(), "Pack/Kick Not Yet.wav") != kicks.end());
    CHECK(std::find(kicks.begin(), kicks.end(), "Pack/Clap Not Yet.wav") == kicks.end());
}

TEST_CASE("no query shows what the place keeps, by name")
{
    const std::vector<SearchEntry> entries{entry("A", "Zed"), entry("B", "Alpha"), entry("A", "Beta")};
    std::vector<std::string> names;
    for (const auto index : searchSounds(
             entries, readQuery(""), [](const SearchEntry& sound) { return sound.path.starts_with("A/"); }))
        names.push_back(entries[index].path);
    CHECK(names == std::vector<std::string>{"A/Beta.wav", "A/Zed.wav"});
}

TEST_CASE("each sample is placed by thirds among those of its own role")
{
    std::vector<SearchEntry> entries;
    for (int index = 0; index < 6; ++index)
    {
        auto sound = entry("Kicks", "K" + std::to_string(index));
        SoundFacts facts;
        facts.role = Role::kick;
        facts.features.centroidHz = 100.0 + index * 100.0;
        facts.features.lengthSeconds = 1.0 - index * 0.1;
        sound.facts = facts;
        entries.push_back(std::move(sound));
    }
    // A hat far brighter than any kick, alone of its role: it stands out from nothing.
    auto hat = entry("Hats", "H");
    SoundFacts facts;
    facts.role = Role::closedHat;
    facts.features.centroidHz = 9000.0;
    hat.facts = facts;
    entries.push_back(std::move(hat));

    rankFacts(entries);
    CHECK(entries[0].facts->bright == -1);
    CHECK(entries[1].facts->bright == -1);
    CHECK(entries[2].facts->bright == 0);
    CHECK(entries[3].facts->bright == 0);
    CHECK(entries[5].facts->bright == 1);
    CHECK(entries[0].facts->length == 1);
    CHECK(entries[5].facts->length == -1);
    CHECK(entries[6].facts->bright == 0);
}

TEST_CASE("a column sorts both ways, and what has no value stays last")
{
    std::vector<SearchEntry> entries{measured("Long", Role::kick, 0, 0, 3.0),
                                     measured("Short", Role::kick, 0, 0, 0.1),
                                     entry("Pack", "Unmeasured"),
                                     measured("Mid", Role::kick, 0, 0, 1.0)};
    std::vector<std::size_t> order{0, 1, 2, 3};
    sortSounds(entries, order, SoundColumn::seconds, true);
    CHECK(order == std::vector<std::size_t>{1, 3, 0, 2});
    sortSounds(entries, order, SoundColumn::seconds, false);
    CHECK(order == std::vector<std::size_t>{0, 3, 1, 2});

    auto kept = order;
    sortSounds(entries, kept, SoundColumn::relevance, true);
    CHECK(kept == order);
}

TEST_CASE("on an English screen, the English words of a search are facts too")
{
    // A French search on a pack called « Dark » keeps finding its name.
    CHECK(readQuery("kick dark").names == std::vector<std::string>{"dark"});

    struct English
    {
        English() { daw::setLanguage(daw::Language::english, {}); }
        ~English() { daw::setLanguage(daw::Language::french); }
    } const english;
    const auto query = readQuery("Kick dark short club");
    REQUIRE(query.roles == std::vector<Role>{Role::kick});
    CHECK(query.bright == -1);
    CHECK(query.length == -1);
    CHECK(query.names == std::vector<std::string>{"club"});
    CHECK(readQuery("open hat").roles == std::vector<Role>{Role::openHat});
    CHECK(readQuery("808 in A").pitchClass == 9);
    CHECK(readQuery("loop 140").loop);
    CHECK(readQuery("loop 140").bpm == 140.0);
    CHECK(readQuery("kick sombre").bright == -1); // the French words stay read
}
