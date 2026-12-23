// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/ui/model/EffectChoices.h"

#include <algorithm>

#include <doctest/doctest.h>

namespace choices = daw::ui::effectChoices;
using daw::domain::PluginRef;

namespace
{

PluginRef vst(const char* name)
{
    return PluginRef{"VST3", std::string{"id-"} + name, name};
}

std::vector<std::string> texts(const std::vector<choices::Row>& rows)
{
    std::vector<std::string> out;
    for (const auto& row : rows)
        out.push_back((row.heading ? "# " : "") + row.text);
    return out;
}

} // namespace

TEST_CASE("a plugin's family comes from its category, then its name, and the person's answer wins")
{
    using choices::Family;
    CHECK(choices::familyOf("Fx|Reverb", "Supermassive", std::nullopt) == Family::reverb);
    CHECK(choices::familyOf("Fx|EQ", "Pro-Q 3", std::nullopt) == Family::equaliser);
    CHECK(choices::familyOf("Fx|Dynamics", "Thing", std::nullopt) == Family::dynamics);
    CHECK(choices::familyOf("Fx", "ValhallaDelay", std::nullopt) == Family::delay);
    CHECK(choices::familyOf("Fx", "Supermassive", std::nullopt) == Family::other);
    CHECK(choices::familyOf("Fx", "Supermassive", Family::reverb) == Family::reverb);
    // « Valhalla » is not read as « hall », nor « Compo » as « comp ».
    CHECK(choices::familyOf("", "Composer", std::nullopt) == Family::other);
}

TEST_CASE("the picker shows the DAW's effects, the last used, then the families, and filters by every word")
{
    const std::vector<PluginRef> internal{{"internal", "daw.eq", "Égaliseur"},
                                          {"internal", "daw.compressor", "Compresseur"}};
    const std::vector<PluginRef> recent{vst("Pro-Q 3")};
    const std::vector<choices::Installed> installed{{vst("Valhalla Room"), choices::Family::reverb},
                                                    {vst("Pro-Q 3"), choices::Family::equaliser},
                                                    {vst("OTT"), choices::Family::dynamics}};

    const auto all = choices::rows(internal, recent, installed, "");
    CHECK(texts(all) == std::vector<std::string>{"# Effets de Proof Studio",
                                                 "Égaliseur",
                                                 "Compresseur",
                                                 "# Derniers utilisés",
                                                 "Pro-Q 3",
                                                 "# Égaliseurs",
                                                 "Pro-Q 3",
                                                 "# Dynamique",
                                                 "OTT",
                                                 "# Réverbérations",
                                                 "Valhalla Room"});
    CHECK(choices::firstChoice(all) == std::optional<std::size_t>{1});

    // Accents and case aside; a family's name finds its plugins.
    CHECK(texts(choices::rows(internal, recent, installed, "egal")) ==
          std::vector<std::string>{"# Effets de Proof Studio", "Égaliseur", "# Égaliseurs", "Pro-Q 3"});
    CHECK(texts(choices::rows(internal, recent, installed, "réverb")) ==
          std::vector<std::string>{"# Réverbérations", "Valhalla Room"});
    CHECK(texts(choices::rows(internal, recent, installed, "valhalla room")) ==
          std::vector<std::string>{"# Réverbérations", "Valhalla Room"});
    const auto none = choices::rows(internal, recent, installed, "zzz");
    CHECK(none.empty());
    CHECK_FALSE(choices::firstChoice(none).has_value());
}

TEST_CASE("the recent effects: the last used in front, once, five at most")
{
    std::vector<PluginRef> recent;
    for (const auto* name : {"A", "B", "C", "D", "E", "F"})
        recent = choices::afterUse(recent, vst(name));
    CHECK(recent.size() == choices::recentCount);
    CHECK(recent.front().name == "F");
    recent = choices::afterUse(recent, vst("D"));
    CHECK(recent.front().name == "D");
    CHECK(std::count(recent.begin(), recent.end(), vst("D")) == 1);
}
