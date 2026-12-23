// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace daw::app::display
{

// Fluide or léger: how the screen moves on this machine.
//
// A setting of the machine, like where its windows are, and for the reason the
// selection is not in the project: the same project opened on a strong
// machine and a weak one must look the same, and move as each can. It lives in
// the application's settings, in AppData; never in ProjectState, never in the
// history.
//
//   fluide  the frames follow the display (FrameTicker), Direct2D draws
//   léger   thirty frames a second, and JUCE's software renderer instead of
//           Direct2D, for a graphics driver that is the problem
//
// Applied at once, to every window, without a restart.

[[nodiscard]] bool isLight(const juce::PropertySet* settings);
void setLight(juce::PropertySet* settings, bool light);

// The first launch where the person never chose: a modest machine (under
// 8 GB of memory or under four hardware threads) is set to léger, and true is
// returned, once, to say so. A choice made is never redone.
[[nodiscard]] bool chooseForMachine(juce::PropertySet* settings, int megabytes, int threads);

// « Verre »: on by default, off by default on a modest machine (the rule above), and kept
// off once the measure finds the glass too slow here (ui::FrozenGlass::onTooSlow). Off, the light pace too,
// every floating piece lays a plain veil of its shape.
[[nodiscard]] bool isGlass(const juce::PropertySet* settings, int megabytes, int threads);
void setGlass(juce::PropertySet* settings, bool on);

// Clair or sombre, kept with the same settings. Unlike the
// pace, read once at launch: every component keeps the colours it was built
// with, so a change shows at the next launch.
[[nodiscard]] bool isDark(const juce::PropertySet* settings);
void setDark(juce::PropertySet* settings, bool dark);

// The language of the screen, kept with the same settings and read once at launch, before any
// text is. Never chosen, it follows the display language of Windows: English unless that one is French.
[[nodiscard]] bool isEnglish(const juce::PropertySet* settings);
void setEnglish(juce::PropertySet* settings, bool english);

// « Réduire les animations ». Never chosen, it follows « Afficher les animations » of Windows.
[[nodiscard]] bool isReduced(const juce::PropertySet* settings);
void setReduced(juce::PropertySet* settings, bool reduced);

// The pace of every FrameTicker, and the renderer of every window open.
void apply(bool light);

// For a window opened later: its renderer, as the setting says.
void applyTo(juce::ComponentPeer& peer);

// The name of the renderer a window draws with, for the verification.
[[nodiscard]] juce::String rendererOf(juce::ComponentPeer& peer);

} // namespace daw::app::display
