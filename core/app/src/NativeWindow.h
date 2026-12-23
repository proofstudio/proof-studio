// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace daw::app::native
{

// What the system says is under a point of the screen, asked of the window's
// own procedure the way Windows asks it (WM_NCHITTEST): "caption", "minimise",
// "maximise", "close", "edge" or "client". "unsupported" on another system.
//
// For the verification: the title bar is a caption because Windows is told so,
// and only asking Windows proves it.
[[nodiscard]] juce::String hitTest(juce::ComponentPeer& peer, juce::Point<int> screen);

// Puts the thread that calls it under the normal priority, for work done behind the
// person's (the measure of the samples). Nothing on another system.
void lowerThisThread();

// A double-click on the caption, delivered as Windows delivers it. False on
// another system.
bool doubleClickCaption(juce::ComponentPeer& peer, juce::Point<int> screen);

// What Windows says of a window and of the screen, for a check that does not
// see a window shown: the window's own state (« réduite », « cachée »,
// « affichée ») and the window in the foreground, its title and whether it is
// this process's. "unsupported" on another system.
[[nodiscard]] juce::String windowState(juce::ComponentPeer& peer);
[[nodiscard]] juce::String foreground();
// The window Windows puts under a point of the screen (logical pixels, as JUCE
// gives them), named like the one in the foreground: for the hand of the
// verifications, whose clicks a window over its point swallows.
[[nodiscard]] juce::String atPoint(juce::Point<int> screen);

// The real mouse moved a pixel and back, as a hand would: Windows lets a
// notification left on the screen go only when the machine is touched, and the
// clicks of the verifications go to it until then. The
// milliseconds since the last input Windows counts, after it; -1 when Windows
// refused it, or on another system.
int touchMouse();

// A window of Windows' shell (a notification) shown over the window of a peer,
// named; empty when there is none (one came during a pass and
// stayed, the machine untouched, and took the clicks of a hundred steps).
[[nodiscard]] juce::String shellOver(juce::ComponentPeer& peer);

// The frame of Windows in a window whose title bar is Proof's own. JUCE
// lays it a pixel into the window, left and right, for the system's shadow; the
// software renderer of the light display leaves it showing there, a light line
// down each side. False takes it away, with the shadow; true gives JUCE's back.
// Nothing for a window with Windows' title bar or without its shadow, or on
// another system.
void systemFrame(juce::ComponentPeer& peer, bool shown);

// The window's client area as the screen shows it, what Windows draws over it
// included, in physical pixels: a line of Windows is on no picture of the
// components. With `layered`, the translucent windows over it too (a menu). Invalid on
// another system.
[[nodiscard]] juce::Image onScreen(juce::ComponentPeer& peer, bool layered = false);

// Out of Windows' power throttling (EcoQoS), for the execution speed and the
// timer resolution: with the display off, or the window
// hidden, Windows slows a process it thinks is in the background, and the
// message thread of a DAW that plays then reads its meters, its loop and its
// sound card half a second late. False when Windows refused, or on another
// system.
bool keepFullSpeed();

// Windows' file dialog shown by this process (the export's went behind Proof, unseen), as Windows
// says it: its title, whether its owner is the window of `peer` (an owned window is always above its owner),
// whether it is in the foreground, and its handle for close(). An empty title when none is shown, or on
// another system.
struct FileDialog
{
    juce::String title;
    bool ownedByPeer{false};
    bool inFront{false};
    void* handle{nullptr};
};
[[nodiscard]] FileDialog fileDialog(juce::ComponentPeer& peer);
// Closes it as its « Annuler » does. Nothing on another system.
void close(const FileDialog& dialog);
// Whether Windows gives the window clicks: an owned dialog disables its owner while it is shown. True on
// another system.
[[nodiscard]] bool enabled(juce::ComponentPeer& peer);

// Whether Windows was told not to animate (« Afficher les animations », off): what
// « Réduire les animations » follows until it is chosen. False on another system.
[[nodiscard]] bool animationsOff();

} // namespace daw::app::native
